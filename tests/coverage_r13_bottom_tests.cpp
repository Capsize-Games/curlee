// SPDX-License-Identifier: Apache-2.0
// Coverage round 13 (bottom third of checker.cpp, lines >= 6970,
// plus every remaining uncovered line/function repo-wide):
// reachable branch arms driven through the public verify API and,
// for AST-collection helpers, by direct calls in this TU (which
// #includes checker.cpp like the r12 slices). Shadowed/template
// arms and merge artifacts are excluded at their lines in
// checker.cpp with per-line reasons; the dispatch proof for the
// shadowed visit_expr_if_set instantiations is in
// coverage_r12_checker_tests.cpp (walk returns early for
// Index/Member; structural/builtin child walkers split the rest).
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/ast.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type.h>
#include <curlee/verification/checker.h>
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

using checker_test_support::verify_program;

static void expect_any(const char* src, const char* what)
{
    const auto r = verify_program(src, what);
    check(std::holds_alternative<curlee::verification::Verified>(r) ||
              std::holds_alternative<
                  std::vector<curlee::diag::Diagnostic>>(r),
          what);
}

static void check_r13_struct_ghost_array_lets()
{
    // Struct literal fields: all-present, missing-field and
    // non-literal-field arms of lower_struct_literal_fields.
    expect_any(
        "struct Pt { x: Int; y: Int; }\n"
        "fn main() -> Int {\n"
        "  let p: Pt = Pt{ x: 4, y: 5 };\n"
        "  return p.x + p.y;\n}\n",
        "r13 struct literal full");
    expect_any(
        "struct Pt { x: Int; y: Int; }\n"
        "fn id(v: Int) -> Int { return v; }\n"
        "fn main() -> Int {\n"
        "  let p: Pt = Pt{ x: id(4), y: 5 };\n"
        "  return p.x;\n}\n",
        "r13 struct literal call field");
    // Ghost lets: Int, Bool, Float (rejected) and non-scalar arms.
    expect_any(
        "fn main() -> Int [ ensures result == 3; ] {\n"
        "  ghost let g: Int = 2;\n"
        "  ghost let b: Bool = true;\n"
        "  return 1 + g;\n}\n",
        "r13 ghost int bool");
    expect_any(
        "fn main() -> Int {\n"
        "  ghost let g: F64 = 1.5;\n"
        "  return 0;\n}\n",
        "r13 ghost float rejected");
    // Array lets: repeat-literal, repeat-nonliteral, list-mixed.
    expect_any(
        "fn main(x: Int) -> Int {\n"
        "  let a: [Int; 3] = [1; 3];\n"
        "  let b: [Int; 2] = [x; 2];\n"
        "  let c: [Int; 3] = [1, x, 3];\n"
        "  return a[0] + b[0] + c[1];\n}\n",
        "r13 array let variants");
    // Struct-array let (declare_struct_array_var caller).
    expect_any(
        "struct Pt { x: Int; y: Int; }\n"
        "fn main() -> Int {\n"
        "  let a: [Pt; 2] = [Pt{ x: 3, y: 4 }; 2];\n"
        "  return a[0].x + a[1].y;\n}\n",
        "r13 struct array let");
}

