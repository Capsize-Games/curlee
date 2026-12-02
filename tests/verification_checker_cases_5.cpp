// SPDX-License-Identifier: Apache-2.0
#include "verification_checker_test_support.h"
using namespace checker_test_support;
void run_added_verification_checker_cases_1();
void run_added_verification_checker_cases_2();
void run_added_verification_checker_cases_3();
void run_added_verification_checker_cases_4();
void run_added_verification_checker_cases_6();

static void added_case_401()
{
    // A decreases variant that mentions a ghost call (with canceling
    // terms, so entry and preservation still prove) exercises the cost
    // scan's call-argument walk without tripping it: the shadowed body
    // name is never mentioned.
    {
        const std::string source =
            "ghost fn gid(x: Int) -> Int { return x; }\n"
            "fn main(n: Int) -> Int [ requires n >= 0; requires n <= 5; fuel "
            "500; ] {\n"
            "  let i: Int = 0;\n"
            "  while (i < n)\n"
            "    [ decreases (n - i) + gid(n) - gid(n); ]\n"
            "  {\n"
            "    let q: Int = 1;\n"
            "    i = i + 1;\n"
            "  }\n"
            "  return i;\n"
            "}\n";
        const auto verified =
            verify_program(source, "ghost call decreases no shadow");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected unmentioned-shadow decreases to verify");
        }
    }
}

static void added_case_402()
{
    // A decreases variant mentioning a parameter shadowed by a body let
    // is rejected before any bound is accepted.
    {
        const std::string source = "fn main(n: Int, q: Int) -> Int [ requires "
                                   "n >= 0; requires q > 0; fuel 500; ] {\n"
                                   "  let i: Int = 0;\n"
                                   "  while (i < n)\n"
                                   "    [ decreases n - i + q; ]\n"
                                   "  {\n"
                                   "    let q: Int = 1;\n"
                                   "    i = i + 1;\n"
                                   "  }\n"
                                   "  return i;\n"
                                   "}\n";
        const auto verified =
            verify_program(source, "shadowed decreases variant");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected shadowed decreases variant to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "references a name shadowed in the loop body"))
        {
            fail("expected shadowing diagnostic for decreases variant");
        }
    }
}

static void added_case_403()
{
    // The same shadowing rejection fires when the shadowed name reaches
    // the variant through a ghost call argument: the call terms cancel,
    // so the entry and preservation proofs pass and the cost scan runs.
    {
        const std::string source =
            "ghost fn gid(x: Int) -> Int { return x; }\n"
            "fn main(n: Int, q: Int) -> Int [ requires n >= 0; fuel 500; ] {\n"
            "  let i: Int = 0;\n"
            "  while (i < n)\n"
            "    [ decreases (n - i) + gid(q) - gid(q); ]\n"
            "  {\n"
            "    let q: Int = 1;\n"
            "    i = i + 1;\n"
            "  }\n"
            "  return i;\n"
            "}\n";
        const auto verified =
            verify_program(source, "shadowed decreases call argument");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected shadowed call-argument variant to fail "
                 "verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "references a name shadowed in the loop body"))
        {
            fail("expected shadowing diagnostic for call-argument variant");
        }
    }
}

static void added_case_404()
{
    // A symbolic index into a struct array fails the bounds obligation
    // discharged while resolving the field access.
    {
        const std::string source = "struct Pt { x: Int; }\n"
                                   "fn main(i: Int) -> Int {\n"
                                   "  let pts: [Pt; 2] = [Pt{ x: 1 }; 2];\n"
                                   "  return pts[i].x;\n"
                                   "}\n";
        const auto verified =
            verify_program(source, "struct array symbolic read");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected struct array symbolic read to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "array index out of bounds for 'pts'"))
        {
            fail("expected bounds diagnostic for struct array symbolic read");
        }
    }
}

static void added_case_405()
{
    // A symbolic store index with no bounding facts fails the store's
    // bounds obligation.
    {
        const std::string source = "fn main(i: Int) -> Int {\n"
                                   "  let a: [Int; 2] = [1, 2];\n"
                                   "  a[i] = 5;\n"
                                   "  return 0;\n"
                                   "}\n";
        const auto verified = verify_program(source, "symbolic store index");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected symbolic store index to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "array index out of bounds for 'a'"))
        {
            fail("expected bounds diagnostic for symbolic store index");
        }
    }
}

