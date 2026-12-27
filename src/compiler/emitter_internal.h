// SPDX-License-Identifier: Apache-2.0
#pragma once

// Internal declaration of the compiler bytecode emitter.
//
// The Emitter class used to be defined entirely inside
// src/compiler/emitter.cpp. Its member definitions now live across
// emitter.cpp (program driver), emitter_function.cpp, emitter_stmt.cpp,
// emitter_array.cpp, emitter_expr.cpp and emitter_call.cpp; this header
// carries the single class declaration they share. Not a public
// interface: include <curlee/compiler/emitter.h> for emit_bytecode.
#include <curlee/compiler/emitter.h>
#include <curlee/diag/diagnostic.h>
#include <curlee/lexer/token.h>
#include <curlee/parser/ast.h>
#include <curlee/source/span.h>
#include <curlee/types/type.h>
#include <curlee/types/type_check.h>
#include <curlee/vm/bytecode.h>

#include "emitter_helpers.h"

#include "../frontend/entry_guard.h"
#include "../frontend/module_scope.h"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace curlee::compiler
{

using curlee::diag::Diagnostic;
using curlee::diag::Severity;
using curlee::frontend::check_ghost_main;
using curlee::frontend::check_has_main;
using curlee::frontend::ModuleImports;
using curlee::lexer::TokenKind;
using curlee::parser::AssignStmt;
using curlee::parser::BinaryExpr;
using curlee::parser::BlockStmt;
using curlee::parser::BoolExpr;
using curlee::parser::BreakStmt;
using curlee::parser::CallExpr;
using curlee::parser::ContinueStmt;
using curlee::parser::Expr;
using curlee::parser::ExprStmt;
using curlee::parser::Function;
using curlee::parser::ArrayLiteralExpr;
using curlee::parser::GhostLetStmt;
using curlee::parser::IfStmt;
using curlee::parser::IndexAssignStmt;
using curlee::parser::IndexExpr;
using curlee::parser::LetStmt;
using curlee::parser::MatchArm;
using curlee::parser::MatchStmt;
using curlee::parser::MemberExpr;
using curlee::parser::NameExpr;
using curlee::parser::Program;
using curlee::parser::ReturnStmt;
using curlee::parser::ScopedNameExpr;
using curlee::parser::StaticVarDecl;
using curlee::parser::Stmt;
using curlee::parser::StructLiteralExpr;
using curlee::parser::StructDecl;
using curlee::parser::UnsafeStmt;
using curlee::parser::WhileStmt;
using curlee::source::Span;
using curlee::vm::Chunk;
using curlee::vm::OpCode;
using curlee::vm::Value;
using emitter_detail::collect_member_chain;
using emitter_detail::error_at;
using emitter_detail::strip_float_underscores;

class Emitter
{
  public:
    void set_type_info(const types::TypeInfo* type_info)
    {
        type_info_ = type_info;
    }

    EmitResult run(const curlee::parser::Program& program);
    void register_imports(const curlee::parser::Program& program);
    bool register_functions(const curlee::parser::Program& program);
    bool register_structs_and_enums(const curlee::parser::Program& program);
    bool reject_invalid_decls(const curlee::parser::Program& program);
    bool declare_static_slots(const std::vector<StaticVarDecl>& statics);
    bool emit_static_initializers(const std::vector<StaticVarDecl>& statics);
    void emit_all_functions(const curlee::parser::Program& program,
        const Function& entry);
    void patch_forward_calls();

  private:
    Chunk chunk_;
    std::vector<Diagnostic> diags_;
    // Expression types recorded by the type checker; used only to select the
    // float opcodes (issue #305 phase F2). Null when the caller had no type
    // information (direct emitter unit tests).
    const types::TypeInfo* type_info_ = nullptr;
    // Id of the Expr currently being emitted; its node types do not carry the
    // id themselves, but TypeInfo is keyed by it.
    std::size_t current_expr_id_ = 0;
    std::unordered_map<std::string_view, std::uint16_t> locals_;
    // Fixed-array shapes are visible from declaration through the lexical
    // scope, including the initializer where resolver/type checking already
    // bind the new name. They are compile-time metadata, not VM values.
    std::unordered_map<std::string_view, std::string> local_array_lengths_;
    // Slots handed out so far in the current function (parameters first).
    // A slot is never reused: a name leaving its scope drops only its
    // mapping in locals_, so a later `let` of the same name in a sibling or
    // enclosing scope gets a slot of its own.
    std::uint16_t slot_count_ = 0;
    // Module mutable state (#287): name -> VM local-slot.
    // live in the low region of the locals array and persist across the whole
    // run (function locals start after them).
    std::unordered_map<std::string_view, std::uint16_t> globals_;

    // One entry per `while` currently being emitted (innermost last), for
    // `break`/`continue` (no labels, so only the innermost loop matters).
    // Both `break` and `continue` always emit a forward `Jump` with a
    // placeholder operand, collected here and patched once the loop's
    // emission knows the real address: `break_patches` to the loop's exit
    // (same address `exit_patch` below is patched to); `continue_patches`
    // to the loop's condition re-check (`loop_start`) for a hand-written
    // `while`, or to the start of `continue_step`'s bytecode for a
    // `for`-desugared one (see WhileStmt::continue_step) — `continue` must
    // still run that step, unlike a plain `while`'s `continue`.
    struct LoopCtx
    {
        std::vector<std::size_t> break_patches;
        std::vector<std::size_t> continue_patches;
    };
    std::vector<LoopCtx> loop_stack_;
    std::uint16_t local_base_ = 0;
    std::uint16_t next_local_base_ = 0;
    bool current_is_main_ = false;

    std::unordered_map<std::string_view, const Function*> functions_;
    std::unordered_map<std::string_view, const StructDecl*> structs_;
    std::unordered_set<std::string_view> enum_names_;

    ModuleImports imports_;

    // member decl
    std::unordered_map<std::string_view,
        std::size_t> function_addrs_; // GCOVR_EXCL_LINE
    std::unordered_map<std::string_view,
        std::vector<std::size_t>> pending_calls_;
    std::size_t ip() const;
    std::size_t emit_u32_placeholder(Span span);
    void patch_u32(std::size_t pos, std::uint32_t value);
    std::uint16_t emit_string_constant(std::string_view value, Span span,
                                       std::string_view context);
    void emit_enum_constructor(std::string_view enum_name,
        std::string_view variant_name,
                               const Expr* payload_expr, Span span);
    std::uint16_t allocate_slot();
    // Runs `emit` as a nested lexical scope: a `let` inside it hides an
    // outer binding of the same name until scope ends.
    template <class F> void in_scope(F&& emit)
    {
        const auto outer = locals_;
        const auto outer_array_lengths = local_array_lengths_;
        emit();
        locals_ = outer;
        local_array_lengths_ = outer_array_lengths;
    }

    void emit_function(const Function& fn, bool is_main);
    bool check_entry_params(const Function& fn, bool is_main);
    bool check_param_types(const Function& fn);
    bool is_runnable_scalar_param(
        const curlee::parser::TypeName& type) const;
    void emit_param_prologue(const Function& fn, bool is_main);
    bool emit_function_body(const Function& fn);

    void emit_stmt(const Stmt& stmt);
    std::optional<std::uint16_t> find_slot(std::string_view name) const;
    bool emit_named_slot(std::string_view name, OpCode op, Span span);
    void emit_stmt_node(const LetStmt& stmt, Span span);
    void emit_stmt_node(const GhostLetStmt&, Span);
    void emit_stmt_node(const IndexAssignStmt& stmt, Span span);
    void emit_stmt_node(const AssignStmt& stmt, Span span);
    void emit_stmt_node(const ReturnStmt& stmt, Span span);
    void emit_stmt_node(const ExprStmt& stmt, Span span);
    void emit_scoped_block(const curlee::parser::Block& block);
    void emit_stmt_node(const BlockStmt& stmt, Span);
    void emit_stmt_node(const UnsafeStmt& stmt, Span);
    void emit_stmt_node(const IfStmt& stmt, Span);
    void emit_stmt_node(const WhileStmt& stmt, Span);
    std::size_t emit_continue_step(const WhileStmt& stmt,
        std::size_t loop_start);
    void emit_stmt_node(const BreakStmt&, Span span);
    void emit_stmt_node(const ContinueStmt&, Span span);
    void emit_stmt_node(const MatchStmt& stmt, Span);
    bool emit_match_arm(const MatchArm& arm, std::uint16_t match_slot,
                        std::vector<std::size_t>& end_patches);

    bool emit_array_element_load(std::string_view array_name,
        const Expr& index, Span span);
    std::uint16_t emit_scratch_store(Span span);
    std::optional<std::uint16_t> emit_set_field_and_scratch(
        std::string_view field_name,
                const Expr& value_expr, Span span);
    std::optional<std::uint16_t> emit_updated_struct_field(
        const IndexAssignStmt& stmt, Span span);
    void emit_struct_array_field_assign(const IndexAssignStmt& stmt,
        Span span);
    void emit_array_initializer(Span span, std::string_view name,
                                const curlee::parser::TypeName& type,
                                    const Expr& value);
    void emit_ingest_array_initializer(Span span, std::string_view name,
                                       const curlee::parser::TypeName& type,
                                       const ArrayLiteralExpr& arr,
                                            std::uint16_t slot);
    void emit_list_array_initializer(Span span, std::string_view name,
                                     const curlee::parser::TypeName& type,
                                     const ArrayLiteralExpr& arr,
                                            std::uint16_t slot);
    void emit_list_fill_constant(std::string_view elem_name, Span span);

    void emit_expr(const Expr& expr);
    static std::optional<long long> int_literal_value(std::string_view lexeme);
    void emit_expr_node(const curlee::parser::IntExpr& expr, Span span);
    [[nodiscard]] bool is_float_expr(const Expr& expr) const;
    void emit_expr_node(const curlee::parser::FloatExpr& expr, Span span);
    void emit_expr_node(const BoolExpr& expr, Span span);
    [[nodiscard]] static std::optional<std::string> decode_string_literal(
        std::string_view lexeme,
                std::string& error);
    void emit_expr_node(const curlee::parser::StringExpr& expr, Span span);
    void emit_expr_node(const NameExpr& expr, Span span);
    void emit_expr_node(const MemberExpr& expr, Span span);
    void emit_expr_node(const ScopedNameExpr& expr, Span span);
    bool check_struct_literal(const StructDecl* decl,
        const StructLiteralExpr& expr, Span span);
    bool emit_struct_literal_fields(const StructDecl* decl,
        const StructLiteralExpr& expr,
                                    Span span);
    void emit_expr_node(const StructLiteralExpr& expr, Span span);
    void emit_expr_node(const curlee::parser::UnaryExpr& expr, Span span);
    void emit_logical_and(const BinaryExpr& expr, Span span);
    void emit_logical_or(const BinaryExpr& expr, Span span);
    bool emit_float_binary_op(TokenKind op, Span span);
    void emit_int_binary_op(TokenKind op, Span span);
    void emit_expr_node(const BinaryExpr& expr, Span span);
    void emit_call(std::string_view callee, Span span);
    bool emit_intrinsic_call(OpCode op, std::size_t arity,
        const char* display_name,
                             const CallExpr& expr, Span span);
    bool emit_variant_predicate_args(OpCode op, const char* display_name,
        const CallExpr& expr,
                                     Span span);
    bool try_emit_len_call(std::string_view callee, const CallExpr& expr,
        Span span);
    bool try_emit_host_intrinsic(std::string_view callee, const CallExpr& expr,
        Span span);
    bool try_emit_vec_intrinsic(std::string_view callee, const CallExpr& expr,
        Span span);
    bool try_emit_set_intrinsic(std::string_view callee, const CallExpr& expr,
        Span span);
    // Issue #390: general `Vec<T>`, `Option<T>`, `Result<T>` and
    // string-keyed `Map<V>` builtins. Returns true when `callee` is one of
    // them (emitted, or a diagnostic was recorded).
    bool try_emit_issue390_call(std::string_view callee, const CallExpr& expr,
        Span span);
    // Issue #390: emit `args`, then `op`, then (unless `elem_spelling` is
    // empty) a u16 string-constant operand naming the element type.
    bool emit_container_intrinsic_call(OpCode op, std::size_t arity,
        const char* display_name, const CallExpr& expr, Span span,
        std::string_view elem_spelling);
    void emit_expr_node(const curlee::parser::TryExpr& expr, Span span);
    bool try_emit_float_conversion(std::string_view callee,
        const CallExpr& expr, Span span);
    bool try_emit_variant_predicate(std::string_view callee,
        const CallExpr& expr, Span span);
    bool try_emit_builtin_call(std::string_view callee, const CallExpr& expr,
        Span span);
    void emit_scoped_enum_call(const CallExpr& expr,
        const ScopedNameExpr& callee, Span span);
    bool emit_print_call(const CallExpr& expr, Span span);
    std::optional<std::string_view> resolve_call_target(const CallExpr& expr,
        Span span);
    bool emit_direct_call(std::string_view callee_name, const CallExpr& expr,
        Span span);
    void emit_expr_node(const CallExpr& expr, Span span);
    void emit_expr_node(const curlee::parser::GroupExpr& expr, Span);
    void emit_expr_node(const curlee::parser::PhysExpr&, Span span);
    void emit_expr_node(const curlee::parser::PhysReadExpr&, Span span);
    void emit_expr_node(const curlee::parser::PhysWriteExpr&, Span span);
    void emit_expr_node(const curlee::parser::PortIOExpr&, Span span);
    void emit_expr_node(const curlee::parser::RuntimePhysReadExpr&, Span span);
    void emit_expr_node(const curlee::parser::RuntimePhysWriteExpr&,
        Span span);
    void emit_expr_node(const curlee::parser::AddrOfExpr&, Span span);
    void emit_expr_node(const curlee::parser::PtrOfExpr&, Span span);
    void emit_expr_node(const curlee::parser::PtrReadExpr&, Span span);
    void emit_expr_node(const curlee::parser::PtrAddrExpr&, Span span);
    void emit_expr_node(const curlee::parser::RefArgExpr& expr, Span span);
    void emit_expr_node(const curlee::parser::BoxNewExpr& expr, Span span);
    bool try_emit_box_call(std::string_view callee, const CallExpr& expr,
        Span span);
    void emit_expr_node(const curlee::parser::IndexExpr& expr, Span span);
    void emit_expr_node(const curlee::parser::ArrayLiteralExpr&, Span span);
};

} // namespace curlee::compiler
