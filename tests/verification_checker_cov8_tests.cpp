// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage round 3 for checker.cpp. Targets (uncovered lines in
// /tmp/uncovered/checker.txt):
//  - lower_expr visit (L3567 lambda): UnaryExpr-attributed lines
//    3570, 3650, 3678-3680, 3684, 3716-3718, 3736, 3747, 3798,
//    3833-3843, 3856-3864, 3886-3891, 3912-3917, 3938, 3978,
//    3991, 4035, 4091 (body-position operators, strict_overflow
//    checks, float comparison, Phys read/write, unmodelled float
//    name). Lines 3710-3711, 3727, 3740 error returns are NOT
//    targeted: the type checker rejects those operand kinds first
//    (type_check.cpp check_expr_node UnaryExpr), so they are
//    second-line enforcement, unreachable via verify().
//  - CallExpr/len lines 4368, 4375, 4391-4395 (attributed to
//    lower_callee_snapshots L4366 in the report; the len error
//    returns 4377/4383/4389 are likewise type-checker-shadowed:
//    type_check.cpp validates len arity/arg/binding first).
//  - check_function (L9910): struct-slice params 10052-10071,
//    fixed struct-array params 10074-10077, slice params 10081,
//    float param refinement 10135.
//  - lower_callee_snapshots (L4921): Int/Bool ghost snapshots
//    re-lowered at call sites (4963-4967 Bool arm, 4957-4961 Int).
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