static void added_case_406()
{
    // A symbolic index into a struct array fails the write path's bounds
    // obligation as well.
    {
        const std::string source = "struct Pt { x: Int; }\n"
                                   "fn main(i: Int) -> Int {\n"
                                   "  let pts: [Pt; 2] = [Pt{ x: 1 }; 2];\n"
                                   "  pts[i].x = 5;\n"
                                   "  return 0;\n"
                                   "}\n";
        const auto verified =
            verify_program(source, "struct array symbolic write");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected struct array symbolic write to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "array index out of bounds for 'pts'"))
        {
            fail("expected bounds diagnostic for struct array symbolic write");
        }
    }
}

static void added_case_407()
{
    // A struct literal field that reads out of bounds fails while the
    // literal's fields are lowered.
    {
        const std::string source = "struct Pt { x: Int; }\n"
                                   "fn main(i: Int) -> Int {\n"
                                   "  let a: [Int; 2] = [1, 2];\n"
                                   "  let p: Pt = Pt{ x: a[i] };\n"
                                   "  return 0;\n"
                                   "}\n";
        const auto verified =
            verify_program(source, "struct literal oob field");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected struct literal oob field to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "array index out of bounds for 'a'"))
        {
            fail("expected bounds diagnostic for struct literal oob field");
        }
    }
}

static void added_case_408()
{
    // A struct-array member read in a walked call argument fails the
    // walk's bounds obligation.
    {
        const std::string source =
            "struct Pt { x: Int; }\n"
            "fn h(n: Int, y: F32) -> Int { return n; }\n"
            "fn main(i: Int) -> Int {\n"
            "  let pts: [Pt; 2] = [Pt{ x: 1 }; 2];\n"
            "  let f: F32 = 1.0;\n"
            "  return h(pts[i].x, f);\n"
            "}\n";
        const auto verified =
            verify_program(source, "walked struct member oob");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected walked struct member oob to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "array index out of bounds for 'pts'"))
        {
            fail("expected bounds diagnostic for walked struct member oob");
        }
    }
}

static void added_case_409()
{
    // A ghost snapshot of a float literal is rejected: floats have no
    // solver carrier.
    {
        const std::string source = "fn main() -> Int {\n"
                                   "  ghost let g = 1.5;\n"
                                   "  return 0;\n"
                                   "}\n";
        const auto verified = verify_program(source, "ghost let float");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected ghost float snapshot to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "ghost snapshots of floating-point values are not supported"))
        {
            fail("expected float diagnostic for ghost float let");
        }
    }
}

static void added_case_410()
{
    // Float subtraction discharges the magnitude obligation path.
    {
        const std::string source = "fn f(x: F32, y: F32) -> F32 [ ensures "
                                   "result > 0.0; ] { return x - y; }\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "float subtraction");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected float subtraction to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "floating-point magnitude obligation not discharged"))
        {
            fail("expected magnitude diagnostic for float subtraction");
        }
    }
}

static void added_case_411()
{
    // Float multiplication of two symbolic terms is rejected.
    {
        const std::string source = "fn f(x: F32, y: F32) -> F32 [ ensures "
                                   "result > 0.0; ] { return x * y; }\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "float multiplication");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected float multiplication to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "non-linear multiplication of two floating-point terms is not "
                "supported"))
        {
            fail("expected non-linear diagnostic for float multiplication");
        }
    }
}

static void added_case_412()
{
    // Float division by a symbolic divisor is rejected.
    {
        const std::string source = "fn f(x: F32, y: F32) -> F32 [ ensures "
                                   "result > 0.0; ] { return x / y; }\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "float division");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected float division to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "division by a non-constant floating-point divisor is not "
                "supported"))
        {
            fail("expected divisor diagnostic for float division");
        }
    }
}

static void added_case_413()
{
    // Bitwise xor and logical shift on variables verify.
    {
        const std::string source = "fn main(x: Int, y: Int) -> Int {\n"
                                   "  let a: Int = x ^ y;\n"
                                   "  let b: Int = x >> 1;\n"
                                   "  return a + b;\n"
                                   "}\n";
        const auto verified = verify_program(source, "bitwise xor and shift");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected bitwise xor and shift to verify");
        }
    }
}

static void added_case_414()
{
    // Equivalent straight-line bodies verify by product construction
    // (issue #264): shared inputs, per-side return terms, and an
    // unsatisfiable `r_A != r_B` obligation.
    {
        const std::string source = "fn old_total(x: Int) -> Int {\n"
                                   "  let y: Int = x + 1;\n"
                                   "  return y + 1;\n"
                                   "}\n"
                                   "fn new_total(x: Int) -> Int {\n"
                                   "  return x + 2;\n"
                                   "}\n"
                                   "equiv new_total == old_total forall x "
                                   "where x >= 0;\n";
        const auto verified = verify_program(source, "equiv straightline");
        if (!std::holds_alternative<curlee::verification::Verified>(
                verified))
        {
            fail("expected equivalent bodies to verify");
        }
    }
    // Boolean parameters flow through the same product construction.
    {
        const std::string source = "fn f(b: Bool) -> Bool {\n"
                                   "  return b;\n"
                                   "}\n"
                                   "fn g(b: Bool) -> Bool {\n"
                                   "  return b;\n"
                                   "}\n"
                                   "equiv f == g forall b;\n";
        const auto verified = verify_program(source, "equiv bool");
        if (!std::holds_alternative<curlee::verification::Verified>(
                verified))
        {
            fail("expected equivalent boolean bodies to verify");
        }
    }
}

