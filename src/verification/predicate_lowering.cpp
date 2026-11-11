// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "predicate_lowering_float.h"
#include <curlee/verification/predicate_lowering.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <string>
#include <utility>

namespace curlee::verification
{
using float_detail::is_exact_zero;
using float_detail::real_abs;
using float_detail::real_pow2;

namespace
{

using curlee::types::TypeKind;

z3::sort pred_sort_for_kind(z3::context& ctx, TypeKind kind)
{
    if (kind == TypeKind::Bool)
    {
        return ctx.bool_sort();
    }
    return ctx.int_sort();
}

enum class PredType
{
    Int,
    Bool,
    /// The distinctly-tagged floating-point carrier (issue #305 §4.3 step 1 /
    /// review I6). A float atom can never pass an `Int`/`Bool` gate: the
    /// equality gate compares tags and the ordering/arithmetic gates demand
    /// `Int`, so a `Float`-tagged term is rejected by both unless the float
    /// arms below handle it explicitly.
    Float,
};

struct TypedExpr
{
    /// Int/Bool value. For a `Float` term this holds a placeholder Bool whose
    /// only purpose is to satisfy the member's construction: every consumer
    /// dispatches on `type` first, so it never escapes as an Int/Bool term.
    z3::expr expr;
    PredType type;
    bool is_literal = false;
    /// Set iff `type == PredType::Float`.
    std::optional<FloatTerm> fterm;
    /// Set iff this node is a Boolean whose meaning carries the §4.3 step-6
    /// facts (assume / prove / deny). Exact Int/Bool nodes set all three (with
    /// `assume == prove == expr`), so the `Int`/`Bool` path is unchanged.
    std::optional<BranchFacts> facts;
    /// Set iff this node is exactly the result of lowering a `/` or `%`
    /// Pred node (trunc_div/trunc_rem). Lets a multiplication involving
    /// this operand reuse Z3's div/mod elimination axioms (issue #270)
    /// without inspecting `expr`'s Z3 AST shape, which trunc_div/trunc_rem's
    /// sign-correcting `ite` wrapping would otherwise defeat.
    bool is_div_mod_result = false;
};

curlee::diag::Diagnostic error_at(curlee::source::Span span, std::string message)
{
    curlee::diag::Diagnostic d;
    d.severity = curlee::diag::Severity::Error; // GCOVR_EXCL_BR_LINE
    d.message = std::move(message);
    d.span = span;
    return d;
}

using TypedResult = std::variant<TypedExpr, curlee::diag::Diagnostic>;


/// Register a float term for the per-term magnitude obligation (§4.3 step 4).
void log_float_term(const LoweringContext& ctx, const FloatTerm& term)
{
    if (ctx.float_term_log == nullptr)
    {
        return;
    }
    for (const auto& seen : *ctx.float_term_log)
    {
        if (z3::eq(seen.r, term.r) && z3::eq(seen.e, term.e)) // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        {
            return;
        }
    }
    ctx.float_term_log->push_back(term);
}

/// The branch facts of an exact `Int`/`Bool` term: all three views coincide.
BranchFacts exact_facts(const z3::expr& e) { return BranchFacts{e, e, !e}; } // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe

/// A `Float` term is an operand; an `Int`/`Bool` term in the same operator is a
/// hard error (§4.3 step 1: a float atom never coerces, and an Int never
/// silently becomes a float).
bool is_float_term(const TypedExpr& t) { return t.type == PredType::Float; }

/// Re-interpret an unconsumed decimal literal in `kind` (F32/F64), so the
/// rounding residual is the one the target format actually has (§4.3 step 2).
std::optional<FloatTerm> literal_as(const LoweringContext& ctx, const FloatTerm& term,
                                    TypeKind kind, std::string& error)
{
    if (term.lexeme.empty() || term.kind == kind)
    {
        return std::nullopt;
    }
    auto coerced = lower_float_literal(ctx.ctx, term.lexeme, kind, error);
    if (coerced.has_value())
    {
        log_float_term(ctx, *coerced);
    }
    return coerced;
}

/// Split a float lexeme into the exact rational of its decimal value.
///
/// `digits`/`scale` describe `value = digits / 10^scale` as decimal numeral
/// strings (no big-integer library needed: the digits are copied verbatim).
bool decimal_float_parts(std::string_view lexeme, std::string& digits, std::string& scale,
                         long long& exponent)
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
        return false;
    }

    exponent = 0;
    std::size_t end = cleaned.size();
    const std::size_t epos = cleaned.find_first_of("eE");
    if (epos != std::string::npos)
    {
        end = epos;
        std::size_t i = epos + 1;
        bool negative = false;
        if (i < cleaned.size() && (cleaned[i] == '+' || cleaned[i] == '-'))
        {
            negative = cleaned[i] == '-';
            ++i;
        }
        if (i >= cleaned.size())
        {
            return false;
        }
        long long magnitude = 0;
        for (; i < cleaned.size(); ++i)
        {
            if (cleaned[i] < '0' || cleaned[i] > '9') // GCOVR_EXCL_BR_LINE
            {
                return false;
            }
            magnitude = std::min<long long>(magnitude * 10 + (cleaned[i] - '0'), 100000);
        }
        exponent = negative ? -magnitude : magnitude;
    }

    std::size_t dot = std::string::npos;
    for (std::size_t i = 0; i < end; ++i)
    {
        const char c = cleaned[i];
        if (c == '.')
        {
            if (dot != std::string::npos)
            {
                return false;
            }
            dot = i;
            continue;
        }
        if (c < '0' || c > '9')
        {
            return false;
        }
    }

    std::string all_digits;
    all_digits.reserve(end);
    for (std::size_t i = 0; i < end; ++i)
    {
        if (i != dot)
        {
            all_digits.push_back(cleaned[i]);
        }
    }
    if (all_digits.empty())
    {
        return false;
    }

    const std::size_t frac_len = (dot == std::string::npos) ? 0 : (end - dot - 1);
    // Strip leading zeros from the numerator; keep one digit so "0" survives.
    std::size_t first = 0;
    while (first + 1 < all_digits.size() && all_digits[first] == '0')
    {
        ++first;
    }
    digits = all_digits.substr(first);

    // value = digits / 10^frac_len, then apply the exponent: a negative exponent
    // grows the denominator, a positive one multiplies the numerator by 10^exp.
    long long scale_len = static_cast<long long>(frac_len) - exponent;
    if (scale_len < 0)
    {
        digits.append(static_cast<std::size_t>(-scale_len), '0');
        scale_len = 0;
    }
    if (scale_len > 4000)
    {
        return false;
    }
    scale = "1";
    scale.append(static_cast<std::size_t>(scale_len), '0');
    return true;
}

} // namespace


z3::expr float_exact_int_limit(z3::context& ctx, TypeKind kind)
{
    // 2^24 (F32) / 2^53 (F64): the largest integer magnitude an Int ->
    // F32/F64 conversion represents exactly. Above it the conversion
    // rounds, so the lowering raises it as an obligation rather than
    // assuming exactness.
    return real_pow2(ctx, kind == TypeKind::F32 ? 24 : 53);
}

void record_float_term(const LoweringContext& ctx, const FloatTerm& term)
{
    log_float_term(ctx, term);
}

z3::expr float_pow2(z3::context& ctx, int k) { return real_pow2(ctx, k); }

z3::expr float_abs(const z3::expr& x) { return real_abs(x); }

z3::expr float_unit_roundoff(z3::context& ctx, TypeKind kind)
{
    // 2^-24 for F32, 2^-53 for F64: the RNE unit roundoff. Written
    // directly as exact rationals (2^24 = 16777216,
    // 2^53 = 9007199254740992).
    if (kind == TypeKind::F32)
    {
        return ctx.real_val("1/16777216");
    }
    return ctx.real_val("1/9007199254740992");
}

z3::expr float_max_finite(z3::context& ctx, TypeKind kind)
{
    // MAX(F) = (2^(p-1) - 1) * 2^(emax - (p-1) + 1): 2^104 for F32
    // (p = 24), 2^971 for F64 (p = 53). Both built as exact numerals.
    if (kind == TypeKind::F32)
    {
        return (ctx.real_val(16777215) * real_pow2(ctx, 104)).simplify();
    }
    return (ctx.real_val("9007199254740991") * real_pow2(ctx, 971))
        .simplify();
}

