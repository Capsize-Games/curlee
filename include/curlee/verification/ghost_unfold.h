// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

#include <curlee/parser/ast.h>
#include <memory>
#include <string_view>
#include <unordered_map>

/**
 * @file ghost_unfold.h
 * @brief Ghost functions whose body a contract can expand in place.
 */

namespace curlee::verification
{

/** @brief A ghost function body as a predicate over its parameter names. */
using GhostBodyTable =
    std::unordered_map<std::string_view,
                       std::shared_ptr<const curlee::parser::Pred>>;

/**
 * @brief The ghost functions a contract may unfold, with their bodies.
 *
 * A `ghost fn` qualifies when it has no `requires` clause and no contract
 * `ghost let`, its parameters and result are Int, Bool or an unsigned
 * integer, and its body is one `return <expr>;` whose expression is total:
 * literals, parameters, `!`, unary `-`, `+`, `-`, `*` (one operand free of
 * parameters), `/` and `%` by a non-zero literal, comparisons, `&&`, `||`,
 * and calls to other ghost functions. A function that reaches itself
 * through calls to other ghost functions never qualifies. Every other
 * ghost function stays an uninterpreted function symbol in contracts.
 */
[[nodiscard]] GhostBodyTable
unfoldable_ghost_bodies(const curlee::parser::Program& program);

} // namespace curlee::verification