static void added_case_415()
{
    // A planted behavioral difference fails with a span-precise
    // counterexample: the compile-time regression-test replacement.
    // The `where x == 3` guard forces the model input.
    {
        const std::string source = "fn legacy_sum(x: Int) -> Int {\n"
                                   "  return x + 1;\n"
                                   "}\n"
                                   "fn buggy_sum(x: Int) -> Int {\n"
                                   "  return x + 2;\n"
                                   "}\n"
                                   "equiv buggy_sum == legacy_sum forall x "
                                   "where x == 3;\n";
        const auto verified = verify_program(source, "equiv off-by-one");
        if (!std::holds_alternative<
                std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected the off-by-one equivalence to fail");
        }
        const auto& diags =
            std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "differ on some input"))
        {
            fail("expected the equivalence counterexample diagnostic");
        }
        if (!any_note_has_prefix(diags, "goal: "))
        {
            fail("expected a goal note for the equivalence failure");
        }
        if (!any_note_has_substr(diags, "x@0 = 3"))
        {
            fail("expected the forced input in the model note");
        }
        if (!any_note_has_prefix(diags, "hint:"))
        {
            fail("expected a hint note for the equivalence failure");
        }
    }
}

static void added_case_416()
{
    // The relational `ensures result == old_sum(v)` clause (issue
    // #264 form B) proves when bodies agree and fails with a
    // counterexample when they differ.
    {
        const std::string ok = "ghost fn old_sum(v: Int) -> Int {\n"
                               "  return v;\n"
                               "}\n"
                               "fn new_sum(v: Int) -> Int [\n"
                               "  ensures result == old_sum(v);\n"
                               "] {\n"
                               "  return v;\n"
                               "}\n";
        const auto verified = verify_program(ok, "equiv ghost ensures");
        if (!std::holds_alternative<curlee::verification::Verified>(
                verified))
        {
            fail("expected the ghost ensures form to verify");
        }
    }
    {
        const std::string bad = "ghost fn old_sum(v: Int) -> Int {\n"
                                "  return v;\n"
                                "}\n"
                                "fn new_sum(v: Int) -> Int [\n"
                                "  requires v == 3;\n"
                                "  ensures result == old_sum(v);\n"
                                "] {\n"
                                "  return v + 1;\n"
                                "}\n";
        const auto verified =
            verify_program(bad, "equiv ghost ensures mismatch");
        if (!std::holds_alternative<
                std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected the ghost ensures mismatch to fail");
        }
        const auto& diags =
            std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "ensures clause not satisfied"))
        {
            fail("expected an ensures failure for the mismatch");
        }
    }
}

static void added_case_417()
{
    // Loop-bearing bodies fail closed until loop invariants land
    // (issue #261): no silent single-pass equivalence proof.
    {
        const std::string source = "fn sum_a(n: Int) -> Int [\n"
                                   "  requires n >= 0;\n"
                                   "] {\n"
                                   "  let total: Int = 0;\n"
                                   "  let i: Int = 0;\n"
                                   "  while (i < n)\n"
                                   "    [ invariant 0 <= i && i <= n;\n"
                                   "      decreases n - i; ]\n"
                                   "  {\n"
                                   "    total = total + i;\n"
                                   "    i = i + 1;\n"
                                   "  }\n"
                                   "  return total;\n"
                                   "}\n"
                                   "fn sum_b(n: Int) -> Int [\n"
                                   "  requires n >= 0;\n"
                                   "] {\n"
                                   "  let total: Int = 0;\n"
                                   "  let i: Int = 0;\n"
                                   "  while (i < n)\n"
                                   "    [ invariant 0 <= i && i <= n;\n"
                                   "      decreases n - i; ]\n"
                                   "  {\n"
                                   "    total = total + i;\n"
                                   "    i = i + 1;\n"
                                   "  }\n"
                                   "  return total;\n"
                                   "}\n"
                                   "equiv sum_a == sum_b forall n;\n";
        const auto verified = verify_program(source, "equiv loop");
        if (!std::holds_alternative<
                std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected loop equivalence to fail closed");
        }
        const auto& diags =
            std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "outside the straight-line"))
        {
            fail("expected the loop fail-closed diagnostic");
        }
    }
}

