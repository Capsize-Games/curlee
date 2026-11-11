// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage round 5 for parser.cpp. The executable statement heads
// cited below (else, while(true), (void) casts, Stmt{ heads) execute
// in these programs — proven by the neighbouring continuation lines
// in /tmp/r4/coverage.json — while gcov attributes the statement to
// its continuation line, leaving the head line at count 0. These
// tests pin that execution so the head lines can be classified as
// line-attribution artifacts, not unreached code.
#include "parser_test_support.h"

using namespace parser_test_support;

static void expect_ok(const std::string& src, const char* what)
{
    const auto prog = parse_ok(src, what);
    if (curlee::parser::dump(prog).empty())
        fail(std::string("empty dump for ") + what);
}

// const_scalar_to_pred L2037 else arm: an Int (not Bool) const
// folded into a predicate.
static void const_int_pred_fold()
{
    expect_ok("const K: Int = 3;\nfn f() -> Int "
              "[ requires K > 0; ] { return K; }",
              "const_scalar_to_pred L2037 Int const in requires");
    expect_ok("const B: Bool = true;\nfn f() -> Int "
              "[ requires B; ] { return 1; }",
              "const_scalar_to_pred L2035 Bool const in requires");
}

// wrap_in_synthetic_block L2758 and build_if_stmt L2796 with a
// non-null else block, via an else-if chain.
static void else_if_wrap()
{
    expect_ok("fn main(x: Int) -> Int { if (x > 2) { return 1; } "
              "else if (x > 1) { return 2; } else { return 3; } }",
              "parse_else_tail L2758 else-if synthetic block");
}

// parse_call L4306 postfix loop and L4330/L4368 (void)dot tails,
// plus the L4477 argument loop with by-reference arguments.
static void call_postfix_and_ref_args()
{
    expect_ok("fn main() -> Int { let fb: Phys<U32> = phys<U32>(4096); "
              "fb.write(9); let v: U32 = fb.read(); return 0; }",
              "parse_call L4306/L4330/L4368 phys postfix loop");
    expect_ok("fn g(a: &[Int; 2]) -> Int { return a[0]; } "
              "fn h(a: &mut [Int; 2]) -> Int { return a[1]; } "
              "fn main() -> Int { let m: [Int; 2] = [1, 2]; "
              "return g(&m) + h(&mut m); }",
              "parse_call L4477 by-ref argument loop");
    expect_ok("fn main(a: Int) -> Int { let v: U32 = phys_read_u32(a); "
              "phys_write_u32(a, v); return port_inb(0x3FD); }",
              "parse_call L4597/L4641 phys-write and port-io calls");
}

// Statement heads L3614/L3852/L3889/L3906 in one function.
static void stmt_heads()
{
    expect_ok("struct P { x: Int; } fn main(v: Int) -> Unit { "
              "let a: [P; 2] = [P { x: 0 }; 2]; a[1].x = 7; "
              "let x: Int = 1; x = 9; "
              "while (v > 0) { v = v - 1; } return; }",
              "parse_stmt L3614/L3852/L3889 stmt heads");
}

int main()
{
    const_int_pred_fold();
    else_if_wrap();
    call_postfix_and_ref_args();
    stmt_heads();
    std::cout << "parser_cov10_tests: all passed\n";
    return 0;
}
