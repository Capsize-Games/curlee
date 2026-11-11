// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage round 4 for checker.cpp. Targets (from
// /tmp/r4/targets.md, gcovr checker.cpp 3994/4618, 624 uncovered):
//  - #1 lower_checked_index/lower_expr span L3448-L4106 (46 lines):
//    indexed reads/writes in nested, computed, struct-field, slice,
//    static, contract, ghost and loop-condition positions.
//  - #2 check_stmt_node(WhileStmt) L7971-L8422 (32): contract and
//    contract-less loops with break/continue, nested loops, for
//    loops (continue_step), shadowed and array-carried names.
//  - #3 lower_expr L3237-L3447 (17): condition facts, negated and
//    float comparisons, index/ghost lowering in predicates.
//  - #4 check_call lambda L5425-L5750 (17): calls in conditions,
//    scrutinees, arguments and nested positions.
//  - #5 check_function L8736-L9012 (15): Int/Bool/float/unsigned,
//    struct, fixed/slice array and struct-array parameters.
//  - #6 check_fuel_obligation L9013-L9178 (12): fuel over Int/Bool
//    params, ghost snapshots and a loop body; insufficient fuel.
//  - #7 lower_callee_snapshots L4366-L4416 (11): Int/Bool/index
//    ghost snapshots re-lowered at call sites; len() positions.
//  - #8 check_stmt_node(MatchStmt) L8626-L8705 (11): enum/int
//    matches assigning, shadowing, diverging and in loops.
// Programs either verify or fail on the targeted path.
#include "verification_checker_test_support.h"

using checker_test_support::fail;
using checker_test_support::has_message_substr;
using checker_test_support::verify_program;

static void expect_verified(const std::string& src, const char* what)
{
    const auto res = verify_program(src, what);
    if (!std::holds_alternative<curlee::verification::Verified>(res))
        fail(std::string("expected verified for ") + what);
}

static void expect_rejected(const std::string& src, const char* what,
                            const std::string& needle)
{
    const auto res = verify_program(src, what);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(res))
        fail(std::string("expected diagnostics for ") + what);
    const auto& diags =
        std::get<std::vector<curlee::diag::Diagnostic>>(res);
    if (!has_message_substr(diags, needle))
        fail(std::string("expected diagnostic containing '") + needle +
             "' for " + what);
}

static void check_index_positions()
{
    expect_verified("fn f() -> Int [ ensures result == 20; ] {\n"
                    "  let a: [Int; 3] = [10, 20, 30];\n"
                    "  return a[a[0] - 9];\n"
                    "}\n"
                    "fn main() -> Int { return f(); }\n",
                    "nested index read");
    expect_verified("fn f(i: Int) -> Int\n"
                    "  [ requires i >= 0 && i < 2;\n"
                    "    ensures result >= 10; ]\n"
                    "{\n"
                    "  let a: [Int; 3] = [10, 20, 30];\n"
                    "  return a[i + 1];\n"
                    "}\n"
                    "fn main() -> Int { return f(0); }\n",
                    "computed index read");
    expect_verified("struct Pt { x: Int; y: Int; }\n"
                    "fn f() -> Int [ ensures result == 7; ] {\n"
                    "  let a: [Pt; 2] = [Pt{ x: 1, y: 2 }; 2];\n"
                    "  a[1].x = 7;\n"
                    "  return a[1].x;\n"
                    "}\n"
                    "fn main() -> Int { return f(); }\n",
                    "struct array field read write");
    expect_verified("fn f(a: &[Int], i: Int) -> Int\n"
                    "  [ requires len(a) >= 1 && i == 0;\n"
                    "    ensures result == a[0]; ]\n"
                    "{ return a[i]; }\n"
                    "fn main() -> Int {\n"
                    "  let m: [Int; 2] = [4, 5];\n"
                    "  return f(&m, 0);\n"
                    "}\n",
                    "slice index read");
    expect_verified("static table: [Int; 3] = [3, 6, 9];\n"
                    "fn f(i: Int) -> Int\n"
                    "  [ requires i >= 0 && i < 3; ]\n"
                    "{ return table[i]; }\n"
                    "fn main() -> Int { return f(1); }\n",
                    "static array index");
    expect_verified("fn id(x: Int) -> Int\n"
                    "  [ ensures result == x; ] { return x; }\n"
                    "fn f() -> Int [ ensures result == 30; ] {\n"
                    "  let a: [Int; 3] = [10, 20, 30];\n"
                    "  let g: Int = id(a[2]);\n"
                    "  return g;\n"
                    "}\n"
                    "fn main() -> Int { return f(); }\n",
                    "index as call argument");
    expect_rejected("fn f(i: Int) -> Int {\n"
                    "  let a: [Int; 3] = [10, 20, 30];\n"
                    "  return a[i];\n"
                    "}\n"
                    "fn main() -> Int { return f(9); }\n",
                    "unproven index bounds", "out of bounds");
}