static void added_case_418()
{
    // Stateful equivalence: two copy orders over `&mut` arrays agree
    // on every final element, and a planted wrong-index write fails.
    {
        const std::string ok = "fn copy_fwd(src: &[Int; 4], "
                               "dst: &mut [Int; 4]) -> Unit {\n"
                               "  dst[0] = src[0];\n"
                               "  dst[1] = src[1];\n"
                               "  dst[2] = src[2];\n"
                               "  dst[3] = src[3];\n"
                               "}\n"
                               "fn copy_rev(src: &[Int; 4], "
                               "dst: &mut [Int; 4]) -> Unit {\n"
                               "  dst[3] = src[3];\n"
                               "  dst[2] = src[2];\n"
                               "  dst[1] = src[1];\n"
                               "  dst[0] = src[0];\n"
                               "}\n"
                               "equiv copy_fwd == copy_rev forall src, dst;\n";
        const auto verified = verify_program(ok, "equiv transfer");
        if (!std::holds_alternative<curlee::verification::Verified>(
                verified))
        {
            fail("expected the transfer versions to verify");
        }
    }
    {
        const std::string bad = "fn copy_ok(src: &[Int; 4], "
                                "dst: &mut [Int; 4]) -> Unit {\n"
                                "  dst[0] = src[0];\n"
                                "  dst[1] = src[1];\n"
                                "}\n"
                                "fn copy_bad(src: &[Int; 4], "
                                "dst: &mut [Int; 4]) -> Unit {\n"
                                "  dst[0] = src[1];\n"
                                "  dst[1] = src[1];\n"
                                "}\n"
                                "equiv copy_ok == copy_bad forall src, dst;\n";
        const auto verified =
            verify_program(bad, "equiv transfer mismatch");
        if (!std::holds_alternative<
                std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected the transfer mismatch to fail");
        }
        const auto& diags =
            std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "differ on some input"))
        {
            fail("expected a counterexample for the transfer mismatch");
        }
        if (!any_note_has_substr(diags, "'dst'"))
        {
            fail("expected the goal note to name the array");
        }
    }
    // A side with both a return value and a `&mut` parameter compares
    // both observables.
    {
        const std::string source = "fn bump_v1(a: &[Int; 2], "
                                   "m: &mut [Int; 2]) -> Int {\n"
                                   "  m[0] = a[0] + 1;\n"
                                   "  return m[0];\n"
                                   "}\n"
                                   "fn bump_v2(a: &[Int; 2], "
                                   "m: &mut [Int; 2]) -> Int {\n"
                                   "  m[0] = a[0] + 1;\n"
                                   "  return m[0];\n"
                                   "}\n"
                                   "equiv bump_v1 == bump_v2 forall a, m;\n";
        const auto verified = verify_program(source, "equiv mixed");
        if (!std::holds_alternative<curlee::verification::Verified>(
                verified))
        {
            fail("expected the mixed version to verify");
        }
    }
}

static void added_case_420()
{
    // Fail-closed shapes stay errors, never silent passes: extern
    // bodies, calls in bodies, unresolvable guards, and declarations
    // with no observable output to compare.
    {
        const std::string source = "extern fn e(x: Int) -> Int;\n"
                                   "fn f(x: Int) -> Int {\n"
                                   "  return x;\n"
                                   "}\n"
                                   "equiv e == f forall x;\n";
        const auto verified = verify_program(source, "equiv extern");
        if (!std::holds_alternative<
                std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected extern equivalence to fail");
        }
        const auto& diags =
            std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "assumed, not verified"))
        {
            fail("expected the extern fail-closed diagnostic");
        }
    }
    {
        const std::string source = "fn g(x: Int) -> Int {\n"
                                   "  return x;\n"
                                   "}\n"
                                   "fn f(x: Int) -> Int {\n"
                                   "  return g(x);\n"
                                   "}\n"
                                   "equiv f == g forall x;\n";
        const auto verified = verify_program(source, "equiv call");
        if (!std::holds_alternative<
                std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected call-bearing equivalence to fail");
        }
        const auto& diags =
            std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "function call"))
        {
            fail("expected the call fail-closed diagnostic");
        }
    }
    {
        const std::string source = "fn f(x: Int) -> Int {\n"
                                   "  return x;\n"
                                   "}\n"
                                   "fn g(x: Int) -> Int {\n"
                                   "  return x;\n"
                                   "}\n"
                                   "equiv f == g forall x where zzz > 0;\n";
        const auto verified = verify_program(source, "equiv guard");
        if (!std::holds_alternative<
                std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected the bad-guard equivalence to fail");
        }
        const auto& diags =
            std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "cannot use the 'where' guard"))
        {
            fail("expected the guard fail-closed diagnostic");
        }
    }
    {
        const std::string source = "fn f() -> Unit {\n"
                                   "  return;\n"
                                   "}\n"
                                   "fn g() -> Unit {\n"
                                   "  return;\n"
                                   "}\n"
                                   "equiv f == g;\n";
        const auto verified = verify_program(source, "equiv vacuous");
        if (!std::holds_alternative<
                std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected the vacuous equivalence to fail");
        }
        const auto& diags =
            std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "no observable output"))
        {
            fail("expected the vacuous fail-closed diagnostic");
        }
    }
}