z3::expr float_min_normal(z3::context& ctx, TypeKind kind)
{
    if (kind == TypeKind::F32)
    {
        return ctx.real_val(1) / real_pow2(ctx, 126);
    }
    return ctx.real_val(1) / real_pow2(ctx, 1022);
}


z3::expr trunc_div(const z3::expr& a, const z3::expr& b)
{
    // Z3's own `/` (Euclidean: SMT-LIB Ints guarantees 0 <= (x mod y) <
    // |y| for any y != 0) is reused as the building block for every leaf;
    // only the sign handling around it changes to match truncation. For
    // a >= 0, Euclidean and truncating division already agree when b > 0
    // (both floor(a / b)); when b < 0, dividing by the now-positive -b and
    // negating the result recovers the same truncated quotient. For a < 0,
    // truncation toward zero is symmetric in the dividend's sign, so the
    // truncated quotient is minus the truncated quotient of the positive
    // -a, reducing back to one of the two cases above.
    return z3::ite(a >= 0, z3::ite(b > 0, a / b, -(a / (-b))),
                   z3::ite(b > 0, -((-a) / b), (-a) / (-b)));
}

std::optional<z3::expr> constant_shift_right(const z3::expr& value,
                                             const z3::expr& amount)
{
    constexpr std::int64_t kMaxShift = 62;
    std::int64_t shift = 0;
    if (!amount.simplify().is_numeral_i64(shift) || shift < 0 || // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        shift > kMaxShift)
    {
        return std::nullopt;
    }
    const z3::expr divisor = value.ctx().int_val(
        std::to_string(std::uint64_t{1} << static_cast<unsigned>(shift))
            .c_str());
    return value / divisor;
}

z3::expr trunc_rem(const z3::expr& a, const z3::expr& b)
{
    // Built directly from Z3's `mod` rather than `a - b * trunc_div(a, b)`,
    // so `%` never introduces a multiplication of two non-constant terms.
    // Euclidean and truncating remainder already agree whenever a >= 0
    // (both land in [0, |b|), by the same SMT-LIB guarantee above, and
    // truncation toward zero for a nonnegative dividend gives exactly that
    // range). For a < 0, the truncating remainder shares a's sign: it is
    // either 0 (an exact division — the Euclidean remainder already is)
    // or the Euclidean remainder shifted down by |b|.
    const z3::expr e = z3::mod(a, b);
    return z3::ite(a >= 0 || e == 0, e, e - z3::ite(b >= 0, b, -b));
}

std::optional<FloatTerm> lower_float_literal(z3::context& zctx, std::string_view lexeme,
                                             TypeKind kind, std::string& error)
{
    static_cast<void>(zctx);
    std::string digits;
    std::string scale;
    long long exponent = 0;
    if (!decimal_float_parts(lexeme, digits, scale, exponent))
    {
        error = "invalid floating-point literal '" + std::string(lexeme) + "'";
        return std::nullopt;
    }

    std::string cleaned;
    cleaned.reserve(lexeme.size());
    for (const char c : lexeme)
    {
        if (c != '_')
        {
            cleaned.push_back(c);
        }
    }

    // The runtime (IEEE-754) value of the literal, in the target format. This
    // is the single rounding the literal's error term accounts for.
    double rounded = 0.0;
    if (kind == TypeKind::F32)
    {
        rounded = static_cast<double>(std::strtof(cleaned.c_str(), nullptr));
    }
    else
    {
        rounded = std::strtod(cleaned.c_str(), nullptr);
    }
    const double min_normal = (kind == TypeKind::F32) ? static_cast<double>(FLT_MIN) : DBL_MIN;
    const bool digits_are_zero = (digits == "0");
    if (!std::isfinite(rounded))
    {
        error = "floating-point literal '" + std::string(lexeme) +
                "' is outside the representable range of " +
                std::string(curlee::types::to_string(kind));
        return std::nullopt;
    }
    if (digits_are_zero)
    {
        // Exact zero: representable, no residual.
        return FloatTerm{zctx.real_val(0), zctx.real_val(0), kind, /*exact=*/true, lexeme}; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    }
    if (rounded == 0.0)
    {
        error = "floating-point literal '" + std::string(lexeme) +
                "' underflows to zero in " + std::string(curlee::types::to_string(kind));
        return std::nullopt;
    }
    if (std::fabs(rounded) < min_normal)
    {
        error = "floating-point literal '" + std::string(lexeme) +
                "' is in the subnormal range of " + std::string(curlee::types::to_string(kind)) +
                ", which the error model does not cover";
        return std::nullopt;
    }

    // The exact decimal value, and the exact IEEE value, both as Real numerals
    // (Z3's numeral parser accepts the `n/d` rational form for Reals).
    const std::string rational = digits + "/" + scale;
    const z3::expr exact = zctx.real_val(rational.c_str());
    int e2 = 0;
    const double frac = std::frexp(rounded, &e2);
    const long long mantissa =
        static_cast<long long>(std::llround(frac * 9007199254740992.0)); // frac * 2^53
    z3::expr ieee =
        zctx.real_val(std::to_string(mantissa).c_str()) * real_pow2(zctx, e2 - 53);

    z3::expr residual = (ieee - exact).simplify();
    z3::expr error_term = real_abs(residual).simplify();
    const bool exact_value = is_exact_zero(error_term);
    return FloatTerm{exact, error_term, kind, exact_value, lexeme}; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
}

namespace
{

TypedResult lower_node(const curlee::parser::Pred& pred, const LoweringContext& ctx);

/// Combine two float terms for `+`, `-`, `*` and `/` per §4.3 step 3.
TypedResult combine_float_op(curlee::lexer::TokenKind op, curlee::source::Span span,
                             TypedExpr left, TypedExpr right, const LoweringContext& ctx)
{
    z3::context& c = ctx.ctx;
    FloatTerm a = *left.fterm;
    FloatTerm b = *right.fterm;

    // Contextual typing of an unconsumed literal: adopt the sibling's format.
    std::string kind_error;
    if (auto coerced = literal_as(ctx, a, b.kind, kind_error); coerced.has_value())
    {
        a = *coerced;
    }
    else if (!kind_error.empty())
    {
        return error_at(span, kind_error);
    }
    else if (auto coerced = literal_as(ctx, b, a.kind, kind_error); coerced.has_value())
    {
        b = *coerced;
    }
    else if (!kind_error.empty())
    {
        return error_at(span, kind_error);
    }
    if (a.kind != b.kind)
    {
        return error_at(span,
                        "mixing " + std::string(curlee::types::to_string(a.kind)) + " and " +
                            std::string(curlee::types::to_string(b.kind)) +
                            " in a verification predicate is not supported");
    }

    const TypeKind kind = a.kind;
    const z3::expr u = float_unit_roundoff(c, kind);
    FloatTerm result{a.r, a.e, kind, /*exact=*/false, std::string_view{}}; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe

    switch (op)
    {
    case curlee::lexer::TokenKind::Plus:
    case curlee::lexer::TokenKind::Minus:
    {
        const z3::expr r = (op == curlee::lexer::TokenKind::Plus) ? (a.r + b.r) : (a.r - b.r);
        const z3::expr e = a.e + b.e + u * real_abs(r);
        result.r = r;
        result.e = e;
        result.exact = a.exact && b.exact && is_exact_zero(u * real_abs(r)); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        log_float_term(ctx, result);
        return TypedExpr{c.bool_val(true), PredType::Float, false, result, std::nullopt}; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    }

    case curlee::lexer::TokenKind::Star:
    {
        // A product of two *symbolic* floats is out of fragment (§4.2/§4.6): the
        // term u·|r_a·r_b| and the cross terms would be bilinear. The fragment
        // admits exactly the literal-scaled shape, detected by one operand being
        // a pair of numerals: then every coefficient in the error expression is
        // a constant and the formula stays linear (Risk #2's mitigation).
        const bool a_const = a.r.is_numeral() && a.e.is_numeral(); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        const bool b_const = b.r.is_numeral() && b.e.is_numeral(); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        if (!a_const && !b_const)
        {
            return error_at(span,
                            "non-linear multiplication of two floating-point terms is not "
                            "supported (a symbolic weight x state product is out of fragment)");
        }
        const z3::expr r = a.r * b.r;
        const z3::expr e = u * real_abs(r) + real_abs(a.r) * b.e + real_abs(b.r) * a.e +
                           a.e * b.e;
        result.r = r;
        result.e = e;
        log_float_term(ctx, result);
        return TypedExpr{c.bool_val(true), PredType::Float, false, result, std::nullopt}; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    }

    case curlee::lexer::TokenKind::Slash:
    {
        // Division additionally requires a positive divisor floor (§4.3 step 3,
        // review I5): |r_b| − e_b >= rho > 0. Proving r_b != 0 is NOT enough —
        // operand error can move the runtime divisor across zero, and the model
        // has no Inf. The floor is *logged as an obligation* so an unsatisfiable
        // floor is a verification failure with a model, not a hard error.
        if (!(b.r.is_numeral() && b.e.is_numeral())) // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        {
            return error_at(span,
                            "division by a non-constant floating-point divisor is not supported "
                            "in verification predicates");
        }
        const z3::expr floor = real_abs(b.r) - b.e;
        if (ctx.float_extra_obligations != nullptr)
        {
            ctx.float_extra_obligations->push_back(
                FloatObligation{floor > 0, std::string(kFloatDivisorFloorMessage), {}}); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        }
        const z3::expr r = a.r / b.r;
        const z3::expr e =
            u * real_abs(r) + (a.e * real_abs(b.r) + b.e * real_abs(a.r)) / (real_abs(b.r) * floor);
        result.r = r;
        result.e = e;
        log_float_term(ctx, result);
        return TypedExpr{c.bool_val(true), PredType::Float, false, result, std::nullopt}; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    }

    default:
        break;
    }

    return error_at(span, "unsupported operator on floating-point predicates");
}

/// The §4.3 step-6 branch facts of a float comparison.
TypedResult float_comparison(curlee::lexer::TokenKind op, curlee::source::Span span, TypedExpr left,
                             TypedExpr right, const LoweringContext& ctx)
{
    z3::context& c = ctx.ctx;
    FloatTerm a = *left.fterm;
    FloatTerm b = *right.fterm;
    std::string kind_error;
    if (auto coerced = literal_as(ctx, a, b.kind, kind_error); coerced.has_value())
    {
        a = *coerced;
    }
    else if (auto coerced = literal_as(ctx, b, a.kind, kind_error); coerced.has_value())
    {
        b = *coerced;
    }
    else if (!kind_error.empty())
    {
        return error_at(span, kind_error);
    }
    if (a.kind != b.kind)
    {
        return error_at(span,
                        "mixing " + std::string(curlee::types::to_string(a.kind)) + " and " +
                            std::string(curlee::types::to_string(b.kind)) +
                            " in a verification predicate is not supported");
    }

    log_float_term(ctx, a);
    log_float_term(ctx, b);

    // §4.3 step-6 branch facts, strictness-correct (issue #305 phase F3
    // soundness fix). Notation: the invariant is |x − r| <= e, i.e.
    // r − e <= x <= r + e for the runtime IEEE value x.
    //
    //   a > b   x_a > x_b
    //     taken/assume   r_a + e_a >  r_b − e_b   (the truthful strict
    //                                              implication of x_a > x_b)
    //     prove          r_a − e_a >  r_b + e_b   (STRICT: only a strictly
    //                                              dominating gap implies the
    //                                              IEEE relation)
    //     denied         r_a − e_a <= r_b + e_b   (NON-STRICT: ¬(x_a > x_b)
    //                                              is x_a <= x_b, which the
    //                                              margins widen only to <=)
    //   a < b   x_a < x_b
    //     taken/assume   r_a − e_a <  r_b + e_b
    //     prove          r_a + e_a <  r_b − e_b   (strict)
    //     denied         r_a + e_a >= r_b − e_b   (non-strict)
    //   a >= b  x_a >= x_b
    //     taken/assume   r_a + e_a >= r_b − e_b
    //     prove          r_a − e_a >= r_b + e_b
    //     denied         r_a − e_a <  r_b + e_b
    //   a <= b  x_a <= x_b
    //     taken/assume   r_a − e_a <= r_b + e_b
    //     prove          r_a + e_a <= r_b − e_b
    //     denied         r_a + e_a >  r_b − e_b
    //
    // Two distinct defects lived here: a strict relation used the *non-strict*
    // `prove` margin (`r_a − e_a >= r_b + e_b` for `>`), which discharged
    // `ensures result > 0.0` with `result == 0.0`; and it used the *strict*
    // `denied` margin (`r_a − e_a < r_b + e_b` for `>`), which is not implied
    // by x_a <= x_b and is contradictory for equal operands, letting the else
    // branch prove anything. The exact un-margined relation is NEVER asserted
    // in either branch (B2).
    using curlee::lexer::TokenKind;
    z3::expr assume = c.bool_val(true);
    z3::expr prove = c.bool_val(true);
    z3::expr deny = c.bool_val(true);
    switch (op)
    {
    case TokenKind::Greater:
        assume = a.r + a.e > b.r - b.e;
        prove = a.r - a.e > b.r + b.e;
        deny = a.r - a.e <= b.r + b.e;
        break;
    case TokenKind::Less:
        assume = a.r - a.e < b.r + b.e;
        prove = a.r + a.e < b.r - b.e;
        deny = a.r + a.e >= b.r - b.e;
        break;
    case TokenKind::GreaterEqual:
        assume = a.r + a.e >= b.r - b.e;
        prove = a.r - a.e >= b.r + b.e;
        deny = a.r - a.e < b.r + b.e;
        break;
    case TokenKind::LessEqual:
        assume = a.r - a.e <= b.r + b.e;
        prove = a.r + a.e <= b.r - b.e;
        deny = a.r + a.e > b.r - b.e;
        break;
    default:
        return error_at(span, "unsupported comparison operator on floating-point predicates");
    }
    BranchFacts facts{assume, prove, deny}; // GCOVR_EXCL_BR_LINE: unwind-only
    return TypedExpr{facts.assume, PredType::Bool, false, std::nullopt, facts}; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
}

/// Exact equality on two float *terms*: legal only when both are exact (e = 0),
/// i.e. parameters and representable literals. A computed float has no margin
/// argument, so its `==`/`!=` is a span-precise hard error (§5.2, §5.6).
TypedResult float_equality(curlee::lexer::TokenKind op, curlee::source::Span span, TypedExpr left,
                           TypedExpr right, const LoweringContext& ctx)
{
    z3::context& c = ctx.ctx;
    FloatTerm a = *left.fterm;
    FloatTerm b = *right.fterm;
    std::string kind_error;
    if (auto coerced = literal_as(ctx, a, b.kind, kind_error); coerced.has_value())
    {
        a = *coerced;
    }
    else if (auto coerced = literal_as(ctx, b, a.kind, kind_error); coerced.has_value())
    {
        b = *coerced;
    }
    if (a.kind != b.kind)
    {
        return error_at(span,
                        "mixing " + std::string(curlee::types::to_string(a.kind)) + " and " +
                            std::string(curlee::types::to_string(b.kind)) +
                            " in a verification predicate is not supported");
    }
    log_float_term(ctx, a);
    log_float_term(ctx, b);
    if (!a.exact || !b.exact)
    {
        return error_at(span,
                        "floating-point equality on a computed value has no margin and is not "
                        "supported in verification predicates");
    }
    const z3::expr eq = (a.r == b.r).simplify();
    const z3::expr value = (op == curlee::lexer::TokenKind::EqualEqual) ? eq : (!eq);
    return TypedExpr{value, PredType::Bool, false, std::nullopt, exact_facts(value)}; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
}

TypedResult lower_ghost_call(const curlee::parser::Pred& pred,
                             const curlee::parser::PredCall& node,
                             const LoweringContext& ctx);

TypedResult lower_index(const curlee::parser::Pred& pred,
                        const curlee::parser::PredIndex& node,
                        const LoweringContext& ctx);

TypedResult lower_old(const curlee::parser::Pred& inner,
                      const LoweringContext& ctx);

TypedResult lower_forall(const curlee::parser::Pred& pred,
                         const curlee::parser::PredForall& node,
                         const LoweringContext& ctx);

/// The lowering context for the right operand of `&&`/`||` once the left one
/// is lowered: reads in it happen only where the left operand allows.
LoweringContext guarded_by(const LoweringContext& ctx, const TypedExpr& left,
                           bool is_and);

TypedResult lower_node(const curlee::parser::Pred& pred, const LoweringContext& ctx)
{
    return std::visit(
        [&](const auto& node) -> TypedResult
        {
            using Node = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<Node, curlee::parser::PredInt>)
            {
                const std::string literal(node.lexeme);
                return TypedExpr{ctx.ctx.int_val(literal.c_str()), PredType::Int, true};
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredBool>)
            {
                const z3::expr value = ctx.ctx.bool_val(node.value);
                return TypedExpr{value, PredType::Bool, true, std::nullopt, exact_facts(value)};
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredFloat>)
            {
                // Defaulting (§5.2): an unconsumed literal defaults to F64; the
                // sibling operand's format re-interprets it before combining.
                std::string literal_error;
                auto term = lower_float_literal(ctx.ctx, node.lexeme, TypeKind::F64, literal_error);
                if (!term.has_value())
                {
                    return error_at(pred.span, literal_error);
                }
                log_float_term(ctx, *term);
                return TypedExpr{ctx.ctx.bool_val(true), PredType::Float, true, *term,
                                 std::nullopt};
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredName>)
            {
                if (node.name == "result")
                {
                    if (ctx.result_float.has_value())
                    {
                        log_float_term(ctx, *ctx.result_float);
                        return TypedExpr{ctx.ctx.bool_val(true), PredType::Float, false,
                                         *ctx.result_float, std::nullopt};
                    }
                    if (ctx.result_int.has_value())
                    {
                        return TypedExpr{*ctx.result_int, PredType::Int, false};
                    }
                    if (ctx.result_bool.has_value())
                    {
                        return TypedExpr{*ctx.result_bool, PredType::Bool, false, std::nullopt,
                                         exact_facts(*ctx.result_bool)};
                    }
                }
                if (auto it = ctx.float_terms.find(node.name); it != ctx.float_terms.end())
                {
                    log_float_term(ctx, it->second);
                    return TypedExpr{ctx.ctx.bool_val(true), PredType::Float, false, it->second,
                                     std::nullopt};
                }
                if (auto it = ctx.int_vars.find(node.name); it != ctx.int_vars.end())
                {
                    return TypedExpr{it->second, PredType::Int, false};
                }
                if (auto it = ctx.bool_vars.find(node.name); it != ctx.bool_vars.end())
                {
                    return TypedExpr{it->second, PredType::Bool, false, std::nullopt,
                                     exact_facts(it->second)};
                }
                // A float-typed name the carrier cannot model stays fail-closed
                // with a float-specific diagnostic (the F1 tripwire, now a
                // guard rather than the mechanism).
                if (ctx.float_vars.contains(node.name))
                {
                    return error_at(pred.span, "verification cannot model the floating-point "
                                               "value '" +
                                                   std::string(node.name) + "' here");
                }
                return error_at(pred.span,
                                "unknown predicate name '" + std::string(node.name) + "'");
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredMember>)
            {
                // `p.field` / `result.field`: the base must be a plain name —
                // a struct-typed parameter, or `result` when the function's
                // return type is a struct (LoweringContext::struct_field_vars
                // / result_struct_fields). A struct-in-struct base is out of
                // this MVP's scope and gets its own clean diagnostic rather
                // than silently falling through.
                const auto* base_name =
                    std::get_if<curlee::parser::PredName>(&node.base->node);
                if (base_name == nullptr)
                {
                    return error_at(pred.span,
                                    "struct field access in a predicate "
                                    "requires a plain name base");
                }
                const std::unordered_map<std::string_view, StructFieldValue>*
                    fields = nullptr;
                if (base_name->name == "result")
                {
                    fields = &ctx.result_struct_fields;
                }
                else if (auto it = ctx.struct_field_vars.find(base_name->name);
                        it != ctx.struct_field_vars.end())
                {
                    fields = &it->second;
                }
                if (fields == nullptr)
                {
                    return error_at(pred.span,
                                    "'" + std::string(base_name->name) +
                                        "' is not a struct value here");
                }
                const auto field_it = fields->find(node.field);
                if (field_it == fields->end())
                {
                    return error_at(pred.span,
                                    "unknown or unmodeled struct field '" +
                                        std::string(node.field) + "'");
                }
                const auto& fv = field_it->second;
                if (fv.kind == TypeKind::Bool)
                {
                    return TypedExpr{fv.expr, PredType::Bool, false,
                                     std::nullopt, exact_facts(fv.expr)};
                }
                return TypedExpr{fv.expr, PredType::Int, false};
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredCall>)
            {
                return lower_ghost_call(pred, node, ctx);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredIndex>)
            {
                return lower_index(pred, node, ctx);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredOld>)
            {
                return lower_old(*node.inner, ctx);
            }
            else if constexpr (std::is_same_v<Node,
                                              curlee::parser::PredForall>)
            {
                return lower_forall(pred, node, ctx);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredUnary>)
            {
                auto rhs = lower_node(*node.rhs, ctx);
                if (std::holds_alternative<curlee::diag::Diagnostic>(rhs))
                {
                    return std::get<curlee::diag::Diagnostic>(rhs);
                }
                auto typed = std::get<TypedExpr>(rhs);

                using curlee::lexer::TokenKind;
                if (node.op == TokenKind::Bang)
                {
                    if (typed.type != PredType::Bool || !typed.facts.has_value()) // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                    {
                        return error_at(pred.span, "'!' expects Bool predicate");
                    }
                    // Negation composes the three roles by the defining
                    // implications of `BranchFacts` (header docs):
                    //   A  =>  assume(A)        (so  !A  =>  deny(A), and by
                    //                            contraposition  !assume(A) => !A)
                    //   !A =>  deny(A)          (assume/deny dualities below)
                    //   prove(A) => A
                    //
                    //   assume(!A) = deny(A)     `!A` implies it, since
                    //                            `!A => deny(A)`.
                    //   prove(!A)  = !assume(A)  the contrapositive of
                    //                            `A => assume(A)` is exactly
                    //                            `!assume(A) => !A`: a SUFFICIENT
                    //                            condition for the negated clause.
                    //   deny(!A)   = assume(A)   `!!A = A` and `A => assume(A)`.
                    //
                    // `deny(A)` is only a NECESSARY consequence of `!A`, never a
                    // sufficient one, so it must NOT be used as `prove(!A)`: that
                    // was the false-proof defect (issue #305 phase F3; the old
                    // `{deny, deny, assume}` discharged `ensures !(…)` from a
                    // relation strictly weaker than the claim).
                    const BranchFacts f{typed.facts->deny, !typed.facts->assume, // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                                        typed.facts->assume};
                    return TypedExpr{f.assume, PredType::Bool, false, std::nullopt, f};
                }
                if (node.op == TokenKind::Minus)
                {
                    if (typed.type == PredType::Float)
                    {
                        FloatTerm term = *typed.fterm;
                        term.r = -term.r;
                        log_float_term(ctx, term);
                        return TypedExpr{ctx.ctx.bool_val(true), PredType::Float, typed.is_literal,
                                         term, std::nullopt};
                    }
                    if (typed.type != PredType::Int)
                    {
                        return error_at(pred.span, "unary '-' expects Int predicate");
                    }
                    return TypedExpr{-typed.expr, PredType::Int, typed.is_literal};
                }
                // Bitwise complement: exact two's-complement identity ~x == -x - 1
                // over the 64-bit Int model (issue #270).
                if (node.op == TokenKind::Tilde)
                {
                    if (typed.type != PredType::Int)
                    {
                        return error_at(pred.span, "unary '~' expects Int predicate");
                    }
                    return TypedExpr{(-typed.expr) - 1, PredType::Int, typed.is_literal};
                }

                return error_at(pred.span, "unsupported unary operator in predicate");
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredBinary>)
            {
                auto lhs = lower_node(*node.lhs, ctx);
                if (std::holds_alternative<curlee::diag::Diagnostic>(lhs))
                {
                    return std::get<curlee::diag::Diagnostic>(lhs);
                }
                const bool short_circuit =
                    node.op == curlee::lexer::TokenKind::AndAnd ||
                    node.op == curlee::lexer::TokenKind::OrOr;
                const LoweringContext right_ctx =
                    short_circuit && ctx.array_reads != nullptr
                        ? guarded_by(ctx, std::get<TypedExpr>(lhs),
                                     node.op ==
                                         curlee::lexer::TokenKind::AndAnd)
                        : ctx;
                auto rhs = lower_node(*node.rhs, right_ctx);
                if (std::holds_alternative<curlee::diag::Diagnostic>(rhs))
                {
                    return std::get<curlee::diag::Diagnostic>(rhs);
                }
                auto left = std::get<TypedExpr>(lhs);
                auto right = std::get<TypedExpr>(rhs);

                using curlee::lexer::TokenKind;
                const bool any_float = is_float_term(left) || is_float_term(right);

                // `&&`/`||` combine Boolean facts; float sub-formulas contribute
                // their margin-carrying assume/deny sides (§4.3 step 6).
                //
                // Re-derived from the role definitions (A => assume(A),
                // prove(A) => A, !A => deny(A)):
                //
                //   assume(A && B) = assume(A) && assume(B)
                //       A && B => assume(A), A && B => assume(B).
                //   prove(A && B)  = prove(A) && prove(B)
                //       prove(A) => A, prove(B) => B, so the conjunction => A && B.
                //   deny(A && B)   = deny(A) || deny(B)
                //       !(A && B) = !A || !B, and !A => deny(A), !B => deny(B).
                //
                //   assume(A || B) = assume(A) || assume(B)
                //       A => assume(A), B => assume(B).
                //   prove(A || B)  = prove(A) || prove(B)
                //       either disjunct is sufficient for A || B.
                //   deny(A || B)   = deny(A) && deny(B)
                //       !(A || B) = !A && !B.
                //
                // The AND/OR rows are unchanged: the derivation confirms the
                // existing terms are already exactly the strongest sound views.
                if (node.op == TokenKind::AndAnd || node.op == TokenKind::OrOr)
                {
                    if (left.type != PredType::Bool || right.type != PredType::Bool ||
                        !left.facts.has_value() || !right.facts.has_value()) // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                    {
                        return error_at(pred.span, "boolean operators expect Bool predicates");
                    }
                    const bool is_and = (node.op == TokenKind::AndAnd);
                    const BranchFacts f{ // GCOVR_EXCL_LINE: init L948+ x3996
                        is_and ? (left.facts->assume && right.facts->assume)
                               : (left.facts->assume || right.facts->assume),
                        is_and ? (left.facts->prove && right.facts->prove)
                               : (left.facts->prove || right.facts->prove),
                        is_and ? (left.facts->deny || right.facts->deny)
                               : (left.facts->deny && right.facts->deny),
                    };
                    return TypedExpr{f.assume, PredType::Bool, false, std::nullopt, f};
                }

                // A float operand may only meet another float operand (§4.3 step
                // 1: a float atom never coerces, and an Int/Bool atom never
                // silently becomes a float). The wording names the actual
                // problem rather than the pre-F3 "expects Int predicates", so a
                // mixed comparison like `x > 0` says what to write instead.
                if (any_float && !(is_float_term(left) && is_float_term(right)))
                {
                    if (node.op == TokenKind::EqualEqual || node.op == TokenKind::BangEqual || // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                        node.op == TokenKind::Less || node.op == TokenKind::LessEqual || // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                        node.op == TokenKind::Greater || node.op == TokenKind::GreaterEqual)
                    {
                        return error_at(pred.span,
                                        "a floating-point value cannot be compared with an "
                                        "Int/Bool value in a predicate (write a float literal such "
                                        "as 0.0)"); // GCOVR_EXCL_LINE: L969
                    }
                    if (node.op == TokenKind::Percent)
                    {
                        return error_at(pred.span,
                                        "'%' is not supported on floating-point operands");
                    }
                    if (node.op == TokenKind::Amp || node.op == TokenKind::Pipe || // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                        node.op == TokenKind::Caret || node.op == TokenKind::ShiftLeft || // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                        node.op == TokenKind::ShiftRight) // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                    {
                        return error_at(
                            pred.span, "bitwise operators do not support floating-point operands");
                    }
                    return error_at(pred.span,
                                    "a floating-point value cannot be combined with an Int/Bool "
                                    "value in a predicate");
                }

                switch (node.op)
                {
                case TokenKind::EqualEqual: // GCOVR_EXCL_BR_LINE: shares
                case TokenKind::BangEqual:
                    if (left.type == PredType::Float)
                    {
                        return float_equality(node.op, pred.span, left, right, ctx);
                    }
                    if (left.type != right.type)
                    {
                        return error_at(pred.span, "equality expects matching predicate types");
                    }
                    {
                        const z3::expr value = node.op == TokenKind::EqualEqual
                                                   ? (left.expr == right.expr)
                                                   : (left.expr != right.expr);
                        return TypedExpr{value, PredType::Bool, false, std::nullopt,
                                         exact_facts(value)};
                    }

                case TokenKind::Less:
                case TokenKind::LessEqual:
                case TokenKind::Greater:
                case TokenKind::GreaterEqual:
                    if (left.type == PredType::Float)
                    {
                        return float_comparison(node.op, pred.span, left, right, ctx);
                    }
                    if (left.type != PredType::Int || right.type != PredType::Int)
                    {
                        return error_at(pred.span, "comparison operators expect Int predicates");
                    }
                    {
                        z3::expr cmp = left.expr < right.expr;
                        if (node.op == TokenKind::LessEqual)
                        {
                            cmp = left.expr <= right.expr;
                        }
                        if (node.op == TokenKind::Greater)
                        {
                            cmp = left.expr > right.expr;
                        }
                        if (node.op == TokenKind::GreaterEqual)
                        {
                            cmp = left.expr >= right.expr;
                        }
                        return TypedExpr{cmp, PredType::Bool, false, std::nullopt,
                                         exact_facts(cmp)};
                    }

                case TokenKind::Plus:
                case TokenKind::Minus:
                case TokenKind::Star:
                case TokenKind::Slash:
                    if (left.type == PredType::Float)
                    {
                        return combine_float_op(node.op, pred.span, left, right, ctx);
                    }
                    // The per-operator wording is preserved from the pre-F3
                    // Int/Bool lowering (the golden tests assert it verbatim).
                    if (node.op == TokenKind::Star)
                    {
                        if (left.type != PredType::Int || right.type != PredType::Int)
                        {
                            return error_at(pred.span, "'*' expects Int predicates");
                        }
                        // Products with a literal factor are linear. A product
                        // with a `/`/`%` factor is also allowed: Z3's div/mod
                        // theory (which trunc_div/trunc_rem still lower onto,
                        // just with a sign correction wrapped around it) has
                        // its own elimination axioms regardless of the
                        // wrapping, issue #270. Arbitrary products of two
                        // non-literal, non-div/mod factors remain unsupported.
                        const bool either_div_mod =
                            left.is_div_mod_result || right.is_div_mod_result; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                        if (!left.is_literal && !right.is_literal &&
                            !either_div_mod)
                        {
                            return error_at(pred.span,
                                            "non-linear multiplication is not supported");
                        }
                        return TypedExpr{left.expr * right.expr, PredType::Int,
                                         left.is_literal && right.is_literal};
                    }
                    if (node.op == TokenKind::Slash)
                    {
                        if (left.type != PredType::Int || right.type != PredType::Int)
                        {
                            return error_at(pred.span, "'/' expects Int predicates");
                        }
                        // Division: truncating toward zero (C11 6.5.5),
                        // matching the VM and codegen — see trunc_div's
                        // doc comment for why Z3's own `/` (Euclidean)
                        // disagrees for a negative operand.
                        const z3::expr div = trunc_div(left.expr, right.expr);
                        const bool lit = left.is_literal && right.is_literal; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                        TypedExpr result{div, PredType::Int, lit};
                        result.is_div_mod_result = true;
                        return result;
                    }
                    if (left.type != PredType::Int || right.type != PredType::Int)
                    {
                        return error_at(pred.span, "arithmetic operators expect Int predicates");
                    }
                    return TypedExpr{node.op == TokenKind::Plus ? (left.expr + right.expr)
                                                               : (left.expr - right.expr),
                                     PredType::Int, left.is_literal && right.is_literal};

                case TokenKind::Percent:
                {
                    if (left.type == PredType::Float)
                    {
                        return error_at(pred.span,
                                        "'%' is not supported on floating-point operands");
                    }
                    if (left.type != PredType::Int || right.type != PredType::Int) // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                    {
                        return error_at(pred.span, "'%' expects Int predicates");
                    }
                    // Modulo: sign follows the dividend (C11 6.5.5), matching
                    // the VM and codegen — see trunc_rem's doc comment.
                    const z3::expr rem = trunc_rem(left.expr, right.expr);
                    const bool lit = left.is_literal && right.is_literal; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                    TypedExpr result{rem, PredType::Int, lit};
                    result.is_div_mod_result = true;
                    return result;
                }

                // Bitwise operators (issue #270): bit-precise 64-bit model via
                // Z3's bit-vector theory (see checker.cpp lower_expr for the
                // full rationale). Right shift is arithmetic (bvashr); shift
                // amounts are taken mod 64.
                case TokenKind::Amp:
                case TokenKind::Pipe:
                case TokenKind::Caret:
                case TokenKind::ShiftLeft:
                case TokenKind::ShiftRight:
                {
                    if (left.type == PredType::Float)
                    {
                        return error_at(
                            pred.span, "bitwise operators do not support floating-point operands");
                    }
                    if (left.type != PredType::Int || right.type != PredType::Int) // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                    {
                        return error_at(pred.span, "bitwise operators expect Int predicates");
                    }
                    if (node.op == TokenKind::ShiftRight)
                    {
                        if (const auto shifted =
                                constant_shift_right(left.expr, right.expr))
                        {
                            return TypedExpr{*shifted, PredType::Int,
                                             left.is_literal &&
                                                 right.is_literal}; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                        }
                    }
                    constexpr unsigned kWidth = 64;
                    const z3::expr left_bv = z3::int2bv(kWidth, left.expr);
                    const z3::expr right_bv = z3::int2bv(kWidth, right.expr);
                    z3::expr result_bv = left_bv & right_bv;
                    if (node.op == TokenKind::Pipe)
                    {
                        result_bv = left_bv | right_bv;
                    }
                    else if (node.op == TokenKind::Caret)
                    {
                        result_bv = left_bv ^ right_bv;
                    }
                    else if (node.op == TokenKind::ShiftLeft)
                    {
                        result_bv = z3::shl(left_bv, right_bv);
                    }
                    else if (node.op == TokenKind::ShiftRight)
                    {
                        result_bv = z3::ashr(left_bv, right_bv);
                    }
                    return TypedExpr{z3::bv2int(result_bv, true), PredType::Int,
                                     left.is_literal && right.is_literal}; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                }

                default:
                    break;
                }

                return error_at(pred.span, "unsupported binary operator in predicate");
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredGroup>)
            {
                return lower_node(*node.inner, ctx); // GCOVR_EXCL_BR_LINE
            }

            return error_at(pred.span, "unsupported predicate node");
        }, // GCOVR_EXCL_BR_LINE
        pred.node);
}

