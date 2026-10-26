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

static curlee::parser::TypeName type_name(std::string_view name)
{
    curlee::parser::TypeName out;
    out.name = name;
    return out;
}

static curlee::parser::Expr int_expr(const char* lexeme)
{
    curlee::parser::Expr out;
    out.node = curlee::parser::IntExpr{lexeme};
    return out;
}

static curlee::parser::Expr name_expr(std::string_view name)
{
    curlee::parser::Expr out;
    out.node = curlee::parser::NameExpr{name};
    return out;
}

static curlee::parser::Function::Param int_param(std::string_view name)
{
    curlee::parser::Function::Param out;
    out.name = name;
    out.type = type_name("Int");
    return out;
}

static curlee::parser::Stmt
return_stmt(curlee::parser::Expr value)
{
    curlee::parser::Stmt out;
    out.node = curlee::parser::ReturnStmt{std::move(value)};
    return out;
}

static curlee::parser::Expr call_expr(
    std::string_view callee, std::vector<curlee::parser::Expr> args)
{
    curlee::parser::Expr out;
    out.node = curlee::parser::CallExpr{
        .callee = std::make_unique<curlee::parser::Expr>(
            name_expr(callee)),
        .args = std::move(args)};
    return out;
}

static curlee::parser::Expr binary_expr(TokenKind op,
                                        curlee::parser::Expr lhs,
                                        curlee::parser::Expr rhs)
{
    curlee::parser::BinaryExpr node;
    node.op = op;
    node.lhs = std::make_unique<curlee::parser::Expr>(std::move(lhs));
    node.rhs = std::make_unique<curlee::parser::Expr>(std::move(rhs));
    return curlee::parser::Expr{.span = Span{}, .node = std::move(node)};
}

static curlee::parser::Function ghost_scalar(std::string_view name,
                                             std::string_view result)
{
    curlee::parser::Function fn;
    fn.name = name;
    fn.is_ghost = true;
    fn.return_type = type_name(result);
    return fn;
}

static void add_diamond(curlee::parser::Program& program)
{
    using namespace curlee::verification;
    curlee::parser::Function leaf =
        ghost_scalar("r_e", "Int");
    leaf.params.push_back(int_param("x"));
    leaf.body.stmts.push_back(
        return_stmt(name_expr("x")));
    program.functions.push_back(std::move(leaf));
    const auto calls_d = [&](std::string_view name)
    {
        curlee::parser::Function fn =
            ghost_scalar(name, "Int");
        fn.params.push_back(int_param("x"));
        std::vector<curlee::parser::Expr> args;
        args.push_back(name_expr("x"));
        fn.body.stmts.push_back(
            return_stmt(call_expr("r_e", std::move(args))));
        program.functions.push_back(std::move(fn));
    };
    calls_d("r_b");
    calls_d("r_c");
    curlee::parser::Function top =
        ghost_scalar("r_a", "Int");
    top.params.push_back(int_param("x"));
    std::vector<curlee::parser::Expr> left_args;
    left_args.push_back(name_expr("x"));
    std::vector<curlee::parser::Expr> right_args;
    right_args.push_back(name_expr("x"));
    top.body.stmts.push_back(return_stmt(binary_expr(
        TokenKind::Plus,
        call_expr("r_b", std::move(left_args)),
        call_expr("r_c", std::move(right_args)))));
    program.functions.push_back(std::move(top));
}

static void check_ghost_diamond_unfolds()
{
    using namespace curlee::verification;
    curlee::parser::Program program;
    add_diamond(program);
    const auto table = unfoldable_ghost_bodies(program);
    for (const char* kept : {"r_a", "r_b", "r_c", "r_e"})
    {
        if (table.find(kept) == table.end())
        {
            fail(std::string("expected ") + kept + " to unfold");
        }
    }
    {
        const auto empty_table =
            unfoldable_ghost_bodies(curlee::parser::Program{});
        if (!empty_table.empty())
        {
            fail("expected nothing to unfold with no functions");
        }
    }
}


int main()
{
    check_ghost_diamond_unfolds();

    std::cout << "verification_predicate_lowering_covm5_tests: all passed\n";
    return 0;
}
