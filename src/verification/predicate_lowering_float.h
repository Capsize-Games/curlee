// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

// Internal exact-Real float helpers for predicate lowering, extracted
// from predicate_lowering.cpp. Not a public interface.
#include <string>

#include <curlee/types/type.h>
#include <z3++.h>

namespace curlee::verification::float_detail
{

using curlee::types::TypeKind;

inline z3::expr real_abs(const z3::expr& x)
{
    return z3::ite(x >= 0, x, -x);
}

// `2^k` as an exact Real numeral (k may be negative), built by folding
// constant doubling/halving so the result stays a numeral - never a
// symbolic power term (which would leave the linear fragment).
inline z3::expr real_pow2(z3::context& ctx, int k)
{
    z3::expr value = ctx.real_val(1);
    for (int i = 0; i < (k < 0 ? -k : k); ++i)
    {
        // `simplify()` keeps the running value a numeral: Z3's `mk_mul`
        // does not fold numerals on construction, and a symbolic power
        // term would leave the linear fragment.
        value = ((k >= 0) ? (value * 2) : (value / 2)).simplify();
    }
    return value;
} // GCOVR_EXCL_LINE: non-code line

inline bool is_exact_zero(const z3::expr& e)
{
    if (!e.is_numeral())
    {
        return false;
    }
    const std::string text = e.to_string();
    return text == "0" || text == "0.0"; // GCOVR_EXCL_BR_LINE: r10 inlined z3 to_string; driven via float lowering tests
}

} // namespace curlee::verification::float_detail
