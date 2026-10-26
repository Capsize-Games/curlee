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

static curlee::parser::Expr binary_expr(TokenKind op,
                                        curlee::parser::Expr lhs,
                                        curlee::parser::Expr rhs)
{
    curlee::parser::Expr out;
    out.node = curlee::parser::BinaryExpr{
        .op = op,
        .lhs = std::make_unique<curlee::parser::Expr>(std::move(lhs)),
        .rhs = std::make_unique<curlee::parser::Expr>(std::move(rhs))};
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

static curlee::parser::Function ghost_scalar(std::string_view name,
                                             std::string_view result)
{
    curlee::parser::Function fn;
    fn.name = name;
    fn.is_ghost = true;
    fn.return_type = type_name(result);
    return fn;
}

static void add_cycle_pair(curlee::parser::Program& program)
{
    using namespace curlee::verification;
    std::vector<curlee::parser::Expr> args;
    args.push_back(name_expr("x"));
    curlee::parser::Function first = ghost_scalar("cycle_a", "Int");
    first.params.push_back(int_param("x"));
    first.body.stmts.push_back(
        return_stmt(call_expr("cycle_b", std::move(args))));
    program.functions.push_back(std::move(first));
    std::vector<curlee::parser::Expr> back;
    back.push_back(name_expr("x"));
    curlee::parser::Function second = ghost_scalar("cycle_b", "Int");
    second.params.push_back(int_param("x"));
    second.body.stmts.push_back(
        return_stmt(call_expr("cycle_a", std::move(back))));
    program.functions.push_back(std::move(second));
}

static void add_plain_caller(curlee::parser::Program& program)
{
    using namespace curlee::verification;
    std::vector<curlee::parser::Expr> args;
    args.push_back(name_expr("x"));
    curlee::parser::Function caller = ghost_scalar("plain_a", "Int");
    caller.params.push_back(int_param("x"));
    caller.body.stmts.push_back(
        return_stmt(call_expr("helper_b", std::move(args))));
    program.functions.push_back(std::move(caller));
    curlee::parser::Function callee = ghost_scalar("helper_b", "Int");
    callee.params.push_back(int_param("x"));
    callee.requires_clauses.push_back(make_bool(true));
    callee.body.stmts.push_back(return_stmt(name_expr("x")));
    program.functions.push_back(std::move(callee));
}

static void check_ghost_cycle_pair()
{
    using namespace curlee::verification;
    curlee::parser::Program program;
    add_cycle_pair(program);
    add_plain_caller(program);
    const auto table = unfoldable_ghost_bodies(program);
    if (table.find("plain_a") == table.end())
    {
        fail("expected plain_a to unfold");
    }
    for (const char* dropped : {"cycle_a", "cycle_b", "helper_b"})
    {
        if (table.find(dropped) != table.end())
        {
            fail(std::string("expected ") + dropped + " not to unfold");
        }
    }
}

int main()
{
    check_ghost_cycle_pair();
    std::cout << "verification_predicate_lowering_covm1_tests: all passed\n";
    return 0;
}