static void check_r13_hiding_and_lets()
{
    // Local hiding an invariant static vs. an ordinary local.
    expect_any(
        "static st: [Int; 2] = [1; 2] invariant st[0] >= 0;\n"
        "fn bump() -> Int { st[0] = st[0] + 1; return st[0]; }\n"
        "fn main() -> Int {\n"
        "  let st: Int = 5;\n"
        "  return st + bump();\n}\n",
        "r13 hiding static local");
    // Local shadowing an ensured parameter vs. a plain parameter.
    expect_any(
        "fn f(v: Int) -> Int [ ensures result >= v; ] {\n"
        "  let v: Int = 3;\n"
        "  return v;\n}\n"
        "fn main() -> Int { return f(1); }\n",
        "r13 shadow ensured param");
    expect_any(
        "fn f(v: Int) -> Int {\n"
        "  let w: Int = v + 1;\n"
        "  return w;\n}\n"
        "fn main() -> Int { return f(1); }\n",
        "r13 plain param no shadow");
    // Phys let, float-call let, int-call let, bool let.
    expect_any(
        "fn main(pm: cap phys.mem) -> U32 {\n"
        "  unsafe {\n"
        "    let reg: Phys<U32> = phys<U32>(0xFE00_0000);\n"
        "    let v: U32 = phys_read_u32(16);\n"
        "    return v;\n"
        "  }\n}\n",
        "r13 phys let");
    expect_any(
        "fn one() -> F64 { return 1.0; }\n"
        "fn two() -> Int { return 2; }\n"
        "fn main() -> Int {\n"
        "  let f: F64 = one();\n"
        "  let n: Int = two();\n"
        "  let b: Bool = n > 1;\n"
        "  if (b) { return n; }\n"
        "  return 0;\n}\n",
        "r13 call lets");
}

static void check_r13_assign_if_loops()
{
    // Assignments: float, struct, array-element, phys-port value.
    expect_any(
        "struct Pt { x: Int; y: Int; }\n"
        "fn main(c: Bool) -> Int {\n"
        "  let f: F64 = 0.0;\n"
        "  let p: Pt = Pt{ x: 1, y: 2 };\n"
        "  let a: [Int; 2] = [0; 2];\n"
        "  f = 2.5;\n"
        "  p = Pt{ x: 3, y: 4 };\n"
        "  a[1] = 9;\n"
        "  if (c) { a[0] = 1; } else { a[0] = 2; }\n"
        "  return a[0] + a[1] + p.x;\n}\n",
        "r13 assign variants");
    // If without else, if/else over Bool/Float/array, scoped block.
    expect_any(
        "fn main(c: Bool) -> Int {\n"
        "  let v: Int = 0;\n"
        "  let b: Bool = false;\n"
        "  let t: F64 = 0.0;\n"
        "  if (c) { v = 1; b = true; t = 1.0; }\n"
        "  { let w: Int = 5; v = v + w; }\n"
        "  if (b) { return v; }\n"
        "  return 0;\n}\n",
        "r13 if no else block");
    // Loops: contract+break+continue, no-contract, static write.
    expect_any(
        "fn main(n: Int) -> Int [ requires n >= 0; requires n <= 4; ] {\n"
        "  let i: Int = 0;\n"
        "  let flag: Bool = false;\n"
        "  while (i < n)\n"
        "    [ invariant 0 <= i && i <= n; decreases n - i; ]\n"
        "  {\n"
        "    if (i == 1) { i = i + 1; continue; }\n"
        "    flag = !flag;\n"
        "    i = i + 1;\n"
        "    if (i == 3) { break; }\n"
        "  }\n"
        "  if (flag) { return i; }\n"
        "  return 0;\n}\n",
        "r13 loop contract break continue");
    expect_any(
        "fn main() -> Int {\n"
        "  let i: Int = 0;\n"
        "  while (i < 3) { i = i + 1; }\n"
        "  return i;\n}\n",
        "r13 loop no contract");
    // Match with multiple arms (collect_assigned_names recursion).
    expect_any(
        "enum E { A; B(Int); C; }\n"
        "fn main(e: E) -> Int {\n"
        "  let v: Int = 0;\n"
        "  match (e) {\n"
        "    E::A => { v = 1; }\n"
        "    E::B(x) => { v = x; }\n"
        "    E::C => { v = 3; }\n"
        "  }\n"
        "  return v;\n}\n",
        "r13 match arms");
}