static void added_case_419()
{
    // A contract-block ghost snapshot inside an equivalence side is
    // lowered on that side's entry symbols and composes with the
    // relational check (issue #264 form C).
    {
        const std::string source = "fn f(x: Int) -> Int [\n"
                                   "  ghost let t = x + 1;\n"
                                   "  ensures result == t + 1;\n"
                                   "] {\n"
                                   "  return x + 2;\n"
                                   "}\n"
                                   "fn g(x: Int) -> Int [\n"
                                   "  ensures result == x + 2;\n"
                                   "] {\n"
                                   "  return x + 2;\n"
                                   "}\n"
                                   "equiv f == g forall x;\n";
        const auto verified =
            verify_program(source, "equiv ghost snapshot");
        if (!std::holds_alternative<curlee::verification::Verified>(
                verified))
        {
            fail("expected the snapshot equivalence to verify");
        }
    }
}

static void added_case_421()
{
    // A matching interface (identical requires/ensures, two entries) verifies:
    // the implementation accepts everything advertised and delivers
    // everything guaranteed.
    {
        const std::string source = R"(
fn get(x: Int) -> Int [ requires x >= 0; ensures result >= x; ] {
  return x;
}
fn put(x: Int) -> Int {
  return x;
}
interface m {
  fn get(x: Int) -> Int [ requires x >= 0; ensures result >= x; ];
  fn put(x: Int) -> Int;
}
fn main() -> Int {
  return get(3) + put(4);
}
)";
        const auto verified = verify_program(source, "matching interface");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected matching interface to verify");
        }
    }
}

static void added_case_422()
{
    // Requires are contravariant: an implementation that demands more than
    // the interface advertises is rejected.
    {
        const std::string source = R"(
fn get(x: Int) -> Int [ requires x >= 10; ] {
  return x;
}
interface m {
  fn get(x: Int) -> Int [ requires x >= 0; ];
}
fn main() -> Int {
  return 0;
}
)";
        const auto verified =
            verify_program(source, "narrowing requires interface");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected narrowing requires interface to fail");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "implementation requires more than the interface advertises"))
        {
            fail("expected contravariance diagnostic for requires");
        }
    }
}

static void added_case_423()
{
    // Ensures are covariant: an implementation that delivers less than the
    // interface guarantees is rejected.
    {
        const std::string source = R"(
fn get(x: Int) -> Int [ ensures result == x; ] {
  return x;
}
interface m {
  fn get(x: Int) -> Int [ ensures result == x + 1; ];
}
fn main() -> Int {
  return 0;
}
)";
        const auto verified =
            verify_program(source, "weakening ensures interface");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected weakening ensures interface to fail");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "interface ensures clause not satisfied by implementation"))
        {
            fail("expected covariance diagnostic for ensures");
        }
    }
}

static void added_case_424()
{
    // An entry with no matching implementation is rejected.
    {
        const std::string source = R"(
fn get(x: Int) -> Int {
  return x;
}
interface m {
  fn nope(x: Int) -> Int;
}
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "missing impl interface");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected missing-implementation interface to fail");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "but no such function is available"))
        {
            fail("expected missing-implementation diagnostic");
        }
    }
    // A String entry with no implementation is rejected the same way:
    // String is modelled now, so the missing implementation is the
    // failure, not an unsupported type.
    {
        const std::string source = R"(
interface m {
  fn nope(x: String) -> Int;
}
fn main() -> Int {
  return 0;
}
)";
        const auto verified =
            verify_program(source, "String entry interface");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected String entry without implementation to fail");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "but no such function is available"))
        {
            fail("expected missing-implementation diagnostic for entry");
        }
    }
}

static void added_case_425()
{
    // An entry with a different arity than the implementation is rejected.
    {
        const std::string source = R"(
fn get(x: Int) -> Int {
  return x;
}
interface m {
  fn get(x: Int, y: Int) -> Int;
}
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "arity interface");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected arity-mismatched interface to fail");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "declares a different number of parameters"))
        {
            fail("expected arity diagnostic for interface entry");
        }
    }
}

