// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "verification_checker_test_support.h"
using namespace checker_test_support;
void run_added_verification_checker_cases_1();
void run_added_verification_checker_cases_2();
void run_added_verification_checker_cases_3();
void run_added_verification_checker_cases_4();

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
}

int run_added_verification_checker_cases()
{
    run_added_verification_checker_cases_1();
    run_added_verification_checker_cases_2();
    run_added_verification_checker_cases_3();
    run_added_verification_checker_cases_4();
    run_added_verification_checker_cases_5();
    std::cout << "OK\n";
    return 0;
}
