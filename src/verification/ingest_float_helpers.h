// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "predicate_lowering_float.h"
#include <curlee/interop/npy_reader.h>
#include <curlee/parser/ast.h>
#include <curlee/types/type.h>
#include <curlee/verification/predicate_lowering.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <z3++.h>

namespace curlee::verification
{

struct FloatIngestMeta
{
    std::optional<std::pair<double, double>> bounds;
    std::optional<std::vector<double>> values;
};

[[nodiscard]] inline z3::expr exact_real_from_double(z3::context& ctx,
                                                     double value)
{
    if (value == 0.0)
    {
        return ctx.real_val(0);
    }
    int e2 = 0;
    const double frac = std::frexp(value, &e2);
    const long long mantissa =
        static_cast<long long>(std::llround(frac * 9007199254740992.0));
    return (ctx.real_val(std::to_string(mantissa).c_str()) *
            float_detail::real_pow2(ctx, e2 - 53))
        .simplify();
}

[[nodiscard]] inline std::optional<std::pair<std::int64_t, std::int64_t>>
ingest_min_max(const curlee::parser::Expr& initializer)
{
    const auto* lit =
        std::get_if<curlee::parser::ArrayLiteralExpr>(&initializer.node);
    if (lit == nullptr || !lit->is_ingest || lit->ingest_elements.empty())
    {
        return std::nullopt;
    }
    std::int64_t min_v = std::numeric_limits<std::int64_t>::max();
    std::int64_t max_v = std::numeric_limits<std::int64_t>::min();
    for (const std::uint64_t raw : lit->ingest_elements)
    {
        const auto v = static_cast<std::int64_t>(raw);
        min_v = std::min(min_v, v);
        max_v = std::max(max_v, v);
    }
    return std::make_pair(min_v, max_v);
}

[[nodiscard]] inline std::optional<std::vector<std::int64_t>>
ingest_exact_values(const curlee::parser::Expr& initializer)
{
    const auto* lit =
        std::get_if<curlee::parser::ArrayLiteralExpr>(&initializer.node);
    if (lit == nullptr || !lit->is_ingest || lit->ingest_elements.empty())
    {
        return std::nullopt;
    }
    std::vector<std::int64_t> values;
    values.reserve(lit->ingest_elements.size());
    for (const std::uint64_t raw : lit->ingest_elements)
    {
        values.push_back(static_cast<std::int64_t>(raw));
    }
    return values;
}

[[nodiscard]] inline std::pair<std::int64_t, std::int64_t>
min_max_of(const std::vector<std::int64_t>& values)
{
    auto min_v = values.front();
    auto max_v = values.front();
    for (const auto v : values)
    {
        min_v = std::min(min_v, v);
        max_v = std::max(max_v, v);
    }
    return {min_v, max_v};
}

[[nodiscard]] inline FloatIngestMeta
extract_float_ingest_meta(const curlee::parser::Expr& initializer,
                          bool is_const, curlee::types::TypeKind elem_kind)
{
    FloatIngestMeta out;
    if (is_const || !curlee::types::is_float_kind(elem_kind))
    {
        return out;
    }
    const auto* lit =
        std::get_if<curlee::parser::ArrayLiteralExpr>(&initializer.node);
    if (lit == nullptr || !lit->is_ingest || lit->ingest_elements.empty())
    {
        return out;
    }
    const auto npy_kind = elem_kind == curlee::types::TypeKind::F32
                              ? curlee::interop::NpyKind::F32
                              : curlee::interop::NpyKind::F64;
    std::vector<double> values;
    values.reserve(lit->ingest_elements.size());
    for (const std::uint64_t raw : lit->ingest_elements)
    {
        values.push_back(
            curlee::interop::npy_float_element_value(raw, npy_kind));
    }
    double lo = values.front();
    double hi = values.front();
    for (const double v : values)
    {
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
    out.bounds = std::make_pair(lo, hi);
    out.values = std::move(values);
    return out;
}

struct GlobalArrayFacts
{
    std::optional<std::pair<std::int64_t, std::int64_t>> bounds;
    std::optional<std::vector<std::int64_t>> const_vals;
    FloatIngestMeta float_ingest;
};

[[nodiscard]] inline GlobalArrayFacts
extract_global_array_facts(
    const curlee::parser::Expr& initializer, bool is_const,
    curlee::types::TypeKind elem_kind,
    const std::optional<std::vector<std::int64_t>>& list_vals)
{
    GlobalArrayFacts out;
    out.float_ingest =
        extract_float_ingest_meta(initializer, is_const, elem_kind);
    if (curlee::types::is_float_kind(elem_kind))
    {
        return out;
    }
    out.const_vals = is_const ? list_vals : ingest_exact_values(initializer);
    out.bounds = out.const_vals.has_value()
                     ? std::optional(min_max_of(*out.const_vals))
                     : ingest_min_max(initializer);
    return out;
}

[[nodiscard]] inline bool is_immutable_array_meta(const ArrayMeta& meta)
{
    return meta.ingest_bounds.has_value() || meta.const_values.has_value() ||
           meta.ingest_float_bounds.has_value() ||
           meta.const_float_values.has_value();
}

[[nodiscard]] inline std::optional<FloatTerm>
try_ingested_float_read_term(z3::context& ctx, const z3::expr& arr,
                             const z3::expr& idx,
                             curlee::types::TypeKind elem_kind,
                             const ArrayMeta* meta,
                             std::vector<z3::expr>& facts)
{
    if (meta == nullptr)
    {
        return std::nullopt;
    }
    if (meta->const_float_values.has_value())
    {
        std::int64_t const_idx = 0;
        if (idx.is_numeral_i64(const_idx) && const_idx >= 0 &&
            static_cast<std::size_t>(const_idx) <
                meta->const_float_values->size())
        {
            const auto pos = static_cast<std::size_t>(const_idx);
            const z3::expr exact =
                exact_real_from_double(ctx, (*meta->const_float_values)[pos]);
            facts.push_back(z3::select(arr, idx) == exact);
            return FloatTerm{exact, ctx.real_val(0), elem_kind, true, {}};
        }
    }
    if (meta->ingest_float_bounds.has_value())
    {
        const z3::expr elem_val = z3::select(arr, idx);
        const auto& b = *meta->ingest_float_bounds;
        facts.push_back(elem_val >= exact_real_from_double(ctx, b.first) &&
                        elem_val <= exact_real_from_double(ctx, b.second));
        return FloatTerm{elem_val, ctx.real_val(0), elem_kind, true, {}};
    }
    return std::nullopt;
}

[[nodiscard]] inline std::optional<z3::expr>
try_ingested_float_element_fact(z3::context& ctx, const z3::expr& element,
                                const z3::expr& index,
                                const ArrayMeta& meta)
{
    std::int64_t const_idx = 0;
    if (meta.const_float_values.has_value() &&
        index.is_numeral_i64(const_idx) && const_idx >= 0 &&
        static_cast<std::size_t>(const_idx) < meta.const_float_values->size())
    {
        const auto pos = static_cast<std::size_t>(const_idx);
        return element ==
               exact_real_from_double(ctx, (*meta.const_float_values)[pos]);
    }
    if (meta.ingest_float_bounds.has_value())
    {
        const auto& b = *meta.ingest_float_bounds;
        return element >= exact_real_from_double(ctx, b.first) &&
               element <= exact_real_from_double(ctx, b.second);
    }
    return std::nullopt;
}

} // namespace curlee::verification
