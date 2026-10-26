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

static Pred make_name(std::string_view name)
{
    return Pred{.span = Span{}, .node = PredName{.name = name}};
}

static Pred make_int(std::string_view lexeme)
{
    return Pred{.span = Span{},
                    .node = PredInt{.lexeme = std::string(lexeme)}};
}

static Pred make_bool(bool value)
{
    return Pred{.span = Span{}, .node = PredBool{.value = value}};
}

static Pred make_call(std::string_view callee, std::vector<Pred> args)
{
    return Pred{.span = Span{},
                .node = curlee::parser::PredCall{.callee = callee,
                                                 .args = std::move(args)}};
}

static void check_ghost_bool_arg()
{
    using namespace curlee::verification;
    Solver solver;
    auto& ctx = solver.context();
    LoweringContext lower_ctx(ctx);
    auto a = ctx.int_const("a");
    lower_ctx.int_vars.emplace("a", a);
    auto b = ctx.bool_const("b");
    lower_ctx.bool_vars.emplace("b", b);
    GhostFnTable ghosts;
    GhostFnSig want_bool;
    want_bool.result = curlee::types::TypeKind::Int;
    want_bool.params.push_back(curlee::types::TypeKind::Bool);
    ghosts.emplace("want_bool", std::move(want_bool));
    GhostFnSig unfold_int;
    unfold_int.result = curlee::types::TypeKind::Int;
    unfold_int.params.push_back(curlee::types::TypeKind::Int);
    unfold_int.param_names.push_back("n");
    unfold_int.body = std::make_shared<const Pred>(
        make_binary(TokenKind::Plus, make_name("n"), make_int("1")));
    ghosts.emplace("unfold_int", std::move(unfold_int));
    GhostFnSig unfold_bool;
    unfold_bool.result = curlee::types::TypeKind::Bool;
    unfold_bool.params.push_back(curlee::types::TypeKind::Bool);
    unfold_bool.param_names.push_back("p");
    unfold_bool.body = std::make_shared<const Pred>(
        make_binary(TokenKind::AndAnd, make_name("p"),
                    make_bool(true)));
    ghosts.emplace("unfold_bool", std::move(unfold_bool));
    GhostFnSig bool_app;
    bool_app.result = curlee::types::TypeKind::Bool;
    ghosts.emplace("bool_app", std::move(bool_app));
    lower_ctx.ghost_fns = &ghosts;
    std::vector<Pred> bool_args;
    bool_args.push_back(make_name("b"));
    if (std::holds_alternative<curlee::diag::Diagnostic>(
            lower_predicate(
                make_binary(TokenKind::Greater,
                            make_call("want_bool",
                                      std::move(bool_args)),
                            make_int("0")),
                lower_ctx)))
    {
        fail("expected a Bool ghost argument to lower");
    }
    std::vector<Pred> failing_args;
    failing_args.push_back(make_name("missing"));
    const auto failing = lower_predicate(
        make_call("want_bool", std::move(failing_args)), lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(failing) ||
        std::get<curlee::diag::Diagnostic>(failing).message.find(
            "unknown predicate name") == std::string::npos)
    {
        fail("expected a failing ghost argument to propagate");
    }
}

static void check_ghost_unfold_calls()
{
    using namespace curlee::verification;
    Solver solver;
    auto& ctx = solver.context();
    LoweringContext lower_ctx(ctx);
    auto a = ctx.int_const("a");
    lower_ctx.int_vars.emplace("a", a);
    auto b = ctx.bool_const("b");
    lower_ctx.bool_vars.emplace("b", b);
    GhostFnTable ghosts;
    GhostFnSig unfold_int;
    unfold_int.result = curlee::types::TypeKind::Int;
    unfold_int.params.push_back(curlee::types::TypeKind::Int);
    unfold_int.param_names.push_back("n");
    unfold_int.body = std::make_shared<const Pred>(
        make_binary(TokenKind::Plus, make_name("n"), make_int("1")));
    ghosts.emplace("unfold_int", std::move(unfold_int));
    GhostFnSig unfold_bool;
    unfold_bool.result = curlee::types::TypeKind::Bool;
    unfold_bool.params.push_back(curlee::types::TypeKind::Bool);
    unfold_bool.param_names.push_back("p");
    unfold_bool.body = std::make_shared<const Pred>(
        make_binary(TokenKind::AndAnd, make_name("p"),
                    make_bool(true)));
    ghosts.emplace("unfold_bool", std::move(unfold_bool));
    GhostFnSig bool_app;
    bool_app.result = curlee::types::TypeKind::Bool;
    ghosts.emplace("bool_app", std::move(bool_app));
    lower_ctx.ghost_fns = &ghosts;
    std::vector<Pred> unfold_args;
    unfold_args.push_back(make_name("a"));
    const auto unfolded = lower_predicate(
        make_binary(TokenKind::Greater,
                    make_call("unfold_int", std::move(unfold_args)),
                    make_int("0")),
        lower_ctx);
    if (std::holds_alternative<curlee::diag::Diagnostic>(unfolded))
    {
        fail("expected an unfolded Int ghost call to lower");
    }
    std::vector<Pred> unfold_bool_args;
    unfold_bool_args.push_back(make_name("b"));
    if (std::holds_alternative<curlee::diag::Diagnostic>(
            lower_predicate(make_call("unfold_bool",
                                      std::move(unfold_bool_args)),
                            lower_ctx)))
    {
        fail("expected an unfolded Bool ghost call to lower");
    }
    if (std::holds_alternative<curlee::diag::Diagnostic>(
            lower_predicate(make_call("bool_app", {}), lower_ctx)))
    {
        fail("expected an uninterpreted Bool ghost call to lower");
    }
}

static void check_ghost_bad_unfolds()
{
    using namespace curlee::verification;
    Solver solver;
    auto& ctx = solver.context();
    LoweringContext lower_ctx(ctx);
    GhostFnTable ghosts;
    GhostFnSig bad_body;
    bad_body.result = curlee::types::TypeKind::Int;
    bad_body.body = std::make_shared<const Pred>(
        make_name("missing"));
    ghosts.emplace("bad_body", std::move(bad_body));
    GhostFnSig wrong_result;
    wrong_result.result = curlee::types::TypeKind::Int;
    wrong_result.body = std::make_shared<const Pred>(
        make_bool(true));
    ghosts.emplace("wrong_result", std::move(wrong_result));
    lower_ctx.ghost_fns = &ghosts;
    const auto bad_unfold = lower_predicate(
        make_call("bad_body", {}), lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(
            bad_unfold) ||
        std::get<curlee::diag::Diagnostic>(bad_unfold).message.find(
            "in ghost function 'bad_body'") == std::string::npos)
    {
        fail("expected a failing unfold to name its ghost");
    }
    const auto bad_type = lower_predicate(
        make_call("wrong_result", {}), lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(
            bad_type) ||
        std::get<curlee::diag::Diagnostic>(bad_type).message.find(
            "does not return Int") == std::string::npos)
    {
        fail("expected a mistyped unfold to be rejected");
    }
}


int main()
{
    check_ghost_bool_arg();
    check_ghost_unfold_calls();
    check_ghost_bad_unfolds();

    std::cout << "verification_predicate_lowering_covm8_tests: all passed\n";
    return 0;
}