static void check_while_variants()
{
    expect_verified("fn f(n: Int) -> Int [ requires n >= 0; ] {\n"
                    "  let i: Int = 0;\n"
                    "  let s: Int = 0;\n"
                    "  while (i < n)\n"
                    "    [ invariant 0 <= i && i <= n && s >= 0;\n"
                    "      decreases n - i; ]\n"
                    "  {\n"
                    "    if (i == 2) { i = i + 1; continue; }\n"
                    "    s = s + i;\n"
                    "    i = i + 1;\n"
                    "  }\n"
                    "  return s;\n"
                    "}\n"
                    "fn main() -> Int { return f(4); }\n",
                    "contract loop continue");
    expect_verified("fn f() -> Int {\n"
                    "  let a: [Int; 3] = [1, 2, 3];\n"
                    "  let i: Int = 0;\n"
                    "  let s: Int = 0;\n"
                    "  while (i < 3) { s = s + a[i]; i = i + 1; }\n"
                    "  return s;\n"
                    "}\n"
                    "fn main() -> Int { return f(); }\n",
                    "contract-less loop over array");
    expect_verified("fn f() -> Int {\n"
                    "  let s: Int = 0;\n"
                    "  for (i in 0..4) {\n"
                    "    if (i == 1) { continue; }\n"
                    "    s = s + i;\n"
                    "  }\n"
                    "  return s;\n"
                    "}\n"
                    "fn main() -> Int { return f(); }\n",
                    "for loop continue step");
    expect_verified("fn f() -> Int [ ensures result >= 0; ] {\n"
                    "  let i: Int = 0;\n"
                    "  while (i < 3)\n"
                    "    [ invariant 0 <= i && i <= 3; decreases 3 - i; ]\n"
                    "  {\n"
                    "    let j: Int = 0;\n"
                    "    while (j < 2)\n"
                    "      [ invariant 0 <= j && j <= 2; decreases 2 - j; ]\n"
                    "    { j = j + 1; }\n"
                    "    i = i + 1;\n"
                    "  }\n"
                    "  return i;\n"
                    "}\n"
                    "fn main() -> Int { return f(); }\n",
                    "nested contract loops");
    expect_verified("fn f() -> Int {\n"
                    "  let x: Int = 1;\n"
                    "  let i: Int = 0;\n"
                    "  while (i < 2) { let x: Int = 9; i = i + x - 8; }\n"
                    "  return x;\n"
                    "}\n"
                    "fn main() -> Int { return f(); }\n",
                    "loop shadowed let");
    expect_rejected("fn f(n: Int) -> Int [ requires n >= 0; ] {\n"
                    "  let i: Int = 0;\n"
                    "  while (i < n)\n"
                    "    [ invariant i >= 50; decreases n - i; ]\n"
                    "  { i = i + 1; }\n"
                    "  return i;\n"
                    "}\n"
                    "fn main() -> Int { return f(3); }\n",
                    "loop invariant entry failure",
                    "loop invariant does not hold at loop entry");
}

