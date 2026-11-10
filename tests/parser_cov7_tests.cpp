// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage round2 for parser.cpp top uncovered functions:
// parse_stmt, parse_primary, parse_function, parse_call,
// parse_pred_primary, parse_static_decl and parse_type.
#include "parser_test_support.h"

using namespace parser_test_support;

static void expect_ok(const std::string& src, const char* what)
{
    const auto prog = parse_ok(src, what);
    if (curlee::parser::dump(prog).empty())
        fail(std::string("empty dump for ") + what);
}

static void expect_err(const std::string& src, const char* needle,
                       const char* what)
{
    if (!parse_fails_with(src, needle))
        fail(std::string("expected diagnostic for ") + what);
}

static void check_happy_types_and_statics()
{
    expect_ok("static a: [Int; 2] = [1; 2] invariant a[0] >= 0;\n"
              "extern static ext: U64 = 0;\n"
              "static s: Int = 3;\n"
              "fn f(p: cap io.stdout, m: cap phys.mem) -> Unit {\n"
              "  return; }\n"
              "fn g(v: Vec<Int>, d: &[Int], e: &[Int; 2]) -> Int {\n"
              "  return 0; }\n"
              "fn main() -> Unit { return; }\n",
              "cap generic slice and static types");
    expect_ok("fn f(a: [U8; 4]) -> Int { return a[0]; }\n"
              "fn main() -> Int { return f([1, 2, 3, 4]); }\n",
              "fixed array type");
}

static void check_happy_functions_and_preds()
{
    expect_ok("extern fn putc(c: Int) -> Unit;\n"
              "ghost fn dbl(x: Int) -> Int [ ensures result > x; ] {\n"
              "  return x * 2; }\n"
              "fn h(x: Int) -> Int\n"
              "  [ ghost let before = x; requires x >= 0;\n"
              "    ensures result >= 0; fuel 10; strict_overflow; ] {\n"
              "  return x; }\n"
              "fn main() -> Int { return h(1); }\n",
              "extern ghost and contract clauses");
    expect_ok("fn f(a: [Int; 2]) -> Int\n"
              "  [ requires a[0] >= 0; requires 1.5 > 0.0;\n"
              "    requires true; ensures (result >= 0); ] {\n"
              "  return a[0]; }\n"
              "fn main() -> Int { return f([1, 2]); }\n",
              "predicate primary forms");
}

static void check_happy_stmts()
{
    expect_ok("struct P { x: Int; y: Int; }\n"
              "enum E { A(Int); B; }\n"
              "fn main() -> Int {\n"
              "  let p: P = P { x: 1, y: 2 };\n"
              "  { let q: Int = p.x; }\n"
              "  unsafe { let z: Int = 1; }\n"
              "  ghost let snap = p.x;\n"
              "  let y: Int where y > 0 = p.y;\n"
              "  return y; }\n",
              "block unsafe ghost and refined let");
    expect_ok("fn main(v: Int) -> Int {\n"
              "  let r: Int = 0;\n"
              "  while (v > 0) [ invariant v >= 0; decreases v; ] {\n"
              "    if (v == 1) { break; }\n"
              "    v = v - 1; continue; }\n"
              "  for (i in 0..3) { r = r + i; }\n"
              "  return r; }\n",
              "while for break continue assign");
    expect_ok("enum E { A(Int); B; }\n"
              "fn main(v: E) -> Int {\n"
              "  match (v) { E::A(n) => { return n; }\n"
              "    E::B => { return 0; } }\n"
              "  return 1; }\n",
              "match with payload binding");
}

