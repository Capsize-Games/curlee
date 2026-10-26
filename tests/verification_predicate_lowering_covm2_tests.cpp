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

static curlee::parser::Expr group_expr(curlee::parser::Expr inner)
{
    curlee::parser::Expr out;
    out.node = curlee::parser::GroupExpr{
        .inner = std::make_unique<curlee::parser::Expr>(
            std::move(inner))};
    return out;
}

static curlee::parser::Expr neg_expr(curlee::parser::Expr inner)
{
    curlee::parser::Expr out;
    out.node = curlee::parser::UnaryExpr{
        .op = TokenKind::Minus,
        .rhs = std::make_unique<curlee::parser::Expr>(
            std::move(inner))};
    return out;
}

static curlee::parser::Expr name_expr(std::string_view name)
{
    curlee::parser::Expr out;
    out.node = curlee::parser::NameExpr{name};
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

static curlee::parser::Stmt
return_stmt(curlee::parser::Expr value)
{
    curlee::parser::Stmt out;
    out.node = curlee::parser::ReturnStmt{std::move(value)};
    return out;
}

static curlee::parser::TypeName type_name(std::string_view name)
{
    curlee::parser::TypeName out;
    out.name = name;
    return out;
}

static curlee::parser::Function::Param int_param(std::string_view name)
{
    curlee::parser::Function::Param out;
    out.name = name;
    out.type = type_name("Int");
    return out;
}

static curlee::parser::Expr int_expr(const char* lexeme)
{
    curlee::parser::Expr out;
    out.node = curlee::parser::IntExpr{lexeme};
    return out;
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

static void single_add(curlee::parser::Program& program,
                       std::string_view name, curlee::parser::Expr body)
{
    using namespace curlee::verification;
    curlee::parser::Function fn = ghost_scalar(name, "Int");
    fn.body.stmts.push_back(return_stmt(std::move(body)));
    program.functions.push_back(std::move(fn));
}

static void add_hex_big(curlee::parser::Program& program)
{
    using namespace curlee::verification;
    single_add(program, "g_hex", int_expr("0x10"));
    single_add(program, "g_big", int_expr("99999999999999999999999"));
}

static void add_converting_shapes(curlee::parser::Program& program)
{
    using namespace curlee::verification;
    {
        curlee::parser::Function fn = ghost_scalar("g_plus", "Int");
        fn.params.push_back(int_param("x"));
        fn.body.stmts.push_back(return_stmt(
            binary_expr(TokenKind::Plus, name_expr("x"),
                        int_expr("1"))));
        program.functions.push_back(std::move(fn));
    }
    {
        curlee::parser::Function fn = ghost_scalar("g_star", "Int");
        fn.params.push_back(int_param("x"));
        fn.body.stmts.push_back(return_stmt(
            binary_expr(TokenKind::Star, int_expr("2"),
                        name_expr("x"))));
        program.functions.push_back(std::move(fn));
    }
    {
        curlee::parser::Function fn = ghost_scalar("g_grp", "Int");
        fn.params.push_back(int_param("x"));
        fn.body.stmts.push_back(return_stmt(
            binary_expr(TokenKind::Star,
                        group_expr(int_expr("2")),
                        name_expr("x"))));
        program.functions.push_back(std::move(fn));
    }
    {
        curlee::parser::Function fn = ghost_scalar("g_neg", "Int");
        fn.params.push_back(int_param("x"));
        fn.body.stmts.push_back(return_stmt(
            binary_expr(TokenKind::Star, neg_expr(int_expr("2")),
                        name_expr("x"))));
        program.functions.push_back(std::move(fn));
    }
}

static void add_div_shapes(curlee::parser::Program& program)
{
    using namespace curlee::verification;
    {
        curlee::parser::Function fn = ghost_scalar("g_div0", "Int");
        fn.params.push_back(int_param("x"));
        fn.body.stmts.push_back(return_stmt(
            binary_expr(TokenKind::Slash, name_expr("x"),
                        int_expr("0"))));
        program.functions.push_back(std::move(fn));
    }
    {
        curlee::parser::Function fn =
            ghost_scalar("g_divgrp", "Int");
        fn.params.push_back(int_param("x"));
        fn.body.stmts.push_back(return_stmt(
            binary_expr(TokenKind::Slash, name_expr("x"),
                        group_expr(int_expr("2")))));
        program.functions.push_back(std::move(fn));
    }
    {
        curlee::parser::Function fn = ghost_scalar("g_u8", "U8");
        curlee::parser::Function::Param param;
        param.name = "u";
        param.type = type_name("U8");
        fn.params.push_back(std::move(param));
        fn.body.stmts.push_back(return_stmt(name_expr("u")));
        program.functions.push_back(std::move(fn));
    }
}

static void build_shape_program(curlee::parser::Program& program)
{
    add_hex_big(program);
    add_converting_shapes(program);
    add_div_shapes(program);
}

static void check_ghost_converting_shapes()
{
    using namespace curlee::verification;
    curlee::parser::Program program;
    build_shape_program(program);
    const auto table = unfoldable_ghost_bodies(program);
    for (const char* kept : {"g_hex", "g_star", "g_grp", "g_neg",
                             "g_divgrp", "g_u8", "g_plus"})
    {
        if (table.find(kept) == table.end())
        {
            fail(std::string("expected ") + kept + " to unfold");
        }
    }
    for (const char* dropped : {"g_big", "g_div0"})
    {
        if (table.find(dropped) != table.end())
        {
            fail(std::string("expected ") + dropped + " not to unfold");
        }
    }
}


int main()
{
    check_ghost_converting_shapes();

    std::cout << "verification_predicate_lowering_covm2_tests: all passed\n";
    return 0;
}
