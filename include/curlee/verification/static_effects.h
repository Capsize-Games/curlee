// SPDX-License-Identifier: MIT
#pragma once

#include <curlee/parser/ast.h>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

/**
 * @file static_effects.h
 * @brief Which module-level statics a call to a function may write.
 */

namespace curlee::verification
{

/** @brief A set of static names. */
using StaticNames = std::unordered_set<std::string_view>;

/**
 * @brief The statics each function may write, directly or through calls.
 *
 * A function writes a static when its body assigns the name or one of its
 * elements, passes it as a `&mut` argument, or calls a function that writes
 * it. A name that a parameter or local binding shadows is not the static.
 * The call graph is followed to a fixed point, so recursion is handled. An
 * `extern fn` is assumed to write every `extern static`, because the host
 * code behind it can.
 */
struct StaticEffects
{
    std::unordered_map<std::string_view, StaticNames> writes;

    /**
     * The statics whose contents a function may rely on: the ones it names
     * (in its body or its contract), the ones named in the contracts of the
     * functions it calls, and everything those functions rely on in turn.
     * The verifier assumes a static's invariant on entry to a function
     * exactly when the static is in this set. An `extern fn` has an opaque
     * body and touches nothing.
     */
    std::unordered_map<std::string_view, StaticNames> touches;

    /** @brief The statics `callee` may write; empty for an unknown name. */
    [[nodiscard]] const StaticNames& writes_of(std::string_view callee) const;

    /** @brief The statics `callee` touches; empty for an unknown name. */
    [[nodiscard]] const StaticNames& touches_of(std::string_view callee) const;
};

/** @brief Computes the effects of every function in `program`. */
[[nodiscard]] StaticEffects
compute_static_effects(const curlee::parser::Program& program);

} // namespace curlee::verification
