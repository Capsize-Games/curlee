// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage round 6 for checker.cpp: the 27 executable lines left
// uncovered after round 5 (multi-line statement continuations,
// comparison/shift case labels, struct-array field reads and
// discharge-failure messages in /tmp/r6/targets.md S3). Each
// program below routes one of those statements through the full
// parse -> type-check -> verify pipeline. Orphan GCOVR_EXCL_STOP
// lines and other non-code lines are handled by markers, not here.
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

static void check_binary_lowering()
{
    expect_verified("fn f(a: Int, b: Int) -> Bool { return a > b; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "Greater comparison lowering L3798");
    expect_verified("fn f(a: Int) -> Int\n"
                    "  [ requires a >= 0 && a < 100; ensures result >= 0; ]\n"
                    "{ return (a >> 1) * 2; }\n"
                    "fn main() -> Int { return f(8); }\n",
                    "ShiftRight lowering L3938");
    expect_verified("fn f(a: Int, b: Int) -> Int "
                    "[ ensures result == a - b; ] { return a - b; }\n"
                    "fn main() -> Int { return f(5, 2); }\n",
                    "subtraction result L3836/L3843");
    expect_verified("fn f() -> Int [ ensures result == 12; ] "
                    "{ return 3 * 4; }\n"
                    "fn main() -> Int { return f(); }\n",
                    "product result L3864");
}

static void check_struct_array_reads()
{
    expect_verified("struct Pt { x: Int; y: Int; }\n"
                    "fn f() -> Int [ ensures result == 7; ] {\n"
                    "  let a: [Pt; 2] = [Pt{ x: 1, y: 2 }; 2];\n"
                    "  let i: Int = 1;\n"
                    "  a[i].x = 7;\n"
                    "  return a[i].x;\n"
                    "}\n"
                    "fn main() -> Int { return f(); }\n",
                    "struct array field read L4583");
    expect_verified("struct Pt { x: Int; }\n"
                    "fn f(a: &[Pt; 2]) -> Int { return a[0].x; }\n"
                    "fn main() -> Int { let m: [Pt; 2] = "
                    "[Pt{ x: 3 }; 2]; return f(&m); }\n",
                    "struct array parameter field read");
}

static void check_discharge_failures()
{
    expect_rejected("fn f() -> Int [ ensures result > 100; ] "
                    "{ return 1; }\n"
                    "fn main() -> Int { return f(); }\n",
                    "ensures discharge L6337 path", "ensures");
    expect_rejected("fn g(x: Int) -> Int [ requires x > 10; ] "
                    "{ return x; }\n"
                    "fn f() -> Int { return g(3); }\n"
                    "fn main() -> Int { return f(); }\n",
                    "requires discharge L6337", "requires");
    expect_verified("fn f(x: Int) -> Int [ strict_overflow; "
                    "requires x > 0 && x < 100; ensures result > 0; ] "
                    "{ return x + 1; }\n"
                    "fn main() -> Int { return f(3); }\n",
                    "strict overflow check L2795");
}

static void check_assignments_and_loops()
{
    expect_verified("fn g(x: Int) -> Int [ ensures result == x + 1; ] "
                    "{ return x + 1; }\n"
                    "fn f() -> Int [ ensures result == 4; ] {\n"
                    "  let y: Int = 0; y = g(3); return y; }\n"
                    "fn main() -> Int { return f(); }\n",
                    "call-result assignments L7776/L7782");
    expect_verified("fn f(n: Int) -> Int "
                    "[ requires n >= 0; ensures result >= 0; ] {\n"
                    "  let i: Int = 0;\n"
                    "  while (i < n) [ invariant i >= 0; ] { i = i + 1; }\n"
                    "  return i; }\n"
                    "fn main() -> Int { return f(3); }\n",
                    "loop invariant join L8718/L8798");
    expect_verified("fn f(x: F64) -> F64 { let y: F32 = f32(x); "
                    "return f64(y); }\n"
                    "fn main() -> Int { return 0; }\n",
                    "float conversion obligations L3076/L3208");
}

int main()
{
    check_binary_lowering();
    check_struct_array_reads();
    check_discharge_failures();
    check_assignments_and_loops();
    return 0;
}
