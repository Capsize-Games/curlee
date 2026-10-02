// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

/**
 * @file float_format.h
 * @brief Decimal text for F32/F64 values (issue #305 phase F2).
 *
 * Two consumers need a decimal spelling of a float:
 *  - the freestanding C emitter (src/codegen/codegen.cpp) needs a spelling that
 *    round-trips through the C compiler's literal parsing;
 *  - the VM's value display needs a stable, human-readable spelling.
 *
 * Both assumptions are the same as the VM float opcodes' (src/vm/vm.cpp): the
 * host IEEE-754 binary32/binary64 representation with the default
 * round-to-nearest-even rounding mode.
 *
 * The emitted text always carries a '.', an exponent, or is the non-finite
 * spelling, so appending the `f` suffix for a `float` literal is always valid C.
 */

namespace curlee::base
{

/**
 * @brief Shortest decimal text for @p value that parses back to the same value.
 *
 * Tries `%.*g` at increasing precision and returns the first spelling that
 * round-trips through @c strtof (when @p as_float) or @c strtod. A spelling
 * without a '.' or exponent gets a ".0" appended so it is unambiguously a
 * floating literal in C (and never collides with an integer literal).
 */
[[nodiscard]] inline std::string float_text(double value, int max_digits, bool as_float)
{
    auto finish = [](std::string text) -> std::string
    {
        const bool has_point = text.find_first_of(".eE") != std::string::npos;
        const bool is_non_finite = text.find_first_of("niNI") != std::string::npos;
        if (!has_point && !is_non_finite)
        {
            text += ".0";
        }
        return text;
    };

    // 512 is far larger than the widest %g output (a 17-digit mantissa plus a
    // 3-digit exponent and sign), and keeps -Wformat-truncation quiet when the
    // precision is a runtime value.
    if (!std::isfinite(value))
    {
        char buffer[512];
        std::snprintf(buffer, sizeof(buffer), "%g", value);
        return finish(std::string(buffer));
    }

    for (int precision = 1; precision <= max_digits; ++precision)
    {
        char buffer[512];
        std::snprintf(buffer, sizeof(buffer), "%.*g", precision, value);
        const bool round_trips = as_float
                                     ? (std::strtof(buffer, nullptr) == static_cast<float>(value))
                                     : (std::strtod(buffer, nullptr) == value);
        if (round_trips)
        {
            return finish(std::string(buffer));
        }
    }

    char buffer[512];
    std::snprintf(buffer, sizeof(buffer), "%.*g", max_digits, value);
    return finish(std::string(buffer));
}

/** @brief Shortest round-tripping decimal text for an F64 value. */
[[nodiscard]] inline std::string f64_text(double value)
{
    return float_text(value, 17, false);
}

/** @brief Shortest round-tripping decimal text for an F32 value (stored widened). */
[[nodiscard]] inline std::string f32_text(double value)
{
    return float_text(value, 9, true);
}

} // namespace curlee::base