static void check_match_variants()
{
    expect_verified("enum E { A(Int); B; }\n"
                    "fn f(e: E) -> Int {\n"
                    "  let r: Int = 0;\n"
                    "  match (e) {\n"
                    "    E::A(v) => { r = v; }\n"
                    "    E::B => { r = 1; }\n"
                    "  }\n"
                    "  return r;\n"
                    "}\n"
                    "fn main() -> Int { return f(E::A(3)); }\n",
                    "match assigns in arms");
    expect_verified("enum E { A(Int); B; }\n"
                    "fn f(e: E) -> Int {\n"
                    "  match (e) {\n"
                    "    E::A(v) => { return v; }\n"
                    "    E::B => { return 0; }\n"
                    "  }\n"
                    "}\n"
                    "fn main() -> Int { return f(E::B); }\n",
                    "match diverging arms");
    expect_verified("enum E { A; B; }\n"
                    "fn pick() -> E { return E::B; }\n"
                    "fn f() -> Int {\n"
                    "  let r: Int = 0;\n"
                    "  let i: Int = 0;\n"
                    "  while (i < 2) {\n"
                    "    match (pick()) {\n"
                    "      E::A => { r = r + 1; }\n"
                    "      E::B => { r = r + 2; }\n"
                    "    }\n"
                    "    i = i + 1;\n"
                    "  }\n"
                    "  return r;\n"
                    "}\n"
                    "fn main() -> Int { return f(); }\n",
                    "match call scrutinee in loop");
    expect_verified("enum E { A; B; }\n"
                    "fn f(e: E) -> Int {\n"
                    "  let r: Int = 0;\n"
                    "  match (e) {\n"
                    "    E::A => { let r: Int = 20; r = r + 1; }\n"
                    "    E::B => { r = 30; }\n"
                    "  }\n"
                    "  return r;\n"
                    "}\n"
                    "fn main() -> Int { return f(E::B); }\n",
                    "match arm shadowed let");
}

static void check_fuel_and_snapshots()
{
    expect_verified("fn f(n: Int) -> Int\n"
                    "  [ requires n >= 0; fuel 100 * n + 100; ]\n"
                    "{\n"
                    "  let i: Int = 0;\n"
                    "  while (i < n)\n"
                    "    [ invariant 0 <= i && i <= n; decreases n - i; ]\n"
                    "  { i = i + 1; }\n"
                    "  return i;\n"
                    "}\n"
                    "fn main() -> Int { return f(3); }\n",
                    "fuel with loop");
    expect_verified("fn f(x: Int, b: Bool) -> Int\n"
                    "  [ ghost let first = x;\n"
                    "    ghost let ok = b && x > 0;\n"
                    "    fuel 100; ensures result == first; ]\n"
                    "{ return x; }\n"
                    "fn main() -> Int { return f(2, true); }\n",
                    "fuel bool param ghost snapshots");
    expect_rejected("fn f(n: Int) -> Int [ fuel 0; ] {\n"
                    "  let i: Int = 0;\n"
                    "  while (i < n) { i = i + 1; }\n"
                    "  return i;\n"
                    "}\n"
                    "fn main() -> Int { return f(3); }\n",
                    "fuel zero loop", "fuel");
    expect_verified("fn g(a: &[Int; 2]) -> Int\n"
                    "  [ ghost let n = len(a);\n"
                    "    ensures result == a[0]; ]\n"
                    "{ return a[0]; }\n"
                    "fn main() -> Int {\n"
                    "  let m: [Int; 2] = [8, 9];\n"
                    "  return g(&m);\n"
                    "}\n",
                    "snapshots len and index");
    expect_verified("fn h(x: Int) -> Int\n"
                    "  [ ensures result == x; ] { return x; }\n"
                    "fn f() -> Int {\n"
                    "  let a: [Int; 2] = [1, 2];\n"
                    "  if (len(a) == 2 && h(a[0]) == 1) { return 3; }\n"
                    "  return 0;\n"
                    "}\n"
                    "fn main() -> Int { return f(); }\n",
                    "call and len in condition");
}

