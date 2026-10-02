// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

#include <curlee/parser/ast.h>
#include <optional>
#include <string_view>
#include <unordered_set>

/**
 * @file total_expr_pred.h
 * @brief Rewrite an expression as a contract predicate, when that is exact.
 */

namespace curlee::verification
{

/** @brief A set of identifiers. */
using NameSet = std::unordered_set<std::string_view>;

/**
 * @brief The predicate with the same meaning as `e`, or nothing.
 *
 * Only total expressions are rewritten: integer and Boolean literals, names
 * in `params`, `!`, unary `-`, `+`, `-`, `*` (one operand a literal), `/`
 * and `%` (the divisor a non-zero literal), comparisons, `&&`, `||`, and
 * calls to functions in `ghost_fns`. Anything else yields nothing.
 */
[[nodiscard]] std::optional<curlee::parser::Pred>
total_expr_to_pred(const curlee::parser::Expr& e, const NameSet& params,
                   const NameSet& ghost_fns);

} // namespace curlee::verification
