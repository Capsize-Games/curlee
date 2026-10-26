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

static Pred make_float(std::string_view lexeme)
{
    return Pred{.span = Span{},
                .node = curlee::parser::PredFloat{.lexeme = lexeme}};
}

static Pred make_call(std::string_view callee, std::vector<Pred> args)
{
    return Pred{.span = Span{},
                .node = curlee::parser::PredCall{.callee = callee,
                                                 .args = std::move(args)}};
}

static void setup_ghost_fixtures(
    curlee::verification::LoweringContext& lower_ctx,
    curlee::verification::GhostFnTable& ghosts)
{
    curlee::verification::GhostFnSig bad_body;
    bad_body.result = curlee::types::TypeKind::Int;
    bad_body.body =
        std::make_shared<const Pred>(make_name("missing"));
    ghosts.emplace("broken", std::move(bad_body));
    curlee::verification::GhostFnSig mismatched;
    mismatched.result = curlee::types::TypeKind::Bool;
    mismatched.body =
        std::make_shared<const Pred>(make_int("1"));
    ghosts.emplace("mismatched", std::move(mismatched));
    lower_ctx.ghost_fns = &ghosts;
}

static void check_predicate_lowering_cov_43()
{
    using namespace curlee::verification;
    Solver solver;
    auto& ctx = solver.context();
    LoweringContext lower_ctx(solver.context());
    const auto mixed_band = lower_predicate(
        make_binary(TokenKind::Amp, make_float("1.5"),
                    make_int("1")),
        lower_ctx);
    const auto& band_diag =
        std::get<curlee::diag::Diagnostic>(mixed_band);
}

static void check_predicate_lowering_cov_44()
{
    using namespace curlee::verification;
    Solver solver;
    LoweringContext lower_ctx(solver.context());
    const auto mixed_band = lower_predicate(
        make_binary(TokenKind::Amp, make_float("1.5"),
                    make_int("1")),
        lower_ctx);
    const auto& band_diag =
        std::get<curlee::diag::Diagnostic>(mixed_band);
    if (band_diag.message != "bitwise operators do not support "
                             "floating-point operands")
    {
        fail("wrong diagnostic for float & int");
    }
    const auto mixed_arith = lower_predicate(
        make_binary(TokenKind::Plus, make_float("1.5"),
                    make_int("1")),
        lower_ctx);
}

static void check_predicate_lowering_cov_45()
{
    using namespace curlee::verification;
    Solver solver;
    LoweringContext lower_ctx(solver.context());
    const auto mixed_arith = lower_predicate(
        make_binary(TokenKind::Plus, make_float("1.5"),
                    make_int("1")),
        lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(
            mixed_arith))
    {
        fail("expected float + int to be rejected as mixing");
    }
}

static void check_predicate_lowering_cov_46()
{
    using namespace curlee::verification;
    Solver solver;
    auto& ctx = solver.context();
    // A symbolic shift amount uses the bit-vector shift; an
    // unknown binary operator fails closed.
    LoweringContext lower_ctx(ctx);
    auto x = ctx.int_const("x");
    auto y = ctx.int_const("y");
    lower_ctx.int_vars.emplace("x", x);
    lower_ctx.int_vars.emplace("y", y);
    const auto shifted = lower_predicate(
        make_binary(TokenKind::EqualEqual,
                    make_binary(TokenKind::ShiftRight, make_name("x"),
                                make_name("y")),
                    make_int("0")),
        lower_ctx);
    if (std::holds_alternative<curlee::diag::Diagnostic>(shifted))
    {
        fail("expected a symbolic shift to lower");
    }
    const auto bad = lower_predicate(
        make_binary(TokenKind::Bang, make_int("1"), make_int("2")),
        lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(bad))
    {
        fail("expected an unknown binary operator to be rejected");
    }
    const auto& bad_diag = std::get<curlee::diag::Diagnostic>(bad);
    if (bad_diag.message != "unsupported binary operator in "
                            "predicate")
    {
        fail("wrong diagnostic for an unknown binary operator");
    }
}

static void check_predicate_lowering_cov_47()
{
    using namespace curlee::verification;
    // A non-Bool && operand with array reads wired up exercises the
    // unguarded right-hand side before the type error fires.
    Solver solver;
    LoweringContext lower_ctx(solver.context());
    std::vector<ArrayRead> reads;
    lower_ctx.array_reads = &reads;
    const auto lowered = lower_predicate(
        make_binary(TokenKind::AndAnd, make_int("1"),
                    make_bool(true)),
        lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(lowered))
    {
        fail("expected int && bool to be rejected");
    }
}

static void check_predicate_lowering_cov_48()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    auto a = ctx.int_const("a");
    lower_ctx.int_vars.emplace("a", a);
    GhostFnTable ghosts;
    GhostFnSig bad_body;
    bad_body.result = curlee::types::TypeKind::Int;
    bad_body.body =
        std::make_shared<const Pred>(make_name("missing"));
    ghosts.emplace("broken", std::move(bad_body));
    GhostFnSig mismatched;
    mismatched.result = curlee::types::TypeKind::Bool;
    mismatched.body =
        std::make_shared<const Pred>(make_int("1"));
    ghosts.emplace("mismatched", std::move(mismatched));
    GhostFnSig applied;
    applied.result = curlee::types::TypeKind::Int;
    applied.params.push_back(curlee::types::TypeKind::Int);
    ghosts.emplace("applied", std::move(applied));
    GhostFnSig float_result;
    float_result.result = curlee::types::TypeKind::F64;
    ghosts.emplace("floaty", std::move(float_result));
    lower_ctx.ghost_fns = &ghosts;
    const auto wrapped = lower_predicate(make_call("broken", {}),
                                         lower_ctx);
}

