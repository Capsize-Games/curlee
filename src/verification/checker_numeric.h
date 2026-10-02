// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

// Internal unsigned-width and range-fact helpers for the verifier
// (issues #274, #277, #278). Extracted from checker.cpp; not a public
// interface.
#include <algorithm>
#include <cstdint>
#include <optional>
#include <string_view>

#include <curlee/parser/ast_walk.h>
#include <curlee/types/type.h>

namespace curlee::verification::checker_detail
{

using curlee::parser::ArrayLiteralExpr;
using curlee::types::TypeKind;

// True for the unsigned fixed-width integer types the verifier lowers to
// their Int value: U8/U16/U32 (issue #274) and, since issue #277, U64. A
// U64 binding is constructed from an Int (widening) or a literal in the
// MVP - its value IS the Int value (no wraparound, no overflow cases in
// scope) - so the same Int-sort lowering applies. (The front-end's
// operator rules still keep U64 out of arithmetic/mixed comparisons; this
// only affects solver bindings.)
inline bool is_widening_unsigned(TypeKind kind)
{
    return kind == TypeKind::U8 || kind == TypeKind::U16 ||
           kind == TypeKind::U32 || kind == TypeKind::U64;
}

// The largest value representable in an unsigned array element kind, as
// a decimal string: U64's max (2^64 - 1) exceeds int64_t, so this cannot
// be a plain integer - Z3's context::int_val parses an arbitrary-
// precision decimal string, matching check_array_index_bounds's own
// array-length numeral construction.
inline std::string_view unsigned_max_value_decimal(TypeKind kind)
{
    switch (kind)
    {
    case TypeKind::U8:
        return "255";
    case TypeKind::U16:
        return "65535";
    case TypeKind::U32:
        return "4294967295";
    default:
        return "18446744073709551615"; // U64
    }
}

// True for the widths that get an automatic upper-bound range fact on
// every read: U8/U16/U32. U64 is excluded - it does not widen to Int at
// the type-checker level (type_check.cpp's own is_widening_unsigned),
// and its upper bound is never provable for an unconstrained value
// anyway (the verifier's Int is Z3's unbounded sort, with no relation to
// the real 64-bit machine range - see docs/loop-contracts.md's
// narrowing-store section), so no read-time fact is asserted here.
inline bool has_range_fact(TypeKind kind)
{
    return kind == TypeKind::U8 || kind == TypeKind::U16 ||
           kind == TypeKind::U32;
}

// True if `pred` holds for any element of a list literal's own elements
// (an empty result for the repeat/ingest forms, which have none). Shared
// by the small family of recursive expr_is_*/expr_uses_* scanners so
// each only needs one line for its list-literal case.
template <typename Pred>
inline bool any_array_list_element(const ArrayLiteralExpr& node, Pred pred)
{
    const auto& els = node.list_elements;
    return std::any_of(els.begin(), els.end(), pred);
}

// Maps the width tag an opaque-read builtin is keyed by ("U8"/"U16"/
// "U32"/"U64", from base_phys_element_kind /
// runtime_phys_read_element_kind, or "b"/"w"/"l" from
// port_width_for_op) to the TypeKind whose range fact applies;
// std::nullopt for "U64" (no fact - has_range_fact excludes it too) or
// an unrecognized tag. A hardware read of a fixed width can never return
// anything wider: `phys_read_u32` physically reads 32 bits, so
// `0 <= r <= 2^32 - 1` holds regardless of what the device returns, the
// SAME width guarantee an array element's declared kind already gets
// (has_range_fact) - this does not weaken the opaque/untrusted treatment
// of the VALUE itself (still no axiom relates two reads, still rejected
// from a requires/ensures), only assumes the width.
inline std::optional<TypeKind> range_fact_kind_for_tag(std::string_view tag)
{
    if (tag == "U8")
    {
        return TypeKind::U8;
    }
    if (tag == "U16" || tag == "w")
    {
        return TypeKind::U16;
    }
    if (tag == "U32" || tag == "l")
    {
        return TypeKind::U32;
    }
    if (tag == "b")
    {
        return TypeKind::U8;
    }
    return std::nullopt; // U64, or an unrecognized tag.
}

// Whether a non-negative int64_t (every value a Curlee Int can hold)
// fits an unsigned element kind's range. U64's max exceeds int64_t's own
// max, so every non-negative int64_t fits it - there is no narrower
// upper bound to check.
inline bool fits_unsigned_kind(std::int64_t v, TypeKind kind)
{
    switch (kind)
    {
    case TypeKind::U8:
        return v <= 255;
    case TypeKind::U16:
        return v <= 65535;
    case TypeKind::U32:
        return v <= 4294967295LL;
    default:
        return true; // U64
    }
}

} // namespace curlee::verification::checker_detail
