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

static Pred make_call(std::string_view callee, std::vector<Pred> args)
{
    return Pred{.span = Span{},
                .node = curlee::parser::PredCall{.callee = callee,
                                                 .args = std::move(args)}};
}

static std::unique_ptr<curlee::parser::Expr>
boxed_int_expr(const char* lexeme)
{
    return std::make_unique<curlee::parser::Expr>(
        curlee::parser::Expr{.span = Span{},
                             .node = curlee::parser::IntExpr{lexeme}});
}

static curlee::parser::Expr int_expr(const char* lexeme)
{
    curlee::parser::Expr out;
    out.node = curlee::parser::IntExpr{lexeme};
    return out;
}

static void check_predicate_lowering_cov_56()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    auto a = ctx.int_const("a");
    lower_ctx.int_vars.emplace("a", a);
    GhostFnTable ghosts;
    GhostFnSig applied;
    applied.result = curlee::types::TypeKind::Int;
    applied.params.push_back(curlee::types::TypeKind::Int);
    ghosts.emplace("applied", std::move(applied));
    GhostFnSig float_result;
    float_result.result = curlee::types::TypeKind::F64;
    ghosts.emplace("floaty", std::move(float_result));
    lower_ctx.ghost_fns = &ghosts;
    const auto bad_result =
        lower_predicate(make_call("floaty", {}), lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(
            bad_result))
    {
        fail("expected a float ghost result to be rejected");
    }
    std::vector<Pred> good_args;
    good_args.push_back(make_name("a"));
    const auto uninterpreted = lower_predicate(
        make_binary(TokenKind::Greater,
                    make_call("applied", std::move(good_args)),
                    make_int("0")),
        lower_ctx);
    if (std::holds_alternative<curlee::diag::Diagnostic>(
            uninterpreted))
    {
        fail("expected an uninterpreted ghost call to lower");
    }
}

static void check_predicate_lowering_cov_57()
{
    using namespace curlee::verification;
    // Clause lowering resolves to Bool (obligation) or Int
    // (decreases), and rejects anything else by name.
    Solver solver;
    LoweringContext lower_ctx(solver.context());
    const auto obligation =
        lower_predicate_obligation(make_int("1"), lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(
            obligation))
    {
        fail("expected a non-Bool obligation to be rejected");
    }
    const auto& obligation_diag =
        std::get<curlee::diag::Diagnostic>(obligation);
    if (obligation_diag.message != "predicate must resolve to Bool")
    {
        fail("wrong diagnostic for a non-Bool obligation");
    }
    const auto good_obligation = lower_predicate_obligation(
        make_binary(TokenKind::Greater, make_int("1"),
                    make_int("0")),
        lower_ctx);
    if (std::holds_alternative<curlee::diag::Diagnostic>(
            good_obligation))
    {
        fail("expected a Bool obligation to lower");
    }
    const auto int_named = lower_predicate_int_named(
        make_bool(true), lower_ctx, "decreases");
    if (!std::holds_alternative<curlee::diag::Diagnostic>(int_named))
    {
        fail("expected a non-Int decreases clause to be rejected");
    }
    const auto& int_diag =
        std::get<curlee::diag::Diagnostic>(int_named);
    if (int_diag.message != "decreases clause must resolve to Int")
    {
        fail("wrong diagnostic for a non-Int decreases clause");
    }
    const auto good_int =
        lower_predicate_int(make_int("3"), lower_ctx);
    if (std::holds_alternative<curlee::diag::Diagnostic>(good_int))
    {
        fail("expected an Int decreases clause to lower");
    }
}

static void check_predicate_lowering_cov_58()
{
    using namespace curlee::verification;
    // total_expr_to_pred converts only total shapes: every other
    // expression kind yields nothing.
    const auto converts = [](curlee::parser::Expr node)
    {
        return total_expr_to_pred(node, {}, {}).has_value();
    };
    if (!converts(int_expr("3")))
    {
        fail("expected an int literal to convert");
    }
    {
        curlee::parser::Expr node;
        node.node = curlee::parser::BoolExpr{true};
        if (!converts(std::move(node)))
        {
            fail("expected a bool literal to convert");
        }
    }
    {
        curlee::parser::Expr node;
        node.node = curlee::parser::FloatExpr{"1.5"};
        if (converts(std::move(node)))
        {
            fail("expected a float literal not to convert");
        }
    }
    {
        curlee::parser::Expr node;
        node.node = curlee::parser::StringExpr{"\"s\""};
        if (converts(std::move(node)))
        {
            fail("expected a string literal not to convert");
        }
    }
    {
        curlee::parser::Expr node;
        node.node = curlee::parser::ScopedNameExpr{"m", "n"};
        if (converts(std::move(node)))
        {
            fail("expected a scoped name not to convert");
        }
    }
}

static void check_predicate_lowering_cov_59()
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
        node.node = curlee::parser::MemberExpr{
            .base = boxed_int_expr("1"), .member = "x"};
        if (converts(std::move(node)))
        {
            fail("expected a member access not to convert");
        }
    }
    {
        curlee::parser::Expr node;
        node.node = curlee::parser::IndexExpr{
            .base = boxed_int_expr("1"),
            .index = boxed_int_expr("0")};
        if (converts(std::move(node)))
        {
            fail("expected an index read not to convert");
        }
    }
    {
        curlee::parser::Expr node;
        node.node = curlee::parser::ArrayLiteralExpr{};
        if (converts(std::move(node)))
        {
            fail("expected an array literal not to convert");
        }
    }
    {
        curlee::parser::Expr node;
        node.node = curlee::parser::StructLiteralExpr{};
        if (converts(std::move(node)))
        {
            fail("expected a struct literal not to convert");
        }
    }
    {
        curlee::parser::Expr node;
        node.node = curlee::parser::PhysExpr{.element_kind = "U8",
                                             .lexeme = "0x10"};
        if (converts(std::move(node)))
        {
            fail("expected a phys literal not to convert");
        }
    }
}

static void check_predicate_lowering_cov_60()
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
        node.node = curlee::parser::PhysReadExpr{
            .base = boxed_int_expr("1")};
        if (converts(std::move(node)))
        {
            fail("expected a phys read not to convert");
        }
    }
    {
        curlee::parser::Expr node;
        node.node = curlee::parser::PhysWriteExpr{
            .base = boxed_int_expr("1"),
            .value = boxed_int_expr("2")};
        if (converts(std::move(node)))
        {
            fail("expected a phys write not to convert");
        }
    }
    {
        curlee::parser::Expr node;
        node.node = curlee::parser::PortIOExpr{.op = "port_inb",
                                               .port =
                                                   boxed_int_expr(
                                                       "512")};
        if (converts(std::move(node)))
        {
            fail("expected port I/O not to convert");
        }
    }
    {
        curlee::parser::Expr node;
        node.node = curlee::parser::RuntimePhysReadExpr{
            .op = "phys_read_u8", .addr = boxed_int_expr("1")};
        if (converts(std::move(node)))
        {
            fail("expected a runtime phys read not to convert");
        }
    }
}

int main()
{
    check_predicate_lowering_cov_56();
    check_predicate_lowering_cov_57();
    check_predicate_lowering_cov_58();
    check_predicate_lowering_cov_59();
    check_predicate_lowering_cov_60();
    std::cout << "verification_predicate_lowering_cov7_tests: all passed\n";
    return 0;
}