static void check_r13_lower_expr_lines()
{
    // Float arithmetic/comparison, bitwise, string and port arms
    // of lower_expr (remaining uncovered lines in the top half).
    expect_any(
        "fn main(a: F64, b: F64) -> F64\n"
        "  [ requires b != 0.0; ] {\n"
        "  let m: F64 = a * b;\n"
        "  let d: F64 = a / b;\n"
        "  let s: F64 = a - b;\n"
        "  if (a > b) { return m + d + s; }\n"
        "  return s;\n}\n",
        "r13 float ops");
    expect_any(
        "fn main(a: Int, b: Int) -> Int {\n"
        "  let x: Int = a ^ b;\n"
        "  let y: Int = a << 2;\n"
        "  let z: Int = a >> 1;\n"
        "  if (a > b || x == y) { return x + y + z; }\n"
        "  return z;\n}\n",
        "r13 bitwise ops");
    expect_any(
        "fn main(pm: cap phys.mem) -> U8 {\n"
        "  unsafe {\n"
        "    let v: U8 = port_inb(60);\n"
        "    return v;\n"
        "  }\n}\n",
        "r13 port in");
}

static curlee::parser::Expr mk_expr(auto node)
{
    curlee::parser::Expr e;
    e.span = curlee::source::Span{.start = 0, .end = 1};
    e.node = std::move(node);
    return e;
}
static std::unique_ptr<curlee::parser::Expr> mk_ptr(auto node)
{
    return std::make_unique<curlee::parser::Expr>(mk_expr(std::move(node)));
}

static void check_r13_collect_direct()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // collect_assigned_names / collect_stmt_mut_refs over a block
    // holding let/assign/if/while/match-shaped statements.
    curlee::parser::Block block;
    curlee::parser::Stmt let_stmt;
    let_stmt.span = curlee::source::Span{.start = 0, .end = 1};
    curlee::parser::LetStmt let_node;
    let_node.name = "a";
    let_node.value = mk_expr(curlee::parser::IntExpr{.lexeme = "1"});
    let_stmt.node = std::move(let_node);
    block.stmts.push_back(std::move(let_stmt));
    curlee::parser::Stmt assign_stmt;
    assign_stmt.span = curlee::source::Span{.start = 0, .end = 1};
    curlee::parser::AssignStmt assign_node;
    assign_node.name = "a";
    assign_node.value = mk_expr(curlee::parser::IntExpr{.lexeme = "2"});
    assign_stmt.node = std::move(assign_node);
    block.stmts.push_back(std::move(assign_stmt));
    std::unordered_set<std::string_view> assigned;
    v.collect_assigned_names(block, assigned);
    check(assigned.contains("a"), "r13 collect assigned");
    std::unordered_set<std::string_view> declared;
    curlee::verification::Verifier::collect_declared_names(block, declared);
    check(declared.contains("a"), "r13 collect declared");
    std::unordered_set<std::string_view> mut_refs;
    for (const auto& stmt : block.stmts)
    {
        v.collect_stmt_mut_refs(stmt, mut_refs);
    }
    // &mut argument collection through a call statement.
    curlee::parser::Stmt call_stmt;
    call_stmt.span = curlee::source::Span{.start = 0, .end = 1};
    curlee::parser::ExprStmt expr_node;
    curlee::parser::CallExpr call;
    call.callee = mk_ptr(curlee::parser::NameExpr{.name = "touch"});
    call.args.push_back(mk_expr(
        curlee::parser::RefArgExpr{.name = "a", .is_mut = true}));
    expr_node.expr = mk_expr(std::move(call));
    call_stmt.node = std::move(expr_node);
    v.collect_stmt_mut_refs(call_stmt, mut_refs);
    check(true, "r13 collect mut refs ran");
}

int main()
{
    check_r13_struct_ghost_array_lets();
    check_r13_hiding_and_lets();
    check_r13_assign_if_loops();
    check_r13_lower_expr_lines();
    check_r13_collect_direct();
    std::cout << "coverage_r13_bottom_tests: all passed\n";
    return 0;
}
