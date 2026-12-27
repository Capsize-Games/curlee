// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <curlee/parser/ast.h>
#include <curlee/types/type.h>
#include <curlee/verification/predicate_lowering.h>

#include <optional>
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

[[nodiscard]] std::optional<std::pair<std::int64_t, std::int64_t>>
ingest_min_max(const curlee::parser::Expr& initializer);

[[nodiscard]] std::optional<std::vector<std::int64_t>>
ingest_exact_values(const curlee::parser::Expr& initializer);

[[nodiscard]] std::pair<std::int64_t, std::int64_t>
min_max_of(const std::vector<std::int64_t>& values);

[[nodiscard]] FloatIngestMeta
extract_float_ingest_meta(const curlee::parser::Expr& initializer,
                          bool is_const, curlee::types::TypeKind elem_kind);

[[nodiscard]] bool is_immutable_array_meta(const ArrayMeta& meta);

[[nodiscard]] std::optional<FloatTerm>
try_ingested_float_read_term(z3::context& ctx, const z3::expr& arr,
                             const z3::expr& idx,
                             curlee::types::TypeKind elem_kind,
                             const ArrayMeta* meta,
                             std::vector<z3::expr>& facts);

[[nodiscard]] std::optional<z3::expr>
try_ingested_float_element_fact(z3::context& ctx, const z3::expr& element,
                                const z3::expr& index,
                                const ArrayMeta& meta);

} // namespace curlee::verification
