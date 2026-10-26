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

static Pred make_bool(bool value)
{
    return Pred{.span = Span{}, .node = PredBool{.value = value}};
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

static curlee::parser::TypeName type_name(std::string_view name)
{
    curlee::parser::TypeName out;
    out.name = name;
    return out;
}

static curlee::parser::Stmt
return_stmt(curlee::parser::Expr value)
{
    curlee::parser::Stmt out;
    out.node = curlee::parser::ReturnStmt{std::move(value)};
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

static void add_rejected_params(curlee::parser::Program& program)
{
    using namespace curlee::verification;
    {
        curlee::parser::Function arr =
            ghost_scalar("e_arr", "Int");
        curlee::parser::Function::Param param;
        param.name = "a";
        param.type = type_name("Int");
        param.type.array_len = std::string("4");
        arr.params.push_back(std::move(param));
        arr.body.stmts.push_back(return_stmt(int_expr("0")));
        program.functions.push_back(std::move(arr));
        curlee::parser::Function nope =
            ghost_scalar("e_nope", "Int");
        curlee::parser::Function::Param bad_param;
        bad_param.name = "n";
        bad_param.type = type_name("Nope");
        nope.params.push_back(std::move(bad_param));
        nope.body.stmts.push_back(return_stmt(int_expr("0")));
        program.functions.push_back(std::move(nope));
        curlee::parser::Function refined =
            ghost_scalar("e_refine", "Int");
        curlee::parser::Function::Param fine = int_param("x");
        fine.refinement = make_bool(true);
        refined.params.push_back(std::move(fine));
        refined.body.stmts.push_back(
            return_stmt(name_expr("x")));
        program.functions.push_back(std::move(refined));
    }
}

static void add_rejected_fns(curlee::parser::Program& program)
{
    using namespace curlee::verification;
    {
        curlee::parser::Function plain;
        plain.name = "plain_fn";
        plain.return_type = type_name("Int");
        plain.body.stmts.push_back(
            return_stmt(int_expr("1")));
        program.functions.push_back(std::move(plain));
        curlee::parser::Function ext =
            ghost_scalar("ext_ghost", "Int");
        ext.is_extern = true;
        ext.body.stmts.push_back(return_stmt(int_expr("1")));
        program.functions.push_back(std::move(ext));
        curlee::parser::Function lets =
            ghost_scalar("k_lets", "Int");
        curlee::parser::GhostLetStmt snapshot;
        snapshot.name = "g";
        snapshot.value = int_expr("1");
        lets.ghost_lets.push_back(std::move(snapshot));
        lets.body.stmts.push_back(return_stmt(int_expr("1")));
        program.functions.push_back(std::move(lets));
    }
}

static void add_rejected_bodies(curlee::parser::Program& program)
{
    using namespace curlee::verification;
    {
        curlee::parser::Function twice =
            ghost_scalar("two_stmts", "Int");
        twice.body.stmts.push_back(return_stmt(int_expr("1")));
        twice.body.stmts.push_back(return_stmt(int_expr("2")));
        program.functions.push_back(std::move(twice));
        curlee::parser::Function silent =
            ghost_scalar("no_return", "Int");
        curlee::parser::Stmt stmt;
        stmt.node = curlee::parser::ExprStmt{name_expr("x")};
        silent.body.stmts.push_back(std::move(stmt));
        program.functions.push_back(std::move(silent));
        program.functions.push_back(ghost_scalar("empty_body",
                                                 "Int"));
        curlee::parser::Function no_type;
        no_type.name = "no_type";
        no_type.is_ghost = true;
        no_type.body.stmts.push_back(
            return_stmt(int_expr("1")));
        program.functions.push_back(std::move(no_type));
    }
}

static void check_ghost_rejected_shapes()
{
    using namespace curlee::verification;
    curlee::parser::Program program;
    add_rejected_params(program);
    add_rejected_fns(program);
    add_rejected_bodies(program);
    const auto table = unfoldable_ghost_bodies(program);
    for (const char* dropped :
         {"e_arr", "e_nope", "e_refine", "plain_fn", "ext_ghost",
          "k_lets", "two_stmts", "no_return", "empty_body",
          "no_type"})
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
    check_ghost_rejected_shapes();

    std::cout << "verification_predicate_lowering_covm3_tests: all passed\n";
    return 0;
}