static void added_case_426()
{
    // An entry with different parameter types than the implementation is
    // rejected.
    {
        const std::string source = R"(
fn get(x: Int) -> Int {
  return x;
}
interface m {
  fn get(x: Bool) -> Int;
}
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "param kind interface");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected param-mismatched interface to fail");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "declares different parameter types"))
        {
            fail("expected parameter-type diagnostic for interface entry");
        }
    }
}

static void added_case_427()
{
    // An entry with a different return type than the implementation is
    // rejected.
    {
        const std::string source = R"(
fn get(x: Int) -> Int {
  return x;
}
interface m {
  fn get(x: Int) -> Bool;
}
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "return kind interface");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected return-mismatched interface to fail");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "declares a different return type"))
        {
            fail("expected return-type diagnostic for interface entry");
        }
    }
}

static void added_case_428()
{
    // Non-scalar contracts skip clause implication (the #263 state
    // vocabulary is out of scope) while the signature match is still
    // enforced: even an unsatisfiable entry ensures passes here.
    {
        const std::string source = R"(
struct Pt {
  x: Int;
}
fn get(p: Pt) -> Int {
  return 0;
}
interface m {
  fn get(p: Pt) -> Int [ ensures result == 1; ];
}
fn main() -> Int {
  return 0;
}
)";
        const auto verified =
            verify_program(source, "non-scalar interface skip");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected non-scalar interface to skip implications");
        }
    }
}

static void added_case_429()
{
    // A float-bearing implementation reports its own clause diagnostics;
    // the interface pass stays silent about the same entry. The
    // implementation's upper bound keeps the return finite so the F3
    // magnitude obligation discharges.
    {
        const std::string source = R"(
fn f(x: F32) -> F32 [ requires x >= 0.0; requires x <= 100.0; ensures result >= 0.0; ] {
  return x;
}
interface m {
  fn f(x: F32) -> F32 [ requires x >= 0.0; ensures result >= 0.0; ];
}
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "float interface skip");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected float interface to verify");
        }
    }
}

static void added_case_430()
{
    // An entry whose parameter type differs from the implementation
    // (String entry, Int implementation) is rejected on the mismatch.
    {
        const std::string source = R"(
fn get(x: Int) -> Int {
  return x;
}
interface m {
  fn get(x: String) -> Int;
}
fn main() -> Int {
  return 0;
}
)";
        const auto verified =
            verify_program(source, "unsupported entry param interface");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected unsupported entry parameter to fail");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "declares different parameter types"))
        {
            fail("expected parameter-mismatch diagnostic for entry");
        }
    }
}

static void added_case_431()
{
    // An entry without a return type cannot be compared against the
    // implementation. Type checking is bypassed on purpose (it rejects
    // the missing return first), so the return type is dropped after a
    // successful type check to reach the verifier directly.
    {
        const std::string source = R"(
fn get(x: Int) -> Int {
  return x;
}
interface m {
  fn get(x: Int) -> Int [ requires x >= 0; ];
}
fn main() -> Int {
  return get(1);
}
)";
        curlee::parser::Program program =
            parse_program_or_fail(source, "untyped entry interface");
        const auto typed = curlee::types::type_check(program);
        if (!std::holds_alternative<curlee::types::TypeInfo>(typed))
        {
            fail("expected type checking to succeed before mutation");
        }
        program.interfaces[0].entries[0].return_type.reset();
        const auto verified = curlee::verification::verify(
            program, std::get<curlee::types::TypeInfo>(typed));
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected return-less entry to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "must declare a return type"))
        {
            fail("expected missing-return diagnostic for entry");
        }
    }
}

static void added_case_432()
{
    // An entry whose return type differs from the implementation
    // (String entry, Int implementation) is rejected on the mismatch.
    {
        const std::string source = R"(
fn get(x: Int) -> Int {
  return x;
}
interface m {
  fn get(x: Int) -> String;
}
fn main() -> Int {
  return 0;
}
)";
        const auto verified =
            verify_program(source, "unsupported entry return interface");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected unsupported entry return to fail");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "declares a different return type"))
        {
            fail("expected return-mismatch diagnostic for entry return");
        }
    }
}

static void added_case_433()
{
    // An entry clause that fails to lower aborts the entry check.
    {
        const std::string source = R"(
fn get(x: Int) -> Int {
  return x;
}
interface m {
  fn get(x: Int) -> Int [ requires y >= 0; ];
}
fn main() -> Int {
  return 0;
}
)";
        const auto verified =
            verify_program(source, "unlowerable entry interface");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected unlowerable entry clause to fail");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "unknown predicate name 'y'"))
        {
            fail("expected unknown-name diagnostic for entry clause");
        }
    }
}

