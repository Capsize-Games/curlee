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

static Pred make_int(std::string_view lexeme)
{
    return Pred{.span = Span{},
                    .node = PredInt{.lexeme = std::string(lexeme)}};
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

static void check_predicate_lowering_cov_68()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    auto x = ctx.int_const("x");
    lower_ctx.int_vars.emplace("x", x);
    const auto lowers = [&](Pred pred)
    {
        return !std::holds_alternative<curlee::diag::Diagnostic>(
            lower_predicate(std::move(pred), lower_ctx));
    };
    const auto term_for = [&](const char* value)
    {
        FloatTerm term{ctx.real_val(value), ctx.real_val("0"),
                       curlee::types::TypeKind::F64, true, {}};
        return term;
    };
    if (!lowers(make_binary(TokenKind::BangEqual, make_name("x"),
                            make_int("0"))) ||
        !lowers(make_binary(TokenKind::LessEqual, make_name("x"),
                            make_int("0"))) ||
        !lowers(make_binary(TokenKind::GreaterEqual, make_name("x"),
                            make_int("0"))) ||
        !lowers(make_binary(TokenKind::Less, make_name("x"),
                            make_int("0"))) ||
        !lowers(make_binary(TokenKind::Greater, make_name("x"),
                            make_int("0"))) ||
        !lowers(make_binary(TokenKind::EqualEqual, make_name("x"),
                            make_int("0"))))
    {
        fail("expected every Int comparison to lower");
    }
}

static void check_predicate_lowering_cov_69()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    auto x = ctx.int_const("x");
    lower_ctx.int_vars.emplace("x", x);
    const auto term_for = [&](const char* value)
    {
        FloatTerm term{ctx.real_val(value), ctx.real_val("0"),
                       curlee::types::TypeKind::F64, true, {}};
        return term;
    };
    lower_ctx.float_terms.emplace("fa", term_for("1.5"));
    lower_ctx.float_terms.emplace("fb", term_for("2.5"));
    std::vector<FloatTerm> log;
    lower_ctx.float_term_log = &log;
    const auto lowers_float = [&](Pred pred)
    {
        return !std::holds_alternative<curlee::diag::Diagnostic>(
            lower_predicate(std::move(pred), lower_ctx));
    };
    if (!lowers_float(make_binary(TokenKind::EqualEqual,
                                  make_name("fa"), make_name("fb"))) ||
        !lowers_float(make_binary(TokenKind::BangEqual,
                                  make_name("fa"), make_name("fb"))) ||
        !lowers_float(make_binary(TokenKind::Less, make_name("fa"),
                                  make_name("fb"))) ||
        !lowers_float(make_binary(TokenKind::LessEqual,
                                  make_name("fa"), make_name("fb"))) ||
        !lowers_float(make_binary(TokenKind::Greater, make_name("fa"),
                                  make_name("fb"))) ||
        !lowers_float(make_binary(TokenKind::GreaterEqual,
                                  make_name("fa"), make_name("fb"))))
    {
        fail("expected every float comparison to lower");
    }
    const auto bad_op = float_relation(
        lower_ctx, TokenKind::Plus, Span{}, term_for("1.5"),
        term_for("2.5"));
}

static void check_predicate_lowering_cov_70()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    auto x = ctx.int_const("x");
    lower_ctx.int_vars.emplace("x", x);
    const auto term_for = [&](const char* value)
    {
        FloatTerm term{ctx.real_val(value), ctx.real_val("0"),
                       curlee::types::TypeKind::F64, true, {}};
        return term;
    };
    const auto bad_op = float_relation(
        lower_ctx, TokenKind::Plus, Span{}, term_for("1.5"),
        term_for("2.5"));
    if (!std::holds_alternative<curlee::diag::Diagnostic>(bad_op))
    {
        fail("expected float_relation to reject a non-ordering op");
    }
}

