// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage for `state(...)` predicate lowering
// (predicate_lowering.cpp): every arm, both outcomes each.
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/verification/predicate_lowering.h>
#include <curlee/verification/solver.h>
#include <iostream>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

using curlee::lexer::TokenKind;
using curlee::parser::Pred;
using curlee::parser::PredBool;
using curlee::parser::PredCall;
using curlee::parser::PredInt;
using curlee::parser::PredName;
using curlee::source::Span;

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << '\n';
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

static Pred make_call(std::string_view callee, std::vector<Pred> args)
{
    return Pred{.span = Span{},
                .node = PredCall{.callee = callee,
                                 .args = std::move(args)}};
}

static std::vector<Pred> one_pred(Pred pred)
{
    std::vector<Pred> args;
    args.push_back(std::move(pred));
    return args;
}

static Pred make_binary(TokenKind op, Pred lhs, Pred rhs)
{
    return Pred{.span = Span{},
                .node = curlee::parser::PredBinary{
                    .op = op,
                    .lhs = std::make_unique<Pred>(std::move(lhs)),
                    .rhs = std::make_unique<Pred>(std::move(rhs))}};
}

static std::string lower_message(
    curlee::verification::LoweringContext& lower_ctx, Pred pred)
{
    const auto result = curlee::verification::lower_predicate(
        std::move(pred), lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(result))
    {
        return std::string();
    }
    return std::get<curlee::diag::Diagnostic>(result).message;
}

static void expect_message(
    curlee::verification::LoweringContext& lower_ctx, Pred pred,
    const char* needle, const char* what)
{
    if (lower_message(lower_ctx, std::move(pred)).find(needle) ==
        std::string::npos)
    {
        fail(std::string("expected ") + what);
    }
}

// Wrong arity, a non-name argument and an unknown binding fail.
static void check_state_rejects()
{
    using namespace curlee::verification;
    Solver solver;
    auto& ctx = solver.context();
    LoweringContext lower_ctx(ctx);
    expect_message(lower_ctx, make_call("state", {}),
                   "expects exactly one argument",
                   "state arity to be checked");
    expect_message(lower_ctx,
                   make_call("state", one_pred(make_int("0"))),
                   "expects a binding name",
                   "state to require a binding name");
    expect_message(lower_ctx,
                   make_call("state", one_pred(make_name("nope"))),
                   "not a state-tracked binding",
                   "state to reject an unknown binding");
}

// A tracked binding lowers to its state symbol.
static void check_state_lowers()
{
    using namespace curlee::verification;
    Solver solver;
    auto& ctx = solver.context();
    LoweringContext lower_ctx(ctx);
    lower_ctx.state_vars.emplace("f", ctx.int_const("f_state"));
    const auto result = lower_predicate(
        make_binary(TokenKind::EqualEqual,
                    make_call("state", one_pred(make_name("f"))),
                    make_int("0")),
        lower_ctx);
    if (!std::holds_alternative<z3::expr>(result))
    {
        fail("expected state(f) to lower");
    }
    const auto& goal = std::get<z3::expr>(result);
    if (goal.to_string().find("f_state") == std::string::npos)
    {
        fail("expected the tracked state symbol in the goal");
    }
    z3::solver proves(ctx);
    proves.add(goal);
    if (proves.check() != z3::sat)
    {
        fail("expected the state equality to be satisfiable");
    }
}

// A non-state, non-len call falls through to the ghost gate.
static void check_other_call_falls_through()
{
    using namespace curlee::verification;
    Solver solver;
    auto& ctx = solver.context();
    LoweringContext lower_ctx(ctx);
    expect_message(lower_ctx,
                   make_call("other_fn",
                             one_pred(make_name("x"))),
                   "not supported",
                   "other calls to fall through");
}

int main()
{
    check_state_rejects();
    check_state_lowers();
    check_other_call_falls_through();
    std::cout << "predicate_state_cov_tests: all passed\n";
    return 0;
}
