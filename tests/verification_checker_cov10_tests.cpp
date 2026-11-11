// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage round 5 for checker.cpp: reachable lines left after
// artifact (A) and shadowed (B) classification of the 624-line
// full-run list in /tmp/r4/coverage.json. Targets: Greater and
// ShiftRight binary lowering, subtraction/product results, Bool
// call-result let bindings, scalar assignment from a call result,
// struct-array field reads, requires/ensures discharge failures,
// negated and junction condition facts, and F64->F32 conversion.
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

static void check_comparisons_and_shifts()
{
    expect_verified("fn f(a: Int, b: Int) -> Int\n"
                    "  [ requires a > b && b >= 0; ensures result > 0; ]\n"
                    "{ return a - b; }\n"
                    "fn main() -> Int { return f(5, 2); }\n",
                    "greater and subtraction");
    expect_verified("fn f(a: Int) -> Int\n"
                    "  [ requires a >= 0 && a < 100; ensures result >= 0; ]\n"
                    "{ return (a >> 1) * 2; }\n"
                    "fn main() -> Int { return f(8); }\n",
                    "shift right and product");
    expect_verified("fn f(a: Int, b: Int) -> Bool\n"
                    "  [ requires !(a == b) || a > 0; ]\n"
                    "{ return a != b && a > b || a == 0; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "negated and junction facts");
}

static void check_call_result_bindings()
{
    expect_verified("fn g(x: Int) -> Bool [ ensures result == (x > 0); ]\n"
                    "{ return x > 0; }\n"
                    "fn f() -> Int [ ensures result == 1; ] {\n"
                    "  let b: Bool = g(3);\n"
                    "  let y: Int = 0;\n"
                    "  if (b) { y = 1; }\n"
                    "  return y;\n"
                    "}\n"
                    "fn main() -> Int { return f(); }\n",
                    "bool call-result let binding");
    expect_verified("fn g(x: Int) -> Int [ ensures result == x + 1; ]\n"
                    "{ return x + 1; }\n"
                    "fn f() -> Int [ ensures result == 4; ] {\n"
                    "  let y: Int = 0;\n"
                    "  y = g(3);\n"
                    "  return y;\n"
                    "}\n"
                    "fn main() -> Int { return f(); }\n",
                    "scalar assignment from call result");
}

static void check_struct_and_contract_failures()
{
    expect_verified("struct Pt { x: Int; y: Int; }\n"
                    "fn f() -> Int [ ensures result == 7; ] {\n"
                    "  let a: [Pt; 2] = [Pt{ x: 1, y: 2 }; 2];\n"
                    "  a[1].x = 7;\n"
                    "  return a[1].x;\n"
                    "}\n"
                    "fn main() -> Int { return f(); }\n",
                    "struct array field read");
    expect_rejected("fn g(x: Int) -> Int [ requires x > 10; ]\n"
                    "{ return x; }\n"
                    "fn f() -> Int { return g(3); }\n"
                    "fn main() -> Int { return f(); }\n",
                    "requires not satisfied", "requires");
    expect_rejected("fn f() -> Int [ ensures result > 100; ]\n"
                    "{ return 1; }\n"
                    "fn main() -> Int { return f(); }\n",
                    "ensures not discharged", "ensures");
}

static void check_float_and_len()
{
    expect_verified("fn f(x: F64) -> F32 { return f32(x); }\n"
                    "fn main() -> Int { return 0; }\n",
                    "f64 to f32 conversion");
    expect_verified("fn f() -> Int [ ensures result == 3; ] {\n"
                    "  let a: [Int; 3] = [1, 2, 3];\n"
                    "  return len(a);\n"
                    "}\n"
                    "fn main() -> Int { return f(); }\n",
                    "len of fixed array");
}

int main()
{
    check_comparisons_and_shifts();
    check_call_result_bindings();
    check_struct_and_contract_failures();
    check_float_and_len();
    return 0;
}
