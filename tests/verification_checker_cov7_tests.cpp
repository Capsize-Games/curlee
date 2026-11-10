// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage round 2 for checker.cpp top uncovered functions:
// lower_expr UnaryExpr, lower_callee_snapshots, check_function
// parameter binding, frame_violation_diagnostic,
// reject_opaque_return_ensures, reject_hiding_contract_static,
// check_fuel_obligation, add_float_refinement_fact, and loop
// traversal (collect_stmt_mut_refs / fresh_cond_exit_state).
// Programs either verify or fail on the targeted path.
#include "verification_checker_test_support.h"

using checker_test_support::any_note_has_substr;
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

static void check_unary_happy()
{
    // Unary minus and bitwise complement over Int (lower_expr
    // UnaryExpr Minus/Tilde arms), proved against exact ensures.
    expect_verified("fn neg(x: Int) -> Int\n"
                    "  [ ensures result == -x; ]\n"
                    "{ return -x; }\n"
                    "fn inv(x: Int) -> Int\n"
                    "  [ ensures result == -x - 1; ]\n"
                    "{ return ~x; }\n"
                    "fn main() -> Int { return neg(3) + inv(3); }\n",
                    "unary minus and tilde");
    // Double negation and negation of a parenthesised sum.
    expect_verified("fn f(x: Int) -> Int\n"
                    "  [ requires x >= 0; ensures result == x; ]\n"
                    "{ return -(-x); }\n"
                    "fn g(x: Int) -> Int\n"
                    "  [ requires x >= 0; ensures result == 0 - x - 1; ]\n"
                    "{ return -(x + 1); }\n"
                    "fn main() -> Int { return f(1) + g(1); }\n",
                    "nested unary minus");
    // Logical not over Bool in body and branch condition.
    expect_verified("fn flip(b: Bool) -> Int\n"
                    "{\n"
                    "  if (!b) { return 1; }\n"
                    "  return 0;\n"
                    "}\n"
                    "fn main() -> Int { return flip(true); }\n",
                    "unary not branch");
    // Float negation flips the exact carrier (UnaryExpr float arm).
    expect_verified("fn negf(v: F64) -> F64\n"
                    "  [ requires v >= 0.0 && v <= 1.0;\n"
                    "    ensures result <= 0.0 && result >= -1.0; ]\n"
                    "{ return -v; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "float unary minus");
}

static void check_unary_sad()
{
    // Wrong sign: the UnaryExpr lowering is exercised, then the
    // ensures obligation fails.
    expect_rejected("fn f(x: Int) -> Int\n"
                    "  [ ensures result == -x; ]\n"
                    "{ return x; }\n"
                    "fn main() -> Int { return f(1); }\n",
                    "false unary ensures", "ensures clause not satisfied");
    expect_rejected("fn f(x: Int) -> Int\n"
                    "  [ ensures result == ~x; ]\n"
                    "{ return x; }\n"
                    "fn main() -> Int { return f(1); }\n",
                    "false tilde ensures", "ensures clause not satisfied");
}

static void check_snapshots()
{
    // Two callee snapshots (Int expression + Bool) re-lowered at
    // the call site: lower_callee_snapshots Int and Bool arms.
    expect_verified("fn pick(x: Int, b: Bool) -> Int\n"
                    "  [ ghost let doubled = x + x;\n"
                    "    ghost let was_pos = x > 0;\n"
                    "    ensures result == doubled; ]\n"
                    "{ return x + x; }\n"
                    "fn main() -> Int [ ensures result == 10; ] {\n"
                    "  let y: Int = pick(5, true);\n"
                    "  return y;\n"
                    "}\n",
                    "callee snapshots int and bool");
    // A callee requires over its own snapshot discharges at the
    // call site; violating it fails there.
    expect_verified("fn need(x: Int) -> Int\n"
                    "  [ ghost let snap = x;\n"
                    "    requires snap >= 0;\n"
                    "    ensures result == snap; ]\n"
                    "{ return x; }\n"
                    "fn main() -> Int { return need(4); }\n",
                    "requires snapshot satisfied");
    expect_rejected("fn need(x: Int) -> Int\n"
                    "  [ ghost let snap = x;\n"
                    "    requires snap >= 0;\n"
                    "    ensures result == snap; ]\n"
                    "{ return x; }\n"
                    "fn main() -> Int { return need(0 - 1); }\n",
                    "requires snapshot violated", "requires");
}

static void check_function_params()
{
    // check_function parameter binding: struct param fields, an
    // unsigned element param's range fact, a float param.
    expect_verified("struct Pt { x: Int; y: Int; }\n"
                    "fn sum(p: Pt) -> Int\n"
                    "  [ ensures result == p.x + p.y; ]\n"
                    "{ return p.x + p.y; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "struct parameter binding");
    expect_verified("fn idx8(x: U8) -> Int\n"
                    "{\n"
                    "  let t: [U8; 256] = [0; 256];\n"
                    "  return t[x] + 0;\n"
                    "}\n"
                    "static seed8: [U8; 1] = [7; 1];\n"
                    "fn main() -> Int {\n"
                    "  let v: U8 = seed8[0];\n"
                    "  return idx8(v);\n"
                    "}\n",
                    "u8 parameter range fact");
    // Float let refinement: add_float_refinement_fact assumes the
    // discharged refinement for later obligations.
    expect_verified("fn f() -> F64\n"
                    "  [ ensures result >= 0.0; ]\n"
                    "{\n"
                    "  let y: F64 where y >= 0.0 = 1.5;\n"
                    "  return y;\n"
                    "}\n"
                    "fn main() -> Int { return 0; }\n",
                    "float refinement fact");
}

static void check_frames()
{
    // Direct write with an empty modifies frame:
    // frame_violation_diagnostic with an empty callee.
    expect_rejected("static hits: Int = 0;\n"
                    "fn bump() -> Unit [ modifies; ] {\n"
                    "  hits = 1;\n"
                    "  return;\n"
                    "}\n"
                    "fn main() -> Int { return 0; }\n",
                    "direct frame violation", "does not list");
    // Transitive write through a callee: the diagnostic names the
    // intermediate callee (non-empty callee arm).
    expect_rejected("static hits: Int = 0;\n"
                    "fn bump() -> Unit [ modifies hits; ] {\n"
                    "  hits = 1;\n"
                    "  return;\n"
                    "}\n"
                    "fn wrap() -> Unit [ modifies; ] {\n"
                    "  bump();\n"
                    "  return;\n"
                    "}\n"
                    "fn main() -> Int { return 0; }\n",
                    "transitive frame violation", "may write");
    // Listing the written static verifies.
    expect_verified("static hits: Int = 0;\n"
                    "fn bump() -> Unit [ modifies hits; ] {\n"
                    "  hits = 1;\n"
                    "  return;\n"
                    "}\n"
                    "fn main() -> Int { bump(); return 0; }\n",
                    "declared frame verifies");
}

static void check_opaque_and_hiding()
{
    // Returning an opaque MMIO read under an ensures over result:
    // reject_opaque_return_ensures.
    expect_rejected("fn read_reg(pm: cap phys.mem) -> U32 [\n"
                    "  ensures result > 0;\n"
                    "] {\n"
                    "  unsafe {\n"
                    "    let reg: Phys<U32> = phys<U32>(0xFE00_0000);\n"
                    "    return reg.read();\n"
                    "  }\n"
                    "}\n"
                    "fn main() -> Int { return 0; }\n",
                    "opaque return ensures",
                    "cannot prove ensures on opaque MMIO read result");
    // A local array hiding a static named by the function's
    // contract: reject_hiding_contract_static.
    expect_rejected("static buf: [Int; 2] = [0, 0];\n"
                    "fn f() -> Int [ requires buf[0] >= 0; ] {\n"
                    "  let buf: [Int; 2] = [1, 2];\n"
                    "  return buf[0];\n"
                    "}\n"
                    "fn main() -> Int { return f(); }\n",
                    "hiding contract static", "hides the static");
}

static void check_fuel()
{
    // Fuel obligation with a Bool parameter and a ghost snapshot
    // in scope: check_fuel_obligation's Bool binding and ghost
    // lowering arms. Sufficient fuel verifies, too little fails.
    expect_verified("fn sel(b: Bool, x: Int) -> Int\n"
                    "  [ ghost let before = x;\n"
                    "    fuel 100; ]\n"
                    "{\n"
                    "  if (b) { return x; }\n"
                    "  return 0;\n"
                    "}\n"
                    "fn main() -> Int { return sel(true, 1); }\n",
                    "fuel with bool param and ghost");
    expect_rejected("fn sel(b: Bool, x: Int) -> Int\n"
                    "  [ fuel 0; ]\n"
                    "{\n"
                    "  if (b) { return x; }\n"
                    "  return 0;\n"
                    "}\n"
                    "fn main() -> Int { return sel(true, 1); }\n",
                    "fuel bound exceeded", "fuel bound may be exceeded");
}

static void check_traversal()
{
    // While loop writing through a &mut array parameter with an
    // if/else join: collect_stmt_mut_refs (WhileStmt) and
    // fresh_cond_exit_state traversal.
    expect_verified("fn fill(buf: &mut [Int; 4], v: Int) -> Unit\n"
                    "{\n"
                    "  let i: Int = 0;\n"
                    "  while (i < 4)\n"
                    "    [ invariant 0 <= i && i <= 4;\n"
                    "      decreases 4 - i; ]\n"
                    "  {\n"
                    "    if (v > 0) { buf[i] = v; } else { buf[i] = 0; }\n"
                    "    i = i + 1;\n"
                    "  }\n"
                    "  return;\n"
                    "}\n"
                    "static arr: [Int; 4] = [0, 0, 0, 0];\n"
                    "fn main() -> Int { fill(&mut arr, 1); return 0; }\n",
                    "mut ref loop traversal");
    // A loop invariant that fails at entry is diagnosed.
    expect_rejected("fn f(n: Int) -> Int\n"
                    "  [ requires n >= 0; ]\n"
                    "{\n"
                    "  let i: Int = 0;\n"
                    "  while (i < n)\n"
                    "    [ invariant i >= 100;\n"
                    "      decreases n - i; ]\n"
                    "  { i = i + 1; }\n"
                    "  return i;\n"
                    "}\n"
                    "fn main() -> Int { return f(3); }\n",
                    "bad loop invariant entry",
                    "loop invariant does not hold at loop entry");
}

int main()
{
    check_unary_happy();
    check_unary_sad();
    check_snapshots();
    check_function_params();
    check_frames();
    check_opaque_and_hiding();
    check_fuel();
    check_traversal();
    std::cout << "verification_checker_cov7_tests: all passed\n";
    return 0;
}
