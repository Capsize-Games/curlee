// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

// Internal codegen helpers extracted from codegen.cpp to keep that
// translation unit focused. Not a public interface.
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

#include <curlee/diag/diagnostic.h>
#include <curlee/source/span.h>

namespace curlee::codegen::codegen_detail
{

using curlee::diag::Diagnostic;
using curlee::diag::Severity;
using curlee::source::Span;

inline Diagnostic error_at(Span span, std::string message)
{
    Diagnostic d;
    d.severity = Severity::Error;
    d.message = std::move(message);
    d.span = span;
    return d;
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
    std::string out;
    out.reserve(lexeme.size());
    for (const char ch : lexeme)
    {
        if (ch != '_')
        {
            out.push_back(ch);
        }
    }
    return out;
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
        };
    if (const auto it = types.find(name); it != types.end())
    {
        return it->second;
    }
    return std::nullopt;
}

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

} // namespace curlee::codegen::codegen_detail