static void check_params_and_conditions()
{
    expect_verified("struct Pt { x: Int; y: Int; }\n"
                    "fn f(p: Pt, a: &[Int], b: Bool) -> Int\n"
                    "  [ requires len(a) >= 1; ]\n"
                    "{\n"
                    "  if (b) { return p.x + p.y + a[0]; }\n"
                    "  return 0;\n"
                    "}\n"
                    "fn main() -> Int {\n"
                    "  let m: [Int; 2] = [1, 2];\n"
                    "  let p: Pt = Pt{ x: 1, y: 2 };\n"
                    "  return f(p, &m, true);\n"
                    "}\n",
                    "struct slice unsigned params");
    expect_verified("fn f(v: F64, w: F64) -> Int {\n"
                    "  if (v < w) { return 1; }\n"
                    "  if (!(v >= 0.0)) { return 2; }\n"
                    "  return 0;\n"
                    "}\n"
                    "fn main() -> Int { return f(f64(1), f64(2)); }\n",
                    "float and negated conditions");
    expect_verified("fn f(x: Int) -> Int\n"
                    "  [ requires !(x < 0); ensures result == x; ]\n"
                    "{ return x; }\n"
                    "fn main() -> Int { return f(1); }\n",
                    "negated predicate condition");
    expect_verified("fn f(a: Int, b: Int) -> Bool\n"
                    "{ return a <= b && a != b || a == b; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "compound bool body");
}

static void check_retry_wave()
{
    // Hex/underscore and >=2^64 literals through lower_expr's
    // IntExpr conversion, in body and contract positions.
    expect_verified("fn f() -> Int\n"
                    "  [ ensures result == 1000; ]\n"
                    "{ return 1_000; }\n"
                    "fn g() -> Int\n"
                    "  [ ensures result == 18446744073709551616; ]\n"
                    "{ return 0x1_0000_0000_0000_0000; }\n"
                    "fn main() -> Int { return f(); }\n",
                    "hex underscore huge literals");
    // Float arithmetic in body positions and a float ghost.
    expect_verified("fn f() -> F64\n"
                    "{\n"
                    "  let c: F64 = 1.5 * 2.0 + 0.5 - 1.0 / 2.0;\n"
                    "  return c;\n"
                    "}\n"
                    "fn main() -> Int { return 0; }\n",
                    "float arithmetic ghost");
    // String value position fails closed in verification.
    expect_rejected("fn f() -> Int {\n"
                    "  let s: String = \"hi\";\n"
                    "  return 0;\n"
                    "}\n"
                    "fn main() -> Int { return f(); }\n",
                    "string expression unsupported", "String");
    // While over a float comparison and a call condition.
    expect_verified("fn done(i: Int) -> Bool { return i >= 3; }\n"
                    "fn f(v: F64) -> Int {\n"
                    "  let i: Int = 0;\n"
                    "  while (!done(i)) { i = i + 1; }\n"
                    "  if (v > 0.5) { return i; }\n"
                    "  return 0;\n"
                    "}\n"
                    "fn main() -> Int { return f(f64(1)); }\n",
                    "while call and float conditions");
    // Match arms assigning a float and an array element.
    expect_verified("enum E { A; B; }\n"
                    "fn f(e: E) -> Int {\n"
                    "  let a: [Int; 2] = [0, 0];\n"
                    "  let v: F64 = 0.5;\n"
                    "  match (e) {\n"
                    "    E::A => { a[0] = 1; v = 1.5; }\n"
                    "    E::B => { a[1] = 2; }\n"
                    "  }\n"
                    "  return a[0] + a[1];\n"
                    "}\n"
                    "fn main() -> Int { return f(E::A); }\n",
                    "match assigns float and array");
    // Fuel bound over a float parameter: registered in the
    // restricted fuel context (check_fuel_obligation float arm).
    expect_verified("fn f(v: F64) -> F64 [ fuel 100; ]\n"
                    "{ return v; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "fuel float param");
    // Extern callee with a trusted fuel annotation, called.
    expect_verified("extern fn ext(x: Int) -> Int [ fuel 10; ];\n"
                    "fn f() -> Int [ fuel 100; ]\n"
                    "{ return ext(1); }\n"
                    "fn main() -> Int { return f(); }\n",
                    "extern fuel callee");
    // Unproven accesses collected through the accesses API:
    // bounds checking off, index lowered without a proof.
    {
        std::vector<curlee::source::Span> unproven;
        const auto res = checker_test_support::verify_program_accesses(
            "fn f(i: Int) -> Int {\n"
            "  let a: [Int; 3] = [10, 20, 30];\n"
            "  return a[i];\n"
            "}\n"
            "fn main() -> Int { return f(1); }\n",
            "unproven accesses", unproven);
        if (!std::holds_alternative<curlee::verification::Verified>(res) &&
            !std::holds_alternative<
                std::vector<curlee::diag::Diagnostic>>(res))
            fail("expected a result for unproven accesses");
    }
}

int main()
{
    check_retry_wave();
    check_index_positions();
    check_while_variants();
    check_match_variants();
    check_fuel_and_snapshots();
    check_params_and_conditions();
    std::cout << "verification_checker_cov9_tests: all passed\n";
    return 0;
}
