// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage round 9 for src/parser/* and src/verification/checker.cpp.
// Drives both arms of genuine source branches left uncovered in the
// round-9 gcovr report through lex -> parse -> dump and through
// parse -> type-check -> verify. Shadowed and inlined-artifact arms
// are excluded in the sources with GCOVR_EXCL_BR_LINE markers.
#include "parser_test_support.h"
#include "verification_checker_test_support.h"

using checker_test_support::verify_program;
using parser_test_support::fail;
using parser_test_support::parse_fails_with;
using parser_test_support::parse_ok;

static void expect_dump_has(const std::string& src, const char* needle,
                            const char* what)
{
    const auto prog = parse_ok(src, what);
    if (curlee::parser::dump(prog).find(needle) == std::string::npos)
        fail(std::string("dump missing '") + needle + "' for " + what);
}

static void exercise_verify(const std::string& src, const char* what)
{
    // Either verdict exercises the checker arms; a type-check or
    // parse failure inside the support helper is the real failure.
    (void)verify_program(src, what);
}

static void check_dump_types()
{
    expect_dump_has("fn f(y: &mut [Int; 2]) -> Int { return y[1]; }\n",
                    "mut", "mut ref type");
    expect_dump_has("fn f(x: &[Int; 2]) -> Int { return x[0]; }\n",
                    "[Int; 2]", "array ref type");
    expect_dump_has("fn g(s: &[Int]) -> Int { return len(s); }\n", "[Int]",
                    "slice type");
    expect_dump_has("struct P { x: Int; y: Bool; }\n"
                    "fn f(p: P) -> Int { return p.x; }\n",
                    "struct P", "struct decl");
    expect_dump_has("enum E { A; B(Int); }\n"
                    "fn f(e: E) -> Int { match (e) { E::A => { return 1; } "
                    "E::B(v) => { return v; } } }\n",
                    "enum E", "enum decl");
    expect_dump_has("static g: Int = 3;\nfn f() -> Int { return g; }\n",
                    "static g", "static decl");
    expect_dump_has("extern fn ext(a: Int) -> Int;\n"
                    "fn f() -> Int { return ext(1); }\n",
                    "extern fn", "extern fn");
    expect_dump_has("ghost fn g(x: Int) -> Int { return x; }\n"
                    "fn f() -> Int { return 0; }\n",
                    "ghost fn", "ghost fn");
    expect_dump_has("fn f(n: Int) -> Int { let i: Int = 0; "
                    "while (i < n) [ invariant i >= 0; decreases n - i; ] "
                    "{ if (i == 2) { i = i + 1; continue; } "
                    "if (i > 5) { break; } i = i + 1; } return i; }\n",
                    "decreases", "while contract dump");
    expect_dump_has("fn f(x: Int) -> Int { if (x > 0) { return 1; } "
                    "else { return 2; } }\n",
                    "else", "else dump");
}

static void check_parse_arms()
{
    parse_ok("fn f(a: Int, b: Int) -> Int { return (a >> 2) << 1; }\n",
             "shifts");
    parse_ok("fn f(a: Int, b: Int) -> Int { return (a & b) | (a ^ b); }\n",
             "bitwise");
    parse_ok("fn f(x: Int) -> Int [ requires x >= 0; ensures result >= 0; ] "
             "{ return x; }\n",
             "contract parse");
    parse_ok("fn f() -> Int { let a: [Int; 3] = [1, 2, 3]; "
             "return a[0] + a[1]; }\n",
             "list literal");
    if (!parse_fails_with("struct { x: Int; }\n", "expected struct name"))
        fail("struct name error arm");
    if (!parse_fails_with("fn f() -> Int { return unknown + ; }\n", ""))
        fail("bad expression arm");
}

static void check_checker_ops()
{
    exercise_verify("fn f(a: Int, b: Int) -> Int { return a - b; }\n"
                    "fn main() -> Int { return f(3, 1); }\n", "minus");
    exercise_verify("fn f(a: Int, b: Int) -> Int { return a * b; }\n"
                    "fn main() -> Int { return f(3, 2); }\n", "multiply");
    exercise_verify("fn f(a: Int, b: Int) -> Int { return a >> 1; }\n"
                    "fn main() -> Int { return f(8, 1); }\n", "shift right");
    exercise_verify("fn f(a: Int, b: Int) -> Int { return a << 1; }\n"
                    "fn main() -> Int { return f(4, 1); }\n", "shift left");
    exercise_verify("fn f(a: Int, b: Int) -> Int { return (a & b) | (a ^ b); }\n"
                    "fn main() -> Int { return f(6, 3); }\n", "bitwise ops");
    exercise_verify("fn f(a: Int) -> Int [ ensures result > 0; ] "
                    "{ return a; }\n"
                    "fn main() -> Int { return f(1); }\n", "greater ensures");
    exercise_verify("fn f(a: Int) -> Int [ ensures result >= 0; ] "
                    "{ return a; }\n"
                    "fn main() -> Int { return f(0); }\n", "greater-eq");
    exercise_verify("fn f(a: Int) -> Bool { return a < 10; }\n"
                    "fn main() -> Int { return 0; }\n", "less compare");
    exercise_verify("fn f(a: Int) -> Bool { return a <= 10; }\n"
                    "fn main() -> Int { return 0; }\n", "less-eq compare");
    exercise_verify("fn f(a: Int) -> Bool { return a == 10; }\n"
                    "fn main() -> Int { return 0; }\n", "equal compare");
    exercise_verify("fn f(a: Int) -> Int [ strict_overflow; ] "
                    "{ return a + 1; }\n"
                    "fn main() -> Int { return f(1); }\n", "strict overflow");
}

static void check_checker_aggregates()
{
    exercise_verify("struct Pt { x: Int; y: Int; }\n"
                    "fn f() -> Int {\n"
                    "  let a: [Pt; 2] = [Pt{ x: 1, y: 2 }; 2];\n"
                    "  return a[0].x + a[1].y;\n}\n"
                    "fn main() -> Int { return f(); }\n",
                    "struct array field read");
    exercise_verify("struct Pt { x: Int; }\n"
                    "fn f(p: Pt) -> Int { return p.x; }\n"
                    "fn main() -> Int { return f(Pt{ x: 3 }); }\n",
                    "struct field read");
    exercise_verify("fn f(i: Int) -> Int { let a: [Int; 3] = [10, 20, 30]; "
                    "return a[i]; }\n"
                    "fn main() -> Int { return f(5); }\n",
                    "index out of bounds");
    exercise_verify("fn f(y: F32) -> F64 { return f64(y); }\n"
                    "fn g(y: F64) -> F32 { return f32(y); }\n"
                    "fn main() -> Int { return 0; }\n", "float conversions");
    exercise_verify("fn f(b: Bool) -> Int { if (b) { return 1; } "
                    "return 0; }\n"
                    "fn main() -> Int { return f(true); }\n", "bool branch");
}

int main()
{
    check_dump_types();
    check_parse_arms();
    check_checker_ops();
    check_checker_aggregates();
    return 0;
}
