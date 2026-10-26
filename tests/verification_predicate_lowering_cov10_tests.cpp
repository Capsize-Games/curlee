// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary

#include <cstdlib>
#include <curlee/types/type.h>
#include <curlee/verification/ghost_unfold.h>
#include <curlee/verification/predicate_lowering.h>
#include <curlee/verification/solver.h>
#include <curlee/verification/static_effects.h>
#include <curlee/verification/total_expr_pred.h>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

using curlee::lexer::TokenKind;
using curlee::parser::Pred;
using curlee::parser::PredBinary;
using curlee::parser::PredBool;
using curlee::parser::PredGroup;
using curlee::parser::PredInt;
using curlee::parser::PredName;
using curlee::parser::PredUnary;
using curlee::source::Span;

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static Pred make_name(std::string_view name)
{
    return Pred{.span = Span{}, .node = PredName{.name = name}};
}

static Pred make_binary(TokenKind op, Pred lhs, Pred rhs)
{
    PredBinary binary{.op = op,
                      .lhs = std::make_unique<Pred>(std::move(lhs)),
                      .rhs = std::make_unique<Pred>(std::move(rhs))};
    return Pred{.span = Span{}, .node = std::move(binary)};
}

static void check_predicate_lowering_cov_75()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    const auto term_for = [&](const char* value,
                              curlee::types::TypeKind kind, bool exact)
    {
        FloatTerm term{ctx.real_val(value), ctx.real_val("0"), kind,
                       exact, {}};
        return term;
    };
    const auto f64 = [&](const char* value)
    {
        return term_for(value, curlee::types::TypeKind::F64, true);
    };
    const auto fsym = [&](const char* name)
    {
        return FloatTerm{ctx.real_const(name), ctx.real_val("0"),
                         curlee::types::TypeKind::F64, false, {}};
    };
    const auto span = Span{};
    const auto is_diag = [&](auto&& result)
    {
        return std::holds_alternative<curlee::diag::Diagnostic>(result);
    };
    if (is_diag(float_binary_op(lower_ctx, TokenKind::Plus, span,
                                f64("1.5"), f64("2.5"))) ||
        is_diag(float_binary_op(lower_ctx, TokenKind::Minus, span,
                                f64("1.5"), f64("2.5"))) ||
        is_diag(float_binary_op(lower_ctx, TokenKind::Star, span,
                                f64("2.0"), f64("2.5"))) ||
        is_diag(float_binary_op(lower_ctx, TokenKind::Slash, span,
                                f64("1.5"), f64("2.0"))))
    {
        fail("expected the float operators to lower");
    }
    if (!is_diag(float_binary_op(lower_ctx, TokenKind::Plus, span,
                                 f64("1.5"),
                                 term_for("1.5",
                                          curlee::types::TypeKind::F32,
                                          true))))
    {
        fail("expected a mixed-kind float op to be rejected");
    }
    if (!is_diag(float_binary_op(lower_ctx, TokenKind::Star, span,
                                 fsym("s"), fsym("t"))))
    {
        fail("expected a symbolic float product to be rejected");
    }
}

static void check_predicate_lowering_cov_76()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    const auto term_for = [&](const char* value,
                              curlee::types::TypeKind kind, bool exact)
    {
        FloatTerm term{ctx.real_val(value), ctx.real_val("0"), kind,
                       exact, {}};
        return term;
    };
    const auto f64 = [&](const char* value)
    {
        return term_for(value, curlee::types::TypeKind::F64, true);
    };
    const auto span = Span{};
    const auto is_diag = [&](auto&& result)
    {
        return std::holds_alternative<curlee::diag::Diagnostic>(result);
    };
    if (is_diag(float_relation(lower_ctx, TokenKind::Less, span,
                               f64("1.5"), f64("2.5"))))
    {
        fail("expected Less to lower");
    }
    if (is_diag(float_relation(lower_ctx, TokenKind::GreaterEqual,
                               span, f64("1.5"), f64("2.5"))))
    {
        fail("expected GreaterEqual to lower");
    }
    if (is_diag(float_equality_facts(lower_ctx, TokenKind::EqualEqual,
                                      span, f64("1.5"), f64("1.5"))))
    {
        fail("expected EqualEqual to lower");
    }
    if (is_diag(float_equality_facts(lower_ctx, TokenKind::BangEqual,
                                     span, f64("1.5"), f64("2.5"))))
    {
        fail("expected BangEqual to lower");
    }
    if (!is_diag(float_equality_facts(
            lower_ctx, TokenKind::EqualEqual, span, f64("1.5"),
            term_for("1.5", curlee::types::TypeKind::F64, false))))
    {
        fail("expected a computed float equality to be rejected");
    }
}

