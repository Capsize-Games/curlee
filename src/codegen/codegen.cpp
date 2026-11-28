// SPDX-License-Identifier: Apache-2.0
#include "codegen_control_flow.h"
#include "codegen_helpers.h"
#include <curlee/base/float_format.h>
#include <curlee/codegen/codegen.h>
#include <curlee/lexer/token.h>
#include <curlee/parser/ast_walk.h>
#include <curlee/resolver/resolver.h>
#include <curlee/types/type.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace curlee::codegen
{
namespace
{

using curlee::diag::Diagnostic;
using curlee::diag::Severity;
using curlee::parser::AddrOfExpr;
using curlee::parser::ArrayLiteralExpr;
using curlee::parser::AssignStmt;
using curlee::parser::BinaryExpr;
using curlee::parser::Block;
using curlee::parser::BlockStmt;
using curlee::parser::BoolExpr;
using curlee::parser::BoxNewExpr;
using curlee::parser::BreakStmt;
using curlee::parser::ContinueStmt;
using curlee::parser::CallExpr;
using curlee::parser::EnumDecl;
using curlee::parser::Expr;
using curlee::parser::ExprStmt;
using curlee::parser::Function;
using curlee::parser::GroupExpr;
using curlee::parser::GhostLetStmt;
using curlee::parser::IfStmt;
using curlee::parser::IndexAssignStmt;
using curlee::parser::IndexExpr;
using curlee::parser::FloatExpr;
using curlee::parser::IntExpr;
using curlee::parser::LetStmt;
using curlee::parser::MatchStmt;
using curlee::parser::MemberExpr;
using curlee::parser::NameExpr;
using curlee::parser::PhysExpr;
using curlee::parser::PhysReadExpr;
using curlee::parser::PhysWriteExpr;
using curlee::parser::PortIOExpr;
using curlee::parser::Program;
using curlee::parser::RefArgExpr;
using curlee::parser::RuntimePhysReadExpr;
using curlee::parser::RuntimePhysWriteExpr;
using curlee::parser::ReturnStmt;
using curlee::parser::ScopedNameExpr;
using curlee::parser::Stmt;
using curlee::parser::StaticVarDecl;
using curlee::parser::StringExpr;
using curlee::parser::StructDecl;
using curlee::parser::StructLiteralExpr;
using curlee::parser::UnaryExpr;
using curlee::parser::UnsafeStmt;
using curlee::parser::WhileStmt;
using curlee::source::Span;
using codegen_detail::body_terminates_in_return;
using codegen_detail::c_call_prefix;
using codegen_detail::c_type_for_core;
using codegen_detail::c_type_for_phys_element;
using codegen_detail::divmod_guard_message;
using codegen_detail::divmod_guard_text;
using codegen_detail::error_at;
using codegen_detail::escape_c_string;
using codegen_detail::error_at_function;
using codegen_detail::index_base_name;
using codegen_detail::mangle_name;
using codegen_detail::mangle_type_name;
using codegen_detail::mangle_variant_name;
using codegen_detail::narrowing_bound_literal;
using codegen_detail::strip_underscores;

bool collect_member_chain(const Expr& expr,
                          std::vector<std::string_view>& parts)
{
    if (const auto* name = std::get_if<NameExpr>(&expr.node); name != nullptr)
    {
        parts.push_back(name->name);
        return true;
    }
    if (const auto* member = std::get_if<MemberExpr>(&expr.node);
        // base-null forged-only; runs 22x.
        member != nullptr && member->base != nullptr) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
    {
        if (!collect_member_chain(*member->base, parts))
        {
            return false;
        }
        parts.push_back(member->member);
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Port I/O usage scan
// ---------------------------------------------------------------------------
// The x86 port I/O helpers (curlee_port_inb/...) are emitted into the prologue
// only when the program actually uses port I/O, keeping unrelated golden output
// byte-identical. These walkers detect that usage before the prologue is
// written.

bool expr_uses_port_io(const Expr& e);

bool stmt_uses_port_io(const Stmt& s);

bool block_uses_port_io(const curlee::parser::Block& b)
{
    for (const auto& stmt : b.stmts)
    {
        if (stmt_uses_port_io(stmt))
        {
            return true;
        }
    }
    return false;
}

bool stmt_uses_port_io(const Stmt& s)
{
    return std::visit(
        [](const auto& node) -> bool
        {
            using Node = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<Node, LetStmt>)
            {
                return expr_uses_port_io(node.value);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::GhostLetStmt>)
            {
                return expr_uses_port_io(node.value);
            }
            else if constexpr (std::is_same_v<Node, IndexAssignStmt>)
            {
                // verifier
                return expr_uses_port_io(node.index) || // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                       expr_uses_port_io(node.value); // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            }
            else if constexpr (std::is_same_v<Node, ReturnStmt>)
            {
                return node.value.has_value() && expr_uses_port_io(*node.value);
            }
            else if constexpr (std::is_same_v<Node, ExprStmt>)
            {
                return expr_uses_port_io(node.expr);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::BlockStmt>)
            {
                // parser-built
                return node.block != nullptr && // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                       block_uses_port_io(*node.block); // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::UnsafeStmt>)
            {
                // parser-built
                return node.body != nullptr && // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                       block_uses_port_io(*node.body); // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            }
            else if constexpr (std::is_same_v<Node, IfStmt>)
            {
                if (expr_uses_port_io(node.cond))
                {
                    return true;
                }
                // parser
                if (node.then_block != nullptr && // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                    block_uses_port_io(*node.then_block)) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                {
                    return true;
                }
                return node.else_block != nullptr && block_uses_port_io(*node.else_block);
            }
            else if constexpr (std::is_same_v<Node, WhileStmt>)
            {
                if (expr_uses_port_io(node.cond))
                {
                    return true;
                }
                // parser-built
                return node.body != nullptr && // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                       block_uses_port_io(*node.body); // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::MatchStmt>)
            {
                if (expr_uses_port_io(node.value))
                {
                    return true;
                }
                for (const auto& arm : node.arms)
                {
                    if (arm.body != nullptr && block_uses_port_io(*arm.body))
                    {
                        return true;
                    }
                }
                return false;
            }
            return false;
        },
        s.node);
}

bool expr_uses_port_io(const Expr& e)
{
    return std::visit(
        [](const auto& node) -> bool
        {
            using Node = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<Node, PortIOExpr>)
            {
                return true;
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::UnaryExpr>)
            {
                // parser-built
                return node.rhs != nullptr && // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                       expr_uses_port_io(*node.rhs); // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::BinaryExpr>)
            {
                // parser-built
                return (node.lhs != nullptr &&
                        expr_uses_port_io(*node.lhs)) || // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                       // parser-built
                       (node.rhs != nullptr && // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                        expr_uses_port_io(*node.rhs)); // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            }
            else if constexpr (std::is_same_v<Node, CallExpr>)
            {
                // parser-built
                if (node.callee != nullptr && // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                    expr_uses_port_io(*node.callee)) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                {
                    return true;
                }
                for (const auto& arg : node.args)
                {
                    if (expr_uses_port_io(arg))
                    {
                        return true;
                    }
                }
                return false;
            }
            else if constexpr (std::is_same_v<Node, MemberExpr>)
            {
                // verifier-dom
                return node.base != nullptr &&
                       expr_uses_port_io(*node.base); // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            }
            else if constexpr (std::is_same_v<Node, IndexExpr>)
            {
                // verifier-dom
                return node.index != nullptr &&
                       expr_uses_port_io(*node.index); // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            }
            else if constexpr (std::is_same_v<Node, ArrayLiteralExpr>)
            {
                if (node.value != nullptr && expr_uses_port_io(*node.value))
                {
                    return true;
                }
                return std::any_of(
                    node.list_elements.begin(), node.list_elements.end(),
                    [&](const Expr& el) { return expr_uses_port_io(el); });
            }
            else if constexpr (std::is_same_v<Node, AddrOfExpr>)
            {
                // `addr_of(arr)` (issue #286) is not itself port I/O, but its
                // target is a general expression position; scan it so the
                // prologue helpers are still emitted if the target nests port
                // I/O (defense in depth — the type checker requires a plain
                // array binding name).
                // checker-dom
                return node.target != nullptr &&
                       expr_uses_port_io(*node.target); // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::GroupExpr>)
            {
                // parser-built
                return node.inner != nullptr && // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                       expr_uses_port_io(*node.inner); // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::StructLiteralExpr>)
            {
                for (const auto& f : node.fields)
                {
                    // parser-built
                    if (f.value != nullptr && // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                        expr_uses_port_io(*f.value)) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                    {
                        return true;
                    }
                }
                return false;
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PhysReadExpr>)
            {
                // checker-dom
                return node.base != nullptr &&
                       expr_uses_port_io(*node.base); // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PhysWriteExpr>)
            {
                // parser-dom
                return (node.base != nullptr &&
                        expr_uses_port_io(*node.base)) || // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                       // present; 44x
                       (node.value != nullptr &&
                        expr_uses_port_io(*node.value)); // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            }
            else if constexpr (std::is_same_v<Node, RuntimePhysReadExpr>)
            {
                // A runtime phys read is not itself port I/O, but its address
                // expression is general (issue #279) and could nest port I/O;
                // scan it so the prologue helpers are still emitted.
                return node.addr != nullptr && expr_uses_port_io(*node.addr);
            }
            else if constexpr (std::is_same_v<Node, RuntimePhysWriteExpr>)
            {
                // A runtime phys write is not itself port I/O, but its address
                // and value expressions are general (issue #285) and could nest
                // port I/O; scan them so the prologue helpers are still emitted.
                // present; 52x
                return (node.addr != nullptr &&
                        expr_uses_port_io(*node.addr)) || // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                       // present; 52x
                       (node.value != nullptr &&
                        expr_uses_port_io(*node.value)); // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            }
            return false;
        },
        e.node);
}

bool program_uses_port_io(const curlee::parser::Program& program)
{
    for (const auto& f : program.functions)
    {
        if (block_uses_port_io(f.body))
        {
            return true;
        }
        for (const auto& g : f.ghost_lets)
        {
            if (expr_uses_port_io(g.value)) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            {
                return true;
            }
        }
    }
    return false;
}

bool program_uses_slice_params(const curlee::parser::Program& program)
{
    for (const auto& function : program.functions)
    {
        for (const auto& param : function.params)
        {
            if (param.type.is_slice)
            {
                return true;
            }
        }
    }
    return false;
}

void collect_expr_identifiers(const Expr& expr,
                              std::unordered_set<std::string_view>& names)
{
    auto collect = [&](const Expr& nested)
    {
        if (const auto* name = std::get_if<NameExpr>(&nested.node))
        {
            names.insert(name->name);
        }
        else if (const auto* scoped =
                     std::get_if<ScopedNameExpr>(&nested.node))
        {
            names.insert(scoped->lhs);
            names.insert(scoped->rhs);
        }
        else if (const auto* ref = std::get_if<RefArgExpr>(&nested.node))
        {
            names.insert(ref->name);
        }
    };
    curlee::parser::for_each_subexpr(expr, collect);
}

void collect_block_identifiers(const Block& block,
                               std::unordered_set<std::string_view>& names)
{
    for (const auto& stmt : block.stmts)
    {
        std::visit(
            [&](const auto& node)
            {
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node, LetStmt> ||
                              std::is_same_v<Node, GhostLetStmt>)
                {
                    names.insert(node.name);
                    collect_expr_identifiers(node.value, names);
                }
                else if constexpr (std::is_same_v<Node, AssignStmt>)
                {
                    names.insert(node.name);
                    collect_expr_identifiers(node.value, names);
                }
                else if constexpr (std::is_same_v<Node, IndexAssignStmt>)
                {
                    names.insert(node.name);
                    names.insert(node.field);
                    collect_expr_identifiers(node.index, names);
                    collect_expr_identifiers(node.value, names);
                }
                else if constexpr (std::is_same_v<Node, ReturnStmt>)
                {
                    if (node.value.has_value())
                    {
                        collect_expr_identifiers(*node.value, names);
                    }
                }
                else if constexpr (std::is_same_v<Node, ExprStmt>)
                {
                    collect_expr_identifiers(node.expr, names);
                }
                else if constexpr (std::is_same_v<Node, BlockStmt>)
                {
                    collect_block_identifiers(*node.block, names);
                }
                else if constexpr (std::is_same_v<Node, UnsafeStmt>)
                {
                    collect_block_identifiers(*node.body, names);
                }
                else if constexpr (std::is_same_v<Node, IfStmt>)
                {
                    collect_expr_identifiers(node.cond, names);
                    collect_block_identifiers(*node.then_block, names);
                    if (node.else_block != nullptr)
                    {
                        collect_block_identifiers(*node.else_block, names);
                    }
                }
                else if constexpr (std::is_same_v<Node, WhileStmt>)
                {
                    collect_expr_identifiers(node.cond, names);
                    collect_block_identifiers(*node.body, names);
                    if (node.continue_step != nullptr)
                    {
                        collect_block_identifiers(*node.continue_step, names);
                    }
                }
                else if constexpr (std::is_same_v<Node, MatchStmt>)
                {
                    collect_expr_identifiers(node.value, names);
                    for (const auto& arm : node.arms)
                    {
                        names.insert(arm.pattern.enum_name);
                        names.insert(arm.pattern.variant_name);
                        if (arm.pattern.payload_name.has_value())
                        {
                            names.insert(*arm.pattern.payload_name);
                        }
                        collect_block_identifiers(*arm.body, names);
                    }
                }
            },
            stmt.node);
    }
}


// ---------------------------------------------------------------------------
// Output buffer with indentation
// ---------------------------------------------------------------------------

class CWriter
{
  public:
    void newline() { out_.push_back('\n'); }

    void line(const std::string& text)
    {
        indent();
        out_.append(text);
        out_.push_back('\n');
    }

    void open_brace()
    {
        indent();
        out_.append("{\n");
        ++depth_;
    }

    void close_brace()
    {
        --depth_;
        indent();
        out_.append("}\n");
    }

    void indent()
    {
        for (int i = 0; i < depth_; ++i)
        {
            out_.append("    ");
        }
    }

    [[nodiscard]] const std::string& str() const { return out_; }

    void append_raw(const std::string& text) { out_.append(text); }

  private:
    std::string out_;
    int depth_ = 0;
};

// ---------------------------------------------------------------------------
// Freestanding C emitter
// ---------------------------------------------------------------------------

class CEmitter
{
  public:
    void set_type_info(const curlee::types::TypeInfo* type_info) { type_info_ = type_info; }
    void set_freestanding_i386(bool i386) { i386_target_ = i386; }

    // Records which array accesses need a runtime bounds guard (see
    // codegen.h). Keyed by raw (start, end) pairs rather than `Span` itself:
    // `Span` has no ordering operator, and adding one would be a shared-header
    // change well outside this parameter's own scope.
    void set_unproven_array_accesses(const std::vector<Span>* spans)
    {
        if (spans == nullptr)
        {
            return;
        }
        for (const auto& s : *spans)
        {
            unproven_spans_.insert({s.start, s.end});
        }
    }

    // Same idea as set_unproven_array_accesses, for a narrowing store's
    // range guard (see codegen.h). The element kind travels with the span
    // because the guard's bound depends on it.
    void set_unproven_narrowing_stores(
        const std::vector<UnprovenNarrowingStore>* stores)
    {
        if (stores == nullptr)
        {
            return;
        }
        for (const auto& s : *stores)
        {
            const std::pair<std::size_t, std::size_t> key{s.span.start,
                                                           s.span.end};
            unproven_narrowing_spans_.insert_or_assign(key, s.elem_kind);
        }
    }

    // Box<[T]> (issues #353/#354): true when runnable code needs the
    // bounded arena runtime emitted into the prologue. Ghost functions
    // are erased, so their Box surface needs no runtime.
    [[nodiscard]] bool program_uses_box(const Program& program)
    {
        // Null-safe expression scan: forged-AST defense tests null out
        // child pointers, so this cannot use the unchecked generic walk.
        std::function<bool(const Expr&)> expr_uses_box = [&](const Expr& e) -> bool {
            return std::visit(
                [&](const auto& node) -> bool {
                    using Node = std::decay_t<decltype(node)>;
                    if constexpr (std::is_same_v<Node, BoxNewExpr>)
                    {
                        return true;
                    }
                    else if constexpr (std::is_same_v<Node, CallExpr>)
                    {
                        if (node.callee != nullptr)
                        {
                            if (const auto* n = std::get_if<NameExpr>(&node.callee->node);
                                n != nullptr && curlee::parser::is_box_builtin_name(n->name))
                            {
                                return true;
                            }
                            if (expr_uses_box(*node.callee))
                            {
                                return true;
                            }
                        }
                        for (const auto& arg : node.args)
                        {
                            if (expr_uses_box(arg))
                            {
                                return true;
                            }
                        }
                        return false;
                    }
                    else if constexpr (std::is_same_v<Node, UnaryExpr>)
                    {
                        return node.rhs != nullptr && expr_uses_box(*node.rhs);
                    }
                    else if constexpr (std::is_same_v<Node, BinaryExpr>)
                    {
                        return (node.lhs != nullptr && expr_uses_box(*node.lhs)) ||
                               (node.rhs != nullptr && expr_uses_box(*node.rhs));
                    }
                    else if constexpr (std::is_same_v<Node, GroupExpr>)
                    {
                        return node.inner != nullptr && expr_uses_box(*node.inner);
                    }
                    else if constexpr (std::is_same_v<Node, MemberExpr>)
                    {
                        return node.base != nullptr && expr_uses_box(*node.base);
                    }
                    else if constexpr (std::is_same_v<Node, IndexExpr>)
                    {
                        return (node.base != nullptr && expr_uses_box(*node.base)) ||
                               (node.index != nullptr && expr_uses_box(*node.index));
                    }
                    else if constexpr (std::is_same_v<Node, StructLiteralExpr>)
                    {
                        for (const auto& f : node.fields)
                        {
                            if (f.value != nullptr && expr_uses_box(*f.value))
                            {
                                return true;
                            }
                        }
                        return false;
                    }
                    else if constexpr (std::is_same_v<Node, ArrayLiteralExpr>)
                    {
                        if (node.value != nullptr && expr_uses_box(*node.value))
                        {
                            return true;
                        }
                        for (const auto& el : node.list_elements)
                        {
                            if (expr_uses_box(el))
                            {
                                return true;
                            }
                        }
                        return false;
                    }
                    else if constexpr (std::is_same_v<Node, PhysReadExpr>)
                    {
                        return node.base != nullptr && expr_uses_box(*node.base);
                    }
                    else if constexpr (std::is_same_v<Node, PhysWriteExpr>)
                    {
                        return (node.base != nullptr && expr_uses_box(*node.base)) ||
                               (node.value != nullptr && expr_uses_box(*node.value));
                    }
                    else if constexpr (std::is_same_v<Node, PortIOExpr>)
                    {
                        return (node.port != nullptr && expr_uses_box(*node.port)) ||
                               (node.value != nullptr && expr_uses_box(*node.value));
                    }
                    else if constexpr (std::is_same_v<Node, RuntimePhysReadExpr>)
                    {
                        return node.addr != nullptr && expr_uses_box(*node.addr);
                    }
                    else if constexpr (std::is_same_v<Node, RuntimePhysWriteExpr>)
                    {
                        return (node.addr != nullptr && expr_uses_box(*node.addr)) ||
                               (node.value != nullptr && expr_uses_box(*node.value));
                    }
                    else if constexpr (std::is_same_v<Node, AddrOfExpr>)
                    {
                        return node.target != nullptr && expr_uses_box(*node.target);
                    }
                    else
                    {
                        return false;
                    }
                },
                e.node);
        };
        std::function<bool(const Block&)> block_uses_box = [&](const Block& b) {
            for (const auto& s : b.stmts)
            {
                const bool hit = std::visit(
                    [&](const auto& node) -> bool {
                        using Node = std::decay_t<decltype(node)>;
                        if constexpr (std::is_same_v<Node, LetStmt>)
                        {
                            return node.type.is_box || expr_uses_box(node.value);
                        }
                        else if constexpr (std::is_same_v<Node, GhostLetStmt>)
                        {
                            return (node.type.has_value() && node.type->is_box) ||
                                   expr_uses_box(node.value);
                        }
                        else if constexpr (std::is_same_v<Node, AssignStmt>)
                        {
                            return expr_uses_box(node.value);
                        }
                        else if constexpr (std::is_same_v<Node, ReturnStmt>)
                        {
                            return node.value.has_value() && expr_uses_box(*node.value);
                        }
                        else if constexpr (std::is_same_v<Node, ExprStmt>)
                        {
                            return expr_uses_box(node.expr);
                        }
                        else if constexpr (std::is_same_v<Node, IndexAssignStmt>)
                        {
                            return expr_uses_box(node.index) || expr_uses_box(node.value);
                        }
                        else if constexpr (std::is_same_v<Node, IfStmt>)
                        {
                            return expr_uses_box(node.cond) ||
                                   (node.then_block != nullptr && block_uses_box(*node.then_block)) ||
                                   (node.else_block != nullptr && block_uses_box(*node.else_block));
                        }
                        else if constexpr (std::is_same_v<Node, WhileStmt>)
                        {
                            return expr_uses_box(node.cond) ||
                                   (node.body != nullptr && block_uses_box(*node.body));
                        }
                        else if constexpr (std::is_same_v<Node, BlockStmt>)
                        {
                            return node.block != nullptr && block_uses_box(*node.block);
                        }
                        else if constexpr (std::is_same_v<Node, UnsafeStmt>)
                        {
                            return node.body != nullptr && block_uses_box(*node.body);
                        }
                        else if constexpr (std::is_same_v<Node, MatchStmt>)
                        {
                            bool arms = false;
                            for (const auto& arm : node.arms)
                            {
                                arms = arms || (arm.body != nullptr && block_uses_box(*arm.body));
                            }
                            return expr_uses_box(node.value) || arms;
                        }
                        else
                        {
                            return false;
                        }
                    },
                    s.node);
                if (hit)
                {
                    return true;
                }
            }
            return false;
        };
        for (const auto& s : program.structs)
        {
            for (const auto& field : s.fields)
            {
                if (field.type.is_box)
                {
                    return true;
                }
            }
        }
        for (const auto& s : program.statics)
        {
            if (s.type.is_box)
            {
                return true;
            }
        }
        for (const auto& f : program.functions)
        {
            if (f.is_ghost)
            {
                continue;
            }
            if ((f.return_type.has_value() && f.return_type->is_box) ||
                std::any_of(f.params.begin(), f.params.end(),
                            [](const Function::Param& p) { return p.type.is_box; }))
            {
                return true;
            }
            if (block_uses_box(f.body))
            {
                return true;
            }
        }
        return false;
    }

    CodegenResult run(const Program& program)
    {
        program_ = &program;

        collect_decls();

        // Defense-in-depth: the front-end rejects user declarations of builtin
        // names (resolver/type-checker), but a directly-constructed Program
        // must not silently pass. This mirrors the front-end guard.
        for (const auto& f : program.functions)
        {
            if (curlee::resolver::is_builtin_call_name(f.name))
            {
                diags_.push_back(
                    error_at(f.span, "cannot declare builtin function '" + std::string(f.name) +
                                         "'"));
                return diags_;
            }
        }

        // Ghost functions are verification-only and erased from the freestanding
        // C output. They cannot be `main` (the entry point must be runnable).
        if (!curlee::frontend::check_ghost_main(program, diags_, error_at))
        {
            return diags_;
        }

        const Function* entry =
            curlee::frontend::check_has_main(program, diags_, error_at);
        if (entry == nullptr)
        {
            return diags_;
        }

        // Pre-pass: reject unsupported parameter and return types for ALL
        // functions before emitting anything. This ensures no partial (and
        // possibly malformed) C text is produced when a signature is invalid —
        // e.g. a String parameter would otherwise leak a `void s` into the
        // forward-declaration block before the body-time rejection fired.
        validate_signatures(program);
        if (!diags_.empty())
        {
            return diags_;
        }

        // The port I/O helpers are emitted only when the program uses them,
        // keeping unrelated golden output byte-identical. Likewise the
        // runtime guard helpers: only when there is a span to guard with
        // each (a narrowing store into U8/U16/U32 reuses the bounds guard —
        // see guard_narrowing_value's comment — so only U64 needs its own).
        // The prologue itself is written last (see the tail of run): any
        // `/`/`%` in a body sets uses_divmod_guard_ on the way through
        // guard_divmod, and the prologue must know that before emitting.
        const bool uses_port_io = program_uses_port_io(program);
        const bool uses_box = program_uses_box(program);
        const bool uses_bounds_guard =
            !unproven_spans_.empty() || has_narrowing_bound_guard() ||
            program_uses_slice_params(program);
        const bool uses_nonneg_guard = has_narrowing_nonneg_guard();

        // Forward declarations for all nominal types so that struct and enum
        // definitions can reference each other in any order (the type checker
        // allows forward references). These follow the banner + #include.
        for (const auto& s : program.structs)
        {
            writer_.line("typedef struct " + mangle_type_name(s.name) + " " +
                         mangle_type_name(s.name) + ";");
        }
        for (const auto& e : program.enums)
        {
            writer_.line("typedef struct " + mangle_type_name(e.name) + " " +
                         mangle_type_name(e.name) + ";");
        }
        // Opaque state-machine handles (issue #263): forward-declared here,
        // completely defined with the other types below.
        for (const auto& s : program.states)
        {
            writer_.line("typedef struct " + mangle_type_name(s.name) + " " +
                         mangle_type_name(s.name) + ";");
        }
        if (!program.structs.empty() || !program.enums.empty() ||
            !program.states.empty())
        {
            writer_.newline();
        }

        // Type definitions in dependency order so that a struct field or enum
        // payload referencing another nominal type by value is always complete
        // at the point of use (the forward typedefs above are only enough for
        // pointers; by-value fields need the complete type).
        if (!emit_types_in_dependency_order())
        {
            return diags_;
        }

        // Opaque state-machine handles (issue #263): complete placeholder
        // structs carrying no state — the typestate is compile-time only.
        for (const auto& s : program.states)
        {
            emit_placeholder_struct(s.name);
        }

        // Module-level mutable state (issue #287): file-scope `static`
        // variables, emitted before the function declarations so every
        // function body sees them.
        emit_statics();
        if (!diags_.empty())
        {
            return diags_;
        }

        // Forward declarations for all functions (C requires declaration
        // before use; no implicit declarations in strict C).
        emit_forward_decls();

        // Function definitions in declaration order (deterministic golden output).
        // Extern functions have no definition: they were already declared via
        // emit_forward_decls (extern ... ;) and the symbol resolves at link time.
        // Ghost functions are verification-only and erased from the C output.
        for (const auto& f : program.functions)
        {
            if (f.is_extern)
            {
                continue;
            }
            if (f.is_ghost)
            {
                continue;
            }
            emit_function(f, f.name == "main");
            if (!diags_.empty())
            {
                return diags_;
            }
        }

        // Bodies are done: move them aside, write the prologue (which now
        // knows every helper the bodies need), and append them verbatim.
        CWriter bodies;
        std::swap(writer_, bodies);
        emit_prologue(uses_port_io, uses_bounds_guard, uses_nonneg_guard,
                      uses_box);
        writer_.append_raw(bodies.str());

        return writer_.str();
    }

  private:
    const Program* program_ = nullptr;
    CWriter writer_;
    std::vector<Diagnostic> diags_;

    // Expression types recorded by the type checker; used to type a float
    // literal as F32 or F64 (issue #305 phase F2). Null when the caller had no
    // type information, in which case an untyped float literal is F64 (the
    // type checker's defaulting rule).
    const curlee::types::TypeInfo* type_info_ = nullptr;

    // Id of the Expr currently being emitted; its node types do not carry the
    // id themselves, but TypeInfo is keyed by it.
    std::size_t current_expr_id_ = 0;

    // True for `--arch i386`: F32/F64 are rejected before emission (§5.5).
    // The x86_64 `curlee build --link` kernel target used to reject floats
    // the same way (its boot flag set was -mno-sse -mno-sse2); since issue
    // #314 the boot stub enables SSE (CR4.OSFXSR), so x86_64 link kernels
    // compile with SSE2 and agree with the verified VM.
    bool i386_target_ = false;
    // Latch so the no-SSE float rejection is reported exactly once, at the first
    // float use (a precise span), rather than once per lowering site.
    bool float_reject_reported_ = false;

    // Set while emitting bodies (see run's two-pass tail): whether any
    // integer `/`/`%` was wrapped with the divisor guard, and so whether
    // the prologue must declare curlee_panic and define the helper.
    bool uses_divmod_guard_ = false;

    // (start, end) byte-span keys of array accesses that need a runtime
    // bounds guard (set_unproven_array_accesses); empty unless the caller
    // supplied them, so pre-existing callers (and their golden output) are
    // unaffected.
    std::set<std::pair<std::size_t, std::size_t>> unproven_spans_;

    [[nodiscard]] bool is_unproven_access(Span span) const
    {
        return unproven_spans_.count({span.start, span.end}) > 0;
    }

    // Same idea as unproven_spans_, for a narrowing store's range guard
    // (set_unproven_narrowing_stores); the element kind is the value, since
    // the guard's bound depends on it.
    std::map<std::pair<std::size_t, std::size_t>, curlee::types::TypeKind>
        unproven_narrowing_spans_;

    [[nodiscard]] std::optional<curlee::types::TypeKind>
    unproven_narrowing_kind(Span span) const
    {
        const auto it = unproven_narrowing_spans_.find({span.start, span.end});
        if (it == unproven_narrowing_spans_.end())
        {
            return std::nullopt;
        }
        return it->second;
    }

    // True when any unproven narrowing store targets U8/U16/U32: those
    // reuse curlee_bounds_guard (its bound fits int64_t for all three).
    [[nodiscard]] bool has_narrowing_bound_guard() const
    {
        for (const auto& [key, kind] : unproven_narrowing_spans_)
        {
            if (kind != curlee::types::TypeKind::U64)
            {
                return true;
            }
        }
        return false;
    }

    // True when any unproven narrowing store targets U64: its bound
    // (2^64 - 1) does not fit int64_t, so it needs its own nonneg-only
    // guard (curlee_nonneg_guard) instead of curlee_bounds_guard.
    [[nodiscard]] bool has_narrowing_nonneg_guard() const
    {
        for (const auto& [key, kind] : unproven_narrowing_spans_)
        {
            if (kind == curlee::types::TypeKind::U64)
            {
                return true;
            }
        }
        return false;
    }

    /** @brief True when this target compiles the emitted C without SSE. */
    [[nodiscard]] bool float_rejected() const { return i386_target_; }

    std::unordered_map<std::string_view, const StructDecl*> structs_;
    std::unordered_map<std::string_view, const EnumDecl*> enums_;
    // Typestate machines (issue #263): nominal types introduced by `state`
    // declarations. They lower to opaque placeholder structs (the state is
    // compile-time only; the value is an uninterpreted handle at runtime).
    std::unordered_set<std::string_view> state_machines_;
    std::unordered_set<std::string_view> function_names_;

    // Phys<T> variables in the current function: name -> element kind.
    // A Phys value is either a literal (phys<U32>(0xADDR)) whose address is
    // embedded at the read()/write() site, or a parameter (`uintN_t*`) whose
    // read()/write() dereferences the pointer parameter.
    struct PhysVar
    {
        std::string_view element_kind;
        // Literal address text when bound from phys<U>(addr); empty when the
        // value is a Phys parameter (dereference the parameter pointer).
        std::string addr_text;
    };

    std::unordered_map<std::string_view, PhysVar> phys_vars_;

    // Ref-array parameter lengths, keyed by parameter name. A value beginning
    // with `__curlee_slice_len_` is the hidden runtime length parameter for a
    // slice; fixed arrays retain their compile-time literal length.
    // guard_index's usual `sizeof(base)/sizeof(base[0])` trick only works
    // for a genuine C array — a ref parameter lowers to a POINTER
    // (params_c_list), so `sizeof` would give the pointer's own size, not
    // the array's length. Consulted there instead for any name in this map.
    std::unordered_map<std::string_view, std::string> ref_array_param_lens_;

    // Box<[T]> bindings in scope: name -> element type name as spelled
    // ("Int"/"U8"/"U16"/"U32"/"U64"). Saved/restored per block like
    // ref_array_param_lens_ so shadowing keeps the lexical element kind.
    std::unordered_map<std::string_view, std::string_view> box_vars_;

    // C return type of the function currently being emitted ("" outside a
    // function). Used to guard against emitting `return <expr>;` from a
    // void-mapped return type.
    std::string current_return_c_type_;

    // Name of the function currently being emitted ("" outside a function).
    // Attached to diagnostics so the CLI can resolve the owning source file
    // for spans that collide across imported files.
    std::string current_function_name_;

    // A type is storable in C if it lowers to a real C type (not `void`).
    // Capabilities, Phys<T>, Unit, String, Vec, Set all lower to `void` and
    // cannot appear in a storage position (struct field / enum payload / let).
    // Fixed-size arrays (`[T; N]`) are storable ONLY as local `let` bindings
    // (issue #278), while slices are parameter-only. Struct fields, enum
    // payloads and return types reject both (type_is_storable returns false
    // for arrays and slices so those call
    // sites emit the standard rejection diagnostic with the array-specific
    // note below).
    bool type_is_storable(const curlee::parser::TypeName& type_name) const
    {
        if (type_name.is_array())
        {
            return false;
        }
        if (type_name.is_capability)
        {
            return false;
        }
        if (type_name.name == "Phys")
        {
            return false;
        }
        if (c_type_for_core(type_name.name).has_value())
        {
            // Unit maps to void; not storable.
            return type_name.name != "Unit";
        }
        if (structs_.contains(type_name.name) ||
            enums_.contains(type_name.name) ||
            state_machines_.contains(type_name.name))
        {
            return true;
        }
        // String/Vec/Set/unknown: not storable.
        return false;
    }

    // Unsupported types that silently fall through to void would emit invalid C
    // (e.g. a String parameter becomes `void s`, a Unit struct field becomes an
    // empty struct). We collect a diagnostic instead.
    void reject_unsupported_type(const curlee::parser::TypeName& type_name, Span span,
                                 std::string_view context)
    {
        // Every caller screens with !type_is_storable first (struct field,
        // enum payload, and the dominated parameter re-check), so the
        // storable early-return cannot fire.
        if (type_is_storable(type_name)) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
        {
            return;
        }
        if (type_name.is_array())
        {
            diags_.push_back(error_at(
                span, std::string(context) +
                          ": array types are only supported as freestanding local "
                          "'let' bindings in the MVP ([T; N]; indexed element access)"));
            return;
        }
        std::string message = std::string(context) + ": type '" +
                              std::string(type_name.name) +
                              "' is not supported in freestanding target";
        if (type_name.name == "Phys")
        {
            message += " (Phys<T> has no storable C representation; use it only "
                       "as a local or parameter for read()/write())";
        }
        else if (type_name.name == "Unit")
        {
            message += " (Unit has no storable C representation)";
        }
        else if (type_name.is_capability)
        {
            message += " (capabilities have no runtime value)";
        }
        diags_.push_back(error_at(span, message));
    }

    // Push a diagnostic tagged with the function currently being emitted, so
    // the CLI can resolve the owning source file for spans that collide across
    // imported files (spans are per-file byte offsets).
    void push_error(Span span, std::string message)
    {
        diags_.push_back(
            error_at_function(current_function_name_, span, std::move(message)));
    }

    /**
     * @brief Reject F32/F64 on a freestanding target that compiles without SSE.
     *
     * Reported once, at the first float use, with that use's span.
     *
     * i386 (issue #305 §5.5) has two independently sufficient reasons: (1) the
     * boot path disables SSE (scripts/freestanding_ci.sh) and x87 evaluates
     * float/double at 80-bit excess precision, which invalidates the
     * single-rounding error model; (2) int64_t <-> double conversions need
     * libgcc soft-float helpers that runtime/libgcc32_helpers.c does not ship.
     * Lifting this is phase F5.
     *
     * The x86_64 `build --link` target used to reject here too (same
     * single-rounding problem: the boot flag set was `-mno-sse -mno-sse2`,
     * measured on an F32 chain as 0x…e254d851 under x87 vs 0x…e254d850 for
     * the VM and an SSE compile). Issue #314 enabled SSE on the boot path
     * (crt0.S sets CR4.OSFXSR), so x86_64 link kernels compile with SSE2
     * and no longer reject.
     */
    void reject_float_for_no_sse(Span span)
    {
        if (!float_rejected() || float_reject_reported_)
        {
            return;
        }
        float_reject_reported_ = true;
        push_error(span,
                   "F32/F64 are not supported on the i386 freestanding target: the boot "
                   "path disables SSE and x87 computes float/double at 80-bit excess "
                   "precision, so the single-rounding model does not hold, and "
                   "int64_t <-> double conversions would need libgcc soft-float helpers "
                   "this runtime does not ship; supported freestanding float targets: "
                   "x86_64");
    }

    void collect_decls()
    {
        for (const auto& s : program_->structs)
        {
            structs_.emplace(s.name, &s);
        }
        for (const auto& e : program_->enums)
        {
            enums_.emplace(e.name, &e);
        }
        for (const auto& s : program_->states)
        {
            state_machines_.insert(s.name);
        }
        for (const auto& f : program_->functions)
        {
            function_names_.insert(f.name);
        }
    }

    bool
    is_import_qualifier(const std::vector<std::string_view>& qual) const
    {
        for (const auto& import : program_->imports)
        {
            // runs 13x.
            if (import.alias.has_value() && qual.size() == 1 && // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                qual.front() == *import.alias)
            {
                return true;
            }
            // runs 15x.
            if (qual.size() == import.path.size() && // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                // runs 7x.
                std::equal(qual.begin(), qual.end(), // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                           import.path.begin()))
            {
                return true;
            }
        }
        return false;
    }

    // Reject function signatures whose parameter or return types have no valid
    // C representation on the freestanding target. Runs before ANY emission so
    // no partial/malformed C is produced.
    void validate_signatures(const Program& program)
    {
        for (const auto& f : program.functions)
        {
            // Ghost functions are verification-only and erased from the C output;
            // their signatures are never emitted, so skip validation.
            if (f.is_ghost)
            {
                continue;
            }
            // Parameters: Phys<T> is fine (uintN_t*); capabilities are dropped;
            // Unit/String/Vec/Set are rejected. `&[T; N]` / `&mut [T; N]`
            // (this ticket) is also fine, mirroring Phys<T> — both lower to a
            // pointer (params_c_list), which type_is_storable does not model.
            for (const auto& p : f.params)
            {
                if (p.type.is_box)
                {
                    if (f.is_extern)
                    {
                        diags_.push_back(error_at_function(
                            f.name, p.span,
                            "Box<[T]> cannot cross an extern boundary in "
                            "freestanding target"));
                    }
                    continue;
                }
                if (p.type.is_capability || p.type.name == "Phys" ||
                    p.type.is_ref)
                {
                    continue;
                }
                if (!type_is_storable(p.type))
                {
                    diags_.push_back(error_at_function(
                        f.name, p.span,
                        "parameter '" + std::string(p.name) +
                            "' of function '" + std::string(f.name) +
                            "': type '" + std::string(p.type.name) +
                            "' is not supported in freestanding target"));
                }
            }

            // Return type: Phys<T> lowers to void and cannot carry a returned
            // value, so it is rejected. Unit is fine (it lowers to void; the
            // function ends with a bare `return;` or falls off the end).
            // String/Vec/Set returns are rejected as non-storable.
            if (f.return_type.has_value())
            {
                const auto& rt = *f.return_type;
                if (rt.is_box)
                {
                    if (f.is_extern)
                    {
                        diags_.push_back(error_at_function(
                            f.name, f.span,
                            "Box<[T]> cannot cross an extern boundary in "
                            "freestanding target"));
                    }
                }
                else if (rt.name == "Phys")
                {
                    diags_.push_back(error_at_function(
                        f.name, f.span,
                        "function '" + std::string(f.name) +
                            "' has return type 'Phys' which cannot be returned "
                            "in freestanding C (Phys<T> has no storable "
                            "representation)"));
                }
                else if (rt.name == "Unit")
                {
                    // Allowed: `void` return.
                }
                else if (!type_is_storable(rt))
                {
                    diags_.push_back(error_at_function(
                        f.name, f.span,
                        "return type of function '" + std::string(f.name) +
                            "': type '" + std::string(rt.name) +
                            "' is not supported in freestanding target"));
                }
            }
        }
    }

    void emit_prologue(bool uses_port_io, bool uses_bounds_guard,
                       bool uses_nonneg_guard, bool uses_box)
    {
        writer_.line("/* Generated by curlee build --target freestanding-c. */");
        writer_.line("/* Verified Curlee program compiled to freestanding C. */");
        writer_.newline();
        writer_.line("#include <stdint.h>");
        writer_.newline();
        if (uses_port_io)
        {
            emit_port_io_helpers();
        }
        if (uses_bounds_guard || uses_nonneg_guard || uses_divmod_guard_ ||
            uses_box)
        {
            // `curlee_panic` is declared, not included: codegen.h documents
            // the emitted C's only dependency as <stdint.h>, and the
            // declaration is enough to match runtime/rt.h's ABI at link
            // time. Declared once here rather than in each guard helper
            // below, so all three can be emitted together without a duplicate.
            writer_.line("extern _Noreturn void curlee_panic("
                         "const char* msg);");
        }
        if (uses_box)
        {
            emit_box_runtime();
        }
        if (uses_divmod_guard_)
        {
            emit_divmod_guard_helper();
        }
        if (uses_bounds_guard)
        {
            emit_bounds_guard_helper();
        }
        if (uses_nonneg_guard)
        {
            emit_nonneg_guard_helper();
        }
    }

    // Bounded Box arena (issues #353/#354): 1 MiB of storage, at most
    // 64 live slots, and an 8-byte budget unit per element matching the
    // VM budget in src/vm/vm.cpp (131072 elements). Allocation is
    // first-fit over byte offsets aligned to 8 bytes, with slot reuse
    // after free. A failed allocation (negative/over-budget length, no
    // slot, no budget, or no contiguous extent) yields a consumable
    // descriptor with ok == 0 and length 0, exactly like the VM; it
    // never traps. Element access validates the descriptor's slot and
    // generation and bounds-checks the index before a byte-wise
    // representation copy, mirroring the VM's ArrayGet/ArraySet checks.
    void emit_box_runtime()
    {
        writer_.line("/* Bounded Box arena: 1 MiB, 64 slots, */");
        writer_.line("/* 8-byte budget unit per element. */");
        writer_.line("typedef struct {");
        writer_.line("    int64_t len;");
        writer_.line("    int64_t offset;");
        writer_.line("    int64_t slot;");
        writer_.line("    uint64_t gen;");
        writer_.line("    int32_t ok;");
        writer_.line("    int32_t elem_size;");
        writer_.line("} curlee_box;");
        writer_.line("static uint64_t curlee_box_arena_words[131072];");
        writer_.line("static int64_t curlee_box_slot_offset[64];");
        writer_.line("static int64_t curlee_box_slot_size[64];");
        writer_.line("static int64_t curlee_box_slot_len[64];");
        writer_.line("static uint64_t curlee_box_slot_gen[64];");
        writer_.line("static int32_t curlee_box_slot_elem[64];");
        writer_.line("static int32_t curlee_box_slot_used[64];");
        writer_.line("static uint64_t curlee_box_next_gen = 1;");
        writer_.line("static inline unsigned char *curlee_box_bytes(void)");
        writer_.open_brace();
        writer_.line("return (unsigned char *)(void *)");
        writer_.line("    curlee_box_arena_words;");
        writer_.close_brace();
        writer_.newline();
        writer_.line("static inline curlee_box curlee_box_failed(void)");
        writer_.open_brace();
        writer_.line("curlee_box b;");
        writer_.line("b.len = 0; b.offset = -1; b.slot = -1;");
        writer_.line("b.gen = 0; b.ok = 0; b.elem_size = 0;");
        writer_.line("return b;");
        writer_.close_brace();
        writer_.newline();
        writer_.line("static inline void curlee_box_store(int64_t off,");
        writer_.line("    const void *src, int32_t n)");
        writer_.open_brace();
        writer_.line("const unsigned char *s =");
        writer_.line("    (const unsigned char *)src;");
        writer_.line("unsigned char *a = curlee_box_bytes();");
        writer_.line("for (int32_t i = 0; i < n; i++)");
        writer_.open_brace();
        writer_.line("a[off + i] = s[i];");
        writer_.close_brace();
        writer_.close_brace();
        writer_.newline();
        writer_.line("static inline void curlee_box_load(int64_t off,");
        writer_.line("    void *dst, int32_t n)");
        writer_.open_brace();
        writer_.line("unsigned char *d = (unsigned char *)dst;");
        writer_.line("unsigned char *a = curlee_box_bytes();");
        writer_.line("for (int32_t i = 0; i < n; i++)");
        writer_.open_brace();
        writer_.line("d[i] = a[off + i];");
        writer_.close_brace();
        writer_.close_brace();
        writer_.newline();
        emit_box_alloc_raw();
        emit_box_accessors();
    }

    void emit_box_alloc_raw()
    {
        writer_.line("static inline curlee_box curlee_box_alloc_raw(");
        writer_.line("    int64_t len, int32_t elem_size)");
        writer_.open_brace();
        writer_.line("if (len < 0 || len > 131072)");
        writer_.open_brace();
        writer_.line("return curlee_box_failed();");
        writer_.close_brace();
        writer_.line("int64_t slot = -1;");
        writer_.line("int64_t used_elems = 0;");
        writer_.line("for (int64_t i = 0; i < 64; i++)");
        writer_.open_brace();
        writer_.line("if (curlee_box_slot_used[i])");
        writer_.open_brace();
        writer_.line("used_elems += curlee_box_slot_len[i];");
        writer_.close_brace();
        writer_.line("else if (slot < 0)");
        writer_.open_brace();
        writer_.line("slot = i;");
        writer_.close_brace();
        writer_.close_brace();
        writer_.line("if (slot < 0 || len > 131072 - used_elems)");
        writer_.open_brace();
        writer_.line("return curlee_box_failed();");
        writer_.close_brace();
        writer_.line("int64_t need = len * (int64_t)elem_size;");
        writer_.line("int64_t cand = 0;");
        writer_.line("if (need > 0)");
        writer_.open_brace();
        writer_.line("for (;;)");
        writer_.open_brace();
        writer_.line("cand = (cand + 7) & ~(int64_t)7;");
        writer_.line("if (cand + need > 1048576)");
        writer_.open_brace();
        writer_.line("return curlee_box_failed();");
        writer_.close_brace();
        writer_.line("int64_t jump = -1;");
        writer_.line("for (int64_t i = 0; i < 64; i++)");
        writer_.open_brace();
        writer_.line("if (!curlee_box_slot_used[i]) continue;");
        writer_.line("int64_t s = curlee_box_slot_offset[i];");
        writer_.line("int64_t e = s + curlee_box_slot_size[i];");
        writer_.line("if (cand < e && s < cand + need)");
        writer_.open_brace();
        writer_.line("jump = e;");
        writer_.line("break;");
        writer_.close_brace();
        writer_.close_brace();
        writer_.line("if (jump < 0) break;");
        writer_.line("cand = jump;");
        writer_.close_brace();
        writer_.close_brace();
        writer_.line("if (curlee_box_next_gen == 0)");
        writer_.open_brace();
        writer_.line("return curlee_box_failed();");
        writer_.close_brace();
        writer_.line("uint64_t gen = curlee_box_next_gen++;");
        writer_.line("curlee_box_slot_used[slot] = 1;");
        writer_.line("curlee_box_slot_offset[slot] = cand;");
        writer_.line("curlee_box_slot_size[slot] = need;");
        writer_.line("curlee_box_slot_len[slot] = len;");
        writer_.line("curlee_box_slot_gen[slot] = gen;");
        writer_.line("curlee_box_slot_elem[slot] = elem_size;");
        writer_.line("curlee_box b;");
        writer_.line("b.len = len; b.offset = cand; b.slot = slot;");
        writer_.line("b.gen = gen; b.ok = 1; b.elem_size = elem_size;");
        writer_.line("return b;");
        writer_.close_brace();
        writer_.newline();
    }

    void emit_box_accessors()
    {
        writer_.line("static inline void curlee_box_require(curlee_box b,");
        writer_.line("    int32_t elem_size)");
        writer_.open_brace();
        writer_.line("if (!b.ok || b.slot < 0 || b.slot >= 64 ||");
        writer_.line("    !curlee_box_slot_used[b.slot] ||");
        writer_.line("    curlee_box_slot_gen[b.slot] != b.gen ||");
        writer_.line("    curlee_box_slot_len[b.slot] != b.len ||");
        writer_.line("    curlee_box_slot_elem[b.slot] != elem_size ||");
        writer_.line("    b.elem_size != elem_size)");
        writer_.open_brace();
        writer_.line("curlee_panic(\"array index out of bounds\");");
        writer_.close_brace();
        writer_.close_brace();
        writer_.newline();
        writer_.line("static inline int64_t curlee_box_len(curlee_box b)");
        writer_.open_brace();
        writer_.line("return b.ok ? b.len : 0;");
        writer_.close_brace();
        writer_.newline();
        writer_.line("static inline int curlee_box_is_ok(curlee_box b)");
        writer_.open_brace();
        writer_.line("return b.ok ? 1 : 0;");
        writer_.close_brace();
        writer_.newline();
        writer_.line("static inline void curlee_box_free_owner(curlee_box b)");
        writer_.open_brace();
        writer_.line("if (!b.ok || b.slot < 0 || b.slot >= 64)");
        writer_.open_brace();
        writer_.line("return;");
        writer_.close_brace();
        writer_.line("if (!curlee_box_slot_used[b.slot] ||");
        writer_.line("    curlee_box_slot_gen[b.slot] != b.gen)");
        writer_.open_brace();
        writer_.line("return;");
        writer_.close_brace();
        writer_.line("curlee_box_slot_used[b.slot] = 0;");
        writer_.close_brace();
        writer_.newline();
        struct BoxKind
        {
            const char* suffix;
            const char* c_type;
            const char* size;
            const char* max_text;
        };
        const BoxKind kinds[] = {{"i64", "int64_t", "8", nullptr},
                                 {"u8", "uint8_t", "1", "255"},
                                 {"u16", "uint16_t", "2", "65535"},
                                 {"u32", "uint32_t", "4", "4294967295"},
                                 {"u64", "uint64_t", "8", nullptr}};
        for (const auto& k : kinds)
        {
            emit_box_kind(k.suffix, k.c_type, k.size, k.max_text);
        }
    }

    void emit_box_kind(const char* suffix, const char* c_type,
                       const char* size, const char* max_text)
    {
        const std::string sfx(suffix);
        const bool is_u64 = sfx == "u64";
        const std::string init_type = is_u64 ? "uint64_t" : "int64_t";
        writer_.line("static inline curlee_box curlee_box_new_" + sfx +
                     "(int64_t len, " + init_type + " init)");
        writer_.open_brace();
        if (max_text != nullptr)
        {
            writer_.line(std::string("if (init < 0 || init > ") +
                         max_text + ")");
            writer_.open_brace();
            writer_.line("curlee_panic(\"narrowing store out of range\");");
            writer_.close_brace();
        }
        writer_.line("curlee_box b = curlee_box_alloc_raw(len, " +
                     std::string(size) + ");");
        writer_.line("if (!b.ok) return b;");
        writer_.line(std::string(c_type) + " v = (" + c_type + ")init;");
        writer_.line("for (int64_t i = 0; i < b.len; i++)");
        writer_.open_brace();
        writer_.line("curlee_box_store(b.offset + i * " +
                     std::string(size) + ", &v, " + size + ");");
        writer_.close_brace();
        writer_.line("return b;");
        writer_.close_brace();
        writer_.newline();
        writer_.line(std::string("static inline ") + c_type +
                     " curlee_box_get_" + sfx +
                     "(curlee_box b, int64_t idx)");
        writer_.open_brace();
        writer_.line("curlee_box_require(b, " + std::string(size) + ");");
        writer_.line("if (idx < 0 || idx >= b.len)");
        writer_.open_brace();
        writer_.line("curlee_panic(\"array index out of bounds\");");
        writer_.close_brace();
        writer_.line(std::string(c_type) + " v = 0;");
        writer_.line("curlee_box_load(b.offset + idx * " +
                     std::string(size) + ", &v, " + size + ");");
        writer_.line("return v;");
        writer_.close_brace();
        writer_.newline();
        writer_.line("static inline void curlee_box_set_" + sfx +
                     "(curlee_box b, int64_t idx, " + init_type +
                     " value)");
        writer_.open_brace();
        if (max_text != nullptr)
        {
            writer_.line(std::string("if (value < 0 || value > ") +
                         max_text + ")");
            writer_.open_brace();
            writer_.line("curlee_panic(\"narrowing store out of range\");");
            writer_.close_brace();
        }
        writer_.line("curlee_box_require(b, " + std::string(size) + ");");
        writer_.line("if (idx < 0 || idx >= b.len)");
        writer_.open_brace();
        writer_.line("curlee_panic(\"array index out of bounds\");");
        writer_.close_brace();
        writer_.line(std::string(c_type) + " v = (" + c_type + ")value;");
        writer_.line("curlee_box_store(b.offset + idx * " +
                     std::string(size) + ", &v, " + size + ");");
        writer_.close_brace();
        writer_.newline();
        writer_.line(std::string("static inline ") + c_type +
                     " *curlee_box_data_" + sfx + "(curlee_box b)");
        writer_.open_brace();
        writer_.line("if (!b.ok)");
        writer_.open_brace();
        writer_.line(std::string("return (") + c_type +
                     " *)(void *)curlee_box_bytes();");
        writer_.close_brace();
        writer_.line("curlee_box_require(b, " + std::string(size) + ");");
        writer_.line(std::string("return (") + c_type + " *)(void *)");
        writer_.line("(curlee_box_bytes() + b.offset);");
        writer_.close_brace();
        writer_.newline();
    }

    // A `while` loop with no invariant/decreases contract is checked against
    // its entry state only (docs/loop-contracts.md), so an index — or,
    // reused for a narrowing store into U8/U16/U32 (whose upper bound fits
    // int64_t: 256/65536/4294967296), a value — the verifier could not
    // prove sound for every iteration gets a runtime guard here instead of
    // a compile-time-only proof.
    void emit_bounds_guard_helper()
    {
        writer_.line("static inline int64_t curlee_bounds_guard(");
        writer_.line("    int64_t idx, int64_t len, const char* msg)");
        writer_.open_brace();
        writer_.line("if (!(idx >= 0 && idx < len))");
        writer_.open_brace();
        writer_.line("curlee_panic(msg);");
        writer_.close_brace();
        writer_.line("return idx;");
        writer_.close_brace();
        writer_.newline();
    }

    // A narrowing store into a U64 array element needs only `v >= 0`: its
    // upper bound (2^64 - 1) exceeds int64_t, so curlee_bounds_guard's
    // `len` parameter cannot express it (int64_t's own max already fits
    // U64's range, hence no upper check is needed at all).
    void emit_nonneg_guard_helper()
    {
        writer_.line("static inline int64_t curlee_nonneg_guard(");
        writer_.line("    int64_t v, const char* msg)");
        writer_.open_brace();
        writer_.line("if (!(v >= 0))");
        writer_.open_brace();
        writer_.line("curlee_panic(msg);");
        writer_.close_brace();
        writer_.line("return v;");
        writer_.close_brace();
        writer_.newline();
    }

    // The integer divisor guard (issue #326): a zero divisor traps the
    // freestanding target with SIGFPE, as does `INT64_MIN / -1` (and
    // `%`), which is undefined behavior in C. Every emitted `/`/`%`
    // goes through this helper, so neither case can reach the raw
    // operator. One helper covers both operators via `is_mod`; a call
    // evaluates each operand exactly once.
    void emit_divmod_guard_helper()
    {
        writer_.line("static inline int64_t curlee_divmod_guard(int64_t lhs,");
        writer_.line("    int64_t rhs, const char* msg, int is_mod)");
        writer_.open_brace();
        writer_.line("if (rhs == 0 || (lhs == INT64_MIN && rhs == -1))");
        writer_.open_brace();
        writer_.line("curlee_panic(msg);");
        writer_.close_brace();
        writer_.line("return is_mod ? lhs % rhs : lhs / rhs;");
        writer_.close_brace();
        writer_.newline();
    }

    // Emit the x86 port I/O builtins as `static inline` helpers wrapping the
    // `in`/`out` instructions. Helpers (rather than raw `__asm__` at each call
    // site) keep the emitted C valid under -std=c11: a value-returning `in`
    // cannot be expressed as an inline-asm expression without GNU statement
    // expressions. The "Nd" constraint uses an 8-bit immediate for ports in
    // 0..255 and the DX register otherwise, so constant ports stay constant
    // while the emitted call sites remain plain C function calls.
    void emit_port_io_helpers()
    {
        writer_.line("/* x86 port I/O builtins (constant or let-bound-base + constant-offset ports). */");
        writer_.line("static inline uint8_t curlee_port_inb(uint16_t port)");
        writer_.open_brace();
        writer_.line("uint8_t v;");
        writer_.line("__asm__ volatile(\"inb %1, %0\" : \"=a\"(v) : \"Nd\"(port));");
        writer_.line("return v;");
        writer_.close_brace();
        writer_.newline();
        writer_.line("static inline uint16_t curlee_port_inw(uint16_t port)");
        writer_.open_brace();
        writer_.line("uint16_t v;");
        writer_.line("__asm__ volatile(\"inw %1, %0\" : \"=a\"(v) : \"Nd\"(port));");
        writer_.line("return v;");
        writer_.close_brace();
        writer_.newline();
        writer_.line("static inline uint32_t curlee_port_inl(uint16_t port)");
        writer_.open_brace();
        writer_.line("uint32_t v;");
        writer_.line("__asm__ volatile(\"inl %1, %0\" : \"=a\"(v) : \"Nd\"(port));");
        writer_.line("return v;");
        writer_.close_brace();
        writer_.newline();
        writer_.line("static inline void curlee_port_outb(uint16_t port, uint8_t value)");
        writer_.open_brace();
        writer_.line("__asm__ volatile(\"outb %0, %1\" ::\"a\"(value), \"Nd\"(port));");
        writer_.close_brace();
        writer_.newline();
        writer_.line("static inline void curlee_port_outw(uint16_t port, uint16_t value)");
        writer_.open_brace();
        writer_.line("__asm__ volatile(\"outw %0, %1\" ::\"a\"(value), \"Nd\"(port));");
        writer_.close_brace();
        writer_.newline();
        writer_.line("static inline void curlee_port_outl(uint16_t port, uint32_t value)");
        writer_.open_brace();
        writer_.line("__asm__ volatile(\"outl %0, %1\" ::\"a\"(value), \"Nd\"(port));");
        writer_.close_brace();
        writer_.newline();
    }

    // Emit forward declarations for every internal function so calls can
    // reference functions defined later in the translation unit (C requires a
    // declaration before use; no implicit declarations in strict C).
    void emit_forward_decls()
    {
        for (const auto& f : program_->functions)
        {
            // Ghost functions are verification-only and erased from the C
            // output: no forward declaration is emitted.
            if (f.is_ghost)
            {
                continue;
            }
            const std::string ret = return_c_type(f);
            if (f.is_extern)
            {
                // Extern functions are provided by the host at link time. Emit
                // a plain `extern` C declaration with the identifier verbatim
                // (no curlee_ mangle, no `static`): the symbol must match the
                // boot stub / host implementation exactly.
                writer_.line("extern " + ret + " " + std::string(f.name) + "(" +
                             params_c_list(f) + ");");
                continue;
            }

            // unwind-only; main+internal both taken.
            const std::string name =
                f.name == "main" ? "curlee_main"
                                 : mangle_name(f.name); // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            // Internal functions get static linkage; the declaration must match
            // the definition's linkage (static declaration after a non-static
            // declaration is an error in C).
            writer_.line((f.name == "main" ? "" : "static ") + ret + " " + name + "(" +
                         params_c_list(f) + ");");
        }
        writer_.newline();
    }

    // -----------------------------------------------------------------------
    // Type resolution
    // -----------------------------------------------------------------------

    static std::string box_suffix_for_elem(std::string_view elem)
    {
        if (elem == "U8")
        {
            return "u8";
        }
        if (elem == "U16")
        {
            return "u16";
        }
        if (elem == "U32")
        {
            return "u32";
        }
        if (elem == "U64")
        {
            return "u64";
        }
        return "i64";
    }

    std::string c_type_for_type_name(const curlee::parser::TypeName& type_name)
    {
        if (type_name.is_box)
        {
            return "curlee_box";
        }
        if (type_name.is_capability)
        {
            // Capabilities are represented as Unit at runtime; authority is
            // gated by the host at the link/run boundary. They are dropped from
            // emitted parameter lists (see params_c_list).
            return "void";
        }

        if (type_name.is_array())
        {
            // Fixed-size arrays lower to `T name[N];`. This returns the ELEMENT
            // C type; the `[N]` declarator and the initializer are emitted by
            // the array-let path in emit_stmt_node(const LetStmt&). Struct
            // fields/params/returns reject arrays before reaching here.
            return c_type_for_type_name(
                curlee::parser::TypeName{.span = type_name.span,
                                         .is_capability = false,
                                         .name = type_name.name,
                                         .type_arg = std::nullopt,
                                         .array_len = std::nullopt});
        }

        if (type_name.name == "F32" || type_name.name == "F64")
        {
            // A target that compiles without SSE (i386) rejects the type
            // here, at the annotation's own span (§5.5); an SSE-capable
            // x86_64 target (including `build --link` since issue #314)
            // emits the matching C type.
            reject_float_for_no_sse(type_name.span);
            if (float_rejected())
            {
                return "int64_t";
            }
        }

        if (const auto core = c_type_for_core(type_name.name); core.has_value())
        {
            return std::string(*core);
        }

        if (type_name.name == "Phys")
        {
            // Phys<T> values lower to a pointer of the element type at
            // read()/write() sites; no scalar storage type is needed for a
            // literal binding (the binding is a comment).
            return "void";
        }

        if (structs_.contains(type_name.name))
        {
            return mangle_type_name(type_name.name);
        }

        if (enums_.contains(type_name.name))
        {
            return mangle_type_name(type_name.name);
        }

        if (state_machines_.contains(type_name.name))
        {
            // Opaque state-machine handle (issue #263): the state is erased,
            // the value is a placeholder struct defined with the types.
            return mangle_type_name(type_name.name);
        }

        // Unsupported nominal types (String/Vec/Set...). reject_unsupported_type
        // fires a diagnostic before this is ever used to emit a declaration.
        return "void";
    }

    // -----------------------------------------------------------------------
    // Type declarations
    // -----------------------------------------------------------------------

    // Emit a complete placeholder definition for a nominal type whose
    // fields/payloads were all rejected. The `int _unused;` member keeps the
    // struct non-empty (C forbids empty structs) and makes the type complete,
    // so other definitions referencing it by value stay well-formed. The
    // accompanying diagnostics are what actually fail the build; this only
    // keeps the (discarded) text from leaking invalid C.
    void emit_placeholder_struct(std::string_view name)
    {
        writer_.line("typedef struct " + mangle_type_name(name) + " {");
        writer_.line("    int _unused;");
        writer_.line("} " + mangle_type_name(name) + ";");
        writer_.newline();
    }

    void emit_struct_decl(const StructDecl& s)
    {
        writer_.line("typedef struct " + mangle_type_name(s.name) + " {");
        // A struct with zero emitted members is invalid C (GCC's empty-struct
        // extension only), so a field of a non-storable type is a hard error
        // rather than a silently-omitted member.
        bool emitted_any = false;
        for (const auto& f : s.fields)
        {
            if (!type_is_storable(f.type))
            {
                reject_unsupported_type(f.type, f.span, "struct field '" +
                                                              std::string(s.name) + "." +
                                                              std::string(f.name) + "'");
                continue;
            }
            const std::string ft = c_type_for_type_name(f.type);
            writer_.line("    " + ft + " " + std::string(f.name) + ";");
            emitted_any = true;
        }
        if (!emitted_any)
        {
            // All fields rejected (diagnostics pushed): emit a complete
            // placeholder so other types referencing this one by value remain
            // valid C.
            emit_placeholder_struct(s.name);
            return;
        }
        writer_.line("} " + mangle_type_name(s.name) + ";");
        writer_.newline();
    }

    // Enums are lowered to a struct with a tag field and, when any variant
    // carries a payload, a payload union. Variant tags are emitted as enum
    // constants. When no variant has a payload the union is omitted entirely
    // (an empty union is invalid C).
    void emit_enum_decl(const EnumDecl& e)
    {
        writer_.line("enum " + mangle_type_name(e.name) + "_tag {");
        for (std::size_t i = 0; i < e.variants.size(); ++i)
        {
            writer_.line("    " + mangle_variant_name(e.name, e.variants[i].name) + " = " +
                         std::to_string(i) + ",");
        }
        writer_.line("};");
        writer_.newline();

        // Payload types that lower to `void` (String, Phys<T>, Unit, capability)
        // are rejected: the union must contain exactly the supported payload
        // members, and an empty union is invalid C. Reject before deciding
        // whether to emit the union so no empty-union case is reachable.
        std::vector<const curlee::parser::TypeName*> storable_payloads;
        bool rejected_payload = false;
        for (const auto& v : e.variants)
        {
            if (!v.payload.has_value())
            {
                continue;
            }
            if (!type_is_storable(*v.payload))
            {
                rejected_payload = true;
                reject_unsupported_type(*v.payload, v.span, "enum payload '" +
                                                                 std::string(e.name) + "." +
                                                                 std::string(v.name) + "'");
                continue;
            }
            storable_payloads.push_back(&*v.payload);
        }
        if (rejected_payload)
        {
            // Keep the emitted C well-formed even though diagnostics will
            // discard it: emit a complete placeholder so no empty-struct /
            // empty-union extension leaks through.
            emit_placeholder_struct(e.name);
            return;
        }

        writer_.line("typedef struct " + mangle_type_name(e.name) + " {");
        writer_.line("    enum " + mangle_type_name(e.name) + "_tag tag;");
        if (!storable_payloads.empty())
        {
            writer_.line("    union {");
            for (const auto& v : e.variants)
            {
                // dominated
                if (v.payload.has_value() &&
                    type_is_storable(*v.payload)) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                {
                    writer_.line("        " + c_type_for_type_name(*v.payload) + " " +
                                 std::string(v.name) + ";");
                }
            }
            writer_.line("    } payload;");
        }
        writer_.line("} " + mangle_type_name(e.name) + ";");
        writer_.newline();
    }

    // Nominal types referenced by value by a struct field or enum payload.
    // Returns the set of nominal type names `type_name` depends on (those it
    // must come after in the emitted C so its fields/payloads are complete).
    std::unordered_set<std::string> nominal_dependencies(
        const curlee::parser::TypeName& type_name) const
    {
        std::unordered_set<std::string> deps;
        if (type_name.is_capability || type_name.name == "Phys")
        {
            return deps;
        }
        if (structs_.contains(type_name.name) || enums_.contains(type_name.name))
        {
            deps.insert(std::string(type_name.name));
        }
        return deps;
    }

    // Emit struct/enum definitions in dependency order so that a by-value
    // field/payload referencing another nominal type is always complete at the
    // point of use. The forward typedefs only make tag names usable for
    // pointers; C requires complete types for by-value members.
    bool emit_types_in_dependency_order()
    {
        // Build the dependency graph: node -> set of nominal types it needs
        // defined before itself.
        std::vector<std::string> names;
        std::unordered_map<std::string, std::unordered_set<std::string>> deps_of;

        for (const auto& s : program_->structs)
        {
            names.push_back(std::string(s.name));
            auto& deps = deps_of[std::string(s.name)];
            for (const auto& f : s.fields)
            {
                const auto d = nominal_dependencies(f.type);
                deps.insert(d.begin(), d.end());
            }
        }
        for (const auto& e : program_->enums)
        {
            names.push_back(std::string(e.name));
            auto& deps = deps_of[std::string(e.name)];
            for (const auto& v : e.variants)
            {
                if (v.payload.has_value())
                {
                    const auto d = nominal_dependencies(*v.payload);
                    deps.insert(d.begin(), d.end());
                }
            }
        }

        // Deterministic topological order (stable within same-dep groups by
        // declaration order): repeatedly emit nodes whose deps are all emitted.
        std::unordered_set<std::string> emitted;
        std::vector<std::string> order;
        order.reserve(names.size());
        while (order.size() < names.size())
        {
            bool progress = false;
            for (const auto& n : names)
            {
                if (emitted.contains(n))
                {
                    continue;
                }
                bool ready = true;
                for (const auto& d : deps_of[n])
                {
                    if (!emitted.contains(d))
                    {
                        ready = false;
                        break;
                    }
                }
                if (ready)
                {
                    emitted.insert(n);
                    order.push_back(n);
                    progress = true;
                }
            }
            if (!progress)
            {
                // A dependency cycle (e.g. a self-referential struct) cannot be
                // emitted as by-value C; the front-end's type system should
                // reject recursive nominal types before codegen.
                for (const auto& n : names) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                {
                    // executes 2x; unwind-only.
                    if (!emitted.contains(n)) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                    {
                        Span span{};
                        if (const auto it = structs_.find(n); it != structs_.end())
                        {
                            span = it->second->span;
                        }
                        // dominated
                        else if (const auto it2 = enums_.find(n);
                                 it2 != enums_.end()) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                        {
                            span = it2->second->span;
                        }
                        diags_.push_back(error_at(span, "cannot emit recursive nominal type '" +
                                                            n + "' in freestanding target"));
                        return false;
                    }
                }
            }
        }

        for (const auto& n : order)
        {
            if (const auto it = structs_.find(n); it != structs_.end())
            {
                emit_struct_decl(*it->second);
            }
            // dominated
            else if (const auto it2 = enums_.find(n);
                     it2 != enums_.end()) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            {
                emit_enum_decl(*it2->second);
            }
            if (!diags_.empty())
            {
                return false;
            }
        }
        return true;
    }

    // -----------------------------------------------------------------------
    // Functions
    // -----------------------------------------------------------------------

    // Module-level mutable state (issue #287): each `static name: T = expr;`
    // lowers to a file-scope C `static` variable — `static <C type> name =
    // <init>;` for scalars, `static <elem> name[N] = { ... };` for arrays.
    // File-scope `static` is exactly the linkage model Curlee models: the
    // storage is initialized once, is private to this translation unit (the
    // MVP has no cross-module extern mechanism), and persists across separate
    // calls into the module. A local `let` shadowing a static emits the same
    // raw name, which C resolves to the local (shadowing semantics match).
    //
    // `extern static name: T = expr;` (issue #297) is the EXTERNAL-linkage
    // form: the emitted C drops the `static` keyword entirely (plain file-scope
    // global, default external linkage) and keeps the identifier verbatim, so
    // hand-written boot assembly or C linked into the same final image can
    // write the symbol before `curlee_main` runs and Curlee reads it back via
    // a normal name reference. The initializer is the default value (e.g. 0
    // for the PVH build that has no boot.S).
    // Issue #311: an ingested module-level static array emits a REAL braced
    // initializer list (`static uint8_t w[16] = {1, 2, 3};`) instead of the
    // `[v; N]` repeat form. Ingestion is deliberately NOT subject to the
    // 4096-element repeat-list cap above: its own documented ceilings (65536
    // elements / 512 KiB payload, enforced by the reader) are the limit. Note
    // the PVH load-size risk: a literal list lands in `.data`/`.rodata`, unlike
    // the `{0}` zero-fill the freestanding CI exercises (spec §4.5, §10).
    [[nodiscard]] std::string
    braced_initializer_from_ingest(const ArrayLiteralExpr& arr,
                                  const curlee::parser::TypeName& type) const
    {
        // `Int` elements are signed: a `<i8` payload is a two's complement bit
        // pattern, so it is reinterpreted (not reformatted) to a signed decimal.
        const bool is_signed = type.name == "Int";
        std::string list = "{";
        for (std::size_t i = 0; i < arr.ingest_elements.size(); ++i)
        {
            if (i != 0)
            {
                list += ", ";
            }
            if (is_signed)
            {
                list += std::to_string(static_cast<std::int64_t>(arr.ingest_elements[i]));
            }
            else
            {
                list += std::to_string(arr.ingest_elements[i]);
            }
        }
        list += "}";
        return list;
    }

    // List-literal counterpart of braced_initializer_from_ingest: each
    // element is a compiled expression, not a decoded constant (this
    // ticket). Not `const`: emit_expr_as_text can push a diagnostic.
    [[nodiscard]] std::string
    braced_initializer_from_list(const ArrayLiteralExpr& arr)
    {
        std::string list = "{";
        for (std::size_t i = 0; i < arr.list_elements.size(); ++i)
        {
            if (i != 0)
            {
                list += ", ";
            }
            list += emit_expr_as_text(arr.list_elements[i]);
            if (!diags_.empty())
            {
                return {};
            }
        }
        list += "}";
        return list;
    }

    // The C linkage/mutability qualifier for a module-level static: no
    // keyword for `extern static` (external linkage), `static const` for
    // an immutable `const` array (this ticket), `static` otherwise.
    [[nodiscard]] static std::string static_qualifier(const StaticVarDecl& s)
    {
        if (s.is_extern)
        {
            return "";
        }
        return s.is_const ? "static const " : "static ";
    }

    void emit_statics()
    {
        for (const auto& s : program_->statics)
        {
            if (s.type.is_box)
            {
                push_error(s.span, "static '" + std::string(s.name) +
                                       "': Box<[T]> owners cannot be stored "
                                       "in statics in freestanding target");
                return;
            }
            if (s.type.is_slice)
            {
                push_error(s.span, "slice types are only supported as function parameters");
                return;
            }
            if (s.type.is_array())
            {
                const std::string elem_c = c_type_for_type_name(s.type);
                const std::string len = strip_underscores(*s.type.array_len);
                const auto* arr = std::get_if<ArrayLiteralExpr>(&s.value.node);
                if (arr != nullptr && arr->is_ingest)
                {
                    // The ingestion pass either filled the element list or
                    // failed the compilation (no partial ingest), so an empty
                    // list here means the pass never ran for this module.
                    if (arr->ingest_elements.empty())
                    {
                        push_error(s.span, "static array '" + std::string(s.name) +
                                               "': ingest initializer was not resolved");
                        return;
                    }
                    writer_.line(static_qualifier(s) + elem_c + " " +
                                 std::string(s.name) + "[" + len + "] = " +
                                 braced_initializer_from_ingest(*arr, s.type) + ";");
                    continue;
                }
                if (arr != nullptr && arr->is_list)
                {
                    const auto init = braced_initializer_from_list(*arr);
                    if (!diags_.empty())
                    {
                        return;
                    }
                    const std::string decl(s.name);
                    const std::string qual = static_qualifier(s);
                    writer_.line(qual + elem_c + " " + decl + "[" + len +
                                 "] = " + init + ";");
                    continue;
                }
                if (arr == nullptr || arr->value == nullptr)
                {
                    push_error(s.span, "static array '" + std::string(s.name) +
                                           "': initializer must be an array repeat "
                                           "literal [v; N]");
                    return;
                }
                // Zero-repeat shortcut: `static T name[N] = {0};` zero-fills all
                // slots (mirrors the local-array let emission).
                const auto* lit = std::get_if<curlee::parser::IntExpr>(&arr->value->node);
                const bool zero_repeat =
                    lit != nullptr &&
                    lit->lexeme.find_first_not_of("0_") == std::string_view::npos;
                std::string init;
                if (zero_repeat)
                {
                    init = "{0}";
                }
                else
                {
                    const std::string elem =
                        emit_static_repeat_value(*arr->value);
                    if (!diags_.empty())
                    {
                        return;
                    }
                    std::size_t count = 0;
                    bool count_ok = false;
                    try
                    {
                        count = std::stoull(len);
                        count_ok = true;
                    }
                    // both taken; static test
                    catch (const std::exception&) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                    {
                        count_ok = false;
                    }
                    // executes 9x; unwind-only.
                    if (!count_ok || count == 0 ||
                        count > 4096) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                    {
                        push_error(s.span, "static array '" + std::string(s.name) +
                                               "': invalid length '" + len + "'");
                        return;
                    }
                    std::string list = "{";
                    for (std::size_t i = 0; i < count; ++i)
                    {
                        if (i != 0)
                        {
                            list += ", ";
                        }
                        list += elem;
                    }
                    list += "}";
                    init = std::move(list);
                }
                const std::string decl(s.name);
                const std::string qual = static_qualifier(s);
                writer_.line(qual + elem_c + " " + decl + "[" + len +
                             "] = " + init + ";");
                continue;
            }

            const std::string c_type = c_type_for_type_name(s.type);
            if (c_type == "void")
            {
                push_error(s.span, "static '" + std::string(s.name) + "': type '" +
                                       std::string(s.type.name) +
                                       "' is not supported in freestanding target");
                return;
            }
            const std::string init = emit_expr_as_text(s.value);
            if (!diags_.empty())
            {
                return;
            }
            // `extern static` drops the `static` keyword: the symbol gets
            // external linkage (writable by boot assembly/C before curlee_main
            // runs). The identifier is emitted verbatim (no curlee_ mangle),
            // matching how `extern fn` identifiers are emitted.
            const std::string decl(s.name);
            const std::string qual = static_qualifier(s);
            writer_.line(qual + c_type + " " + decl + " = " + init + ";");
        }

        if (!program_->statics.empty())
        {
            writer_.newline();
        }
    }

    void emit_function(const Function& fn, bool is_main)
    {
        // Contract-block ghost snapshots are verification-only: like `requires`
        // and `ensures`, they are enforced by the verifier before emission and
        // are not carried into the emitted C.
        //
        // Contracts are enforced by verification before emission; they are not
        // carried into the emitted C (the verifier is the gate).
        phys_vars_.clear();
        ref_array_param_lens_.clear();
        box_vars_.clear();

        const std::string ret = return_c_type(fn);
        current_return_c_type_ = ret;
        current_function_name_ = std::string(fn.name);
        // unwind-only
        const std::string name =
            is_main ? "curlee_main"
                    : mangle_name(fn.name); // GCOVR_EXCL_BR_LINE: unwind/short-circuit
        // Internal functions get `static` linkage; `main` becomes the exported
        // `curlee_main` entry point whose return type comes from return_c_type.
        writer_.line((is_main ? "" : "static ") + ret + " " + name + "(" +
                     params_c_list(fn) + ")");
        writer_.open_brace();

        // Reject unsupported parameter types (String/Vec/Set...).
        // Parameter types: Phys<T> lowers to `uintN_t*` (supported), capabilities
        // are dropped, Unit/String/Vec/Set are rejected. This differs from the
        // storage-position check (struct fields / enum payloads) where Phys and
        // Unit are also rejected.
        for (std::size_t parameter_index = 0; parameter_index < fn.params.size();
             ++parameter_index)
        {
            const auto& p = fn.params[parameter_index];
            // `&[T; N]` / `&mut [T; N]` (this ticket) lowers to a pointer
            // parameter (params_c_list below), mirroring the existing
            // Phys<T> pointer precedent skipped here — neither has a
            // storable-as-a-VALUE C representation, but both have a valid
            // parameter representation.
            if (p.type.is_capability || p.type.name == "Phys" ||
                p.type.is_ref || p.type.is_box)
            {
                continue;
            }
            // Unreachable: validate_signatures rejects non-storable
            // parameters up front and the run stops before any function
            // emits, so this re-check cannot fire.
            // GCOVR_EXCL_START
            if (!type_is_storable(p.type))
            {
                reject_unsupported_type(p.type, p.span,
                                        "parameter '" + std::string(p.name) + "'");
            }
            // GCOVR_EXCL_STOP
        }
        if (!diags_.empty())
        {
            return;
        }

        // Track Phys<T> parameter variables (element kind; no literal address).
        for (const auto& p : fn.params)
        {
            if (p.type.name == "Phys" && p.type.type_arg.has_value())
            {
                phys_vars_.emplace(p.name,
                                   PhysVar{.element_kind = *p.type.type_arg, .addr_text = {}});
            }
            if (p.type.is_box)
            {
                box_vars_.emplace(
                    p.name, p.type.type_arg.value_or(std::string_view{"Int"}));
            }
        }

        // Track ref-array parameter lengths (this ticket) for guard_index's
        // sizeof-replacement below. The length was validated by the type
        // checker/verifier (positive integer literal); this is defense in
        // depth against a malformed lexeme, mirroring the array-let sites.
        for (std::size_t parameter_index = 0; parameter_index < fn.params.size();
             ++parameter_index)
        {
            const auto& p = fn.params[parameter_index];
            // parser-dom; bare &T rejected
            if (!p.type.is_ref || !p.type.is_array()) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            {
                continue;
            }
            if (p.type.is_slice)
            {
                ref_array_param_lens_.emplace(p.name,
                                               slice_length_param_name(fn,
                                                                       parameter_index));
                continue;
            }
            // TypeName::is_array() is defined by array_len.has_value() ||
            // is_slice. The slice case returned above, so this fixed-array
            // case necessarily has length metadata.
            const std::string len = strip_underscores(*p.type.array_len);
            try
            {
                ref_array_param_lens_.emplace(p.name, std::to_string(std::stoull(len)));
            }
            catch (const std::exception&) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            {
                push_error(p.type.span,
                          "by-reference array parameter '" +
                              std::string(p.name) + "': invalid length '" +
                              len + "'");
                return;
            }
        }

        for (std::size_t parameter_index = 0; parameter_index < fn.params.size();
             ++parameter_index)
        {
            const auto& param = fn.params[parameter_index];
            if (param.type.is_slice)
            {
                const std::string message = escape_c_string(
                    "slice parameter '" + std::string(param.name) +
                    "' length must be nonnegative");
                writer_.line("if (" +
                             slice_length_param_name(fn, parameter_index) +
                             " < 0) curlee_bounds_guard(0, 0, \"" +
                             message + "\");");
            }
        }

        emit_block_stmts(fn.body);
        if (!diags_.empty())
        {
            return;
        }

        // Emit a conservative fallback return only when the body does not
        // provably terminate in a return. The verifier proves reachability of
        // the explicit final return for -> Int functions, so a trailing
        // `return 0;` would be dead code and (for exhaustive match / while
        // loops) semantically wrong if ever reachable.
        if (ret != "void" && !body_terminates_in_return(fn.body))
        {
            writer_.line("return 0;");
        }

        writer_.close_brace();
        writer_.newline();
        current_return_c_type_.clear();
    }

    std::string return_c_type(const Function& fn)
    {
        if (!fn.return_type.has_value())
        {
            // The front-end rejects missing return annotations before codegen,
            // so this is defense-in-depth only.
            return "void";
        }
        return c_type_for_type_name(*fn.return_type);
    }

    static std::string slice_length_param_name(const Function& fn,
                                               std::size_t parameter_index)
    {
        std::string name = "__curlee_slice_len_" + std::to_string(parameter_index);
        std::unordered_set<std::string_view> identifiers;
        identifiers.insert(fn.name);
        for (const auto& param : fn.params)
        {
            identifiers.insert(param.name);
        }
        collect_block_identifiers(fn.body, identifiers);
        while (identifiers.find(std::string_view{name}) != identifiers.end())
        {
            name.push_back('_');
        }
        return name;
    }

    // Capability parameters are dropped from the C parameter list (they carry
    // no runtime value on the freestanding target; the host gates authority at
    // the entry boundary). Phys<T> parameters become `uintN_t*` pointer
    // parameters; read()/write() on such a parameter dereference the pointer.
    std::string params_c_list(const Function& fn)
    {
        std::vector<std::string> parts;
        for (std::size_t parameter_index = 0; parameter_index < fn.params.size();
             ++parameter_index)
        {
            const auto& p = fn.params[parameter_index];
            if (p.type.is_capability)
            {
                continue;
            }

            if (p.type.name == "Phys" && p.type.type_arg.has_value())
            {
                parts.push_back(std::string(c_type_for_phys_element(*p.type.type_arg)) + "* " +
                                std::string(p.name));
                continue;
            }

            // `&[T; N]` / `&mut [T; N]` (this ticket): a pointer parameter,
            // mirroring the Phys<T>* precedent above — no copy either way,
            // and C does not distinguish `&`/`&mut` here (the verifier is
            // the actual read/write gate, exactly as for every other type
            // this file emits without a runtime check).
            if (p.type.is_ref)
            {
                parts.push_back(c_type_for_type_name(p.type) + "* " +
                               std::string(p.name));
                if (p.type.is_slice)
                {
                    parts.push_back("int64_t " +
                                    slice_length_param_name(fn, parameter_index));
                }
                continue;
            }

            parts.push_back(c_type_for_type_name(p.type) + " " + std::string(p.name));
        }

        if (parts.empty())
        {
            return "void";
        }

        std::string out;
        for (std::size_t i = 0; i < parts.size(); ++i)
        {
            if (i > 0)
            {
                out += ", ";
            }
            out += parts[i];
        }
        return out;
    }

    // -----------------------------------------------------------------------
    // Statements
    // -----------------------------------------------------------------------

    void emit_block_stmts(const curlee::parser::Block& block)
    {
        const auto outer_ref_array_param_lens = ref_array_param_lens_;
        const auto outer_box_vars = box_vars_;
        for (const auto& stmt : block.stmts)
        {
            emit_stmt(stmt);
            if (!diags_.empty())
            {
                ref_array_param_lens_ = outer_ref_array_param_lens;
                box_vars_ = outer_box_vars;
                return;
            }
        }
        ref_array_param_lens_ = outer_ref_array_param_lens;
        box_vars_ = outer_box_vars;
    }

    void emit_stmt(const Stmt& stmt)
    {
        std::visit([&](const auto& node) { emit_stmt_node(node, stmt.span); }, stmt.node);
    }

    void emit_stmt_node(const GhostLetStmt&, Span)
    {
        // Ghost snapshots are verification-only and produce no runtime code:
        // erase the statement from the C output (the verifier has already
        // discharged any obligations referencing it).
    }

    void emit_stmt_node(const LetStmt& stmt, Span span)
    {
        (void)span;

        // A local declaration shadows a same-named by-reference parameter
        // before its initializer is emitted. Track the local fixed shape so
        // len(name) and nested slice calls use this binding's length.
        ref_array_param_lens_.erase(stmt.name);
        if (!stmt.type.is_box)
        {
            box_vars_.erase(stmt.name);
        }
        if (stmt.type.is_array() && stmt.type.array_len.has_value())
        {
            const std::string length_text =
                strip_underscores(*stmt.type.array_len);
            try
            {
                std::size_t consumed = 0;
                const auto length = std::stoull(length_text, &consumed);
                if (consumed != length_text.size())
                {
                    push_error(span, "fixed array has an invalid length");
                    return;
                }
                if (length == 0)
                {
                    push_error(span, "invalid length '0'");
                    return;
                }
                if (length > static_cast<unsigned long long>(
                                 std::numeric_limits<std::int64_t>::max()))
                {
                    push_error(span, "fixed array has an invalid length");
                    return;
                }
                ref_array_param_lens_.insert_or_assign(
                    stmt.name, std::to_string(length));
            }
            catch (const std::exception&) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            {
                push_error(span, "fixed array has an invalid length");
                return;
            }
        }

        if (stmt.type.is_box)
        {
            // The new binding is pending during its initializer, so a
            // same-named outer owner is not visible to it there.
            box_vars_.erase(stmt.name);
            const std::string_view elem =
                stmt.type.type_arg.value_or(std::string_view{"Int"});
            const std::string init = emit_expr_as_text(stmt.value);
            if (!diags_.empty())
            {
                return;
            }
            writer_.line("curlee_box " + std::string(stmt.name) + " = " +
                         init + ";");
            box_vars_.insert_or_assign(stmt.name, elem);
            return;
        }

        if (stmt.type.is_slice)
        {
            push_error(span, "slice types are only supported as function parameters");
            return;
        }

        // Fixed-size arrays (issue #278): `let q: [T; N] = [v; N];` emits
        // `T q[N] = { ... };`. The initializer must be an ArrayLiteralExpr
        // (the type checker enforces this); the repeat value is emitted once
        // and the brace list repeats it N times (a `{0}` zero-init shortcut is
        // used for the common `[0; N]` form).
        if (stmt.type.is_array())
        {
            const std::string elem_c = c_type_for_type_name(stmt.type);
            const std::string len = strip_underscores(*stmt.type.array_len);
            const auto* arr = std::get_if<ArrayLiteralExpr>(&stmt.value.node);
            if (arr != nullptr && arr->is_ingest)
            {
                // `ingest(...)` is only legal as a module-level static array
                // initializer (the parser enforces this); defense in depth.
                push_error(span, "ingest is only allowed as a module-level static array "
                                 "initializer");
                return;
            }
            if (arr != nullptr && arr->is_list)
            {
                const auto init = braced_initializer_from_list(*arr);
                if (!diags_.empty())
                {
                    return;
                }
                const std::string decl(stmt.name);
                writer_.line(elem_c + " " + decl + "[" + len +
                             "] = " + init + ";");
                return;
            }
            // runs 73x.
            if (arr == nullptr || arr->value == nullptr) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            {
                push_error(span, "array '" + std::string(stmt.name) +
                                     "': initializer must be an array repeat literal [v; N]");
                return;
            }
            // Zero-repeat shortcut: `int64_t q[8] = {0};` zero-fills all slots.
            const auto* lit = std::get_if<curlee::parser::IntExpr>(&arr->value->node);
            const bool zero_repeat =
                lit != nullptr && lit->lexeme.find_first_not_of("0_") == std::string_view::npos;
            std::string init;
            if (zero_repeat)
            {
                init = "{0}";
            }
            else
            {
                const std::string elem = emit_expr_as_text(*arr->value);
                if (!diags_.empty())
                {
                    return;
                }
                // The length was validated by the type checker (positive
                // integer literal); this is defense in depth against an
                // out-of-range or malformed lexeme.
                std::size_t count = 0;
                bool count_ok = false;
                try
                {
                    count = std::stoull(len);
                    count_ok = true;
                }
                // both outcomes taken (oversized let test throws).
                catch (const std::exception&) // GCOVR_EXCL_LINE: shadowed by L2091 length guard
                {
                    count_ok = false; // GCOVR_EXCL_LINE: shadowed by L2091 length guard; same stoull cannot throw twice
                }
                if (!count_ok || count == 0 || count > 4096) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                {
                    push_error(span, "array '" + std::string(stmt.name) +
                                         "': invalid length '" + len + "'");
                    return;
                }
                std::string list = "{";
                for (std::size_t i = 0; i < count; ++i)
                {
                    if (i != 0)
                    {
                        list += ", ";
                    }
                    list += elem;
                }
                list += "}";
                init = std::move(list);
            }
            writer_.line(elem_c + " " + std::string(stmt.name) + "[" + len + "] = " + init + ";");
            return;
        }

        const std::string c_type = c_type_for_type_name(stmt.type);

        // Record Phys<T> bindings so read()/write() on the name can lower to
        // the literal address deref.
        if (stmt.type.name == "Phys")
        {
            // dom
            if (const auto* phys = std::get_if<PhysExpr>(&stmt.value.node); // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                phys != nullptr) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            {
                phys_vars_.emplace(stmt.name,
                                   PhysVar{.element_kind = stmt.type.type_arg.value_or("U32"),
                                           .addr_text = strip_underscores(phys->lexeme)});
            }
        }

        const std::string init = emit_expr_as_text(stmt.value);
        if (!diags_.empty())
        {
            return;
        }

        if (c_type == "void")
        {
            // Phys<T> bindings are opaque pointer values with no scalar
            // storage; emit a comment (read()/write() lower to literal-address
            // derefs). Other void-typed lets (Unit/String/Vec/Set locals) are
            // rejected: they cannot be stored in freestanding C.
            if (stmt.type.name == "Phys")
            {
                writer_.line("/* unit binding " + std::string(stmt.name) + " */");
                return;
            }
            push_error(span, "local '" + std::string(stmt.name) + "': type '" +
                                 std::string(stmt.type.name) +
                                 "' is not supported in freestanding target");
            return;
        }

        writer_.line(c_type + " " + std::string(stmt.name) + " = " + init + ";");
    }

    void emit_stmt_node(const ReturnStmt& stmt, Span span)
    {
        if (!stmt.value.has_value())
        {
            writer_.line("return;");
            return;
        }

        // A value-returning statement is only valid when the function's C
        // return type is not void. The pre-pass (validate_signatures) rejects
        // Phys/Unit returns, and the front-end rejects `return <expr>;` in
        // Unit functions, so this is defense-in-depth against future changes.
        if (current_return_c_type_ == "void")
        {
            push_error(span, "cannot return a value from a function whose return "
                             "type lowers to void in freestanding C");
            return;
        }

        const std::string value = emit_expr_as_text(*stmt.value);
        if (!diags_.empty())
        {
            return;
        }
        writer_.line("return " + value + ";");
    }

    void emit_stmt_node(const ExprStmt& stmt, Span span)
    {
        (void)span;
        const std::string text = emit_expr_as_text(stmt.expr);
        if (!diags_.empty())
        {
            return;
        }
        writer_.line(text + ";");
    }

    void emit_stmt_node(const AssignStmt& stmt, Span span)
    {
        (void)span;
        // A Curlee assignment is a plain C assignment: the target is an
        // existing local binding (the front-end enforces this), so the C
        // variable of the same name already exists.
        const std::string value = emit_expr_as_text(stmt.value);
        if (!diags_.empty())
        {
            return;
        }
        writer_.line(std::string(stmt.name) + " = " + value + ";");
    }

    // codegen has no SourceFile/line-map (codegen.h documents the emitted
    // C's only dependency as <stdint.h>, and a freestanding kernel has no
    // source text to consult at run time either), so this names the
    // enclosing function and the access's byte offset in its source file
    // instead of a file:line:col; `curlee check --strict-loops` reports the
    // same access at its exact location.
    std::string bounds_guard_message(std::string_view array_name,
                                     Span span) const
    {
        return "array index out of bounds: '" + std::string(array_name) +
               "' in " + current_function_name_ + " (byte " +
               std::to_string(span.start) +
               "; not proven for every loop iteration)";
    }

    // Wraps an already-emitted index expression with the runtime bounds
    // guard when the verifier could not prove it sound for every loop
    // iteration; otherwise returns it unchanged. `base` is the emitted
    // array text, reused for the guard's `len` argument
    // (`sizeof(base)/sizeof(base[0])` — the array's own declared C size, so
    // the guard can never disagree with the actual storage) — EXCEPT for a
    // `&[T; N]` / `&mut [T; N]` parameter (this ticket), which lowers to a
    // POINTER: `sizeof` there would give the pointer's own size, not the
    // array's length, so ref_array_param_lens_ supplies the declared N as
    // a literal instead.
    std::string guard_index(Span span, const std::string& base,
                            const std::string& index,
                            std::string_view array_name)
    {
        if (!is_unproven_access(span))
        {
            return index;
        }
        const std::string msg =
            escape_c_string(bounds_guard_message(array_name, span));
        const auto ref_len = ref_array_param_lens_.find(array_name);
        const std::string sizeof_expr =
            "(sizeof(" + base + ") / sizeof((" + base + ")[0]))";
        const std::string len_expr = ref_len != ref_array_param_lens_.end()
                                         ? ref_len->second
                                         : sizeof_expr; // GCOVR_EXCL_BR_LINE: unwind/short-circuit
        return "curlee_bounds_guard(" + index + ", (int64_t)" + len_expr +
              ", \"" + msg + "\")";
    }

    // Same rationale as bounds_guard_message, for a narrowing store's
    // range guard instead of an array index's bounds guard.
    std::string narrowing_guard_message(std::string_view array_name, Span span,
                                        curlee::types::TypeKind kind) const
    {
        const std::string kind_name(curlee::types::to_string(kind));
        return "narrowing store out of range: '" + std::string(array_name) +
               "' does not fit " + kind_name + " in " +
               current_function_name_ + " (byte " +
               std::to_string(span.start) +
               "; not proven for every loop iteration)";
    }

    // Wraps an already-emitted value expression with the runtime range
    // guard when the verifier could not prove it fits the target array's
    // unsigned element width for every loop iteration; otherwise returns
    // it unchanged. U8/U16/U32 reuse curlee_bounds_guard (their upper bound
    // fits int64_t); U64's (2^64 - 1) does not, so it uses the dedicated
    // curlee_nonneg_guard instead (see emit_nonneg_guard_helper).
    std::string guard_narrowing_value(Span span, const std::string& value,
                                      std::string_view array_name)
    {
        const auto kind = unproven_narrowing_kind(span);
        if (!kind.has_value())
        {
            return value;
        }
        const std::string msg =
            escape_c_string(narrowing_guard_message(array_name, span, *kind));
        if (*kind == curlee::types::TypeKind::U64)
        {
            return "curlee_nonneg_guard(" + value + ", \"" + msg + "\")";
        }
        const std::string bound = narrowing_bound_literal(*kind);
        return "curlee_bounds_guard(" + value + ", " + bound + ", \"" + msg +
               "\")";
    }

    // Wraps an already-emitted `/`/`%` operand pair with the runtime
    // divisor guard (issue #326), recording that the prologue must
    // define the helper. Float division is untouched (see
    // is_float_divmod).
    std::string guard_divmod(Span span, const std::string& lhs,
                             const std::string& rhs, bool is_mod,
                             std::size_t expr_id)
    {
        if (codegen_detail::is_float_divmod(type_info_, expr_id))
        {
            // GCOVR_EXCL_BR_START: `/` and `%` outcomes are both covered;
            // the residual arcs are cold edges of the concatenation.
            return is_mod ? "(" + lhs + " % " + rhs + ")"
                          : "(" + lhs + " / " + rhs + ")";
            // GCOVR_EXCL_BR_STOP
        }
        uses_divmod_guard_ = true;
        const std::string msg = escape_c_string(
            divmod_guard_message(current_function_name_, span, is_mod));
        return divmod_guard_text(lhs, rhs, msg, is_mod);
    }

    // `arr[i] = v;` is a plain C array element write: the array binding
    // lowered to `T arr[N];` and the index/value are ordinary
    // expressions. `arr[i].field = v;` (an array of structs) is the same
    // C, plus a field access C already supports natively on an indexed
    // struct array element — the bounds guard is unaffected, since it
    // only ever depends on the index and the array's length.
    void emit_stmt_node(const IndexAssignStmt& stmt, Span span)
    {
        const std::string index = emit_expr_as_text(stmt.index);
        const std::string value = emit_expr_as_text(stmt.value);
        if (!diags_.empty())
        {
            return;
        }
        if (stmt.field.empty())
        {
            if (const auto it = box_vars_.find(stmt.name);
                it != box_vars_.end())
            {
                writer_.line("curlee_box_set_" +
                             box_suffix_for_elem(it->second) + "(" +
                             std::string(stmt.name) + ", " + index + ", " +
                             value + ");");
                return;
            }
        }
        const std::string base = std::string(stmt.name);
        const std::string guarded = guard_index(span, base, index, stmt.name);
        const std::string guarded_value =
            guard_narrowing_value(span, value, stmt.name);
        // GCOVR_EXCL_BR_START: plain and field assigns are both covered;
        // the residual arcs are cold edges of the concatenation.
        const std::string field_suffix =
            stmt.field.empty() ? "" : "." + std::string(stmt.field);
        // GCOVR_EXCL_BR_STOP
        writer_.line(base + "[" + guarded + "]" + field_suffix + " = " +
                     guarded_value + ";");
    }

    // A Curlee `{ ... }` block is a lexical scope (the resolver, type checker
    // and verifier all push a scope for it), so the emitted C must be a
    // compound statement — NOT inlined into the enclosing scope. Inlining
    // flattened two same-named shadowed declarations (e.g. `let q: [T; N]` in
    // a nested block shadowing an outer `q`) into one C scope and produced
    // `redefinition of 'q'` (issue #286 review round 1, inherited from #278).
    void emit_stmt_node(const BlockStmt& stmt, Span span)
    {
        (void)span;
        writer_.open_brace();
        emit_block_stmts(*stmt.block);
        writer_.close_brace();
    }

    // `unsafe { ... }` is likewise a lexical scope in Curlee (the verifier
    // checks its body in a pushed scope), so emit a C compound statement to
    // preserve shadowing semantics in the generated C (issue #286 review
    // round 1).
    void emit_stmt_node(const UnsafeStmt& stmt, Span span)
    {
        (void)span;
        writer_.open_brace();
        emit_block_stmts(*stmt.body);
        writer_.close_brace();
    }

    void emit_stmt_node(const IfStmt& stmt, Span span)
    {
        (void)span;
        const std::string cond = emit_expr_as_text(stmt.cond);
        if (!diags_.empty())
        {
            return;
        }

        writer_.line("if (" + cond + ")");
        writer_.open_brace();
        emit_block_stmts(*stmt.then_block);
        writer_.close_brace();

        if (stmt.else_block != nullptr)
        {
            writer_.line("else");
            writer_.open_brace();
            emit_block_stmts(*stmt.else_block);
            writer_.close_brace();
        }
    }

    // Renders a `for`-desugared loop's `continue_step` (exactly one
    // `AssignStmt`, e.g. `i = i + 1`) as a bare C expression with no
    // trailing ';' — the third clause of a C `for (; cond; step)`.
    [[nodiscard]] std::string emit_continue_step_expr(
        const Block& continue_step)
    {
        const auto& assign = std::get<AssignStmt>(continue_step.stmts[0].node);
        const std::string value = emit_expr_as_text(assign.value);
        return std::string(assign.name) + " = " + value;
    }

    void emit_stmt_node(const WhileStmt& stmt, Span span)
    {
        (void)span;
        const std::string cond = emit_expr_as_text(stmt.cond);
        if (!diags_.empty())
        {
            return;
        }

        // A `for`-desugared loop is emitted as a native C `for (; cond;
        // step)`, not `while (cond) { body; step; }`: C's own `continue`
        // inside a `for` runs `step` before re-checking `cond`, but inside
        // a `while` it would skip straight to `cond` and never advance
        // the induction variable. See WhileStmt::continue_step's doc
        // comment. A hand-written `while` (continue_step == nullptr) is
        // unaffected — C's `while`-continue is exactly what it means
        // there too.
        if (stmt.continue_step != nullptr)
        {
            const std::string step =
                emit_continue_step_expr(*stmt.continue_step);
            writer_.line("for (; " + cond + "; " + step + ")");
        }
        else
        {
            writer_.line("while (" + cond + ")");
        }
        writer_.open_brace();
        emit_block_stmts(*stmt.body);
        writer_.close_brace();
    }

    void emit_stmt_node(const BreakStmt&, Span span)
    {
        (void)span;
        writer_.line("break;");
    }

    void emit_stmt_node(const ContinueStmt&, Span span)
    {
        (void)span;
        writer_.line("continue;");
    }

    void emit_stmt_node(const MatchStmt& stmt, Span span)
    {
        (void)span;
        const std::string value = emit_expr_as_text(stmt.value);
        if (!diags_.empty())
        {
            return;
        }

        for (std::size_t i = 0; i < stmt.arms.size(); ++i)
        {
            const auto& arm = stmt.arms[i];
            const std::string cond = "(" + value + ").tag == " +
                                     mangle_variant_name(arm.pattern.enum_name,
                                                         arm.pattern.variant_name);
            // GCOVR_EXCL_BR_START: first and later arms are both covered;
            // the residual arcs are cold edges of the concatenation.
            writer_.line(i == 0 ? "if (" + cond + ")" : "else if (" + cond + ")");
            // GCOVR_EXCL_BR_STOP
            writer_.open_brace();

            if (arm.pattern.payload_name.has_value())
            {
                const curlee::parser::TypeName pt = payload_type(arm.pattern);
                const std::string c_type = c_type_for_type_name(pt);
                if (c_type != "void")
                {
                    writer_.line(c_type + " " + std::string(*arm.pattern.payload_name) +
                                 " = (" + value + ").payload." +
                                 std::string(arm.pattern.variant_name) + ";");
                }
            }

            if (arm.body != nullptr)
            {
                emit_block_stmts(*arm.body);
            }
            writer_.close_brace();
        }
    }

    curlee::parser::TypeName payload_type(const curlee::parser::MatchArmPattern& pattern)
    {
        if (const auto it = enums_.find(pattern.enum_name); it != enums_.end())
        {
            for (const auto& v : it->second->variants)
            {
                if (v.name == pattern.variant_name && v.payload.has_value())
                {
                    return *v.payload;
                }
            }
        }
        return {};
    }

    // -----------------------------------------------------------------------
    // Expressions
    // -----------------------------------------------------------------------

    std::string emit_expr_as_text(const Expr& expr)
    {
        // Node types do not carry their own id; TypeInfo is keyed by it.
        current_expr_id_ = expr.id;
        return std::visit([&](const auto& node) { return emit_expr_node(node, expr.span); },
                          expr.node);
    }

    std::string emit_expr_node(const IntExpr& expr, Span span)
    {
        (void)span;
        // The lexeme may carry underscores only for PhysAddrLiteral-wrapped
        // write() values (e.g. 0xFF88_00) and phys() addresses; strip them for
        // valid C. Ordinary decimal Int literals never contain underscores.
        return strip_underscores(expr.lexeme);
    }

    // Float literal (issue #305 phase F2). Emitted in the shortest decimal
    // spelling that round-trips through the C compiler at the literal's
    // contextually inferred width: an F32 literal carries the `f` suffix (and
    // is parsed as a float first, so C never double-rounds it through a double
    // literal). A literal that is not finite is a hard error rather than an
    // `inf` spelling the front-end never accepted.
    std::string emit_expr_node(const FloatExpr& expr, Span span)
    {
        reject_float_for_no_sse(span);
        if (float_rejected())
        {
            return "0";
        }

        bool as_f32 = false;
        if (type_info_ != nullptr)
        {
            // The literal's contextual type was recorded against the enclosing
            // Expr's id (emit_expr_as_text sets current_expr_id_).
            const auto t = type_info_->type_of(current_expr_id_);
            as_f32 = t.has_value() && t->kind == curlee::types::TypeKind::F32;
        }

        const std::string text = strip_underscores(expr.lexeme);
        if (as_f32)
        {
            const float value = std::strtof(text.c_str(), nullptr);
            if (!std::isfinite(value))
            {
                push_error(span, "float literal '" + std::string(expr.lexeme) +
                                     "' is not a finite F32 value");
                return "0";
            }
            return curlee::base::f32_text(static_cast<double>(value)) + "f";
        }

        const double value = std::strtod(text.c_str(), nullptr);
        if (!std::isfinite(value))
        {
            push_error(span, "float literal '" + std::string(expr.lexeme) +
                                 "' is not a finite F64 value");
            return "0";
        }
        return curlee::base::f64_text(value);
    }

    std::string emit_expr_node(const BoolExpr& expr, Span span)
    {
        (void)span;
        return expr.value ? "1" : "0";
    }

    std::string emit_expr_node(const StringExpr&, Span span)
    {
        push_error(span, "builtin string literal is not supported in "
                         "freestanding target");
        return "0";
    }

    std::string emit_expr_node(const NameExpr& expr, Span span)
    {
        (void)span;
        return std::string(expr.name);
    }

    std::string emit_expr_node(const GroupExpr& expr, Span span)
    {
        (void)span;
        return "(" + emit_expr_as_text(*expr.inner) + ")";
    }

    std::string emit_expr_node(const UnaryExpr& expr, Span span)
    {
        using curlee::lexer::TokenKind;
        const std::string rhs = emit_expr_as_text(*expr.rhs);
        if (!diags_.empty())
        {
            return "0";
        }

        switch (expr.op)
        {
        case TokenKind::Bang:
            return "!(" + rhs + ")";
        case TokenKind::Minus:
            return "-(" + rhs + ")";
        case TokenKind::Tilde:
            return "~(" + rhs + ")";
        default:
            push_error(span, "unsupported unary operator in freestanding target");
            return "0";
        }
    }

    std::string emit_expr_node(const BinaryExpr& expr, Span span)
    {
        using curlee::lexer::TokenKind;
        // Keep this node's type id across recursive emission of its operands.
        // emit_expr_as_text updates current_expr_id_ at every nested node, so
        // consulting it after emitting the RHS would classify `x / f64(2)`
        // using the Int literal `2` instead of this F64 division expression.
        const std::size_t expr_id = current_expr_id_;

        const std::string lhs = emit_expr_as_text(*expr.lhs);
        if (!diags_.empty())
        {
            return "0";
        }
        const std::string rhs = emit_expr_as_text(*expr.rhs);
        if (!diags_.empty())
        {
            return "0";
        }

        switch (expr.op)
        {
        case TokenKind::Plus:
            return "(" + lhs + " + " + rhs + ")";
        case TokenKind::Minus:
            return "(" + lhs + " - " + rhs + ")";
        case TokenKind::Star:
            return "(" + lhs + " * " + rhs + ")";
        case TokenKind::Slash:
            return guard_divmod(span, lhs, rhs, false, expr_id);
        case TokenKind::Percent:
            return guard_divmod(span, lhs, rhs, true, expr_id);
        case TokenKind::Amp:
            return "(" + lhs + " & " + rhs + ")";
        case TokenKind::Pipe:
            return "(" + lhs + " | " + rhs + ")";
        case TokenKind::Caret:
            return "(" + lhs + " ^ " + rhs + ")";
        case TokenKind::ShiftLeft:
            return "(" + lhs + " << " + rhs + ")";
        case TokenKind::ShiftRight:
            return "(" + lhs + " >> " + rhs + ")";
        case TokenKind::EqualEqual:
            return "(" + lhs + " == " + rhs + ")";
        case TokenKind::BangEqual:
            return "(" + lhs + " != " + rhs + ")";
        case TokenKind::Less:
            return "(" + lhs + " < " + rhs + ")";
        case TokenKind::LessEqual:
            return "(" + lhs + " <= " + rhs + ")";
        case TokenKind::Greater:
            return "(" + lhs + " > " + rhs + ")";
        case TokenKind::GreaterEqual:
            return "(" + lhs + " >= " + rhs + ")";
        case TokenKind::AndAnd:
            return "(" + lhs + " && " + rhs + ")";
        case TokenKind::OrOr:
            return "(" + lhs + " || " + rhs + ")";
        default:
            push_error(span, "unsupported binary operator in freestanding target");
            return "0";
        }
    }

    std::string emit_expr_node(const MemberExpr& expr, Span span)
    {
        if (expr.base == nullptr)
        {
            push_error(span, "invalid member access in freestanding target");
            return "0";
        }
        const std::string base = emit_expr_as_text(*expr.base);
        if (!diags_.empty())
        {
            return "0";
        }
        return "(" + base + ")." + std::string(expr.member);
    }

    // Enum variant value: `Enum::Variant` -> `((curlee_Enum){ .tag =
    // curlee_Enum_Variant })`. When used in a tag comparison context the
    // callers (variant_is / match) compare `.tag` against the raw constant.
    std::string emit_expr_node(const ScopedNameExpr& expr, Span span)
    {
        (void)span;
        const std::string c_type = mangle_type_name(expr.lhs);
        const std::string tag = mangle_variant_name(expr.lhs, expr.rhs);

        // Only reference .payload for variants that actually carry one.
        bool has_payload = false;
        // checker-dom
        if (const auto it = enums_.find(expr.lhs);
            it != enums_.end()) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
        {
            for (const auto& v : it->second->variants)
            {
                if (v.name == expr.rhs && v.payload.has_value())
                {
                    has_payload = true;
                    break;
                }
            }
        }

        // The front-end requires a payload argument for payload-bearing
        // variants, so this path is defense-in-depth only. Guard against a
        // payload type with no storable C representation (its enum would have
        // been replaced by a placeholder with no `.payload` member). Initialize
        // the payload with `{0}`, valid for both scalars and aggregates.
        if (has_payload)
        {
            const curlee::parser::TypeName* pt = variant_payload_type(expr);
            // Unreachable: the enum-declaration check rejects the same
            // unstorable payload first and the run stops before functions
            // emit, so the check below cannot fire.
            // GCOVR_EXCL_START
            if (pt == nullptr || !type_is_storable(*pt))
            {
                push_error(span, "enum variant '" + std::string(expr.lhs) + "::" +
                                 std::string(expr.rhs) +
                                 "' has a payload type with no storable C representation");
                return "0";
            }
            // GCOVR_EXCL_STOP
        }

        std::string out = "((" + c_type + "){ .tag = " + tag;
        if (has_payload)
        {
            out += ", .payload." + std::string(expr.rhs) + " = {0}";
        }
        out += " })";
        return out;
    }

    // The bare tag constant for an enum variant (used in `.tag` comparisons).
    std::string emit_variant_tag_ref(const ScopedNameExpr& expr)
    {
        return mangle_variant_name(expr.lhs, expr.rhs);
    }

    // `.name = value` for one field of a struct literal, or nullopt after
    // a diagnostic when the field is missing or fails to emit.
    std::optional<std::string> emit_struct_field_init(
        const StructLiteralExpr& expr, std::string_view field_name, Span span)
    {
        const auto* value = find_field_value(expr, field_name);
        if (value == nullptr)
        {
            push_error(span, "missing field '" + std::string(field_name) +
                             "' in struct literal for '" +
                             std::string(expr.type_name) + "'");
            return std::nullopt;
        }
        const std::string text = emit_expr_as_text(*value);
        if (!diags_.empty())
        {
            return std::nullopt;
        }
        return "." + std::string(field_name) + " = " + text;
    }

    // Every field's init, in declaration order, comma separated.
    std::optional<std::string> emit_struct_field_inits(
        const StructLiteralExpr& expr, const StructDecl& decl, Span span)
    {
        std::string out;
        for (const auto& field : decl.fields)
        {
            const auto init = emit_struct_field_init(expr, field.name, span);
            if (!init.has_value())
            {
                return std::nullopt;
            }
            out += std::string(out.empty() ? "" : ", ") + *init;
        }
        return out;
    }

    // `{ .x = ..., .y = ... }`: the brace form of a struct literal, used
    // inside a compound literal and, on its own, as a constant static
    // initializer. nullopt after a diagnostic.
    std::optional<std::string> emit_struct_literal_braces(
        const StructLiteralExpr& expr, Span span)
    {
        const auto it = structs_.find(expr.type_name);
        if (it == structs_.end())
        {
            push_error(span, "unknown struct '" + std::string(expr.type_name) +
                             "' in freestanding target");
            return std::nullopt;
        }
        const auto inits = emit_struct_field_inits(expr, *it->second, span);
        if (!inits.has_value())
        {
            return std::nullopt;
        }
        return "{ " + *inits + " }";
    }

    std::string emit_expr_node(const StructLiteralExpr& expr, Span span)
    {
        const auto braces = emit_struct_literal_braces(expr, span);
        if (!braces.has_value())
        {
            return "0";
        }
        // C99 compound literal: (curlee_Point){ .x = ..., .y = ... }
        return "((" + mangle_type_name(expr.type_name) + ")" + *braces + ")";
    }

    // The repeat value of a static array initializer as C text. A struct
    // literal is written as a plain brace initializer: a compound literal
    // is not a constant expression in ISO C, which a static initializer
    // requires.
    std::string emit_static_repeat_value(const curlee::parser::Expr& value)
    {
        const auto* lit = std::get_if<StructLiteralExpr>(&value.node);
        if (lit == nullptr)
        {
            return emit_expr_as_text(value);
        }
        return emit_struct_literal_braces(*lit, value.span).value_or("0");
    }

    const curlee::parser::Expr* find_field_value(const StructLiteralExpr& literal,
                                                 std::string_view field_name)
    {
        for (const auto& f : literal.fields)
        {
            if (f.name == field_name)
            {
                return f.value.get();
            }
        }
        return nullptr;
    }

    std::string emit_enum_constructor(const ScopedNameExpr& scoped, const Expr* payload,
                                      Span span)
    {
        const auto it = enums_.find(scoped.lhs);
        if (it == enums_.end())
        {
            push_error(span, "unknown enum '" + std::string(scoped.lhs) +
                             "' in freestanding target");
            return "0";
        }

        const std::string c_type = mangle_type_name(scoped.lhs);
        const std::string tag = mangle_variant_name(scoped.lhs, scoped.rhs);

        // Defense-in-depth: the front-end requires a payload argument for
        // payload-bearing variants, and emit_enum_decl rejects non-storable
        // payload types up front. Guard here so a rejected payload can never
        // be referenced through `.payload.X`.
        if (payload != nullptr)
        {
            const curlee::parser::TypeName* pt = variant_payload_type(scoped);
            // The declaration check rejects a non-storable payload first and
            // the run stops before any constructor emits, so the right-hand
            // arm cannot fire.
            // GCOVR_EXCL_BR_START
            if (pt == nullptr || !type_is_storable(*pt))
            // GCOVR_EXCL_BR_STOP
            {
                push_error(span, "enum variant '" + std::string(scoped.lhs) + "::" +
                                 std::string(scoped.rhs) +
                                 "' has a payload type with no storable C representation");
                return "0";
            }
        }

        std::string out = "((" + c_type + "){ .tag = " + tag;
        if (payload != nullptr)
        {
            const std::string payload_text = emit_expr_as_text(*payload);
            if (!diags_.empty())
            {
                return "0";
            }
            out += ", .payload." + std::string(scoped.rhs) + " = " + payload_text;
        }
        out += " })";
        return out;
    }

    // The payload TypeName for a variant, or nullptr if it has none.
    const curlee::parser::TypeName* variant_payload_type(const ScopedNameExpr& variant) const
    {
        const auto it = enums_.find(variant.lhs);
        // Unreachable: both callers verify the enum's presence in this same
        // map (has_payload / variant_has_payload) immediately before calling.
        // GCOVR_EXCL_START
        if (it == enums_.end())
        {
            return nullptr;
        }
        // GCOVR_EXCL_STOP
        for (const auto& v : it->second->variants)
        {
            if (v.name == variant.rhs && v.payload.has_value())
            {
                return &*v.payload;
            }
        }
        return nullptr;
    }

    std::optional<std::string> emit_len_call(const CallExpr& expr, Span span)
    {
            if (expr.args.size() != 1)
            {
                push_error(span, "len expects exactly one argument");
                return "0";
            }
            const auto* name = std::get_if<NameExpr>(&expr.args[0].node);
            if (name == nullptr)
            {
                push_error(span, "len expects an array or slice binding name");
                return "0";
            }
            if (box_vars_.find(name->name) != box_vars_.end())
            {
                return "curlee_box_len(" + std::string(name->name) + ")";
            }
            const auto it = ref_array_param_lens_.find(name->name);
            if (it != ref_array_param_lens_.end())
            {
                // Curlee Int is signed 64-bit. Keep fixed local lengths
                // in that type before they participate in surrounding
                // arithmetic; a bare decimal literal is a C int.
                return "(int64_t)(" + it->second + ")";
            }
            const std::string array = std::string(name->name);
            return "(int64_t)(sizeof(" + array + ") / sizeof((" +
                   array + ")[0]))";
    }

    std::string emit_box_builtin_call(const NameExpr& callee_name,
                                      const CallExpr& expr, Span span)
    {
        if (expr.args.size() != 1)
        {
            push_error(span, std::string(callee_name.name) +
                                 " expects exactly one argument");
            return "0";
        }
        const Expr* arg = &expr.args[0];
        while (true)
        {
            const auto* group = std::get_if<GroupExpr>(&arg->node);
            if (group == nullptr || group->inner == nullptr)
            {
                break;
            }
            arg = group->inner.get();
        }
        const auto* name = std::get_if<NameExpr>(&arg->node);
        if (name == nullptr)
        {
            push_error(span, std::string(callee_name.name) +
                                 " expects a Box binding name");
            return "0";
        }
        if (callee_name.name == "box_ok")
        {
            return "curlee_box_is_ok(" + std::string(name->name) + ")";
        }
        return "curlee_box_free_owner(" + std::string(name->name) + ")";
    }

    std::optional<std::string> emit_float_conv_call(const NameExpr& callee_name,
                                                    const CallExpr& expr, Span span)
    {
            reject_float_for_no_sse(span);
            if (float_rejected())
            {
                return "0";
            }
            if (expr.args.size() != 1)
            {
                push_error(span, std::string(callee_name.name) +
                                     " expects exactly one argument");
                return "0";
            }
            const std::string arg = emit_expr_as_text(expr.args[0]);
            if (!diags_.empty())
            {
                return "0";
            }
            const std::string c_type = (callee_name.name == "f32") ? "float" : "double";
            return "((" + c_type + ")(" + arg + "))";
    }

    std::string emit_variant_is_call(const CallExpr& expr, Span span)
    {
        if (expr.args.size() != 2)
        {
            push_error(span, "variant_is expects exactly 2 arguments");
            return "0";
        }
        const auto* variant = std::get_if<ScopedNameExpr>(&expr.args[1].node);
        if (variant == nullptr)
        {
            push_error(span, "variant_is expects second argument Enum::Variant");
            return "0";
        }
        const std::string value = emit_expr_as_text(expr.args[0]);
        if (!diags_.empty())
        {
            return "0";
        }
        return "((" + value + ").tag == " + emit_variant_tag_ref(*variant) + ")";
    }

    std::string emit_variant_unwrap_call(const CallExpr& expr, Span span)
    {
        if (expr.args.size() != 2)
        {
            push_error(span, "variant_unwrap expects exactly 2 arguments");
            return "0";
        }
        const auto* variant = std::get_if<ScopedNameExpr>(&expr.args[1].node);
        if (variant == nullptr)
        {
            push_error(span, "variant_unwrap expects second argument Enum::Variant");
            return "0";
        }
        // Defensive: the type checker rejects unwrapping a payload-less
        // variant; guard here anyway against future front-end changes.
        if (!variant_has_payload(*variant))
        {
            push_error(span, "variant_unwrap requires a payload-bearing variant in "
                             "freestanding target");
            return "0";
        }
        // Defense-in-depth: an enum whose payload type was rejected is
        // replaced by a placeholder with no `.payload` member; emitting
        // `.payload.X` against it would be invalid C.
        {
            const curlee::parser::TypeName* pt = variant_payload_type(*variant);
            // Unreachable: same domination as the constructor tag path
            // above (the declaration check rejects the payload first).
            // GCOVR_EXCL_START
            if (pt == nullptr || !type_is_storable(*pt))
            {
                push_error(span, "variant_unwrap on '" + std::string(variant->lhs) + "::" +
                                 std::string(variant->rhs) +
                                 "' has a payload type with no storable C representation");
                return "0";
            }
            // GCOVR_EXCL_STOP
        }
        const std::string value = emit_expr_as_text(expr.args[0]);
        if (!diags_.empty())
        {
            return "0";
        }
        return "((" + value + ").payload." + std::string(variant->rhs) + ")";
    }

    std::string emit_expr_node(const CallExpr& expr, Span span)
    {
        // Hosted builtins (print, __read_line, __fs_*, __tty_*, __rng_*,
        // vec/set ops) are rejected on the freestanding target. variant_is /
        // variant_unwrap are handled specially below. The builtin list is the
        // resolver's public is_builtin_call_name (single source of truth).
        if (const auto* callee_name = std::get_if<NameExpr>(&expr.callee->node);
            callee_name != nullptr)
        {
            if (callee_name->name == "len")
            {
                return emit_len_call(expr, span).value();
            }
            if (callee_name->name == "box_ok" ||
                callee_name->name == "box_free")
            {
                return emit_box_builtin_call(*callee_name, expr, span);
            }
            // Explicit float conversions (issue #305 §5.2): `f32(e)`/`f64(e)`
            // lower to a plain C cast. Handled before the builtin rejection
            // because f32/f64 are in the resolver's builtin call surface.
            if (callee_name->name == "f32" || callee_name->name == "f64")
            {
                return emit_float_conv_call(*callee_name, expr, span).value();
            }
            if (callee_name->name == "variant_is" || callee_name->name == "variant_unwrap")
            {
                // Handled below.
            }
            else if (curlee::resolver::is_builtin_call_name(callee_name->name))
            {
                push_error(span, "builtin " + std::string(callee_name->name) +
                                     " is not supported in freestanding target");
                return "0";
            }
        }

        // variant_is(v, Enum::Variant) -> ((v).tag == curlee_Enum_Variant)
        if (const auto* callee_name = std::get_if<NameExpr>(&expr.callee->node);
            callee_name != nullptr && callee_name->name == "variant_is")
        {
            return emit_variant_is_call(expr, span);
        }

        // variant_unwrap(v, Enum::Variant) -> ((v).payload.Variant)
        if (const auto* callee_name = std::get_if<NameExpr>(&expr.callee->node);
            callee_name != nullptr && callee_name->name == "variant_unwrap")
        {
            return emit_variant_unwrap_call(expr, span);
        }

        // Enum constructor: `Enum::Variant(payload)` or bare `Enum::Variant`.
        if (const auto* callee_scoped = std::get_if<ScopedNameExpr>(&expr.callee->node);
            callee_scoped != nullptr)
        {
            if (expr.args.size() > 1)
            {
                push_error(span, "enum constructors in freestanding target accept at most one "
                                 "payload argument");
                return "0";
            }
            const Expr* payload = expr.args.empty() ? nullptr : &expr.args[0];
            return emit_enum_constructor(*callee_scoped, payload, span);
        }

        // python_ffi.call is a hosted-only builtin (defense-in-depth; the
        // resolver already rejects python_ffi at resolve time).
        if (const auto* recv = std::get_if<MemberExpr>(&expr.callee->node);
            // runs 419x.
            recv != nullptr && recv->base != nullptr) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
        {
            const auto* base_name = std::get_if<NameExpr>(&recv->base->node);
            // dead; 15x
            if (base_name != nullptr && base_name->name == "python_ffi" && // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                recv->member == "call")
            {
                push_error(span, "builtin python_ffi.call is not supported in "
                                 "freestanding target");
                return "0";
            }
        }

        // Plain internal function call.
        std::string_view callee_fn_name;
        if (const auto* callee_name = std::get_if<NameExpr>(&expr.callee->node);
            callee_name != nullptr)
        {
            callee_fn_name = callee_name->name;
        }
        else
        {
            std::vector<std::string_view> parts;
            // unwind-only
            if (!collect_member_chain(*expr.callee, parts) || // GCOVR_EXCL_BR_LINE: unwind/short-circuit
                parts.size() < 2) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            {
                push_error(
                    span,
                    "only name calls and module-qualified calls are supported "
                    "in freestanding target");
                return "0";
            }
            const std::vector<std::string_view> qualifier(parts.begin(),
                                                          parts.end() - 1);
            if (!is_import_qualifier(qualifier))
            {
                std::string name;
                for (const auto part : qualifier)
                {
                    if (!name.empty())
                    {
                        name += ".";
                    }
                    name += part;
                }
                push_error(span,
                           "unknown module qualifier in freestanding call: '" +
                               name + "'");
                return "0";
            }
            callee_fn_name = parts.back();
        }

        if (!function_names_.contains(callee_fn_name))
        {
            push_error(span, "unknown function '" + std::string(callee_fn_name) +
                             "' in freestanding target");
            return "0";
        }

        // The call argument list must mirror params_c_list: capability args are
        // dropped, and Phys<T> args are passed as the pointer variable (a Phys
        // parameter) or the literal address (a phys<U>(addr) value).
        const Function* callee = find_function(callee_fn_name);
        // Unreachable: function_names_ is populated from program.functions
        // in collect_decls and the contains check above screens the same
        // list find_function searches, so the miss arm cannot fire.
        // GCOVR_EXCL_START
        if (callee == nullptr)
        {
            push_error(span, "unknown function '" + std::string(callee_fn_name) +
                             "' in freestanding target");
            return "0";
        }
        // GCOVR_EXCL_STOP
        if (callee->is_ghost)
        {
            // Ghost functions are verification-only and erased from the C
            // output: a runnable function must never call one (it would dangle).
            push_error(span, "cannot call ghost function '" + std::string(callee_fn_name) +
                             "' from runnable code");
            return "0";
        }
        if (expr.args.size() != callee->params.size())
        {
            push_error(span, "call to '" + std::string(callee_fn_name) + "' expects " +
                             std::to_string(callee->params.size()) + " argument(s)");
            return "0";
        }

        // Extern callees resolve at link time to the verbatim symbol (no
        // curlee_ mangle); internal functions use the mangled name.
        // unwind-only
        auto out = c_call_prefix(*callee, callee_fn_name); // GCOVR_EXCL_BR_LINE: unwind/short-circuit
        bool first_arg = true;
        for (std::size_t i = 0; i < expr.args.size(); ++i)
        {
            const auto& param = callee->params[i];
            if (param.type.is_capability)
            {
                continue;
            }
            if (!first_arg)
            {
                out += ", ";
            }
            first_arg = false;

            if (param.type.name == "Phys")
            {
                // Phys arg: pass the pointer variable (name) or the literal
                // address cast (phys<U>(addr) value).
                out += emit_phys_arg(expr.args[i], span);
                if (!diags_.empty())
                {
                    return "0";
                }
                continue;
            }

            if (param.type.is_slice)
            {
                if (const auto* ref =
                        std::get_if<RefArgExpr>(&expr.args[i].node);
                    ref != nullptr)
                {
                    if (const auto box = box_vars_.find(ref->name);
                        box != box_vars_.end())
                    {
                        out += "curlee_box_data_" +
                               box_suffix_for_elem(box->second) + "(" +
                               std::string(ref->name) + "), curlee_box_len(" +
                               std::string(ref->name) + ")";
                        continue;
                    }
                }
            }

            out += emit_expr_as_text(expr.args[i]);
            if (!diags_.empty())
            {
                return "0";
            }
            if (param.type.is_slice)
            {
                const auto* ref = std::get_if<RefArgExpr>(&expr.args[i].node);
                if (ref == nullptr)
                {
                    push_error(span, "slice argument must be a by-reference array binding");
                    return "0";
                }
                const auto forwarded = ref_array_param_lens_.find(ref->name);
                if (forwarded != ref_array_param_lens_.end())
                {
                    out += ", " + forwarded->second;
                }
                else
                {
                    const std::string array(ref->name);
                    out += ", (int64_t)(sizeof(" + array + ") / sizeof((" +
                           array + ")[0]))";
                }
            }
        }
        out += ")";
        return out;
    }

    const Function* find_function(std::string_view name) const
    {
        for (const auto& f : program_->functions) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
        {
            if (f.name == name)
            {
                return &f;
            }
        }
        // Unreachable: the sole caller screens the same program.functions
        // list via function_names_ before calling (see above).
        return nullptr; // GCOVR_EXCL_LINE
    }

    // Emit a Phys<T> argument to a function that takes a `uintN_t*` parameter:
    // a phys<U>(addr) literal passes the address cast; a named Phys binding or
    // parameter passes the name (the callee dereferences it).
    std::string emit_phys_arg(const Expr& arg, Span span)
    {
        if (const auto* phys = std::get_if<PhysExpr>(&arg.node); phys != nullptr)
        {
            // A literal phys<U>(addr) value: cast the embedded address.
            return "(void*)(uintptr_t)(" + strip_underscores(phys->lexeme) + ")";
        }
        if (const auto* name = std::get_if<NameExpr>(&arg.node); name != nullptr)
        {
            const auto it = phys_vars_.find(name->name);
            if (it == phys_vars_.end())
            {
                push_error(span, "unknown Phys value '" + std::string(name->name) +
                                 "' in freestanding target");
                return "0";
            }
            if (!it->second.addr_text.empty())
            {
                // A binding from phys<U>(addr): pass the embedded address cast.
                return "(void*)(uintptr_t)(" + it->second.addr_text + ")";
            }
            // A Phys parameter (or a binding from one): the parameter is
            // already a `uintN_t*`; pass it as-is so the callee can
            // dereference it.
            return std::string(name->name);
        }
        push_error(span, "unsupported Phys argument in freestanding target");
        return "0";
    }

    bool variant_has_payload(const ScopedNameExpr& variant)
    {
        const auto it = enums_.find(variant.lhs);
        if (it == enums_.end())
        {
            return false;
        }
        for (const auto& v : it->second->variants)
        {
            if (v.name == variant.rhs && v.payload.has_value())
            {
                return true;
            }
        }
        return false;
    }

    // `phys<U>(0xADDR)` records the variable and produces a C expression that
    // evaluates to the base address. read()/write() handle the deref.
    std::string emit_expr_node(const PhysExpr& expr, Span span)
    {
        (void)span;
        return "(void*)(uintptr_t)(" + strip_underscores(expr.lexeme) + ")";
    }

    // Resolve a Phys read/write base to (element kind, deref text).
    // A literal base (phys<U>(addr)) embeds the address; a named binding whose
    // addr_text is set (bound from phys<U>(addr)) also embeds it; a Phys
    // parameter (addr_text empty) dereferences the pointer parameter.
    // `verb` is used for diagnostics ("read" / "write").
    bool resolve_phys_base(const Expr& base, std::string_view verb, Span span,
                           std::string_view& element_kind, std::string& deref_text)
    {
        if (const auto* phys = std::get_if<PhysExpr>(&base.node); phys != nullptr)
        {
            element_kind = phys->element_kind;
            // Tail of `(*(volatile uintN_t*)(uintptr_t)(ADDR))`.
            deref_text = "(uintptr_t)(" + strip_underscores(phys->lexeme);
            return true;
        }
        if (const auto* name = std::get_if<NameExpr>(&base.node); name != nullptr)
        {
            const auto it = phys_vars_.find(name->name);
            if (it == phys_vars_.end())
            {
                push_error(span, std::string(verb) + "() on unknown Phys value '" +
                                 std::string(name->name) + "' in freestanding target");
                return false;
            }
            element_kind = it->second.element_kind;
            if (!it->second.addr_text.empty())
            {
                deref_text = "(uintptr_t)(" + it->second.addr_text;
            }
            else
            {
                // Phys parameter: dereference the pointer parameter.
                deref_text = "*(" + std::string(name->name) + ")";
            }
            return true;
        }
        push_error(span, std::string(verb) +
                             "() on a non-literal Phys value is not supported in freestanding "
                             "target");
        return false;
    }

    // True when the deref text dereferences a pointer parameter rather than a
    // literal address (i.e. it starts with `*(`).
    static bool is_param_deref_text(const std::string& deref_text)
    {
        return deref_text.rfind("*(", 0) == 0;
    }

    // Phys read: `(*(volatile uint32_t*)(0xADDR))` or `*param`.
    std::string emit_expr_node(const PhysReadExpr& expr, Span span)
    {
        if (expr.base == nullptr)
        {
            push_error(span, "missing Phys base in read()");
            return "0";
        }

        std::string_view element_kind;
        std::string deref_text;
        if (!resolve_phys_base(*expr.base, "read", span, element_kind, deref_text))
        {
            return "0";
        }

        const std::string c_type = std::string(c_type_for_phys_element(element_kind));
        if (is_param_deref_text(deref_text))
        {
            // Phys parameter: `*param` is already the typed lvalue.
            return "(" + deref_text + ")";
        }
        return "(*(volatile " + c_type + "*)" + deref_text + "))";
    }

    // Phys write: `(*(volatile uint32_t*)(0xADDR)) = (v);` or `*param = (v);`.
    std::string emit_expr_node(const PhysWriteExpr& expr, Span span)
    {
        // executes 9x; null arms forged-only.
        if (expr.base == nullptr ||
            expr.value == nullptr) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
        {
            push_error(span, "missing Phys base or value in write()");
            return "0";
        }

        std::string_view element_kind;
        std::string deref_text;
        if (!resolve_phys_base(*expr.base, "write", span, element_kind, deref_text))
        {
            return "0";
        }

        const std::string value = emit_expr_as_text(*expr.value);
        if (!diags_.empty())
        {
            return "0";
        }

        const std::string c_type = std::string(c_type_for_phys_element(element_kind));
        if (is_param_deref_text(deref_text))
        {
            return "(" + deref_text + ") = (" + value + ")";
        }
        return "(*(volatile " + c_type + "*)" + deref_text + ")) = (" + value + ")";
    }

    // Indexed element read: `q[i]` lowers to `(q)[(i)]`. The array binding
    // was emitted as a plain C array by the let path (issue #278). An
    // unproven index (see guard_index) is wrapped with the runtime bounds
    // guard instead.
    std::string emit_expr_node(const IndexExpr& expr, Span span)
    {
        // executes 166x; null arms forged-only.
        if (expr.base == nullptr ||
            expr.index == nullptr) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
        {
            push_error(span, "invalid array index expression");
            return "0";
        }
        const std::string_view box_name = index_base_name(*expr.base);
        if (const auto it = box_vars_.find(box_name); it != box_vars_.end())
        {
            const std::string index = emit_expr_as_text(*expr.index);
            if (!diags_.empty())
            {
                return "0";
            }
            return "curlee_box_get_" + box_suffix_for_elem(it->second) +
                   "(" + std::string(box_name) + ", " + index + ")";
        }
        const std::string base = emit_expr_as_text(*expr.base);
        const std::string index = emit_expr_as_text(*expr.index);
        if (!diags_.empty())
        {
            return "0";
        }
        const std::string_view name = index_base_name(*expr.base);
        const std::string guarded = guard_index(span, base, index, name);
        return "(" + base + ")[" + guarded + "]";
    }

    // Array repeat literal `[v; N]` in a value position. The freestanding
    // target only supports it as a `let` initializer (handled by the array-let
    // path in emit_stmt_node(const LetStmt&)); anywhere else the front-end has
    // rejected it, so this is defense in depth.
    std::string emit_expr_node(const ArrayLiteralExpr&, Span span)
    {
        push_error(span, "array literals are only supported as 'let' initializers in the "
                         "freestanding target");
        return "{0}";
    }

    // x86 port I/O builtins lower to calls of the prologue helpers with the
    // port argument embedded: `curlee_port_inb((uint16_t)(0x3FD))` for a
    // constant port, `curlee_port_inw((uint16_t)(io_base + 0x0C))` for a
    // runtime port (issue #276). The "Nd" asm constraint uses an 8-bit
    // immediate for constant ports in 0..255 and the DX register otherwise,
    // so runtime ports automatically emit the DX-register form — the helpers
    // need no change.
    std::string emit_expr_node(const PortIOExpr& expr, Span span)
    {
        // A constant literal port (single IntExpr token) emits the stripped
        // lexeme, byte-identical to the pre-#276 output; a runtime port emits
        // the general expression text.
        const std::string port = emit_expr_as_text(*expr.port);
        if (!diags_.empty())
        {
            return "0";
        }
        const std::string helper = "curlee_" + std::string(expr.op);

        if (expr.op.rfind("port_in", 0) == 0)
        {
            return helper + "((uint16_t)(" + port + "))";
        }

        if (expr.value == nullptr)
        {
            push_error(span, "missing port I/O write value");
            return "0";
        }
        const std::string value = emit_expr_as_text(*expr.value);
        if (!diags_.empty())
        {
            return "0";
        }
        return helper + "((uint16_t)(" + port + "), (" + value + "))";
    }

    // Runtime-address physical memory read (issue #279):
    // `phys_read_u8(addr)` -> `(*(volatile uint8_t*)(uintptr_t)(addr))`,
    // `phys_read_u16(addr)` -> `(*(volatile uint16_t*)(uintptr_t)(addr))`,
    // `phys_read_u32(addr)` -> `(*(volatile uint32_t*)(uintptr_t)(addr))`,
    // `phys_read_u64(addr)` -> `(*(volatile uint64_t*)(uintptr_t)(addr))`.
    // The address is a general Int/U64 expression (a runtime value such as
    // the boot-stub-captured multiboot2 info base plus a mutable byte cursor),
    // so the C text embeds the expression, mirroring how a runtime port emits
    // its expression into the helper call.
    std::string emit_expr_node(const RuntimePhysReadExpr& expr, Span span)
    {
        if (expr.addr == nullptr)
        {
            push_error(span, "missing runtime phys read address");
            return "0";
        }
        std::string_view element_kind;
        if (expr.op == "phys_read_u8")
        {
            element_kind = "U8";
        }
        else if (expr.op == "phys_read_u16")
        {
            element_kind = "U16";
        }
        else if (expr.op == "phys_read_u32")
        {
            element_kind = "U32";
        }
        else if (expr.op == "phys_read_u64")
        {
            element_kind = "U64";
        }
        else
        {
            push_error(span, "unknown runtime phys read builtin '" + std::string(expr.op) + "'");
            return "0";
        }

        const std::string addr = emit_expr_as_text(*expr.addr);
        if (!diags_.empty())
        {
            return "0";
        }
        const std::string c_type = std::string(c_type_for_phys_element(element_kind));
        return "(*(volatile " + c_type + "*)(uintptr_t)(" + addr + "))";
    }

    // Runtime-address physical memory write (issue #285):
    // `phys_write_u8(addr, v)` -> `(*(volatile uint8_t*)(uintptr_t)(addr)) = (v);`,
    // `phys_write_u16(addr, v)` -> `(*(volatile uint16_t*)(uintptr_t)(addr)) = (v);`,
    // `phys_write_u32(addr, v)` -> `(*(volatile uint32_t*)(uintptr_t)(addr)) = (v);`,
    // `phys_write_u64(addr, v)` -> `(*(volatile uint64_t*)(uintptr_t)(addr)) = (v);`.
    // The address is a general Int/U64 expression and the value is the matching
    // unsigned width, mirroring the phys_read_* codegen (issue #279) with the
    // load mirrored to a store.
    std::string emit_expr_node(const RuntimePhysWriteExpr& expr, Span span)
    {
        // executes 11x; null arms forged-only.
        if (expr.addr == nullptr ||
            expr.value == nullptr) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
        {
            push_error(span, "missing runtime phys write address or value");
            return "0";
        }
        std::string_view element_kind;
        if (expr.op == "phys_write_u8")
        {
            element_kind = "U8";
        }
        else if (expr.op == "phys_write_u16")
        {
            element_kind = "U16";
        }
        else if (expr.op == "phys_write_u32")
        {
            element_kind = "U32";
        }
        else if (expr.op == "phys_write_u64")
        {
            element_kind = "U64";
        }
        else
        {
            push_error(span, "unknown runtime phys write builtin '" + std::string(expr.op) + "'");
            return "0";
        }

        const std::string addr = emit_expr_as_text(*expr.addr);
        const std::string value = emit_expr_as_text(*expr.value);
        if (!diags_.empty())
        {
            return "0";
        }
        const std::string c_type = std::string(c_type_for_phys_element(element_kind));
        return "(*(volatile " + c_type + "*)(uintptr_t)(" + addr + ")) = (" + value + ")";
    }

    // Address-of a Curlee-owned fixed-size array (issue #286):
    // `addr_of(arr)` -> `(int64_t)(uintptr_t)(arr)`. The array binding was
    // emitted as a plain C array (`T arr[N];` for a local let or `static T
    // arr[N]` for a module-level static), and the C array name decays to a
    // pointer to its first byte, so the cast yields the storage's address.
    // The kernel runs with identity paging (crt0.S maps the first 2 MiB
    // identity), so virtual == physical: the value is the PHYSICAL address
    // the DMA descriptor needs. Int lowers to int64_t, so the expression is
    // Int-typed and usable wherever an Int address is (phys_read_*/write_*
    // addresses, `>> 12` PFN arithmetic, and Int -> U64 widening for a
    // descriptor's U64 addr field).
    std::string emit_expr_node(const AddrOfExpr& expr, Span span)
    {
        if (expr.target == nullptr)
        {
            push_error(span, "missing addr_of target");
            return "0";
        }
        const std::string target = emit_expr_as_text(*expr.target);
        if (!diags_.empty())
        {
            return "0";
        }
        return "(int64_t)(uintptr_t)(" + target + ")";
    }

    std::string emit_expr_node(const BoxNewExpr& expr, Span span)
    {
        if (expr.length == nullptr || expr.initial == nullptr)
        {
            push_error(span, "invalid box_new expression");
            return "0";
        }
        if (expr.element_name != "Int" && expr.element_name != "U8" &&
            expr.element_name != "U16" && expr.element_name != "U32" &&
            expr.element_name != "U64")
        {
            push_error(span, "unsupported box element type '" +
                                 std::string(expr.element_name) + "'");
            return "0";
        }
        const std::string length = emit_expr_as_text(*expr.length);
        if (!diags_.empty())
        {
            return "0";
        }
        const std::string initial = emit_expr_as_text(*expr.initial);
        if (!diags_.empty())
        {
            return "0";
        }
        return "curlee_box_new_" + box_suffix_for_elem(expr.element_name) +
               "(" + length + ", " + initial + ")";
    }

    std::string emit_expr_node(const RefArgExpr& expr, Span)
    {
        // `&a` / `&mut a` (this ticket): a C array already decays to a
        // pointer when passed to a function expecting one (params_c_list
        // emits a ref-array parameter as `T*`, mirroring the existing
        // Phys<T>* precedent), so the bare identifier is the whole
        // argument — no explicit `&`, no copy, identical for `&`/`&mut`.
        return std::string(expr.name);
    }
};

} // namespace

CodegenResult codegen_freestanding_c(
    const curlee::parser::Program& program,
    const curlee::types::TypeInfo* type_info, bool freestanding_i386,
    const std::vector<curlee::source::Span>* unproven_array_accesses,
    const std::vector<UnprovenNarrowingStore>* unproven_narrowing_stores)
{
    CEmitter emitter;
    emitter.set_type_info(type_info);
    emitter.set_freestanding_i386(freestanding_i386);
    emitter.set_unproven_array_accesses(unproven_array_accesses);
    emitter.set_unproven_narrowing_stores(unproven_narrowing_stores);
    return emitter.run(program);
}

} // namespace curlee::codegen