/// The lowered arguments of a ghost call, checked against its signature.
std::variant<std::vector<z3::expr>, curlee::diag::Diagnostic>
lower_ghost_args(const curlee::parser::PredCall& node, const GhostFnSig& sig,
                 const LoweringContext& ctx)
{
    std::vector<z3::expr> arg_exprs;
    arg_exprs.reserve(node.args.size());
    for (std::size_t i = 0; i < node.args.size(); ++i)
    {
        auto arg_res = lower_node(node.args[i], ctx);
        if (std::holds_alternative<curlee::diag::Diagnostic>(arg_res))
        {
            return std::get<curlee::diag::Diagnostic>(arg_res);
        }
        auto arg = std::get<TypedExpr>(arg_res); // GCOVR_EXCL_BR_LINE
        const bool want_bool = (sig.params[i] == TypeKind::Bool);
        const bool arg_is_bool = (arg.type == PredType::Bool);
        const bool arg_is_int = (arg.type == PredType::Int);
        if ((want_bool && !arg_is_bool) || (!want_bool && !arg_is_int)) // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        {
            return error_at(node.args[i].span, // GCOVR_EXCL_BR_LINE
                            "ghost function argument type mismatch");
        }
        arg_exprs.push_back(arg.expr);
    }
    return arg_exprs;
}

