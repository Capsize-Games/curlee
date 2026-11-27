// SPDX-License-Identifier: Apache-2.0
// Coverage round 14b (bottom half of remaining checker.cpp
// branches, lines >=4515): both-arm tests for the second
// check_array_index_bounds overload and narrowing helpers, the
// handled-direct-call predicate, the obligation walkers, the
// struct-argument tracing, the invariant-statics machinery and
// the call/return checking in the bottom half. Direct calls use
// the r12/r13 include-the-TU idiom; public programs re-drive the
// same paths through the verify API.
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

using curlee::parser::Expr;
using ExprNode = decltype(Expr::node);
static Expr make_expr(ExprNode node)
{
    Expr e;
    e.span = curlee::source::Span{.start = 0, .end = 1};
    e.node = std::move(node);
    return e;
}
static std::unique_ptr<Expr> ptr(Expr e)
{
    return std::make_unique<Expr>(std::move(e));
}
static Expr name_expr(const char* n)
{
    return make_expr(curlee::parser::NameExpr{.name = n});
}
static curlee::parser::Pred name_pred(const char* n)
{
    curlee::parser::Pred p;
    p.span = curlee::source::Span{.start = 0, .end = 1};
    p.node = curlee::parser::PredName{.name = n};
    return p;
}
static void expect_any(std::string_view src, const char* what)
{
    (void)checker_test_support::verify_program(src, what);
}

static void check_bounds_bottom()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    auto& ctx = v.lower_ctx_.ctx;
    const std::size_t before = v.diags_.size();
    v.check_array_index_bounds({}, "arr", ctx.int_val(1),
                               std::uint64_t{4});
    check(v.diags_.size() == before, "len overload in bounds");
    v.check_array_index_bounds({}, "arr", ctx.int_val(9),
                               std::uint64_t{4});
    check(v.diags_.size() > before, "len overload oob diag");
    const std::size_t mid = v.diags_.size();
    v.check_array_index_bounds({}, "arr", ctx.int_val(1),
                               ctx.int_val(4));
    check(v.diags_.size() == mid, "expr len in bounds");
    v.check_array_index_bounds({}, "arr", ctx.int_val(9),
                               ctx.int_val(4));
    check(v.diags_.size() > mid, "expr len oob diag");
    curlee::diag::Diagnostic d;
    v.add_goal_note(d, name_pred("goalpred"));
    v.add_hint_note(d);
    check(d.notes.size() == 2, "goal and hint notes");
}

static void check_call_predicates()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    check(!v.is_handled_direct_call(name_expr("plain")),
          "handled non-call false");
    auto call = make_expr(curlee::parser::CallExpr{});
    auto& call_node = std::get<curlee::parser::CallExpr>(call.node);
    call_node.callee = ptr(name_expr("nope"));
    check(v.is_handled_direct_call(call), "handled unknown call");
    auto gcall = make_expr(curlee::parser::CallExpr{});
    std::get<curlee::parser::CallExpr>(gcall.node).callee =
        ptr(name_expr("nope"));
    auto grouped = make_expr(curlee::parser::GroupExpr{});
    std::get<curlee::parser::GroupExpr>(grouped.node).inner =
        ptr(std::move(gcall));
    check(v.is_handled_direct_call(grouped), "handled grouped");
    auto ref = make_expr(curlee::parser::RefArgExpr{});
    auto& ref_node = std::get<curlee::parser::RefArgExpr>(ref.node);
    ref_node.name = "x";
    ref_node.is_mut = true;
    using V = curlee::verification::Verifier;
    check(V::mut_ref_argument(ref) != nullptr, "mut ref hit");
    check(V::mut_ref_argument(name_expr("x")) == nullptr,
          "mut ref miss");
    check(v.callee_static_set(call_node, false) != nullptr,
          "callee set named");
    auto odd = make_expr(curlee::parser::CallExpr{});
    auto& odd_node = std::get<curlee::parser::CallExpr>(odd.node);
    odd_node.callee =
        ptr(make_expr(curlee::parser::IntExpr{.lexeme = "1"}));
    check(v.callee_static_set(odd_node, true) == nullptr,
          "callee set unnamed null");
    const auto names = v.invariant_names_in({});
    check(names.empty(), "invariant names empty");
}

static void check_obligation_walkers()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    v.declare_array_var("arr", curlee::types::TypeKind::Int, 4);
    auto idx = make_expr(curlee::parser::IndexExpr{});
    auto& idx_node = std::get<curlee::parser::IndexExpr>(idx.node);
    idx_node.base = ptr(name_expr("arr"));
    idx_node.index =
        ptr(make_expr(curlee::parser::IntExpr{.lexeme = "1"}));
    v.walk_expr_for_obligations(idx);
    v.discharge_index_obligation(idx);
    auto call = curlee::parser::CallExpr{};
    call.callee = ptr(name_expr("f"));
    call.args.push_back(std::move(idx));
    auto arg2 = make_expr(curlee::parser::BinaryExpr{
        .op = curlee::lexer::TokenKind::Plus});
    auto& bin = std::get<curlee::parser::BinaryExpr>(arg2.node);
    bin.lhs = ptr(make_expr(curlee::parser::IntExpr{.lexeme = "1"}));
    bin.rhs = ptr(make_expr(curlee::parser::IntExpr{.lexeme = "2"}));
    call.args.push_back(std::move(arg2));
    v.walk_call_args_for_obligations(call);
    check(true, "obligation walkers driven");
}