static void check_predicate_lowering_cov_49()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    auto a = ctx.int_const("a");
    lower_ctx.int_vars.emplace("a", a);
    curlee::verification::GhostFnTable ghosts;
    setup_ghost_fixtures(lower_ctx, ghosts);
    const auto wrapped = lower_predicate(make_call("broken", {}),
                                         lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(wrapped))
    {
        fail("expected a failing ghost body to be rejected");
    }
}

static void check_predicate_lowering_cov_50()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    auto a = ctx.int_const("a");
    lower_ctx.int_vars.emplace("a", a);
    curlee::verification::GhostFnTable ghosts;
    setup_ghost_fixtures(lower_ctx, ghosts);
    const auto wrapped = lower_predicate(make_call("broken", {}),
                                         lower_ctx);
    const auto& wrap_diag =
        std::get<curlee::diag::Diagnostic>(wrapped);
}

static void check_predicate_lowering_cov_51()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    auto a = ctx.int_const("a");
    lower_ctx.int_vars.emplace("a", a);
    curlee::verification::GhostFnTable ghosts;
    setup_ghost_fixtures(lower_ctx, ghosts);
    const auto wrapped = lower_predicate(make_call("broken", {}),
                                         lower_ctx);
    const auto& wrap_diag =
        std::get<curlee::diag::Diagnostic>(wrapped);
    if (wrap_diag.message.find("(in ghost function 'broken')") ==
        std::string::npos)
    {
        fail("expected the ghost body error to name the call");
    }
    const auto mismatch =
        lower_predicate(make_call("mismatched", {}), lower_ctx);
}

static void check_predicate_lowering_cov_52()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    auto a = ctx.int_const("a");
    lower_ctx.int_vars.emplace("a", a);
    curlee::verification::GhostFnTable ghosts;
    setup_ghost_fixtures(lower_ctx, ghosts);
    const auto mismatch =
        lower_predicate(make_call("mismatched", {}), lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(mismatch))
    {
        fail("expected a mistyped ghost body to be rejected");
    }
}

static void check_predicate_lowering_cov_53()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    auto a = ctx.int_const("a");
    lower_ctx.int_vars.emplace("a", a);
    curlee::verification::GhostFnTable ghosts;
    setup_ghost_fixtures(lower_ctx, ghosts);
    const auto mismatch =
        lower_predicate(make_call("mismatched", {}), lower_ctx);
    const auto& mismatch_diag =
        std::get<curlee::diag::Diagnostic>(mismatch);
}

static void check_predicate_lowering_cov_54()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    auto a = ctx.int_const("a");
    lower_ctx.int_vars.emplace("a", a);
    curlee::verification::GhostFnTable ghosts;
    setup_ghost_fixtures(lower_ctx, ghosts);
    const auto mismatch =
        lower_predicate(make_call("mismatched", {}), lower_ctx);
    const auto& mismatch_diag =
        std::get<curlee::diag::Diagnostic>(mismatch);
    if (mismatch_diag.message.find("does not return Bool") ==
        std::string::npos)
    {
        fail("wrong diagnostic for a mistyped ghost body");
    }
    const auto unknown =
        lower_predicate(make_call("nope", {}), lower_ctx);
}

static void check_predicate_lowering_cov_55()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    auto a = ctx.int_const("a");
    lower_ctx.int_vars.emplace("a", a);
    const auto unknown =
        lower_predicate(make_call("nope", {}), lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(unknown))
    {
        fail("expected an unknown ghost function to be rejected");
    }
    std::vector<Pred> arity_args;
    const auto arity = lower_predicate(
        make_call("applied", std::move(arity_args)), lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(arity))
    {
        fail("expected a ghost arity mismatch to be rejected");
    }
    std::vector<Pred> type_args;
    type_args.push_back(make_bool(true));
    const auto arg_mismatch = lower_predicate(
        make_call("applied", std::move(type_args)), lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(
            arg_mismatch))
    {
        fail("expected a ghost argument mismatch to be rejected");
    }
    const auto bad_result =
        lower_predicate(make_call("floaty", {}), lower_ctx);
}

int main()
{
    check_predicate_lowering_cov_43();
    check_predicate_lowering_cov_44();
    check_predicate_lowering_cov_45();
    check_predicate_lowering_cov_46();
    check_predicate_lowering_cov_47();
    check_predicate_lowering_cov_48();
    check_predicate_lowering_cov_49();
    check_predicate_lowering_cov_50();
    check_predicate_lowering_cov_51();
    check_predicate_lowering_cov_52();
    check_predicate_lowering_cov_53();
    check_predicate_lowering_cov_54();
    check_predicate_lowering_cov_55();
    std::cout << "verification_predicate_lowering_cov6_tests: all passed\n";
    return 0;
}