static void check_predicate_lowering_cov_71()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    auto x = ctx.int_const("x");
    lower_ctx.int_vars.emplace("x", x);
    auto y = ctx.int_const("y");
    lower_ctx.int_vars.emplace("y", y);
    auto b = ctx.bool_const("b");
    lower_ctx.bool_vars.emplace("b", b);
    const auto message_of = [&](Pred pred)
    {
        const auto lowered =
            lower_predicate(std::move(pred), lower_ctx);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(lowered))
        {
            return std::string();
        }
        return std::get<curlee::diag::Diagnostic>(lowered).message;
    };
    if (message_of(make_binary(TokenKind::Slash, make_name("b"),
                               make_name("x")))
               .find("expects Int") == std::string::npos)
    {
        fail("expected a left-Bool division to name Int");
    }
    if (message_of(make_binary(TokenKind::Slash, make_name("x"),
                               make_name("b")))
               .find("expects Int") == std::string::npos)
    {
        fail("expected a right-Bool division to name Int");
    }
    if (message_of(make_binary(TokenKind::Star, make_name("b"),
                               make_name("x")))
               .find("expects Int") == std::string::npos)
    {
        fail("expected a left-Bool product to name Int");
    }
    if (message_of(make_binary(TokenKind::Percent, make_name("x"),
                               make_name("b")))
               .find("expects Int") == std::string::npos)
    {
        fail("expected a right-Bool remainder to name Int");
    }
}

static void check_predicate_lowering_cov_72()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    auto x = ctx.int_const("x");
    lower_ctx.int_vars.emplace("x", x);
    auto y = ctx.int_const("y");
    lower_ctx.int_vars.emplace("y", y);
    auto b = ctx.bool_const("b");
    lower_ctx.bool_vars.emplace("b", b);
    const auto scaled = lower_predicate(
        make_binary(TokenKind::Greater,
                    make_binary(TokenKind::Star,
                                make_binary(TokenKind::Slash,
                                            make_name("x"),
                                            make_int("2")),
                                make_int("3")),
                    make_int("0")),
        lower_ctx);
}

static void check_predicate_lowering_cov_73()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    auto x = ctx.int_const("x");
    lower_ctx.int_vars.emplace("x", x);
    auto y = ctx.int_const("y");
    lower_ctx.int_vars.emplace("y", y);
    auto b = ctx.bool_const("b");
    lower_ctx.bool_vars.emplace("b", b);
    const auto int_low = [&](Pred inner)
    {
        return !std::holds_alternative<curlee::diag::Diagnostic>(
            lower_predicate_int(std::move(inner), lower_ctx));
    };
    const auto scaled = lower_predicate(
        make_binary(TokenKind::Greater,
                    make_binary(TokenKind::Star,
                                make_binary(TokenKind::Slash,
                                            make_name("x"),
                                            make_int("2")),
                                make_int("3")),
                    make_int("0")),
        lower_ctx);
    if (std::holds_alternative<curlee::diag::Diagnostic>(scaled))
    {
        fail("expected a division product to lower");
    }
    if (!int_low(make_binary(TokenKind::Percent, make_int("7"),
                             make_int("2"))))
    {
        fail("expected a literal remainder to lower");
    }
    if (!int_low(make_binary(TokenKind::Percent, make_name("x"),
                             make_int("2"))))
    {
        fail("expected a symbolic remainder to lower");
    }
}

static void check_predicate_lowering_cov_74()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    auto x = ctx.int_const("x");
    lower_ctx.int_vars.emplace("x", x);
    auto y = ctx.int_const("y");
    lower_ctx.int_vars.emplace("y", y);
    auto b = ctx.bool_const("b");
    lower_ctx.bool_vars.emplace("b", b);
    const auto message_of = [&](Pred pred)
    {
        const auto lowered =
            lower_predicate(std::move(pred), lower_ctx);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(lowered))
        {
            return std::string();
        }
        return std::get<curlee::diag::Diagnostic>(lowered).message;
    };
    if (message_of(make_binary(TokenKind::Star, make_name("x"),
                               make_name("y")))
               .find("non-linear") == std::string::npos)
    {
        fail("expected a symbolic product to be rejected");
    }
}

int main()
{
    check_predicate_lowering_cov_68();
    check_predicate_lowering_cov_69();
    check_predicate_lowering_cov_70();
    check_predicate_lowering_cov_71();
    check_predicate_lowering_cov_72();
    check_predicate_lowering_cov_73();
    check_predicate_lowering_cov_74();
    std::cout << "verification_predicate_lowering_cov9_tests: all passed\n";
    return 0;
}
