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

static std::unique_ptr<curlee::parser::Expr>
boxed_int_expr(const char* lexeme)
{
    return std::make_unique<curlee::parser::Expr>(
        curlee::parser::Expr{.span = Span{},
                             .node = curlee::parser::IntExpr{lexeme}});
}

static curlee::parser::Expr name_expr(std::string_view name)
{
    curlee::parser::Expr out;
    out.node = curlee::parser::NameExpr{name};
    return out;
}

static void check_predicate_lowering_cov_61()
{
    using namespace curlee::verification;
    // total_expr_to_pred converts only total shapes: every other
    // expression kind yields nothing.
    const auto converts = [](curlee::parser::Expr node)
    {
        return total_expr_to_pred(node, {}, {}).has_value();
    };
    {
        curlee::parser::Expr node;
        node.node = curlee::parser::RuntimePhysWriteExpr{
            .op = "phys_write_u8",
            .addr = boxed_int_expr("1"),
            .value = boxed_int_expr("2")};
        if (converts(std::move(node)))
        {
            fail("expected a runtime phys write not to convert");
        }
    }
    {
        curlee::parser::Expr node;
        node.node = curlee::parser::AddrOfExpr{
            .target = boxed_int_expr("1")};
        if (converts(std::move(node)))
        {
            fail("expected addr_of not to convert");
        }
    }
    {
        curlee::parser::Expr node;
        node.node = curlee::parser::RefArgExpr{.name = "x"};
        if (converts(std::move(node)))
        {
            fail("expected a ref argument not to convert");
        }
    }
}

static void check_predicate_lowering_cov_62()
{
    using namespace curlee::verification;
    {
        // A ghost call whose argument cannot convert converts
        // nothing: every argument must convert or the call fails.
        curlee::parser::Expr callee = name_expr("g");
        curlee::parser::Expr bad_arg;
        bad_arg.node = curlee::parser::StringExpr{"\"s\""};
        std::vector<curlee::parser::Expr> args;
        args.push_back(std::move(bad_arg));
        curlee::parser::Expr node;
        node.node = curlee::parser::CallExpr{
            .callee = std::make_unique<curlee::parser::Expr>(
                std::move(callee)),
            .args = std::move(args)};
        NameSet ghosts{"g"};
        if (total_expr_to_pred(node, {}, ghosts).has_value())
        {
            fail("expected a call with a bad argument not to "
                 "convert");
        }
    }
}

static void check_predicate_lowering_cov_63()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    auto x = ctx.int_const("x");
    lower_ctx.int_vars.emplace("x", x);
    auto y = ctx.int_const("y");
    lower_ctx.int_vars.emplace("y", y);
    const auto lowers_int = [&](Pred inner)
    {
        return !std::holds_alternative<curlee::diag::Diagnostic>(
            lower_predicate(
                make_binary(TokenKind::EqualEqual, std::move(inner),
                            make_int("0")),
                lower_ctx));
    };
    if (!lowers_int(make_binary(TokenKind::Amp, make_name("x"),
                                make_int("3"))))
    {
        fail("expected & to lower");
    }
    if (!lowers_int(make_binary(TokenKind::Pipe, make_name("x"),
                                make_int("3"))))
    {
        fail("expected | to lower");
    }
    if (!lowers_int(make_binary(TokenKind::Caret, make_name("x"),
                                make_int("3"))))
    {
        fail("expected ^ to lower");
    }
    if (!lowers_int(make_binary(TokenKind::ShiftLeft, make_name("x"),
                                make_int("2"))))
    {
        fail("expected << to lower");
    }
    if (!lowers_int(make_binary(TokenKind::ShiftRight, make_name("x"),
                                make_int("1"))))
    {
        fail("expected a constant >> to lower");
    }
    if (!lowers_int(make_binary(TokenKind::ShiftRight, make_name("x"),
                                make_int("64"))))
    {
        fail("expected a huge >> amount to use bit-vectors");
    }
    if (!lowers_int(make_binary(TokenKind::ShiftRight, make_name("x"),
                                make_name("y"))))
    {
        fail("expected a symbolic >> amount to lower");
    }
}