static void added_case_434()
{
    // An implementation clause that fails to lower aborts the entry check
    // (the implementation's own check reports the same clause first).
    {
        const std::string source = R"(
fn get(x: Int) -> Int [ requires y >= 0; ] {
  return x;
}
interface m {
  fn get(x: Int) -> Int [ requires x >= 0; ];
}
fn main() -> Int {
  return 0;
}
)";
        const auto verified =
            verify_program(source, "unlowerable impl interface");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected unlowerable impl clause to fail");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "unknown predicate name 'y'"))
        {
            fail("expected unknown-name diagnostic for impl clause");
        }
    }
}

static void added_case_435()
{
    // An entry parameter refinement acts as an advertised precondition:
    // facts the implementation's requires must follow from.
    {
        const std::string source = R"(
fn get(x: Int) -> Int [ requires x >= 0; ] {
  return x;
}
interface m {
  fn get(x: Int where x >= 5) -> Int;
}
fn main() -> Int {
  return 0;
}
)";
        const auto verified =
            verify_program(source, "entry refinement interface");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected entry refinement to verify");
        }
    }
}

static void added_case_436()
{
    // An implementation parameter refinement is a demand like any other
    // requires clause: the interface must advertise at least as much.
    {
        const std::string source = R"(
fn get(x: Int where x >= 10) -> Int {
  return x;
}
interface m {
  fn get(x: Int) -> Int;
}
fn main() -> Int {
  return 0;
}
)";
        const auto verified =
            verify_program(source, "impl refinement interface");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected impl refinement to fail the interface");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "implementation requires more than the interface advertises"))
        {
            fail("expected contravariance diagnostic for refinement");
        }
    }
}

static void added_case_437()
{
    // Implementation ghost snapshots lower in the interface context, so an
    // entry may phrase its guarantee with old().
    {
        const std::string source = R"(
fn bump(x: Int) -> Int [ ghost let x0 = x; ensures result == x0 + 1; ] {
  return x + 1;
}
interface m {
  fn bump(x: Int) -> Int [ ensures result == old(x) + 1; ];
}
fn main() -> Int {
  return 0;
}
)";
        const auto verified =
            verify_program(source, "snapshot interface");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected snapshot interface to verify");
        }
    }
}

static void added_case_438()
{
    // Bool parameters and results bind like Int ones.
    {
        const std::string source = R"(
fn flag(b: Bool) -> Bool {
  return b;
}
interface m {
  fn flag(b: Bool) -> Bool;
}
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "bool interface");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected bool interface to verify");
        }
    }
}

static void added_case_439()
{
    // Unit results need no result binding; requires still compose.
    {
        const std::string source = R"(
fn run(x: Int) -> Unit [ requires x >= 0; ] {
  return;
}
interface m {
  fn run(x: Int) -> Unit [ requires x >= 0; ];
}
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "unit interface");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected unit interface to verify");
        }
    }
}

static void added_case_440()
{
    // Interface enforcement is opt-out for bottom-up module passes: with
    // enforcement off, even a dangling entry verifies, since conformance
    // is deferred to the merged verification.
    {
        const std::string source = R"(
fn get(x: Int) -> Int {
  return x;
}
interface m {
  fn nope(x: Int) -> Int;
}
fn main() -> Int {
  return 0;
}
)";
        curlee::parser::Program program =
            parse_program_or_fail(source, "unenforced interface");
        const auto typed = curlee::types::type_check(program);
        if (!std::holds_alternative<curlee::types::TypeInfo>(typed))
        {
            fail("expected type checking to succeed");
        }
        const auto verified = curlee::verification::verify(
            program, std::get<curlee::types::TypeInfo>(typed), nullptr,
            nullptr, nullptr, /*enforce_interfaces=*/false);
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected unenforced interface to verify");
        }
    }
}

static void added_case_441()
{
    // Float arrays (issue #310) verify: repeat and list initializers
    // seed per-slot ideal facts, stores join the ideal, reads re-attach a
    // fresh error, and arithmetic/comparisons on the carrier verify.
    {
        const std::string source = R"(
fn main() -> Int {
  let q: [F64; 2] = [1.5; 2];
  q[1] = 2.5;
  let r: [F32; 2] = [0.25, 0.5];
  let x: F64 = q[0] + q[1];
  let y: F32 = r[0] + r[1];
  if ((x > 3.9) && (y > f32(0.7))) {
    return 1;
  }
  return 1;
}
)";
        const auto verified =
            verify_program(source, "float arrays verify");
        if (!std::holds_alternative<curlee::verification::Verified>(
                verified))
        {
            fail("expected float array program to verify");
        }
    }
}

