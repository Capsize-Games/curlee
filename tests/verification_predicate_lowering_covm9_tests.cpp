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

static Pred make_binary(TokenKind op, Pred lhs, Pred rhs)
{
    PredBinary binary{.op = op,
                      .lhs = std::make_unique<Pred>(std::move(lhs)),
                      .rhs = std::make_unique<Pred>(std::move(rhs))};
    return Pred{.span = Span{}, .node = std::move(binary)};
}

static Pred make_float(std::string_view lexeme)
{
    return Pred{.span = Span{},
                .node = curlee::parser::PredFloat{.lexeme = lexeme}};
}

static Pred make_name(std::string_view name)
{
    return Pred{.span = Span{}, .node = PredName{.name = name}};
}

static Pred make_int(std::string_view lexeme)
{
    return Pred{.span = Span{},
                    .node = PredInt{.lexeme = std::string(lexeme)}};
}

static Pred make_unary(TokenKind op, Pred rhs)
{
    PredUnary unary{.op = op, .rhs = std::make_unique<Pred>(std::move(rhs))};
    return Pred{.span = Span{}, .node = std::move(unary)};
}

static void add_float_param(curlee::verification::LoweringContext& lower_ctx,
                              z3::context& ctx,
                              const char* name,
                              const char* value,
                              curlee::types::TypeKind kind)
{
    using namespace curlee::verification;
    FloatTerm term{ctx.real_val(value), ctx.real_val("0"), kind,
                   true, {}};
    lower_ctx.float_terms.emplace(name, term);
}

static bool lowers_float(curlee::verification::LoweringContext& lower_ctx,
                         Pred inner)
{
    using namespace curlee::verification;
    return !std::holds_alternative<curlee::diag::Diagnostic>(
        lower_predicate(
            make_binary(TokenKind::Greater, std::move(inner),
                        make_float("0.0")),
            lower_ctx));
}

static std::string message_of(
    curlee::verification::LoweringContext& lower_ctx, Pred pred)
{
    using namespace curlee::verification;
    const auto lowered =
        lower_predicate(std::move(pred), lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(lowered))
    {
        return std::string();
    }
    return std::get<curlee::diag::Diagnostic>(lowered).message;
}

static bool rejects_with(curlee::verification::LoweringContext& lower_ctx,
                         Pred inner, const char* fragment)
{
    using namespace curlee::verification;
    return message_of(lower_ctx,
                      make_binary(TokenKind::Greater,
                                  std::move(inner),
                                  make_float("0.0")))
               .find(fragment) != std::string::npos;
}

static void check_float_basic(
    curlee::verification::LoweringContext& lower_ctx,
    std::vector<curlee::verification::FloatObligation>& extra)
{
    using namespace curlee::verification;
    if (!lowers_float(lower_ctx,
                      make_binary(TokenKind::Plus, make_float("0.0"),
                                  make_float("0.0"))))
    {
        fail("float-plus: " +
             message_of(lower_ctx,
                        make_binary(
                            TokenKind::Greater,
                            make_binary(TokenKind::Plus,
                                        make_float("0.0"),
                                        make_float("0.0")),
                            make_float("0.0"))));
    }
    if (!lowers_float(lower_ctx,
                      make_binary(TokenKind::Minus, make_name("fa"),
                                  make_float("0.5"))))
    {
        fail("float-minus-sub");
    }
    if (!lowers_float(lower_ctx,
                      make_unary(TokenKind::Minus, make_float("1.5"))))
    {
        fail("float-neg");
    }
    if (!lowers_float(lower_ctx,
                      make_binary(TokenKind::Star, make_float("2.0"),
                                  make_name("fa"))))
    {
        fail("float-mul");
    }
    if (!lowers_float(lower_ctx,
                      make_binary(TokenKind::Slash, make_name("fa"),
                                  make_float("2.0"))))
    {
        fail("float-div");
    }
    if (extra.empty())
    {
        fail("expected a float division to record its floor");
    }
}

static void check_float_rejects(
    curlee::verification::LoweringContext& lower_ctx)
{
    using namespace curlee::verification;
    if (!rejects_with(lower_ctx,
                      make_binary(TokenKind::Star, make_name("fs"),
                                  make_name("ft")),
                      "non-linear"))
    {
        fail(std::string("P1 product msg: ") +
             message_of(lower_ctx,
                        make_binary(
                            TokenKind::Greater,
                            make_binary(TokenKind::Star, make_name("fs"),
                                        make_name("ft")),
                            make_float("0.0"))));
    }
    if (!rejects_with(lower_ctx,
                      make_binary(TokenKind::Slash, make_name("fs"),
                                  make_name("ft")),
                      "non-constant"))
    {
        fail("expected a symbolic float divisor to be rejected");
    }
    if (!rejects_with(lower_ctx,
                      make_binary(TokenKind::Plus, make_name("fa"),
                                  make_name("fc")),
                      "mixing"))
    {
        fail("expected a mixed-kind float sum to be rejected");
    }
    if (!lowers_float(lower_ctx,
                      make_binary(TokenKind::Plus, make_float("1.5"),
                                  make_name("fc"))))
    {
        fail("expected a coerced float literal to lower");
    }
    if (message_of(lower_ctx,
                   make_binary(TokenKind::Greater,
                               make_binary(TokenKind::Plus,
                                           make_float("1e300"),
                                           make_name("fc")),
                               make_float("0.0")))
               .find("representable range") == std::string::npos)
    {
        fail("expected an unrepresentable coercion to be rejected");
    }
}

static void check_float_arith()
{
    using namespace curlee::verification;
    Solver solver;
    auto& ctx = solver.context();
    LoweringContext lower_ctx(ctx);
    add_float_param(lower_ctx, ctx, "fa", "1.5",
                    curlee::types::TypeKind::F64);
    add_float_param(lower_ctx, ctx, "fb", "2.5",
                    curlee::types::TypeKind::F64);
    add_float_param(lower_ctx, ctx, "fc", "1.5",
                    curlee::types::TypeKind::F32);
    lower_ctx.float_terms.emplace(
        "fs", FloatTerm{ctx.real_const("fs"), ctx.real_val("0"),
                        curlee::types::TypeKind::F64, false, {}});
    lower_ctx.float_terms.emplace(
        "ft", FloatTerm{ctx.real_const("ft"), ctx.real_val("0"),
                        curlee::types::TypeKind::F64, false, {}});
    std::vector<FloatTerm> log;
    lower_ctx.float_term_log = &log;
    std::vector<FloatObligation> extra;
    lower_ctx.float_extra_obligations = &extra;
    check_float_basic(lower_ctx, extra);
    check_float_rejects(lower_ctx);
}

static void check_lower_float_literal_rejects_huge_exponent()
{
    using namespace curlee::verification;
    Solver solver;
    auto& ctx = solver.context();
    for (const char* bad : {"1e-5000", "1e "})
    {
        std::string error;
        const auto term = lower_float_literal(
            ctx, bad, curlee::types::TypeKind::F64, error);
        if (term.has_value())
        {
            fail(std::string("expected lower_float_literal('") + bad +
                 "') to fail");
        }
        if (error.find("invalid floating-point literal '") ==
            std::string::npos)
        {
            fail(std::string("wrong error for lower_float_literal('") +
                 bad + "')");
        }
    }
}


int main()
{
    check_float_arith();
    check_lower_float_literal_rejects_huge_exponent();

    std::cout << "verification_predicate_lowering_covm9_tests: all passed\n";
    return 0;
}
