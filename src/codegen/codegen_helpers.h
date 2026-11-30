// SPDX-License-Identifier: Apache-2.0
#pragma once

// Internal codegen helpers extracted from codegen.cpp to keep that
// translation unit focused. Not a public interface.
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>

#include <cstddef>

#include <curlee/diag/diagnostic.h>
#include <curlee/lexer/token.h>
#include <curlee/parser/ast.h>
#include <curlee/source/span.h>
#include <curlee/types/type.h>
#include <curlee/types/type_check.h>

#include "../frontend/entry_guard.h"

namespace curlee::codegen::codegen_detail
{

using curlee::diag::Diagnostic;
using curlee::diag::Severity;
using curlee::source::Span;

inline Diagnostic error_at(Span span, std::string message)
{
    return curlee::diag::make_error(span, std::move(message));
}

// A diagnostic produced while emitting the current function. Attaches the
// function name so the CLI can resolve the owning source file for spans
// that collide across imported files (spans are per-file byte offsets).
inline Diagnostic error_at_function(std::string_view function_name, Span span,
                                    std::string message)
{
    Diagnostic d = error_at(span, std::move(message));
    d.function_name = std::string(function_name);
    return d;
}

// Top-level Curlee names are prefixed with `curlee_` so they cannot
// collide with runtime/ABI symbols (the freestanding runtime and crt0).
// The `main` entry point is emitted as `curlee_main`.
inline std::string mangle_name(std::string_view name)
{
    return "curlee_" + std::string(name);
}

// Start a C call using the external symbol or the internal mangled name.
inline std::string c_call_prefix(
    const curlee::parser::Function& callee,
    std::string_view name
)
{
    const std::string prefix =
        callee.is_extern ? std::string(name) : mangle_name(name); // GCOVR_EXCL_BR_LINE: unwind-only; extern and internal callees are both emitted by call tests, no source-level arm
    return prefix + "("; // GCOVR_EXCL_BR_LINE: unwind/short-circuit
}

inline std::string mangle_type_name(std::string_view name)
{
    return "curlee_" + std::string(name);
}

inline std::string mangle_variant_name(std::string_view enum_name,
                                       std::string_view variant_name)
{
    return "curlee_" + std::string(enum_name) + "_" +
           std::string(variant_name);
}

// Phys address literals are lexed with underscores preserved (e.g.
// 0xFD00_0000), but underscores are not valid in integer literals until
// C23. Strip them for the emitted C, which targets C11/C17 freestanding.
// This applies to any integer lexeme that may carry underscores (phys
// addresses and phys write values wrapped as IntExpr by the parser);
// ordinary decimal Int literals have no underscores, so stripping is a
// no-op for them.
inline std::string strip_underscores(std::string_view lexeme)
{
    return curlee::lexer::strip_underscores(lexeme);
}

inline std::optional<std::string_view> c_type_for_core(std::string_view name)
{
    // Floating point (issue #305 phase F2): the x86_64 target (SSE2,
    // default round-to-nearest-even) maps F32/F64 onto the matching C type
    // so the emitted C performs the same single-rounded IEEE arithmetic
    // the VM does. The i386 target rejects these types before this mapping
    // is reached.
    static const std::unordered_map<std::string_view, std::string_view> types =
        {
            {"Int", "int64_t"},  {"Bool", "_Bool"},     {"F32", "float"},
            {"F64", "double"},   {"U8", "uint8_t"},     {"U16", "uint16_t"},
            {"U32", "uint32_t"}, {"U64", "uint64_t"},   {"Unit", "void"},
        }; // GCOVR_EXCL_BR_LINE: unwind/short-circuit
    // Both lookup outcomes are covered (hit and miss unit tests); the
    // residual arcs are the static table's own init edges, not the lookup:
    // the first call runs the initializer once, later calls reuse it.
    const auto found = types.find(name);
    if (found != types.end())
    {
        return found->second;
    }
    return std::nullopt;
}

// Minimal C string-literal escaping for a guard panic message: the
// first string literal codegen itself emits into generated C (a Curlee
// `String` literal is rejected outright). Curlee identifiers cannot
// contain '"' or '\\', but this stays correct if that ever changes.
inline std::string escape_c_string(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (const char c : text)
    {
        if (c == '"' || c == '\\')
        {
            out.push_back('\\');
        }
        out.push_back(c);
    }
    return out;
}

// Unwraps GroupExpr to find the plain array-binding name an IndexExpr
// indexes — the type checker requires exactly this shape — for the
// bounds-guard panic message.
inline std::string_view index_base_name(const curlee::parser::Expr& base_expr)
{
    const curlee::parser::Expr* cur = &base_expr;
    while (const auto* g = std::get_if<curlee::parser::GroupExpr>(&cur->node))
    {
        cur = g->inner.get();
    }
    if (const auto* n = std::get_if<curlee::parser::NameExpr>(&cur->node))
    {
        return n->name;
    }
    return "?";
}

// The C literal for curlee_bounds_guard's `len` argument when reused
// for a narrowing store: one past the element kind's max value (so
// `0 <= v < len` matches the obligation `0 <= v <= max`). Only called
// for U8/U16/U32; U64's own max does not fit int64_t.
inline std::string narrowing_bound_literal(curlee::types::TypeKind kind)
{
    switch (kind)
    {
    case curlee::types::TypeKind::U8:
        return "256";
    case curlee::types::TypeKind::U16:
        return "65536";
    default:
        return "4294967296"; // U32
    }
}

// True when a `/`/`%` lowers to a C float/double division (issue #326):
// `%` is rejected on floats and `/` on F32/F64 is defined IEEE behavior,
// so neither needs the integer divisor guard. With no type information
// the integer reading applies (it must not trap).
inline bool is_float_divmod(const curlee::types::TypeInfo* info,
                            std::size_t expr_id)
{
    if (info == nullptr)
    {
        return false;
    }
    const auto t = info->type_of(expr_id);
    return t.has_value() && curlee::types::is_float_kind(t->kind);
}

// Panic text for the integer divisor guard (issue #326), matching the
// bounds-guard message shape: what failed, in which function, at which
// byte offset.
inline std::string divmod_guard_message(std::string_view function_name,
                                        Span span, bool is_mod)
{
    const std::string what = is_mod ? "integer modulo by zero or overflow"
                                    : "integer division by zero or overflow";
    return what + " in '" + std::string(function_name) + "' (byte " +
           std::to_string(span.start) + ")";
}

// Wraps an already-emitted `/`/`%` operand pair with the runtime
// divisor guard: a single call evaluates each side exactly once. The
// `int32_t` variant (issue #358) shares the shape; only the helper name
// differs, so call sites select it by name.
inline std::string divmod_guard_text(const std::string& lhs,
                                     const std::string& rhs,
                                     const std::string& msg, bool is_mod,
                                     const std::string& guard_name =
                                         "curlee_divmod_guard")
{
    return guard_name + "(" + lhs + ", " + rhs + ", \"" + msg + "\", " +
           std::string(is_mod ? "1" : "0") + ")";
}

// Shared entry-point lookup lives in src/frontend/entry_guard.h so the
// bytecode emitter shares the same definition; this alias keeps the
// existing codegen_detail::find_main users compiling.
using curlee::frontend::find_main;

inline std::string_view c_type_for_phys_element(std::string_view element_kind)
{
    if (element_kind == "U8")
    {
        return std::string_view("uint8_t");
    }
    if (element_kind == "U16")
    {
        return std::string_view("uint16_t");
    }
    if (element_kind == "U32")
    {
        return std::string_view("uint32_t");
    }
    if (element_kind == "U64")
    {
        return std::string_view("uint64_t");
    }
    // Defensive fallback (the front-end restricts to U8/U16/U32/U64).
    return std::string_view("uint32_t");
}

// Element C type for a `Ptr<T>` value (issue #340): the fragment admits
// U8/U16/U32/U64/Int (enforced by the type checker), so the final arm is
// Int's `int64_t` — total by construction, no fallback branch.
inline std::string_view c_type_for_ptr_element(curlee::types::TypeKind kind)
{
    using curlee::types::TypeKind;
    if (kind == TypeKind::U8)
    {
        return std::string_view("uint8_t");
    }
    if (kind == TypeKind::U16)
    {
        return std::string_view("uint16_t");
    }
    if (kind == TypeKind::U32)
    {
        return std::string_view("uint32_t");
    }
    if (kind == TypeKind::U64)
    {
        return std::string_view("uint64_t");
    }
    return std::string_view("int64_t");
}

} // namespace curlee::codegen::codegen_detail