static void added_case_442()
{
    // A symbolic store into a float array keeps its bounds obligation: an
    // unprovable index fails verification exactly like an integer array.
    {
        const std::string source = R"(
fn main(n: Int) -> Int {
  let q: [F64; 2] = [1.5; 2];
  q[n] = 2.5;
  return 0;
}
)";
        const auto verified =
            verify_program(source, "float array store bounds");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected float array store to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "array index out of bounds for 'q' (array length 2)"))
        {
            fail("expected bounds diagnostic for float array store");
        }
    }
}

static void added_case_443()
{
    // A Bool-typed `let` in a straight-line body lowers into the
    // relational product: identical boolean bodies verify.
    {
        const std::string source = R"(
fn f(x: Int) -> Bool {
  let b: Bool = x > 0;
  return b;
}
fn g(x: Int) -> Bool {
  return x > 0;
}
equiv f == g forall x;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "bool let equiv");
        if (!std::holds_alternative<curlee::verification::Verified>(
                verified))
        {
            fail("expected the boolean let bodies to verify");
        }
    }
}

static void added_case_443b()
{
    // A non-Boolean `where` guard fails to lower as a proof obligation.
    {
        const std::string source = R"(
fn f(x: Int) -> Int {
  return x;
}
fn g(x: Int) -> Int {
  return x;
}
equiv f == g forall x where x;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "non-bool equiv guard");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected a non-Boolean guard to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "predicate must resolve to Bool"))
        {
            fail("expected a Bool-guard diagnostic");
        }
    }
}

static void added_case_444()
{
    // A branch inside an equivalence body leaves the straight-line
    // relational fragment: verification fails closed.
    {
        const std::string source = R"(
fn f(x: Int) -> Int {
  let y: Int = x;
  if (y > 0) {
    return y;
  }
  return y;
}
fn g(x: Int) -> Int {
  return x;
}
equiv f == g forall x;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "branchy equiv body");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected a branch-bearing body to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "straight-line single-return bodies"))
        {
            fail("expected a straight-line diagnostic for the branch");
        }
    }
}

static void added_case_445()
{
    // A call-valued `let` leaves the total-expression fragment (only
    // ghost calls lower): verification fails closed.
    {
        const std::string source = R"(
fn id(x: Int) -> Int {
  return x;
}
fn f(x: Int) -> Int {
  let y: Int = id(x);
  return y + 1;
}
fn g(x: Int) -> Int {
  return x + 1;
}
equiv f == g forall x;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "call let equiv body");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected a call-valued let to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "straight-line single-return bodies"))
        {
            fail("expected a straight-line diagnostic for the call");
        }
    }
}

static void added_case_446()
{
    // An entry declaring fewer parameters than the implementation is
    // rejected on the arity mismatch. Mirror of added_case_425: the
    // checker must not index the wider stored signature either way.
    {
        const std::string source = R"(
fn get(x: Int, y: Int) -> Int {
  return x + y;
}
interface m {
  fn get(x: Int) -> Int;
}
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "short entry interface");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected short entry interface to fail");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "declares a different number of parameters"))
        {
            fail("expected arity diagnostic for short entry");
        }
    }
}

void run_added_verification_checker_cases_5()
{
    added_case_401();
    added_case_402();
    added_case_403();
    added_case_404();
    added_case_405();
    added_case_406();
    added_case_407();
    added_case_408();
    added_case_409();
    added_case_410();
    added_case_411();
    added_case_412();
    added_case_413();
    added_case_414();
    added_case_415();
    added_case_416();
    added_case_417();
    added_case_418();
    added_case_419();
    added_case_420();
    added_case_421();
    added_case_422();
    added_case_423();
    added_case_424();
    added_case_425();
    added_case_426();
    added_case_427();
    added_case_428();
    added_case_429();
    added_case_430();
    added_case_431();
    added_case_432();
    added_case_433();
    added_case_434();
    added_case_435();
    added_case_436();
    added_case_437();
    added_case_438();
    added_case_439();
    added_case_440();
    added_case_441();
    added_case_442();
    added_case_443();
    added_case_443b();
    added_case_444();
    added_case_445();
    added_case_446();
}

int run_added_verification_checker_cases()
{
    run_added_verification_checker_cases_1();
    run_added_verification_checker_cases_2();
    run_added_verification_checker_cases_3();
    run_added_verification_checker_cases_4();
    run_added_verification_checker_cases_5();
    run_added_verification_checker_cases_6();
    std::cout << "OK\n";
    return 0;
}