static void check_happy_calls_and_primary()
{
    expect_ok("struct P { x: Int; }\n"
              "fn id(x: Int) -> Int { return x; }\n"
              "fn main() -> Int {\n"
              "  let a: [Int; 2] = [10, 20];\n"
              "  let s: String = \"hi\";\n"
              "  let b: Bool = true;\n"
              "  let f: Int = (1 + 2) * 3;\n"
              "  return id(a[0]) + id(a[1]) + f; }\n",
              "calls index grouped and literals");
    expect_ok("fn take(a: &[Int; 2]) -> Int { return a[0]; }\n"
              "fn main(pm: cap phys.mem) -> Int {\n"
              "  unsafe {\n"
              "    let q: [U8; 4] = [0; 4];\n"
              "    let addr: Int = addr_of(q);\n"
              "    let v: U8 = phys_read_u8(addr);\n"
              "    phys_write_u8(addr, v);\n"
              "    let fb: Phys<U32> = phys<U32>(4096);\n"
              "    fb.write(1); let r: U32 = fb.read();\n"
              "    return take(&q) + addr; } }\n",
              "builtins ref arg and phys access");
    expect_ok("fn main() -> Int {\n"
              "  let x: Int = port_inb(123) + E::A;\n"
              "  port_outb(124, x);\n"
              "  return x; }\n",
              "port io and scoped name");
}

static void check_sad_diagnostics()
{
    expect_err("fn main(p: cap) -> Unit { return; }",
               "expected capability name after 'cap'", "cap no name");
    expect_err("fn main(p: cap io.) -> Unit { return; }",
               "expected identifier after '.' in capability name",
               "cap trailing dot");
    expect_err("static s: [Int] = [1];\nfn main() -> Unit { return; }",
               "slices are only supported", "static slice rejected");
    expect_err("static s: Int = 0 invariant s >= 0;\n"
               "fn main() -> Unit { return; }",
               "an invariant can only be declared on an array",
               "scalar static invariant");
    expect_err("fn f() -> Int [ fuel 1; fuel 2; ] { return 0; }",
               "duplicate 'fuel' clause", "duplicate fuel");
    expect_err("fn f() -> Int [ bogus; ] { return 0; }",
               "expected 'requires', 'ensures', 'ghost let'",
               "unknown contract clause");
    expect_err("extern fn f() -> Unit { return; }",
               "expected ';' after extern declaration", "extern body");
}

static void check_sad_stmt_and_call()
{
    expect_err("fn main() -> Unit { unsafe return; }",
               "expected '{' after 'unsafe'", "unsafe without block");
    expect_err("fn main() -> Int { let x Int = 1; return x; }",
               "expected ':' after let name", "let missing colon");
    expect_err("fn main() -> Int { let x: Int = ingest(\"a\");\n"
               "  return x; }",
               "ingest is only allowed", "local ingest");
    expect_err("fn main() -> Int { return p.; }",
               "expected identifier after '.'", "member missing name");
    expect_err("fn main() -> Int { let a: [Int; 2] = [1, 2];\n"
               "  return a[; }",
               "expected expression", "empty index");
    expect_err("fn main() -> Int { return phys_read_u8(; }",
               "expected expression", "phys read no address");
    expect_err("fn main() -> Int { return f(&1); }",
               "expected array name after '&'", "ref arg not a name");
}

static void check_bad_malformed()
{
    expect_err("struct P { x: Int; x: Int; } fn main() -> Unit {}",
               "duplicate field name in struct declaration", "dup field");
    expect_err("enum E { A; A; } fn main() -> Unit {}",
               "duplicate variant name in enum declaration", "dup variant");
    expect_err("import ; fn main() -> Unit {}",
               "expected module name after 'import'", "import no module");
    expect_err("import foo.; fn main() -> Unit {}",
               "expected identifier after '.' in import path",
               "import trailing dot");
    expect_err("fn main() -> Int { return [1; ]; }",
               "array length must be an integer literal",
               "array repeat missing count");
    expect_err("fn main() -> Int { return phys<U32>(x); }",
               "phys() expects an integer literal address",
               "phys non literal");
    expect_err("fn main() -> Int { return (1 + ; }",
               "expected expression", "grouped missing operand");
    expect_err("fn f(x: Int) -> Int [ ensures old(; ] { return x; }",
               "expected predicate", "old empty predicate");
}

int main()
{
    check_happy_types_and_statics();
    check_happy_functions_and_preds();
    check_happy_stmts();
    check_happy_calls_and_primary();
    check_sad_diagnostics();
    check_sad_stmt_and_call();
    check_bad_malformed();
    std::cout << "parser_cov7_tests: all passed\n";
    return 0;
}