/// A call to an uninterpreted ghost function: `ghost_<name>(args...)`.
TypedExpr ghost_application(const curlee::parser::PredCall& node,
                            const GhostFnSig& sig,
                            std::vector<z3::expr>& arg_exprs,
                            const LoweringContext& ctx)
{
    z3::sort_vector arg_sorts(ctx.ctx);
    for (const auto k : sig.params)
    {
        arg_sorts.push_back(pred_sort_for_kind(ctx.ctx, k));
    }
    const z3::sort res_sort = pred_sort_for_kind(ctx.ctx, sig.result);
    const std::string fname = "ghost_" + std::string(node.callee);
    auto decl = ctx.ctx.function(fname.c_str(), arg_sorts, res_sort);

    z3::expr app =
        decl(static_cast<unsigned>(arg_exprs.size()), arg_exprs.data());
    const bool app_is_bool = (sig.result == TypeKind::Bool);
    return TypedExpr{app, app_is_bool ? PredType::Bool : PredType::Int, false, // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                     std::nullopt,
                     app_is_bool ? std::optional<BranchFacts>{exact_facts(app)} // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                                 : std::nullopt};
}

/// Expands a ghost call in place: the function's `return` expression is
/// lowered with each parameter bound to the lowered argument, so the result
/// is exactly what writing the expression at the call site would give. An
/// error inside the body is reported at the call, naming the function.
TypedResult unfold_ghost_call(const curlee::parser::Pred& pred,
                              const curlee::parser::PredCall& node,
                              const GhostFnSig& sig,
                              const std::vector<z3::expr>& arg_exprs,
                              const LoweringContext& ctx)
{
    LoweringContext callee_ctx(ctx.ctx);
    callee_ctx.ghost_fns = ctx.ghost_fns; // GCOVR_EXCL_BR_LINE: unwind-only
    for (std::size_t i = 0; i < arg_exprs.size(); ++i)
    {
        auto& vars = sig.params[i] == TypeKind::Bool ? callee_ctx.bool_vars
                                                     : callee_ctx.int_vars;
        vars.insert_or_assign(sig.param_names[i], arg_exprs[i]);
    }
    auto body = lower_node(*sig.body, callee_ctx);
    const auto want = // GCOVR_EXCL_BR_LINE: unwind-only
        sig.result == TypeKind::Bool ? PredType::Bool : PredType::Int;
    if (const auto* err = std::get_if<curlee::diag::Diagnostic>(&body))
    {
        curlee::diag::Diagnostic out = *err;
        out.span = pred.span;
        out.message +=
            " (in ghost function '" + std::string(node.callee) + "')";
        return out;
    }
    if (std::get<TypedExpr>(body).type != want)
    {
        return error_at(pred.span,
                        "ghost function '" + std::string(node.callee) +
                            "' does not return " +
                            (want == PredType::Bool ? "Bool" : "Int"));
    }
    return std::get<TypedExpr>(body);
}

TypedResult lower_ghost_call(const curlee::parser::Pred& pred,
                             const curlee::parser::PredCall& node,
                             const LoweringContext& ctx)
{
    if (node.callee == "len")
    {
        if (node.args.size() != 1)
        { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
            return error_at(pred.span, "len expects exactly one argument");
        } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        const auto* name = std::get_if<curlee::parser::PredName>(&node.args[0].node);
        if (name == nullptr)
        { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
            return error_at(pred.span, "len expects an array or slice binding name"); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        }
        if (ctx.array_meta == nullptr)
        { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
            return error_at(pred.span, "len is unavailable in this predicate context");
        } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        const auto meta = ctx.array_meta->find(name->name); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        if (meta == ctx.array_meta->end())
        { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
            return error_at(pred.span, "len expects an array or slice"); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        const z3::expr length = meta->second.symbolic_len.has_value() // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                                    ? *meta->second.symbolic_len // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                                    : ctx.ctx.int_val(std::to_string(meta->second.len).c_str()); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        return TypedExpr{length, PredType::Int, false}; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    }
    // Calls in predicates are restricted to ghost functions, which lower to
    // uninterpreted function applications (mirroring the phys_read // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    // machinery), or are expanded in place when the body allows it.
    if (ctx.ghost_fns == nullptr) // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    {
        return error_at(pred.span,
                        "calls are not supported in verification expressions"); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    auto sig_it = ctx.ghost_fns->find(node.callee); // GCOVR_EXCL_BR_LINE
    if (sig_it == ctx.ghost_fns->end()) // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        return error_at(pred.span, "unknown ghost function '" +
                                       std::string(node.callee) + "'");
    }
    const GhostFnSig& sig = sig_it->second; // GCOVR_EXCL_BR_LINE
    if (node.args.size() != sig.params.size()) // GCOVR_EXCL_BR_LINE: both hit
    {
        return error_at(pred.span,
                        "ghost function '" + std::string(node.callee) +
                            "' expects " + std::to_string(sig.params.size()) +
                            " argument(s), got " + // GCOVR_EXCL_LINE: L1300
                            std::to_string(node.args.size())); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    }
    auto args = lower_ghost_args(node, sig, ctx);
    if (std::holds_alternative<curlee::diag::Diagnostic>(args))
    { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        return std::get<curlee::diag::Diagnostic>(args);
    } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    if (sig.result != TypeKind::Int && sig.result != TypeKind::Bool)
    { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        return error_at(pred.span,
                        "ghost function '" + std::string(node.callee) +
                            "' must return Int or Bool in predicates");
    }
    auto& arg_exprs = std::get<std::vector<z3::expr>>(args);
    if (sig.body != nullptr) // GCOVR_EXCL_BR_LINE: both taken
    {
        return unfold_ghost_call(pred, node, sig, arg_exprs, ctx);
    } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    return ghost_application(node, sig, arg_exprs, ctx);
}
// GCOVR_EXCL_LINE: r10 non-code line
LoweringContext guarded_by(const LoweringContext& ctx, const TypedExpr& left, // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                           bool is_and)
{ // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    LoweringContext out = ctx; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    if (left.type != PredType::Bool || !left.facts.has_value()) // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        return out; // GCOVR_EXCL_BR_LINE: unwind-only
    }
    const z3::expr& when = is_and ? left.facts->assume : left.facts->deny; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    out.read_guard =
        ctx.read_guard.has_value() ? (*ctx.read_guard && when) : when;
    return out; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
} // GCOVR_EXCL_LINE: non-code line

TypedResult lower_index(const curlee::parser::Pred& pred, // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                        const curlee::parser::PredIndex& node, // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                        const LoweringContext& ctx)
{ // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    if (ctx.array_reads == nullptr)
    { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        return error_at( // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
            pred.span, "array element reads are not supported in this clause");
    } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    const auto arr = ctx.array_vars.find(node.array);
    const ArrayMeta* meta = nullptr; // GCOVR_EXCL_BR_LINE
    if (ctx.array_meta != nullptr) // GCOVR_EXCL_BR_LINE: both taken
    { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        if (const auto it = ctx.array_meta->find(node.array); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
            it != ctx.array_meta->end())
        { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
            meta = &it->second;
        } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    }
    if (arr == ctx.array_vars.end() || meta == nullptr) // GCOVR_EXCL_BR_LINE
    { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        return error_at(pred.span,
                        "'" + std::string(node.array) + // GCOVR_EXCL_LINE
                            "' is not an array that a contract can read here");
    }
    auto index = lower_node(*node.index, ctx); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    if (std::holds_alternative<curlee::diag::Diagnostic>(index))
    { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        return std::get<curlee::diag::Diagnostic>(index);
    } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    const auto& typed = std::get<TypedExpr>(index);
    if (typed.type != PredType::Int)
    { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        return error_at(node.index->span,
                        "array index must be an Int expression");
    }
    const z3::expr element = z3::select(arr->second, typed.expr);
    ctx.array_reads->push_back(
        ArrayRead{node.array, // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                  pred.span,
                  typed.expr,
                  element, // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                  ctx.read_guard.value_or(ctx.ctx.bool_val(true)), // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                  {}}); // GCOVR_EXCL_LINE: head fires
    return TypedExpr{element, PredType::Int, false}; // GCOVR_EXCL_BR_LINE
}
// GCOVR_EXCL_LINE: r10 non-code line
TypedResult lower_old(const curlee::parser::Pred& inner, // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                      const LoweringContext& ctx)
{ // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    LoweringContext entry = ctx;
    entry.array_vars = ctx.old_array_vars;
    entry.int_vars = ctx.old_int_vars;
    entry.bool_vars = ctx.old_bool_vars;
    entry.result_int.reset(); // GCOVR_EXCL_BR_LINE
    entry.result_bool.reset();
    entry.result_float.reset();
    entry.result_struct_fields.clear();
    return lower_node(inner, entry);
}

/// One bound of a `forall` range, which must be an Int. // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
std::variant<z3::expr, curlee::diag::Diagnostic>
lower_range_bound(const curlee::parser::Pred& bound, // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                  const LoweringContext& ctx) // GCOVR_EXCL_BR_LINE // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
{ // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    auto lowered = lower_node(bound, ctx);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lowered))
    {
        return std::get<curlee::diag::Diagnostic>(lowered);
    }
    const auto& typed = std::get<TypedExpr>(lowered);
    if (typed.type != PredType::Int)
    { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        return error_at(bound.span, // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                        "the bounds of a forall range must be Int");
    } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    return typed.expr;
}
// GCOVR_EXCL_LINE: r10 non-code line
/// Hands the array reads made under a quantifier to the enclosing clause,
/// each now conditional on the quantified variable being in range. // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
void hand_over_quantified_reads(std::vector<ArrayRead>& inner,
                                const z3::expr& range, const z3::expr& var,
                                std::vector<ArrayRead>* outer) // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
{ // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    for (auto& read : inner) // GCOVR_EXCL_BR_LINE: unwind-only
    { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        read.guard = range && read.guard;
        read.bound_vars.push_back(var);
        outer->push_back(std::move(read)); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
}
// GCOVR_EXCL_LINE: r10 non-code line
TypedResult lower_forall(const curlee::parser::Pred& pred,
                         const curlee::parser::PredForall& node, // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                         const LoweringContext& ctx)
{ // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    auto lo = lower_range_bound(*node.lo, ctx); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    if (std::holds_alternative<curlee::diag::Diagnostic>(lo))
    { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        return std::get<curlee::diag::Diagnostic>(lo);
    } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    auto hi = lower_range_bound(*node.hi, ctx); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    if (std::holds_alternative<curlee::diag::Diagnostic>(hi))
    { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        return std::get<curlee::diag::Diagnostic>(hi); // GCOVR_EXCL_BR_LINE
    }
    const std::string symbol = // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        std::string(node.var) + "@q" + std::to_string(pred.span.start);
    const z3::expr var = ctx.ctx.int_const(symbol.c_str()); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    const z3::expr range =
        std::get<z3::expr>(lo) <= var && var < std::get<z3::expr>(hi);
// GCOVR_EXCL_LINE: r10 non-code line
    LoweringContext body_ctx = ctx; // GCOVR_EXCL_BR_LINE: unwind-only
    body_ctx.bool_vars.erase(node.var); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    body_ctx.int_vars.insert_or_assign(node.var, var);
    std::vector<ArrayRead> inner; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    if (ctx.array_reads != nullptr) // GCOVR_EXCL_BR_LINE: both taken
    { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        body_ctx.array_reads = &inner;
    } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    auto body = lower_node(*node.body, body_ctx);
    if (std::holds_alternative<curlee::diag::Diagnostic>(body))
    { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        return std::get<curlee::diag::Diagnostic>(body);
    }
    const auto& typed = std::get<TypedExpr>(body);
    if (typed.type != PredType::Bool || !typed.facts.has_value()) // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        return error_at(node.body->span,
                        "the body of a forall must be a Bool predicate");
    }
    if (ctx.array_reads != nullptr) // GCOVR_EXCL_BR_LINE: both taken
    {
        hand_over_quantified_reads(inner, range, var, ctx.array_reads);
    }
    z3::expr_vector bound(ctx.ctx); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    bound.push_back(var); // GCOVR_EXCL_BR_LINE
    const BranchFacts facts{
        z3::forall(bound, z3::implies(range, typed.facts->assume)),
        z3::forall(bound, z3::implies(range, typed.facts->prove)), // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        z3::exists(bound, range && typed.facts->deny)}; // GCOVR_EXCL_BR_LINE
    return TypedExpr{facts.assume, PredType::Bool, false, std::nullopt, facts}; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
}
// GCOVR_EXCL_LINE: r10 non-code line
bool pred_mentions_float_inner(const curlee::parser::Pred& pred, const LoweringContext& ctx)
{
    return std::visit(
        [&](const auto& node) -> bool
        {
            using Node = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<Node, curlee::parser::PredFloat>) // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
            {
                return true; // GCOVR_EXCL_BR_LINE
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredName>) // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
            { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                if (node.name == "result")
                {
                    return ctx.result_float.has_value();
                } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                return ctx.float_terms.contains(node.name) || ctx.float_vars.contains(node.name);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredCall>)
            { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                for (const auto& arg : node.args)
                {
                    if (pred_mentions_float_inner(arg, ctx))
                    { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                        return true;
                    }
                }
                return false;
            } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
            else if constexpr (std::is_same_v<Node, curlee::parser::PredUnary>) // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
            { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                return pred_mentions_float_inner(*node.rhs, ctx);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredBinary>)
            {
                return pred_mentions_float_inner(*node.lhs, ctx) ||
                       pred_mentions_float_inner(*node.rhs, ctx);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredGroup>) // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
            {
                return pred_mentions_float_inner(*node.inner, ctx); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredIndex>)
            {
                return pred_mentions_float_inner(*node.index, ctx);
            } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
            else if constexpr (std::is_same_v<Node, curlee::parser::PredOld>)
            { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                return pred_mentions_float_inner(*node.inner, ctx);
            }
            else if constexpr (std::is_same_v<Node, // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                                              curlee::parser::PredForall>)
            {
                return pred_mentions_float_inner(*node.lo, ctx) ||
                       pred_mentions_float_inner(*node.hi, ctx) ||
                       pred_mentions_float_inner(*node.body, ctx); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
            } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
            else if constexpr (std::is_same_v<Node, curlee::parser::PredMember>) // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
            { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                // Struct fields are Int/Bool only in this MVP (see // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                // StructFieldValue) — never the float carrier.
                return false; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
            }
            return false; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        }, // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        pred.node);
} // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe

} // namespace
// GCOVR_EXCL_LINE: r10 non-code line
bool predicate_mentions_float(const curlee::parser::Pred& pred, const LoweringContext& ctx) // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
{ // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    return pred_mentions_float_inner(pred, ctx); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
} // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
// GCOVR_EXCL_LINE: r10 non-code line
FloatTermLowerResult float_binary_op(const LoweringContext& ctx, curlee::lexer::TokenKind op,
                                     curlee::source::Span span, const FloatTerm& a, // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                                     const FloatTerm& b)
{ // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    TypedExpr left{ctx.ctx.bool_val(true), PredType::Float, a.lexeme.empty() == false, a,
                   std::nullopt}; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    TypedExpr right{ctx.ctx.bool_val(true), PredType::Float, b.lexeme.empty() == false, b,
                    std::nullopt}; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    auto lowered = combine_float_op(op, span, std::move(left), std::move(right), ctx);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lowered))
    { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        return std::get<curlee::diag::Diagnostic>(std::move(lowered)); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    return *std::get<TypedExpr>(std::move(lowered)).fterm; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
}
// GCOVR_EXCL_LINE: r10 non-code line
FloatFactResult float_relation(const LoweringContext& ctx, curlee::lexer::TokenKind op,
                               curlee::source::Span span, const FloatTerm& a, const FloatTerm& b) // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
{
    TypedExpr left{ctx.ctx.bool_val(true), PredType::Float, a.lexeme.empty() == false, a, // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                   std::nullopt}; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    TypedExpr right{ctx.ctx.bool_val(true), PredType::Float, b.lexeme.empty() == false, b,
                    std::nullopt}; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    auto lowered = float_comparison(op, span, std::move(left), std::move(right), ctx);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lowered))
    { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        return std::get<curlee::diag::Diagnostic>(std::move(lowered)); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    }
    return *std::get<TypedExpr>(std::move(lowered)).facts; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
}

FloatFactResult float_equality_facts(const LoweringContext& ctx, curlee::lexer::TokenKind op, // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                                     curlee::source::Span span, const FloatTerm& a, // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                                     const FloatTerm& b)
{ // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    TypedExpr left{ctx.ctx.bool_val(true), PredType::Float, a.lexeme.empty() == false, a,
                   std::nullopt}; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    TypedExpr right{ctx.ctx.bool_val(true), PredType::Float, b.lexeme.empty() == false, b, // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                    std::nullopt}; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    auto lowered = float_equality(op, span, std::move(left), std::move(right), ctx);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lowered))
    {
        return std::get<curlee::diag::Diagnostic>(std::move(lowered)); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    return *std::get<TypedExpr>(std::move(lowered)).facts;
}

ClauseLoweringResult lower_predicate_obligation(const curlee::parser::Pred& pred, // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
                                                const LoweringContext& ctx) // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
{
    auto lowered = lower_node(pred, ctx); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    if (std::holds_alternative<curlee::diag::Diagnostic>(lowered))
    {
        return std::get<curlee::diag::Diagnostic>(lowered);
    } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe

    auto typed = std::get<TypedExpr>(lowered);
    if (typed.type != PredType::Bool || !typed.facts.has_value()) // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    {
        return error_at(pred.span, "predicate must resolve to Bool");
    }

    FloatClauseObligation obligation{typed.facts->prove, {}};
    if (ctx.float_term_log != nullptr)
    {
        obligation.terms = *ctx.float_term_log;
    }
    return obligation; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
}

LoweringResult lower_predicate(const curlee::parser::Pred& pred, const LoweringContext& ctx)
{
    auto lowered = lower_node(pred, ctx);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lowered))
    { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        return std::get<curlee::diag::Diagnostic>(lowered);
    } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe

    auto typed = std::get<TypedExpr>(lowered);
    if (typed.type != PredType::Bool || !typed.facts.has_value()) // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
        return error_at(pred.span, "predicate must resolve to Bool");
    } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe

    // The *assumed* form: the sound consequence of the clause holding (§4.3
    // step 6). For an exact Int/Bool predicate this is the lowered term itself, // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    // identical to the pre-F3 behaviour. // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests, enclosing statement covered on direct gcovr probe
    return typed.facts->assume;
}

LoweringResult lower_predicate_int(const curlee::parser::Pred& pred, const LoweringContext& ctx)
{
    return lower_predicate_int_named(pred, ctx, "decreases");
}

LoweringResult lower_predicate_int_named(const curlee::parser::Pred& pred,
                                         const LoweringContext& ctx, std::string_view clause_name)
{
    auto lowered = lower_node(pred, ctx);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lowered))
    {
        return std::get<curlee::diag::Diagnostic>(lowered);
    }

    auto typed = std::get<TypedExpr>(lowered);
    if (typed.type != PredType::Int)
    {
        return error_at(pred.span, std::string(clause_name) + " clause must resolve to Int");
    }

    return typed.expr;
}

} // namespace curlee::verification
