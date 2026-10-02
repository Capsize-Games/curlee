// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

#include <curlee/parser/ast.h>
#include <curlee/verification/static_effects.h>

/**
 * @file contract_static_mentions.h
 * @brief The statics a function's contract names.
 */

namespace curlee::verification
{

/**
 * @brief The members of `statics` named in `f`'s `requires`, `ensures` and
 * `modifies` clauses, in element reads, `old`, `forall` bodies and ghost
 * function arguments. A parameter with the same name as a static hides it.
 */
[[nodiscard]] StaticNames
contract_static_mentions(const curlee::parser::Function& f,
                         const StaticNames& statics);

} // namespace curlee::verification
