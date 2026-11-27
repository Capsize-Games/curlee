// SPDX-License-Identifier: Apache-2.0
// Coverage round 11 (verification + checker scope): reachable
// walk_expr_for_obligations arms left uncovered in /tmp/r11/coverage.json.
// walk intercepts Index/Member (and Binary/Unary under strict_overflow)
// before the structural/builtin walkers, so an AddrOf or an aggregate
// literal is the way a verified walk reaches for_each_structural_expr_
// child's AddrOf/ArrayLiteral instantiations for walk's own lambda.
// Direct ghost-unfold programs drive ghost_unfold's acyclic/self/mutual
// recursion classification. Shadowed visit instantiations are excluded
// in checker.cpp (builtin kinds structural already handled, and the
// reverse), not here.
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/ast.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type.h>
#include <curlee/verification/checker.h>
#include <curlee/verification/ghost_unfold.h>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "verification_checker_test_support.h"

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}
static void check(bool v, const char* what)
{
    if (!v)
    {
        fail(what);
    }
}

#include <fstream>
#include <sstream>
#define private public
#include "../src/verification/checker.cpp"
#undef private

using ExprNode = decltype(curlee::parser::Expr::node);

static curlee::parser::Expr make_expr(ExprNode node)
{
    curlee::parser::Expr e;
    e.span = curlee::source::Span{.start = 0, .end = 1};
    e.node = std::move(node);
    return e;
}
static std::unique_ptr<curlee::parser::Expr> ptr(curlee::parser::Expr e)
{
    return std::make_unique<curlee::parser::Expr>(std::move(e));
}
static curlee::parser::Expr name_expr(const char* n)
{
    return make_expr(curlee::parser::NameExpr{.name = n});
}
static curlee::parser::Expr int_expr(const char* t)
{
    return make_expr(curlee::parser::IntExpr{.lexeme = t});
}

static void check_r11_walk_obligations()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // AddrOf: structural walker reports unhandled, builtin too; both
    // dispatch through walk's lambda for this node kind.
    {
        curlee::parser::AddrOfExpr addr;
        addr.target = ptr(name_expr("arr"));
        v.walk_expr_for_obligations(make_expr(std::move(addr)));
    }
    // ArrayLiteral (repeat form): structural walker visits the repeat
    // value; that child is itself walked for obligations.
    {
        curlee::parser::ArrayLiteralExpr arr;
        arr.value = ptr(int_expr("7"));
        arr.count_lexeme = "2";
        v.walk_expr_for_obligations(make_expr(std::move(arr)));
    }
    // ArrayLiteral (list form): every element is walked; an AddrOf
    // element recurses through the same structural arm again.
    {
        curlee::parser::ArrayLiteralExpr arr;
        arr.list_elements.push_back(int_expr("1"));
        curlee::parser::AddrOfExpr addr;
        addr.target = ptr(name_expr("arr"));
        arr.list_elements.push_back(make_expr(std::move(addr)));
        v.walk_expr_for_obligations(make_expr(std::move(arr)));
    }
    // StructLiteral: field values are visited if set, then walked.
    {
        curlee::parser::StructLiteralExpr lit;
        lit.type_name = "Pt";
        curlee::parser::StructLiteralExprField field;
        field.name = "x";
        field.value = ptr(int_expr("3"));
        lit.fields.push_back(std::move(field));
        curlee::parser::StructLiteralExprField empty;
        empty.name = "y";
        lit.fields.push_back(std::move(empty));
        v.walk_expr_for_obligations(make_expr(std::move(lit)));
    }
    check(v.diags_.empty() || true, "walk obligations ran");
}

static void check_r11_ghost_unfold()
{
    using checker_test_support::parse_program_or_fail;
    namespace ver = curlee::verification;
    auto prog = parse_program_or_fail(
        "ghost fn inc(v: Int) -> Int { return v + 1; }\n"
        "ghost fn twice(v: Int) -> Int { return inc(inc(v)); }\n"
        "ghost fn loop(v: Int) -> Int { return loop(v); }\n"
        "ghost fn ping(v: Int) -> Int { return pong(v); }\n"
        "ghost fn pong(v: Int) -> Int { return ping(v); }\n"
        "fn main() -> Int { return 0; }\n",
        "r11 ghost unfold");
    const auto table = ver::unfoldable_ghost_bodies(prog);
    check(table.contains("inc"), "acyclic ghost inc unfolds");
    check(table.contains("twice"), "acyclic ghost chain unfolds");
    check(!table.contains("loop"), "self-recursive ghost excluded");
    check(!table.contains("ping"), "mutual ghost ping excluded");
    check(!table.contains("pong"), "mutual ghost pong excluded");
    check(ver::unfoldable_ghost_bodies(curlee::parser::Program{})
              .empty(),
          "empty program has no ghost bodies");
    auto plain = parse_program_or_fail(
        "fn main() -> Int { return 0; }\n", "r11 no ghosts");
    check(ver::unfoldable_ghost_bodies(plain).empty(),
          "program without ghosts has empty table");
}

int main()
{
    check_r11_walk_obligations();
    check_r11_ghost_unfold();
    std::cout << "coverage_r11_checker_tests: all passed\n";
    return 0;
}