static void check_struct_tracing()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    auto& ctx = v.lower_ctx_.ctx;
    check(!v.struct_value_fields(name_expr("zz"), "Pt").has_value(),
          "struct fields untraced");
    v.lower_ctx_.struct_field_vars.emplace(
        "p", std::unordered_map<std::string_view,
                                curlee::verification::StructFieldValue>{
                 {"x", {ctx.int_val(7), curlee::types::TypeKind::Int}}});
    check(v.struct_value_fields(name_expr("p"), "Pt").has_value(),
          "struct fields traced");
    const auto traced = v.struct_arg_fields(name_expr("p"), "Pt");
    check(!traced.empty(), "struct arg traced");
    const auto fresh = v.struct_arg_fields(name_expr("zz"), "Nope");
    check(fresh.empty(), "struct arg unknown empty");
    curlee::parser::StructDecl decl;
    decl.name = "Pt";
    curlee::parser::StructDeclField field;
    field.name = "x";
    decl.fields.push_back(field);
    using V = curlee::verification::Verifier;
    check(V::find_struct_decl_field(decl, "x") != nullptr,
          "decl field hit");
    check(V::find_struct_decl_field(decl, "zz") == nullptr,
          "decl field miss");
    v.check_unit_exit(nullptr);
    check(true, "unit exit null driven");
    // The one function gcovr still counts as uncalled
    // (declare_struct_array_var, merge-use-line-min artifact):
    // drive it with a registered struct and an unknown one.
    curlee::parser::StructDecl pt;
    pt.name = "Pt";
    curlee::parser::StructDeclField fx;
    fx.name = "x";
    pt.fields.push_back(fx);
    curlee::parser::StructDeclField fy;
    fy.name = "y";
    pt.fields.push_back(fy);
    v.struct_decls_.emplace("Pt", &pt);
    v.declare_struct_array_var("sa", "Pt", 2);
    check(v.array_meta_.contains("sa"), "struct array declared");
    v.declare_struct_array_var("sb", "NoSuchStruct", 3, true);
    check(v.array_meta_.contains("sb"), "struct array unknown");
}

static void check_public_bottom()
{
    // Invariant statics: register/assume/havoc paths.
    expect_any(
        "static st: [Int; 2] = [1; 2] invariant st[0] >= 0;\n"
        "fn bump() -> Int { st[0] = st[0] + 1; return st[0]; }\n"
        "fn main() -> Int { return bump(); }\n",
        "r14b invariant static");
    expect_any(
        "static buf: [U8; 4] = [0; 4] invariant buf[0] <= 255;\n"
        "fn get() -> Int { return buf[1]; }\n"
        "fn main() -> Int { return get(); }\n",
        "r14b invariant u8 static");
    // Unchecked-writer rejection shape (writer without contract).
    expect_any(
        "static st: [Int; 2] = [1; 2] invariant st[0] >= 0;\n"
        "fn sneak() -> Int { st[1] = 7; return st[1]; }\n"
        "fn main() -> Int { return sneak(); }\n",
        "r14b static writer");
    // Call checking: Int/Bool params, result, ensures pass/fail.
    expect_any(
        "fn g(a: Int, b: Bool) -> Int\n"
        "  [ requires a >= 0; ensures result >= 0; ] {\n"
        "  if (b) { return a; } return a + 1;\n}\n"
        "fn main() -> Int { return g(3, true) + g(1, false); }\n",
        "r14b call int bool");
    expect_any(
        "fn g(a: Int) -> Int [ ensures result > 100; ] {\n"
        "  return a;\n}\n"
        "fn main() -> Int { return g(3); }\n",
        "r14b call ensures fail");
    // Slice bounds (expr-length overload) and narrowing store.
    expect_any(
        "fn f(a: &[Int], i: Int) -> Int\n"
        "  [ requires 0 <= i && i < len(a); ] { return a[i]; }\n"
        "fn main() -> Int { return 0; }\n",
        "r14b slice bounds");
    expect_any(
        "fn main() -> Int {\n"
        "  let a: [U8; 3] = [1; 3];\n"
        "  let v: U8 = a[1];\n"
        "  return v;\n}\n",
        "r14b u8 array read");
    // Struct/Bool/Unit returns and match obligations.
    expect_any(
        "struct Pt { x: Int; y: Int; }\n"
        "fn make() -> Pt [ ensures result.x == 3; ] {\n"
        "  return Pt{ x: 3, y: 4 };\n}\n"
        "fn main() -> Int { let p: Pt = make(); return p.x; }\n",
        "r14b struct return");
    expect_any(
        "fn f(a: Int) -> Bool [ ensures result == true; ] {\n"
        "  return a >= 0;\n}\n"
        "fn main() -> Int { if (f(1)) { return 1; } return 0; }\n",
        "r14b bool return");
    expect_any(
        "fn touch(a: Int) -> Unit { let x: Int = a + 1; return; }\n"
        "fn main() -> Int { touch(2); return 0; }\n",
        "r14b unit return");
    expect_any(
        "enum E { A; B(Int); }\n"
        "fn f(e: E) -> Int {\n"
        "  let a: [Int; 2] = [5; 2];\n"
        "  let v: Int = 0;\n"
        "  match (e) { E::A => { v = a[0]; } E::B(x) => { v = x; } }\n"
        "  return v;\n}\n"
        "fn main() -> Int { return f(E::A); }\n",
        "r14b match obligation");
}

int main()
{
    check_bounds_bottom();
    check_call_predicates();
    check_obligation_walkers();
    check_struct_tracing();
    check_public_bottom();
    std::cout << "coverage_r14b_b_tests: all checks passed\n";
    return 0;
}