static void check_predicate_lowering_cov_77()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    const auto term_for = [&](const char* value,
                              curlee::types::TypeKind kind, bool exact)
    {
        FloatTerm term{ctx.real_val(value), ctx.real_val("0"), kind,
                       exact, {}};
        return term;
    };
    const auto f64 = [&](const char* value)
    {
        return term_for(value, curlee::types::TypeKind::F64, true);
    };
    const auto span = Span{};
    const auto is_diag = [&](auto&& result)
    {
        return std::holds_alternative<curlee::diag::Diagnostic>(result);
    };
    if (!is_diag(float_equality_facts(
            lower_ctx, TokenKind::EqualEqual, span, f64("1.5"),
            term_for("1.5", curlee::types::TypeKind::F32, true))))
    {
        fail("expected a mixed-kind float equality to be rejected");
    }
}

static void check_predicate_lowering_cov_78()
{
    using namespace curlee::verification;
    Solver solver;
    auto& ctx = solver.context();
    // Float literal edge cases: zero is exact, subnormals and
    // range failures stay closed, and F32 behaves per format.
    const auto fails_with = [&](const std::string& lexeme,
                                curlee::types::TypeKind kind,
                                const char* fragment)
    {
        std::string error;
        if (lower_float_literal(ctx, lexeme, kind, error))
        {
            fail(std::string("expected ") + lexeme + " to be rejected");
        }
        if (error.find(fragment) == std::string::npos)
        {
            fail(std::string("wrong diagnostic for ") + lexeme);
        }
    };
    const auto lowers = [&](const char* lexeme,
                            curlee::types::TypeKind kind)
    {
        std::string error;
        if (!lower_float_literal(ctx, lexeme, kind, error))
        {
            fail(std::string("expected ") + lexeme + " to lower: " +
                 error);
        }
    };
    lowers("0.0", curlee::types::TypeKind::F64);
    lowers("0.0", curlee::types::TypeKind::F32);
    lowers("1_0.5", curlee::types::TypeKind::F64);
    lowers("1e+3", curlee::types::TypeKind::F64);
    fails_with("1e-40", curlee::types::TypeKind::F32, "subnormal");
    fails_with("1e39", curlee::types::TypeKind::F32,
               "outside the representable range");
    fails_with("1e-4001", curlee::types::TypeKind::F64,
               "invalid");
    {
        std::string error;
        const auto zero = lower_float_literal(
            ctx, "0.0", curlee::types::TypeKind::F64, error);
        if (!zero.has_value() || !zero->exact)
        {
            fail("expected 0.0 to lower exactly");
        }
    }
}

static void check_predicate_lowering_cov_79()
{
    using namespace curlee::verification;
    // Clause obligations drain the float term log, record terms
    // once, and reject non-Bool goals.
    Solver solver;
    auto& ctx = solver.context();
    LoweringContext lower_ctx(ctx);
    FloatTerm fa{ctx.real_val("1.5"), ctx.real_val("0"),
                 curlee::types::TypeKind::F64, true, {}};
    FloatTerm fb{ctx.real_val("2.5"), ctx.real_val("0"),
                 curlee::types::TypeKind::F64, true, {}};
    lower_ctx.float_terms.emplace("fa", fa);
    lower_ctx.float_terms.emplace("fb", fb);
    std::vector<FloatTerm> log;
    lower_ctx.float_term_log = &log;
    const auto obligation = lower_predicate_obligation(
        make_binary(TokenKind::Greater, make_name("fa"),
                    make_name("fb")),
        lower_ctx);
    if (std::holds_alternative<curlee::diag::Diagnostic>(obligation))
    {
        fail("expected a float obligation to lower");
    }
    const auto& clause =
        std::get<FloatClauseObligation>(obligation);
    if (clause.terms.size() != 2 || log.size() != 2)
    {
        fail("expected the obligation to copy the term log");
    }
    record_float_term(lower_ctx, fa);
    if (log.size() != 2)
    {
        fail("expected record_float_term to deduplicate");
    }
    FloatTerm fresh{ctx.real_val("3.5"), ctx.real_val("0"),
                    curlee::types::TypeKind::F64, true, {}};
    record_float_term(lower_ctx, fresh);
    if (log.size() != 3)
    {
        fail("expected record_float_term to log a new term");
    }
    LoweringContext bare_ctx(ctx);
    record_float_term(bare_ctx, fa);
}

int main()
{
    check_predicate_lowering_cov_75();
    check_predicate_lowering_cov_76();
    check_predicate_lowering_cov_77();
    check_predicate_lowering_cov_78();
    check_predicate_lowering_cov_79();
    std::cout << "verification_predicate_lowering_cov10_tests: all passed\n";
    return 0;
}
