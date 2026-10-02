// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

#include <curlee/parser/ast.h>
#include <curlee/source/span.h>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

/**
 * @file static_effects.h
 * @brief Which module-level statics a call to a function may write.
 */

namespace curlee::verification
{

/** @brief A set of static names. */
using StaticNames = std::unordered_set<std::string_view>;

/**
 * @brief A write that a function's `modifies` clause does not allow.
 *
 * `callee` is empty when `function` writes `static_name` itself, and names
 * the function it calls when the write happens in the callee.
 */
struct FrameViolation
{
    std::string_view function;
    std::string_view static_name;
    curlee::source::Span span;
    std::string_view callee;
};

/**
 * @brief The statics each function may write, directly or through calls.
 *
 * A function writes a static when its body assigns the name or one of its
 * elements, passes it as a `&mut` argument, or calls a function that writes
 * it. A name that a parameter or local binding shadows is not the static.
 * The call graph is followed to a fixed point, so recursion is handled.
 *
 * A function with a `modifies` clause writes exactly the statics it lists;
 * `frame_violations` holds every place its body writes something else. An
 * `extern fn` without a `modifies` clause is assumed to write every
 * `extern static`, because the host code behind it can.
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

    /**
     * The statics a function's own reasoning can involve: the ones named in
     * its body or contract, and in the contracts of the functions it calls
     * (whose `requires` it proves and whose `ensures` it inherits). A static
     * outside this set never appears in a fact the function relies on, so
     * the verifier does not track what a call does to it.
     */
    std::unordered_map<std::string_view, StaticNames> mentions;

    /** @brief The statics each function's contract names. */
    std::unordered_map<std::string_view, StaticNames> contract_statics;

    /** @brief Writes that break a function's `modifies` clause. */
    std::vector<FrameViolation> frame_violations;

    /** @brief The statics `callee` may write; empty for an unknown name. */
    [[nodiscard]] const StaticNames& writes_of(std::string_view callee) const;

    /** @brief The statics `callee` touches; empty for an unknown name. */
    [[nodiscard]] const StaticNames& touches_of(std::string_view callee) const;

    /** @brief The statics named in `callee`'s contract; empty if unknown. */
    [[nodiscard]] const StaticNames&
    contract_statics_of(std::string_view callee) const;

    /** @brief The statics `caller`'s reasoning can involve. */
    [[nodiscard]] bool mentions_static(std::string_view caller,
                                       std::string_view name) const;
};

/** @brief Computes the effects of every function in `program`. */
[[nodiscard]] StaticEffects
compute_static_effects(const curlee::parser::Program& program);

} // namespace curlee::verification