static void check_body_ops()
{
    // Body-position Int literal (L3570), Bool literal (L3650),
    // binary minus (L3747, L3833-3836) proved against ensures.
    expect_verified("fn f(x: Int) -> Int\n"
                    "  [ ensures result == x - 5; ]\n"
                    "{ return x - 5; }\n"
                    "fn g() -> Bool { return true; }\n"
                    "fn main() -> Int { return f(10); }\n",
                    "body minus and bool literal");
    // Hex Int literal lowers through the decimal conversion path.
    expect_verified("fn hex() -> Int\n"
                    "  [ ensures result == 16; ]\n"
                    "{ return 0x10; }\n"
                    "fn main() -> Int { return hex(); }\n",
                    "hex int literal");
    // Inequality in a body return (L3991 BangEqual arm).
    expect_verified("fn ne(a: Int, b: Int) -> Bool\n"
                    "{ return a != b; }\n"
                    "fn eq(a: Int, b: Int) -> Bool\n"
                    "{ return a == b; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "body equality and inequality");
    // Variable shift right: arithmetic-shift lowering (L3938,
    // L3978); a constant shift takes the constant path instead.
    expect_verified("fn shr(x: Int, s: Int) -> Int\n"
                    "  [ requires s >= 0 && s < 64;\n"
                    "    ensures result == x >> s; ]\n"
                    "{ return x >> s; }\n"
                    "fn shrc(x: Int) -> Int { return x >> 2; }\n"
                    "fn main() -> Int { return shr(64, 2) + shrc(64); }\n",
                    "shift right variable and constant");
    // Bitwise body ops sharing the bit-vector lowering block.
    expect_verified("fn bits(x: Int) -> Int\n"
                    "{ return (x & 12) | (x ^ 3); }\n"
                    "fn shl(x: Int) -> Int { return x << 2; }\n"
                    "fn main() -> Int { return bits(9) + shl(2); }\n",
                    "body bitwise ops");
}

static void check_strict_overflow()
{
    // strict_overflow checks inside lower_expr: unary minus
    // (L3716-3718), +/- (L3838-3841), * (L3859-3862), /
    // (L3886-3891) and % (L3912-3917). Bounded inputs verify.
    expect_verified("fn f(x: Int) -> Int\n"
                    "  [ requires x >= 0 && x <= 100;\n"
                    "    strict_overflow; ensures result >= 0 - 100; ]\n"
                    "{\n"
                    "  let a: Int = -x;\n"
                    "  let b: Int = x + x;\n"
                    "  let c: Int = x - 1;\n"
                    "  let d: Int = x * 2;\n"
                    "  let e: Int = x / 2;\n"
                    "  let g: Int = x % 7;\n"
                    "  return b + c + d + e + g + a;\n"
                    "}\n"
                    "fn main() -> Int { return f(10); }\n",
                    "strict overflow bounded arithmetic");
    // Unbounded addition and negation can overflow: rejected.
    expect_rejected("fn f(x: Int) -> Int [ strict_overflow; ]\n"
                    "{ return x + 1; }\n"
                    "fn main() -> Int { return f(1); }\n",
                    "strict overflow add",
                    "possible integer overflow in "
                    "'strict_overflow' function");
    expect_rejected("fn f(x: Int) -> Int [ strict_overflow; ]\n"
                    "{ return -x; }\n"
                    "fn main() -> Int { return f(1); }\n",
                    "strict overflow negate",
                    "possible integer overflow in "
                    "'strict_overflow' function");
    expect_rejected("fn f(x: Int, y: Int) -> Int [ strict_overflow; ]\n"
                    "{ return x / y; }\n"
                    "fn main() -> Int { return f(1, 1); }\n",
                    "strict overflow divide",
                    "possible integer overflow in "
                    "'strict_overflow' function");
}

static void check_float_body()
{
    // Float ordering comparison lowered in a body condition:
    // float BinaryExpr switch Greater arm (L3798).
    expect_verified("fn pick(a: F64, b: F64) -> Int\n"
                    "{\n"
                    "  if (a > b) { return 1; }\n"
                    "  if (a < b) { return 2; }\n"
                    "  return 0;\n"
                    "}\n"
                    "fn main() -> Int { return pick(f64(1), f64(2)); }\n",
                    "float comparison in body condition");
    // An unmodelled float binding (float-signature call result)
    // used later: NameExpr fail-closed diagnostic (L3678-3680).
    expect_rejected("fn gf() -> F64 { return 1.5; }\n"
                    "fn f() -> F64\n"
                    "{\n"
                    "  let t: F64 = gf();\n"
                    "  let u: F64 = t;\n"
                    "  return u;\n"
                    "}\n"
                    "fn main() -> Int { return 0; }\n",
                    "unmodelled float name",
                    "verification cannot model the floating-point "
                    "value 't' here");
}

static void check_phys_body()
{
    // Phys literal (L4035), read (PhysReadExpr) and write
    // (L4091 PhysWriteExpr) in body positions, verified.
    expect_verified("fn sink(u: Unit) -> Int { return 0; }\n"
                    "fn main(pm: cap phys.mem) -> Int {\n"
                    "  unsafe {\n"
                    "    let fb: Phys<U32> = phys<U32>(0xFD00_0000);\n"
                    "    return sink(fb.write(0xFF8800));\n"
                    "  }\n"
                    "}\n",
                    "phys write in body");
    expect_verified("fn main(pm: cap phys.mem) -> Int {\n"
                    "  unsafe {\n"
                    "    let reg: Phys<U32> = phys<U32>(0xFE00_0000);\n"
                    "    let v: Int = reg.read();\n"
                    "    return v;\n"
                    "  }\n"
                    "}\n",
                    "phys read in body");
    // A phys literal as a read() base lowers through the PhysExpr
    // branch (L4035) itself, unlike a let-bound Phys name.
    expect_verified("fn main(pm: cap phys.mem) -> Int {\n"
                    "  unsafe {\n"
                    "    return phys<U32>(0xFE00_0000).read();\n"
                    "  }\n"
                    "}\n",
                    "phys literal read base");
    // A phys literal passed directly as a call argument, and a
    // write() result bound to a Unit local: both are value
    // positions lowered through lower_expr (PhysExpr L4035 and
    // PhysWriteExpr L4091), unlike statement-position writes.
    expect_verified("fn take_phys(p: Phys<U32>) -> Int { return 0; }\n"
                    "fn main(pm: cap phys.mem) -> Int {\n"
                    "  unsafe {\n"
                    "    return take_phys(phys<U32>(0xFD00_0000));\n"
                    "  }\n"
                    "}\n",
                    "phys literal call argument");
    expect_verified("fn poke(pm: cap phys.mem) -> Unit {\n"
                    "  unsafe {\n"
                    "    let fb: Phys<U32> = phys<U32>(0xFD00_0000);\n"
                    "    return fb.write(0xFF8800);\n"
                    "  }\n"
                    "}\n"
                    "fn main() -> Int { return 0; }\n",
                    "phys write unit return");
    // A phys literal returned directly as a Phys value.
    expect_verified("fn make(pm: cap phys.mem) -> Phys<U32> {\n"
                    "  unsafe { return phys<U32>(0xFE00_0000); }\n"
                    "}\n"
                    "fn main() -> Int { return 0; }\n",
                    "phys literal direct return");
    // Bitwise complement in a body return (Tilde branch L3736).
    expect_verified("fn inv(x: Int) -> Int\n"
                    "  [ ensures result == -x - 1; ]\n"
                    "{ return ~x; }\n"
                    "fn main() -> Int { return inv(3); }\n",
                    "tilde body return");
}

static void check_len_and_slices()
{
    // len() on a fixed array: CallExpr branch (L4368) and the
    // fixed-length arm (L4391, L4393-4395).
    expect_verified("fn f() -> Int\n"
                    "  [ ensures result == 3; ]\n"
                    "{\n"
                    "  let a: [Int; 3] = [10, 20, 30];\n"
                    "  return len(a);\n"
                    "}\n"
                    "fn main() -> Int { return f(); }\n",
                    "len of fixed array");
    // len() on a slice param: symbolic-length arm (L4391-4392)
    // and check_function slice binding (L10081).
    expect_verified("fn sz(a: &[Int]) -> Int { return len(a); }\n"
                    "fn main() -> Int {\n"
                    "  let m: [Int; 2] = [1, 2];\n"
                    "  return sz(&m);\n"
                    "}\n",
                    "len of slice param");
    // Callee snapshots re-lowered at the call site
    // (lower_callee_snapshots L4921): Int arm (L4957-4961) and
    // Bool arm (L4963-4967) via two ghost lets.
    expect_verified("fn pick(x: Int, b: Bool) -> Int\n"
                    "  [ ghost let doubled = x + x;\n"
                    "    ghost let was_pos = x > 0;\n"
                    "    ensures result == doubled; ]\n"
                    "{ return x + x; }\n"
                    "fn main() -> Int [ ensures result == 10; ] {\n"
                    "  let y: Int = pick(5, true);\n"
                    "  return y;\n"
                    "}\n",
                    "callee snapshots at call site");
    // A ghost snapshot over an inequality lowers the BinaryExpr
    // equality arm (L3990-3991) through lower_expr, in the callee
    // and again at the call site.
    expect_verified("fn cmp(x: Int) -> Int\n"
                    "  [ ghost let diff = x != 0;\n"
                    "    ensures result == x; ]\n"
                    "{ return x; }\n"
                    "fn main() -> Int { return cmp(3); }\n",
                    "inequality ghost snapshot");
}

static void check_struct_params()
{
    // Struct slice param (check_function L10052-10071): symbolic
    // slice length plus per-field symbols for &[Pt].
    expect_verified("struct Pt { x: Int; y: Int; }\n"
                    "fn f(a: &[Pt]) -> Int { return len(a); }\n"
                    "fn main() -> Int {\n"
                    "  let pts: [Pt; 2] = [Pt{ x: 1, y: 2 }; 2];\n"
                    "  return f(&pts);\n"
                    "}\n",
                    "struct slice param");
    // Fixed struct-array ref param (L10074-10077):
    // declare_struct_array_var for &[Pt; 2] (param_array_info is
    // only populated for reference array params).
    expect_verified("struct Pt { x: Int; y: Int; }\n"
                    "fn f(a: &[Pt; 2]) -> Int\n"
                    "{ return a[0].x + a[1].y; }\n"
                    "fn main() -> Int {\n"
                    "  let pts: [Pt; 2] = [Pt{ x: 1, y: 2 }; 2];\n"
                    "  return f(&pts);\n"
                    "}\n",
                    "fixed struct array param");
    // Struct slice element field read in the callee body.
    expect_verified("struct Pt { x: Int; y: Int; }\n"
                    "fn f(a: &[Pt]) -> Int\n"
                    "  [ requires len(a) >= 1; ]\n"
                    "{ return a[0].x; }\n"
                    "fn main() -> Int {\n"
                    "  let pts: [Pt; 2] = [Pt{ x: 7, y: 2 }; 2];\n"
                    "  return f(&pts);\n"
                    "}\n",
                    "struct slice field read");
}

static void check_float_param_refinement()
{
    // Float param refinement assumed as an exact real fact
    // (check_function L10135).
    expect_verified("fn f(v: F64 where v >= 0.0) -> F64\n"
                    "{ return v; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "float param refinement");
    expect_verified("fn f(v: F32 where v <= 1.0) -> F32\n"
                    "{ return v; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "f32 param refinement");
}

int main()
{
    check_body_ops();
    check_strict_overflow();
    check_float_body();
    check_phys_body();
    check_len_and_slices();
    check_struct_params();
    check_float_param_refinement();
    std::cout << "verification_checker_cov8_tests: all passed\n";
    return 0;
}
