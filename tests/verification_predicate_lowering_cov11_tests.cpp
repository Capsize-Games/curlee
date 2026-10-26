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

static Pred make_bool(bool value)
{
    return Pred{.span = Span{}, .node = PredBool{.value = value}};
}

static Pred make_binary(TokenKind op, Pred lhs, Pred rhs)
{
    PredBinary binary{.op = op,
                      .lhs = std::make_unique<Pred>(std::move(lhs)),
                      .rhs = std::make_unique<Pred>(std::move(rhs))};
    return Pred{.span = Span{}, .node = std::move(binary)};
}

static Pred make_group(Pred inner)
{
    PredGroup group{.inner = std::make_unique<Pred>(std::move(inner))};
    return Pred{.span = Span{}, .node = std::move(group)};
}

static Pred make_call(std::string_view callee, std::vector<Pred> args)
{
    return Pred{.span = Span{},
                .node = curlee::parser::PredCall{.callee = callee,
                                                 .args = std::move(args)}};
}

static Pred make_old(Pred inner)
{
    curlee::parser::PredOld node{
        .inner = std::make_unique<Pred>(std::move(inner))};
    return Pred{.span = Span{}, .node = std::move(node)};
}

static void check_predicate_lowering_cov_80()
{
    using namespace curlee::verification;
    // Float helpers answer per format: exactness limits, unit
    // roundoff, extrema, and absolute values.
    Solver solver;
    auto& ctx = solver.context();
    if (!float_exact_int_limit(ctx, curlee::types::TypeKind::F32)
             .is_numeral() ||
        !float_exact_int_limit(ctx, curlee::types::TypeKind::F64)
             .is_numeral())
    {
        fail("expected exact int limits to be numerals");
    }
    solver.add(float_abs(ctx.real_val("-1.5")) ==
                   ctx.real_val("1.5"));
    if (solver.check() != CheckResult::Sat ||

        !float_unit_roundoff(ctx, curlee::types::TypeKind::F32)
             .is_numeral() ||
        !float_unit_roundoff(ctx, curlee::types::TypeKind::F64)
             .is_numeral() ||
        !float_max_finite(ctx, curlee::types::TypeKind::F32)
             .is_numeral() ||
        !float_max_finite(ctx, curlee::types::TypeKind::F64)
             .is_numeral())
    {
        fail("expected float helpers to be numerals");
    }
    Solver abs_solver;
    auto& abs_ctx = abs_solver.context();
    abs_solver.add(float_abs(abs_ctx.int_val(-2)) ==
                   abs_ctx.int_val(2));
    if (abs_solver.check() != CheckResult::Sat)
    {
        fail("expected float_abs over an Int to hold");
    }
}

static void check_predicate_lowering_cov_81()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    auto x = ctx.int_const("x");
    lower_ctx.int_vars.emplace("x", x);
    lower_ctx.old_int_vars.emplace("x", x);
    const auto lowers = [&](Pred pred)
    {
        return !std::holds_alternative<curlee::diag::Diagnostic>(
            lower_predicate(std::move(pred), lower_ctx));
    };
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
    lower_ctx.result_int = ctx.int_const("result");
    std::vector<ArrayRead> reads;
    lower_ctx.array_reads = &reads;
    if (!lowers(make_group(make_binary(TokenKind::Greater,
                                       make_name("x"), make_int("0")))))
    {
        fail("expected a grouped comparison to lower");
    }
    if (message_of(make_group(make_name("missing"))) == "")
    {
        fail("expected a failing grouped name to be rejected");
    }
    if (!lowers(make_binary(TokenKind::Greater,
                            make_old(make_name("x")), make_int("0"))))
    {
        fail("expected old() to lower without result bindings");
    }
    if (lowers(make_binary(TokenKind::AndAnd, make_int("1"),
                           make_bool(true))))
    {
        fail("expected a non-Bool && guard to be rejected");
    }
    const auto decreases_bad = lower_predicate_int(
        make_name("missing"), lower_ctx);
}

static void check_predicate_lowering_cov_82()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    auto x = ctx.int_const("x");
    lower_ctx.int_vars.emplace("x", x);
    lower_ctx.old_int_vars.emplace("x", x);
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
    const auto decreases_bad = lower_predicate_int(
        make_name("missing"), lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(
            decreases_bad))
    {
        fail("expected a failing decreases clause to propagate");
    }
    if (message_of(make_int("1")) == "")
    {
        fail("expected a bare Int to miss Bool");
    }
    const auto int_obligation =
        lower_predicate_obligation(make_int("1"), lower_ctx);
}

static void check_predicate_lowering_cov_83()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    auto x = ctx.int_const("x");
    lower_ctx.int_vars.emplace("x", x);
    lower_ctx.old_int_vars.emplace("x", x);
    const auto int_obligation =
        lower_predicate_obligation(make_int("1"), lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(
            int_obligation))
    {
        fail("expected an Int obligation to be rejected");
    }
    GhostFnTable ghosts;
    GhostFnSig applied;
    applied.result = curlee::types::TypeKind::Int;
    applied.params.push_back(curlee::types::TypeKind::Int);
    ghosts.emplace("applied", std::move(applied));
    lower_ctx.ghost_fns = &ghosts;
    std::vector<Pred> call_args;
    call_args.push_back(make_name("x"));
    if (std::holds_alternative<curlee::diag::Diagnostic>(
            lower_predicate_int(make_call("applied",
                                          std::move(call_args)),
                                lower_ctx)))
    {
        fail("expected a ghost call in decreases to lower");
    }
}

int main()
{
    check_predicate_lowering_cov_80();
    check_predicate_lowering_cov_81();
    check_predicate_lowering_cov_82();
    check_predicate_lowering_cov_83();
    std::cout << "verification_predicate_lowering_cov11_tests: all passed\n";
    return 0;
}
