// SPDX-License-Identifier: Apache-2.0
// Coverage round 12 (checker scope): the remaining never-called
// functions in src/verification/checker.cpp. Sixteen are per-type
// instantiations of the generic lambdas inside for_each_structural_
// expr_child / for_each_builtin_expr_child (walk_expr_for_obligations'
// lambda) and for_each_builtin_call_child (check_expr_for_calls'
// lambda). Caller search shows each is shadowed: walk returns early
// for Index/Member and structural handles Binary/Unary/Group/
// ArrayLiteral/StructLiteral before builtin runs; check returns
// early for Call/Group and structural-call handles Member/Unary/
// Binary/Index/ArrayLiteral before builtin-call runs. Those
// instantiations are excluded at their visit lines in checker.cpp.
// This file proves the dispatch contract directly and drives the
// one reachable function, declare_struct_array_var, via the public
// verify API (local, module-static and parameter declarations).
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/ast.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type.h>
#include <curlee/verification/checker.h>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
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

static void check_r12_struct_array_public()
{
    auto local_param = checker_test_support::verify_program(
        "struct Pt { x: Int; y: Int; }\n"
        "fn f(a: &[Pt; 2]) -> Int { return a[0].x + a[1].y; }\n"
        "fn g() -> Int { let a: [Pt; 2] = [Pt{ x: 3, y: 4 }; 2];\n"
        "  return a[0].x; }\n"
        "fn main() -> Int { let m: [Pt; 2] = [Pt{ x: 1, y: 2 }; 2];\n"
        "  return f(&m) + g(); }\n",
        "r12 struct array local/param");
    check(std::holds_alternative<curlee::verification::Verified>(
              local_param),
          "r12 struct-array local/param verifies");
    auto static_arr = checker_test_support::verify_program(
        "struct Pt { x: Int; }\n"
        "static a: [Pt; 2] = [Pt{ x: 1 }; 2];\n"
        "fn main() -> Int { return a[0].x; }\n",
        "r12 struct array static");
    check(std::holds_alternative<curlee::verification::Verified>(
              static_arr),
          "r12 struct-array static verifies");
}

static void check_r12_declare_direct()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    v.declare_struct_array_var("arr", "Pt", 2);
    v.declare_struct_array_var("glob", "Pt", 3, true);
    const auto it = v.array_meta_.find("arr");
    check(it != v.array_meta_.end(), "r12 direct declare registers meta");
    check(it->second.len == 2, "r12 direct declare records length");
    check(v.array_meta_.at("glob").global, "r12 direct declare global");
}

using Verifier = curlee::verification::Verifier;

static std::pair<bool, int> run_structural(Verifier& v,
                                           curlee::parser::Expr e)
{
    int visits = 0;
    auto visit = [&](const curlee::parser::Expr&) { ++visits; };
    const bool h = v.for_each_structural_expr_child(e, visit);
    return {h, visits};
}
static std::pair<bool, int> run_builtin(Verifier& v,
                                        curlee::parser::Expr e)
{
    int visits = 0;
    auto visit = [&](const curlee::parser::Expr&) { ++visits; };
    const bool h = v.for_each_builtin_expr_child(e, visit);
    return {h, visits};
}
static std::pair<bool, int> run_builtin_call(Verifier& v,
                                             curlee::parser::Expr e)
{
    int visits = 0;
    auto visit = [&](const curlee::parser::Expr&) { ++visits; };
    const bool h = v.for_each_builtin_call_child(e, visit);
    return {h, visits};
}

static void check_r12_walker_dispatch()
{
    curlee::types::TypeInfo type_info;
    Verifier v(type_info);
    // Structural walk shadowed by walk's Index/Member early returns:
    // directly, both fall through unhandled (no children visited).
    {
        curlee::parser::IndexExpr ix;
        ix.base = ptr(name_expr("a"));
        ix.index = ptr(int_expr("0"));
        check(run_structural(v, make_expr(std::move(ix))) ==
                  std::pair{false, 0},
              "r12 structural Index unhandled");
        curlee::parser::MemberExpr m;
        m.base = ptr(name_expr("p"));
        m.member = "x";
        check(run_structural(v, make_expr(std::move(m))) ==
                  std::pair{false, 0},
              "r12 structural Member unhandled");
    }
    // Builtin walk shadowed by the structural walker for these kinds.
    check(run_builtin(v, make_expr(curlee::parser::ArrayLiteralExpr{})) ==
              std::pair{false, 0},
          "r12 builtin ArrayLiteral unhandled");
    check(run_builtin(v, make_expr(curlee::parser::BinaryExpr{})) ==
              std::pair{false, 0},
          "r12 builtin Binary unhandled");
    check(run_builtin(v, make_expr(curlee::parser::GroupExpr{})) ==
              std::pair{false, 0},
          "r12 builtin Group unhandled");
    check(run_builtin(v, make_expr(curlee::parser::IndexExpr{})) ==
              std::pair{false, 0},
          "r12 builtin Index unhandled");
    check(run_builtin(v, make_expr(curlee::parser::MemberExpr{})) ==
              std::pair{false, 0},
          "r12 builtin Member unhandled");
    check(run_builtin(v, make_expr(curlee::parser::StructLiteralExpr{})) ==
              std::pair{false, 0},
          "r12 builtin StructLiteral unhandled");
    check(run_builtin(v, make_expr(curlee::parser::UnaryExpr{})) ==
              std::pair{false, 0},
          "r12 builtin Unary unhandled");
    // Builtin call scan shadowed by check's Call/Group early returns
    // and by the structural call walker for these kinds.
    check(run_builtin_call(v,
                           make_expr(curlee::parser::ArrayLiteralExpr{})) ==
              std::pair{false, 0},
          "r12 builtin-call ArrayLiteral unhandled");
    check(run_builtin_call(v, make_expr(curlee::parser::BinaryExpr{})) ==
              std::pair{false, 0},
          "r12 builtin-call Binary unhandled");
    check(run_builtin_call(v, make_expr(curlee::parser::CallExpr{})) ==
              std::pair{false, 0},
          "r12 builtin-call Call unhandled");
    check(run_builtin_call(v, make_expr(curlee::parser::GroupExpr{})) ==
              std::pair{false, 0},
          "r12 builtin-call Group unhandled");
    check(run_builtin_call(v, make_expr(curlee::parser::IndexExpr{})) ==
              std::pair{false, 0},
          "r12 builtin-call Index unhandled");
    check(run_builtin_call(v, make_expr(curlee::parser::MemberExpr{})) ==
              std::pair{false, 0},
          "r12 builtin-call Member unhandled");
    check(run_builtin_call(v, make_expr(curlee::parser::UnaryExpr{})) ==
              std::pair{false, 0},
          "r12 builtin-call Unary unhandled");
}

int main()
{
    check_r12_struct_array_public();
    check_r12_declare_direct();
    check_r12_walker_dispatch();
    std::cout << "coverage_r12_checker_tests: all passed\n";
    return 0;
}
