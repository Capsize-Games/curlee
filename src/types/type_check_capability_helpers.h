// SPDX-License-Identifier: Apache-2.0
#pragma once

// Helpers for the type checker (issues #345, #351): the pure,
// long-standing helpers extracted from type_check.cpp (reserved-name
// table, constant-initializer checks, name collectors, mismatch
// detail) plus the capability-confinement carrier analysis and the
// extern/ghost boundary check. Keeps that translation unit from
// growing past its size budget. Not a public interface.
//
// Namespace: type_check_detail, matching type_check_helpers.h. Callers
// reach these through using-declarations in type_check.cpp.
//
// Size rules (scripts/quality_audit.py): every function here stays at
// most 60 code lines with complexity at most 15, and every line stays
// at most 79 columns. Justification tails on gcovr exclusion markers
// are trimmed to the marker token for that column limit; the reason
// lives in the surrounding comment instead.
#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

#include <curlee/parser/ast.h>
#include <curlee/parser/ast_walk.h>
#include <curlee/types/type.h>

#include "type_check_helpers.h"

namespace curlee::types::type_check_detail
{

// The reserved builtin/emitter-provided names a user declaration must
// not shadow. Moved from type_check.cpp unchanged apart from line
// wrapping.
inline bool is_reserved_builtin_name(std::string_view name)
{
    static const std::unordered_set<std::string_view> reserved = {
        "print",
        "__read_line",
        "__tty_clear",
        "__fs_read_text",
        "__fs_write_text",
        "__tty_write_at",
        "__tty_flush",
        "__rng_next_int",
        "__vec_new_int",
        "__vec_len_int",
        "__vec_push_int",
        "__vec_get_int",
        "__vec_set_int",
        "__vec_new_bool",
        "__vec_len_bool",
        "__vec_push_bool",
        "__vec_get_bool",
        "__vec_set_bool",
        "__set_new_int",
        "__set_has_int",
        "__set_insert_int",
        "len",
        "port_inb",
        "port_outb",
        "port_inw",
        "port_outw",
        "port_inl",
        "port_outl",
        "phys_read_u8",
        "phys_read_u16",
        "phys_read_u32",
        "phys_read_u64",
        "phys_write_u8",
        "phys_write_u16",
        "phys_write_u32",
        "phys_write_u64",
        "addr_of",
        "box_new",
        "box_ok",
        "box_free",
    }; // GCOVR_EXCL_BR_LINE: static init; no unwind arm in tests
    return reserved.contains(name);
}

// True if the initializer expression is a compile-time constant
// suitable for a C file-scope `static` initializer: a plain Int
// literal (decimal or hex, parentheses unwrapped), a negated Int
// literal (`-1`), a plain or negated float literal (`1.5`, `-1.5`,
// issue #310), or a Bool literal. Arrays additionally require the
// `[v; N]` repeat form with a constant repeat value (checked by the
// caller). Moved from type_check.cpp unchanged.
inline bool is_constant_static_initializer(
    const curlee::parser::Expr& e)
{
    if (plain_int_literal(e) != nullptr ||
        is_negated_int_literal_expr(e))
    {
        return true;
    }
    if (plain_float_literal(e) != nullptr ||
        is_negated_float_literal_expr(e))
    {
        return true;
    }
    if (std::get_if<curlee::parser::BoolExpr>(&e.node) != nullptr)
    {
        return true;
    }
    return false;
}

// True if every element of a `const` array's list literal is a
// compile-time constant (is_constant_static_initializer's own scope:
// a plain/negated Int literal or a Bool literal — a `--define`/`const`
// reference already folded to one of those by the parser). Reports a
// span-precise error through `report` naming the offending element and
// returns false otherwise, so the caller can `continue` past this
// declaration. Moved from type_check.cpp; `error_at` arrives as the
// `report` callback so this header stays Checker-free.
template <typename Report>
inline bool const_array_list_elements_ok(
    const curlee::parser::ArrayLiteralExpr& arr,
    std::string_view name, Report&& report)
{
    // The unwind-only arc below has no source arm to take.
    for (const auto& el : arr.list_elements)
    {
        if (!is_constant_static_initializer(el))
        {
            report(el.span,
                   "const array '" + std::string(name) +
                       "': every element must be a compile-time "
                       "constant");
            return false;
        }
    }
    return true;
}

// State detail for a type-mismatch diagnostic (issue #263 M4):
// `to_string` renders a state-tracked type as its bare base name, so
// `File<Open>` vs `File<Closed>` would print as `File` vs `File`.
// Returns "" for non-stateful pairs (existing messages stay
// byte-identical) or " ('Base<S1>' vs 'Base<S2>')" otherwise. Moved
// from type_check.cpp unchanged apart from line wrapping.
[[nodiscard]] static std::string mismatch_state_detail(Type expected,
                                                       Type got)
{
    if (expected.kind != TypeKind::Struct || got.kind != TypeKind::Struct)
    {
        return {};
    }
    if (expected.state.empty() && got.state.empty())
    {
        return {};
    }
    return " ('" + to_display_string(expected) + "' vs '" +
           to_display_string(got) + "')";
}

// Name collection for the loop-body linearity scan (moved from
// type_check.cpp): every signature below fits on one line so
// scripts/quality_audit.py counts each function. The statement walk
// is one overload per node type for the same reason: a single
// visitor lambda would exceed the function-size budget.
using NameSet = std::unordered_set<std::string_view>;
using curlee::parser::AssignStmt;
using curlee::parser::Block;
using curlee::parser::BlockStmt;
using curlee::parser::BreakStmt;
using curlee::parser::ContinueStmt;
using curlee::parser::Expr;
using curlee::parser::ExprStmt;
using curlee::parser::GhostLetStmt;
using curlee::parser::IfStmt;
using curlee::parser::IndexAssignStmt;
using curlee::parser::LetStmt;
using curlee::parser::MatchStmt;
using curlee::parser::NameExpr;
using curlee::parser::ReturnStmt;
using curlee::parser::Stmt;
using curlee::parser::UnsafeStmt;
using curlee::parser::WhileStmt;

// Collect every name mentioned in an expression subtree.
inline void flow_collect_names(const Expr& e, NameSet& out)
{
    bool root = true;
    auto visit = [&](const Expr& sub) {
        if (root)
        {
            root = false;
            return;
        }
        const auto* n = std::get_if<NameExpr>(&sub.node);
        if (n != nullptr)
        {
            out.insert(n->name);
        }
    };
    curlee::parser::for_each_subexpr(e, visit);
}

inline void flow_collect_stmt_names(const Stmt& s, NameSet& out);
inline void flow_collect_block_names(const Block& b, NameSet& out)
{
    for (const auto& s : b.stmts)
    {
        flow_collect_stmt_names(s, out);
    }
}

// One overload per statement node type, reached by overload
// resolution on the visited alternative. Ghost snapshots are
// skipped (verification-only: they never consume runtime values).
inline void flow_collect_node_names(const LetStmt& n, NameSet& out)
{
    flow_collect_names(n.value, out);
}

inline void flow_collect_node_names(const AssignStmt& n, NameSet& out)
{
    flow_collect_names(n.value, out);
}

inline void flow_collect_node_names(const ReturnStmt& n, NameSet& out)
{
    if (n.value.has_value())
    {
        flow_collect_names(*n.value, out);
    }
}

inline void flow_collect_node_names(const ExprStmt& n, NameSet& out)
{
    flow_collect_names(n.expr, out);
}

inline void flow_collect_node_names(const BlockStmt& n, NameSet& out)
{
    flow_collect_block_names(*n.block, out);
}

inline void flow_collect_node_names(const UnsafeStmt& n, NameSet& out)
{
    flow_collect_block_names(*n.body, out);
}

inline void flow_collect_node_names(const IfStmt& n, NameSet& out)
{
    flow_collect_names(n.cond, out);
    flow_collect_block_names(*n.then_block, out);
    if (n.else_block != nullptr)
    {
        flow_collect_block_names(*n.else_block, out);
    }
}

inline void flow_collect_node_names(const WhileStmt& n, NameSet& out)
{
    flow_collect_names(n.cond, out);
    flow_collect_block_names(*n.body, out);
    if (n.continue_step != nullptr)
    {
        flow_collect_block_names(*n.continue_step, out);
    }
}

inline void flow_collect_node_names(const MatchStmt& n, NameSet& out)
{
    flow_collect_names(n.value, out);
    for (const auto& arm : n.arms)
    {
        // A null arm body is invalid AST (reported by the main
        // pass); it contributes no names here.
        if (arm.body != nullptr)
        {
            flow_collect_block_names(*arm.body, out);
        }
    }
}

inline void flow_collect_node_names(const IndexAssignStmt& n, NameSet& out)
{
    flow_collect_names(n.index, out);
    flow_collect_names(n.value, out);
}

inline void flow_collect_node_names(const GhostLetStmt&, NameSet&)
{
    // GhostLetStmt (verification-only): no runtime name uses.
}

inline void flow_collect_node_names(const BreakStmt&, NameSet&)
{
    // BreakStmt: no runtime name uses.
}

inline void flow_collect_node_names(const ContinueStmt&, NameSet&)
{
    // ContinueStmt: no runtime name uses.
}

// Collect every name mentioned in a statement subtree.
inline void flow_collect_stmt_names(const Stmt& s, NameSet& out)
{
    auto visit = [&](const auto& node) {
        flow_collect_node_names(node, out);
    };
    std::visit(visit, s.node);
}

// Capability-confinement diagnostics (issue #345, phase 1). The
// isolation unit is a source module: authority crosses a unit boundary
// only through an explicit `cap` parameter or return type. Stored
// capabilities would move authority inside a value whose type does
// not declare it, so the messages below reject them at type check.
inline std::string cap_direct_struct_field_message()
{
    return "capability types cannot appear as struct fields (pass "
           "capabilities as explicit `cap` parameters instead)";
}

inline std::string cap_direct_enum_payload_message()
{
    return "capability types cannot appear as enum variant payloads "
           "(pass capabilities as explicit `cap` parameters instead)";
}

inline std::string cap_direct_static_message()
{
    return "capability types cannot appear as static variables (pass "
           "capabilities as explicit `cap` parameters instead)";
}

inline std::string
cap_struct_carrier_message(std::string_view carrier)
{
    return "capability types cannot appear as struct fields (type '" +
           std::string(carrier) +
           "' carries a capability; pass capabilities as explicit "
           "`cap` parameters instead)";
}

inline std::string
cap_enum_carrier_message(std::string_view carrier)
{
    return "capability types cannot appear as enum variant payloads "
           "(type '" +
           std::string(carrier) +
           "' carries a capability; pass capabilities as explicit "
           "`cap` parameters instead)";
}

// Nominal types that transitively carry a capability (issue #345):
// `carriers` holds every struct/enum name whose declaration stores a
// capability, and `edges` maps each nominal to the nominals it names
// so the closure below can propagate carrier status outward.
struct CapCarrierSets
{
    std::unordered_set<std::string_view> carriers;
    std::unordered_map<std::string_view,
                       std::vector<std::string_view>>
        edges;
};

// Propagates carrier status over reference edges (cycles converge):
// any nominal reaching a capability carrier is itself a carrier.
inline void close_capability_carriers(CapCarrierSets& sets)
{
    bool grew = true;
    while (grew)
    {
        grew = false;
        // The unwind-only arc below has no source arm to take.
        for (const auto& [nominal, refs] : sets.edges)
        {
            if (sets.carriers.contains(nominal))
            {
                continue;
            }
            for (const auto& ref : refs)
            {
                if (sets.carriers.contains(ref))
                {
                    sets.carriers.insert(nominal);
                    grew = true;
                    break;
                }
            }
        }
    }
}

// Collects every nominal type that transitively carries a
// capability: a field or payload of struct/enum type must not launder
// authority by wrapping a capability-carrying nominal. Direct
// capabilities were rejected (and skipped) by the declaration pass,
// so this reads the source declarations here; forward references are
// already resolved at that point.
inline CapCarrierSets
collect_capability_carriers(const curlee::parser::Program& program)
{
    CapCarrierSets sets;
    for (const auto& s : program.structs)
    {
        for (const auto& field : s.fields)
        {
            if (field.type.is_capability)
            {
                sets.carriers.insert(s.name);
            }
            else if (!field.type.is_array())
            {
                sets.edges[s.name].push_back(field.type.name);
            }
        }
    }
    for (const auto& e : program.enums)
    {
        for (const auto& v : e.variants)
        {
            if (!v.payload.has_value())
            {
                continue;
            }
            if (v.payload->is_capability)
            {
                sets.carriers.insert(e.name);
            }
            else if (!v.payload->is_array())
            {
                sets.edges[e.name].push_back(v.payload->name);
            }
        }
    }
    close_capability_carriers(sets);
    return sets;
} // GCOVR_EXCL_LINE: closing brace; no executable code

// Re-examines the stored struct fields: anything already rejected
// (direct capability, array, state, unknown) was skipped when the
// declaration pass built the maps, so a stored struct/enum-typed field
// naming a carrier is a laundering wrapper. Reports through `report`
// and erases the stored entry; the maps stay usable for later stages.
// `StructMap` is the checker's struct table; `report` matches
// `error_at`'s (span, message) shape.
template <typename StructMap, typename Report>
inline void reject_wrapped_struct_fields(
    const curlee::parser::Program& program,
    const CapCarrierSets& sets, StructMap& structs,
    Report&& report)
{
    for (const auto& s : program.structs)
    {
        auto it = structs.find(s.name);
        if (it == structs.end())
        {
            continue;
        }
        for (const auto& field : s.fields)
        {
            auto stored = it->second.fields.find(field.name);
            if (stored == it->second.fields.end())
            {
                continue;
            }
            const Type& t = stored->second;
            if ((t.kind == TypeKind::Struct ||
                 t.kind == TypeKind::Enum) &&
                sets.carriers.contains(t.name))
            {
                report(field.type.span,
                       cap_struct_carrier_message(t.name));
                it->second.fields.erase(stored);
            }
        }
    }
}

// Re-examines the stored enum payloads, mirroring the struct pass:
// a stored struct/enum-typed payload naming a carrier is a laundering
// wrapper. Reports through `report` and clears the stored payload.
template <typename EnumMap, typename Report>
inline void reject_wrapped_enum_payloads(
    const curlee::parser::Program& program,
    const CapCarrierSets& sets, EnumMap& enums,
    Report&& report)
{
    for (const auto& e : program.enums)
    {
        auto it = enums.find(e.name);
        if (it == enums.end())
        {
            continue;
        }
        for (const auto& v : e.variants)
        {
            if (!v.payload.has_value())
            {
                continue;
            }
            auto vit = it->second.variants.find(v.name);
            if (vit == it->second.variants.end() ||
                !vit->second.payload.has_value())
            {
                // Rejected above (direct capability, array,
                // state, or unknown type).
                continue;
            }
            const Type& t = *vit->second.payload;
            if ((t.kind == TypeKind::Struct ||
                 t.kind == TypeKind::Enum) &&
                sets.carriers.contains(t.name))
            {
                report(v.payload->span,
                       cap_enum_carrier_message(t.name));
                vit->second.payload.reset();
            }
        }
    }
}

// Boundary diagnostics (issue #345, phase 2). The checked unit is the
// set of checked (non-extern, non-ghost) functions: authority enters
// only through an explicit `cap` parameter or return on a checked
// signature. An extern (native code) or ghost (verification-only)
// boundary is a different trust unit the checker cannot see, so a
// `cap` on either side would mint authority through a return or hand
// it to unchecked code through a parameter. Mirrors the Box rule
// (issue #351): an unchecked callee could retain or duplicate an
// owner; here it could mint or retain a capability.
inline std::string cap_boundary_message()
{
    return "capability types cannot cross an extern or ghost "
           "function boundary (pass capabilities between checked "
           "functions instead)";
}

// The Box form of the boundary message (issue #351), kept here so the
// single boundary check below reports both without duplicating text.
inline std::string box_boundary_message()
{
    return "Box<[T]> cannot cross an extern or ghost function boundary";
}

// Rejects values that must not cross an extern/ghost boundary: Box
// owners first (preserves the issue #351 diagnostic priority), then
// capabilities. Returns the diagnostic message, or nullopt when the
// signature stays inside the checked unit. A missing return type is
// reported by the caller, so an absent return counts as no crossing.
inline std::optional<std::string> extern_ghost_boundary_error(
    const curlee::parser::Function& f)
{
    if (!f.is_extern && !f.is_ghost)
    {
        return std::nullopt;
    }
    const bool box_crosses =
        (f.return_type.has_value() && f.return_type->is_box) || // GCOVR_EXCL_BR_LINE: has_value() is always true here: function_signature reports a missing return and bails before calling (type_check.cpp function_signature), so the absent-return edge never fires
        std::any_of(f.params.begin(), f.params.end(),
                    [](const curlee::parser::Function::Param& p)
                    {
                        return p.type.is_box;
                    });
    if (box_crosses)
    {
        return box_boundary_message();
    }
    const bool cap_crosses =
        (f.return_type.has_value() && f.return_type->is_capability) || // GCOVR_EXCL_BR_LINE: has_value() is always true here: function_signature reports a missing return and bails before calling (type_check.cpp function_signature), so the absent-return edge never fires
        std::any_of(f.params.begin(), f.params.end(),
                    [](const curlee::parser::Function::Param& p)
                    {
                        return p.type.is_capability;
                    });
    if (cap_crosses)
    {
        return cap_boundary_message();
    }
    return std::nullopt;
}

} // namespace curlee::types::type_check_detail
