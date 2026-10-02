// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

#include <curlee/parser/ast.h>
#include <curlee/source/span.h>
#include <curlee/verification/static_effects.h>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

/**
 * @file body_effects.h
 * @brief What one function body does to module-level statics.
 */

namespace curlee::verification
{

/** @brief What one function body does to statics, and which functions it
 * calls. */
struct BodyEffects
{
    /// Statics assigned, element-assigned or passed by `&mut`.
    StaticNames direct;
    /// Statics named anywhere in the body.
    StaticNames mentioned;
    /// Functions called by name.
    StaticNames callees;
    bool is_extern = false;
    /// The first place each static in `direct` is written.
    std::unordered_map<std::string_view, curlee::source::Span> write_sites;
    /// Every call by name, in source order.
    std::vector<std::pair<std::string_view, curlee::source::Span>> call_sites;
};

/**
 * @brief Walks `f`'s body. A parameter or local named like a static hides it.
 * `statics` is the set of writable statics of the program.
 */
[[nodiscard]] BodyEffects walk_body_effects(const StaticNames& statics,
                                            const curlee::parser::Function& f);

} // namespace curlee::verification
