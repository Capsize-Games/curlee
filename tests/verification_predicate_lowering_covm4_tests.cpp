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

static curlee::parser::Function ghost_scalar(std::string_view name,
                                             std::string_view result)
{
    curlee::parser::Function fn;
    fn.name = name;
    fn.is_ghost = true;
    fn.return_type = type_name(result);
    return fn;
}

static void add_ref_shape(curlee::parser::Program& program)
{
    using namespace curlee::verification;
    curlee::parser::Function fn =
        ghost_scalar("r_ref", "Int");
    curlee::parser::Function::Param param;
    param.name = "a";
    param.type = type_name("Int");
    param.type.is_ref = true;
    fn.params.push_back(std::move(param));
    fn.body.stmts.push_back(return_stmt(int_expr("0")));
    program.functions.push_back(std::move(fn));
}

static void add_bare_shape(curlee::parser::Program& program)
{
    using namespace curlee::verification;
    curlee::parser::Function fn =
        ghost_scalar("r_bare", "Int");
    curlee::parser::Stmt stmt;
    stmt.node = curlee::parser::ReturnStmt{};
    fn.body.stmts.push_back(std::move(stmt));
    program.functions.push_back(std::move(fn));
}

static void add_noret_shape(curlee::parser::Program& program)
{
    using namespace curlee::verification;
    curlee::parser::Function fn;
    fn.name = "r_noret";
    fn.is_ghost = true;
    fn.body.stmts.push_back(return_stmt(int_expr("1")));
    program.functions.push_back(std::move(fn));
}

static void add_arrret_shape(curlee::parser::Program& program)
{
    using namespace curlee::verification;
    curlee::parser::Function fn =
        ghost_scalar("r_arrret", "Int");
    fn.return_type->array_len = std::string("4");
    fn.body.stmts.push_back(return_stmt(int_expr("1")));
    program.functions.push_back(std::move(fn));
}

static void add_self_shape(curlee::parser::Program& program)
{
    using namespace curlee::verification;
    curlee::parser::Function fn =
        ghost_scalar("r_self", "Int");
    fn.params.push_back(int_param("x"));
    std::vector<curlee::parser::Expr> args;
    args.push_back(name_expr("x"));
    fn.body.stmts.push_back(
        return_stmt(call_expr("r_self", std::move(args))));
    program.functions.push_back(std::move(fn));
}

static void check_ghost_scalar_shapes()
{
    using namespace curlee::verification;
    curlee::parser::Program program;
    add_ref_shape(program);
    add_bare_shape(program);
    add_noret_shape(program);
    add_arrret_shape(program);
    add_self_shape(program);
    const auto table = unfoldable_ghost_bodies(program);
    for (const char* dropped :
         {"r_ref", "r_bare", "r_noret", "r_arrret", "r_self"})
    {
        if (table.find(dropped) != table.end())
        {
            fail(std::string("expected ") + dropped +
                 " not to unfold");
        }
    }
}


int main()
{
    check_ghost_scalar_shapes();

    std::cout << "verification_predicate_lowering_covm4_tests: all passed\n";
    return 0;
}
