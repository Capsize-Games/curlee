// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <charconv>
#include <cstdint>
#include <curlee/parser/ast.h>
#include <curlee/source/span.h>
#include <limits>
#include <optional>
#include <string>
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
 * @brief Parses a physical address lexeme (decimal or hex, underscores
 * allowed) into its numeric value. Returns nullopt for anything wider than
 * an address (`std::uint64_t`); callers treat that as an unknown write.
 */
[[nodiscard]] inline std::optional<std::uint64_t>
parse_phys_address_lexeme(std::string_view lexeme)
{
    std::string cleaned;
    cleaned.reserve(lexeme.size());
    for (const char c : lexeme)
    {
        if (c != '_')
        {
            cleaned.push_back(c);
        }
    }
    if (cleaned.empty())
    {
        return std::nullopt;
    }
    const char* begin = cleaned.data();
    const char* end = cleaned.data() + cleaned.size();
    int base = 10;
    if (cleaned.size() > 2 && cleaned[0] == '0' &&
        (cleaned[1] == 'x' || cleaned[1] == 'X'))
    {
        base = 16;
        begin += 2;
    }
    std::uint64_t value = 0;
    const auto res = std::from_chars(begin, end, value, base);
    if (res.ec != std::errc{} || res.ptr != end)
    {
        return std::nullopt;
    }
    return value;
}

/**
 * @brief Access width of a `Phys<T>` element kind (`U8`/`U16`/`U32`/`U64`).
 * The parser and type checker admit only these four, so the fallthrough is
 * `U64`.
 */
[[nodiscard]] inline std::uint64_t phys_element_width(std::string_view kind)
{
    if (kind == "U8")
    {
        return 1;
    }
    if (kind == "U16")
    {
        return 2;
    }
    if (kind == "U32")
    {
        return 4;
    }
    return 8;
}

/**
 * @brief Access width of a `phys_write_*` builtin. The parser admits only
 * the four builtins, so the fallthrough is `phys_write_u64`.
 */
[[nodiscard]] inline std::uint64_t
runtime_phys_write_width(std::string_view op)
{
    if (op == "phys_write_u8")
    {
        return 1;
    }
    if (op == "phys_write_u16")
    {
        return 2;
    }
    if (op == "phys_write_u32")
    {
        return 4;
    }
    return 8;
}

/**
 * @brief A half-open physical byte interval `[start, end)` (issue #341).
 *
 * A physical write at address `a` with access width `w` is covered by the
 * range exactly when `start <= a` and `a + w <= end`. An empty range covers
 * nothing. Values in physical memory stay opaque; only framing improves.
 */
struct PhysRange
{
    std::uint64_t start = 0;
    std::uint64_t end = 0;
};

/** @brief True when `[start, end)` covers the write at `addr` of `width`. */
[[nodiscard]] inline bool phys_range_covers(const PhysRange& range,
                                            std::uint64_t addr,
                                            std::uint64_t width)
{
    return range.start <= addr &&
           addr <= std::numeric_limits<std::uint64_t>::max() - width &&
           addr + width <= range.end;
}

/**
 * @brief A write that a function's `modifies` clause does not allow.
 *
 * `callee` is empty when `function` writes `static_name` itself, and names
 * the function it calls when the write happens in the callee. For a physical
 * write (`is_phys`), `static_name` is empty and the write is the half-open
 * interval `[range_start, range_end)`; an unknown-address write has
 * `range_unknown` set and no meaningful bounds.
 */
struct FrameViolation
{
    std::string_view function;
    std::string_view static_name;
    curlee::source::Span span;
    std::string_view callee;
    bool is_phys = false;
    std::uint64_t range_start = 0;
    std::uint64_t range_end = 0;
    bool range_unknown = false;
};

/**
 * @brief The physical writes a call to a function may perform (issue #341).
 *
 * `ranges` holds the constant-address writes (directly or through callees);
 * `unknown` is set when a runtime-address or otherwise unresolvable write
 * may happen. Callers treat an unknown exactly like an uncoverable range:
 * fail closed.
 */
struct PhysFrame
{
    std::vector<PhysRange> ranges;
    bool unknown = false;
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
     * The physical writes a call to each function may perform: the constant
     * ranges from its body plus its callees' (or exactly the `phys[..]`
     * ranges its `modifies` clause lists, when it has one). An `extern fn`
     * without a clause is assumed to write anywhere (`unknown`). Physical
     * values stay opaque; the verifier keeps no phys state and havocs
     * nothing for these — the frame check alone is the feature.
     */
    std::unordered_map<std::string_view, PhysFrame> phys_writes;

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

    /** @brief The physical writes `callee` may perform; empty for unknown. */
    [[nodiscard]] const PhysFrame&
         phys_writes_of(std::string_view callee) const;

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