static void check_predicate_lowering_cov_64()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    auto x = ctx.int_const("x");
    lower_ctx.int_vars.emplace("x", x);
    auto y = ctx.int_const("y");
    lower_ctx.int_vars.emplace("y", y);
    const auto lowers_int = [&](Pred inner)
    {
        return !std::holds_alternative<curlee::diag::Diagnostic>(
            lower_predicate(
                make_binary(TokenKind::EqualEqual, std::move(inner),
                            make_int("0")),
                lower_ctx));
    };
    if (!lowers_int(make_binary(TokenKind::ShiftRight, make_name("x"),
                                make_binary(TokenKind::Minus,
                                            make_int("0"),
                                            make_int("1")))))
    {
        fail("expected a negative >> amount to use the bit-vector");
    }
    const auto shifted = lower_predicate(
        make_binary(TokenKind::EqualEqual,
                    make_binary(TokenKind::ShiftRight, make_int("8"),
                                make_int("1")),
                    make_int("4")),
        lower_ctx);
}

static void check_predicate_lowering_cov_65()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    auto x = ctx.int_const("x");
    lower_ctx.int_vars.emplace("x", x);
    auto y = ctx.int_const("y");
    lower_ctx.int_vars.emplace("y", y);
    const auto shifted = lower_predicate(
        make_binary(TokenKind::EqualEqual,
                    make_binary(TokenKind::ShiftRight, make_int("8"),
                                make_int("1")),
                    make_int("4")),
        lower_ctx);
    if (std::holds_alternative<curlee::diag::Diagnostic>(shifted))
    {
        fail("expected 8 >> 1 == 4 to lower");
    }
}

static void check_predicate_lowering_cov_66()
{
    using namespace curlee::verification;
    Solver solver;
    auto& ctx = solver.context();
    LoweringContext lower_ctx(ctx);
    auto x = ctx.int_const("x");
    lower_ctx.int_vars.emplace("x", x);
    auto y = ctx.int_const("y");
    lower_ctx.int_vars.emplace("y", y);
    const auto shifted = lower_predicate(
        make_binary(TokenKind::EqualEqual,
                    make_binary(TokenKind::ShiftRight, make_int("8"),
                                make_int("1")),
                    make_int("4")),
        lower_ctx);
    solver.add(std::get<z3::expr>(shifted));
    if (solver.check() != CheckResult::Sat)
    {
        fail("expected 8 >> 1 == 4 to hold");
    }
}

static void check_predicate_lowering_cov_67()
{
    using namespace curlee::verification;
    // constant_shift_right answers every amount shape directly,
    // and trunc_div/trunc_rem match C++ truncation toward zero.
    Solver solver;
    auto& ctx = solver.context();
    auto v = ctx.int_const("v");
    auto w = ctx.int_const("w");
    const auto truncates = [&](const z3::expr& got, int want,
                               const char* what)
    {
        solver.push();
        solver.add(got == ctx.int_val(want));
        const bool holds = solver.check() == CheckResult::Sat;
        solver.pop();
        if (!holds)
        {
            fail(std::string("wrong ") + what);
        }
    };
    if (!constant_shift_right(v, ctx.int_val(1)).has_value())
    {
        fail("expected a small shift amount to fold");
    }
    if (constant_shift_right(v, ctx.int_val(64)).has_value())
    {
        fail("expected a huge shift amount not to fold");
    }
    if (constant_shift_right(v, ctx.int_val(-1)).has_value())
    {
        fail("expected a negative shift amount not to fold");
    }
    if (constant_shift_right(v, w).has_value())
    {
        fail("expected a symbolic shift amount not to fold");
    }
    truncates(trunc_div(ctx.int_val(7), ctx.int_val(2)), 3, "7/2");
    truncates(trunc_div(ctx.int_val(-7), ctx.int_val(2)), -3, "-7/2");
    truncates(trunc_div(ctx.int_val(7), ctx.int_val(-2)), -3, "7/-2");
    truncates(trunc_div(ctx.int_val(-7), ctx.int_val(-2)), 3, "-7/-2");
    truncates(trunc_rem(ctx.int_val(7), ctx.int_val(2)), 1, "7%2");
    truncates(trunc_rem(ctx.int_val(-7), ctx.int_val(2)), -1, "-7%2");
}

int main()
{
    check_predicate_lowering_cov_61();
    check_predicate_lowering_cov_62();
    check_predicate_lowering_cov_63();
    check_predicate_lowering_cov_64();
    check_predicate_lowering_cov_65();
    check_predicate_lowering_cov_66();
    check_predicate_lowering_cov_67();
    std::cout << "verification_predicate_lowering_cov8_tests: all passed\n";
    return 0;
}
