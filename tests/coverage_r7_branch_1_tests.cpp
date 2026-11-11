// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage round 7 (branch) for src/parser/parser.cpp: both arms of
// reachable branches left uncovered in /tmp/r7/coverage.json.
// Each ok case exercises the success arm of a variant/get or
// holds_alternative check; each error case exercises its diagnostic
// arm, at every precedence level and declaration form separately
// because those are distinct functions/lines in parser.cpp.
#include "parser_test_support.h"

#include <string>
#include <vector>

using namespace parser_test_support;

static void expect_ok(const std::string& src, const char* what)
{
    const auto prog = parse_ok(src, what);
    if (curlee::parser::dump(prog).empty())
        fail(std::string("empty dump for ") + what);
}

static void expect_err(const std::string& src, const char* what)
{
    if (!parse_fails_with(src, ""))
        fail(std::string("expected parse error for ") + what);
}

static void type_arms()
{
    expect_ok("fn f(a: [Int]) -> Int { return a[0]; }", "slice type");
    expect_ok("fn f(a: [Int; 3]) -> Int { return a[0]; }", "array type");
    expect_ok("fn f(p: cap phys.mem) -> Unit { return; }", "cap phys");
    expect_ok("fn f(p: cap io.stdout) -> Unit { return; }", "cap qual");
    expect_ok("fn f(p: cap foo) -> Unit { return; }", "cap plain");
    expect_ok("fn f(x: Foo<Bar>) -> Int { return 0; }", "generic type");
    expect_ok("fn f(a: &[Int; 2], b: &mut [Int; 2]) -> Int "
              "{ return a[0] + b[1]; }",
              "ref array types");
    expect_err("fn f(p: cap 123) -> Unit { return; }", "cap bad name");
    expect_err("fn f(p: cap io.) -> Unit { return; }", "cap dot end");
    expect_err("fn f(p: cap io .stdout) -> Unit { return; }",
               "cap dot space");
    expect_err("fn f(x: Foo<>) -> Int { return 0; }", "generic empty");
    expect_err("fn f(x: Foo<Bar) -> Int { return 0; }", "generic open");
    expect_err("fn f(x: 123) -> Int { return 0; }", "type not name");
    expect_err("fn f(a: &) -> Int { return 0; }", "ref no array");
    expect_err("fn f(a: [; 3]) -> Int { return 0; }", "array no elem");
    expect_err("fn f(a: [Int 3]) -> Int { return 0; }", "array no semi");
    expect_err("fn f(a: [Int; x]) -> Int { return 0; }", "array bad len");
    expect_err("fn f(a: [Int; 3) -> Int { return 0; }", "array no rb");
}

static void import_struct_enum_arms()
{
    expect_ok("import foo; fn f() -> Unit { return; }", "import plain");
    expect_ok("import foo.bar; fn f() -> Unit { return; }", "import path");
    expect_ok("import foo as bar; fn f() -> Unit { return; }", "import as");
    expect_err("import ; fn f() -> Unit { return; }", "import no path");
    expect_err("import foo as ; fn f() -> Unit { return; }", "as no name");
    expect_err("import foo fn f() -> Unit { return; }", "import no semi");
    expect_err("fn f() -> Unit { return; } import foo;", "import late");
    expect_ok("struct S { x: Int; y: Bool; } fn f() -> Unit { return; }",
              "struct ok");
    expect_err("struct S { x: Int; x: Int; } fn f() -> Unit { return; }",
               "struct dup field");
    expect_err("struct S { : Int; } fn f() -> Unit { return; }",
               "struct no field name");
    expect_err("struct S { x Int; } fn f() -> Unit { return; }",
               "struct no colon");
    expect_err("struct S { x: Int } fn f() -> Unit { return; }",
               "struct no semi");
    expect_err("struct S x: Int; } fn f() -> Unit { return; }",
               "struct no brace");
    expect_ok("enum E { A; B(Int); C(Bool); } fn f() -> Unit { return; }",
              "enum ok");
    expect_err("enum E { A; A; } fn f() -> Unit { return; }", "enum dup");
    expect_err("enum E { ; } fn f() -> Unit { return; }", "enum no name");
    expect_err("enum E { A(123); } fn f() -> Unit { return; }",
               "enum bad payload");
    expect_err("enum E { A(Int; } fn f() -> Unit { return; }",
               "enum payload open");
    expect_err("enum { A; } fn f() -> Unit { return; }", "enum no name2");
}

static void static_const_arms()
{
    expect_ok("static a: [U8; 2] = ingest(\"a.bin\");", "static ingest");
    expect_ok("static x: Int = 3; fn f() -> Int { return x; }", "static");
    expect_ok("extern static x: Int = 0; fn f() -> Int { return 0; }",
              "extern static");
    expect_ok("const N: Int = 3; fn f() -> Int { return N; }", "const");
    expect_err("static a: [U8; 2] = ingest(123);", "ingest non-string");
    expect_err("static a: [U8; 2] = ingest(\"a.bin\";", "ingest open");
    expect_err("static s: Int = ingest(\"a.bin\");", "ingest scalar");
    expect_err("extern static a: [U8; 2] = ingest(\"a.bin\");",
               "ingest extern");
    expect_err("static x: [Int] = 3;", "static slice");
    expect_err("static 5: Int = 3;", "static no name");
    expect_err("static x Int = 3;", "static no colon");
    expect_err("static x: Int = ;", "static no value");
    expect_err("static x: Int = 3", "static no semi");
    expect_err("const N: Int = 3; const N: Int = 4;", "const dup");
    expect_err("const : Int = 3;", "const no name");
    expect_err("const N: [Int] = 3;", "const slice");
    expect_err("const N: Int = 3", "const no semi");
    expect_err("const N: Int = [999999999999999999999999; 2];",
               "const bad array");
}

static void pred_error_arms()
{
    const std::string pre = "fn f(x: Int) -> Int [ requires ";
    const std::string post = "; ] { return x; }";
    expect_err(pre + ";" + post, "pred empty");
    expect_err(pre + "x || ;" + post, "pred or rhs");
    expect_err(pre + "x && ;" + post, "pred and rhs");
    expect_err(pre + "x | ;" + post, "pred bitor rhs");
    expect_err(pre + "x ^ ;" + post, "pred bitxor rhs");
    expect_err(pre + "x & ;" + post, "pred bitand rhs");
    expect_err(pre + "x == ;" + post, "pred eq rhs");
    expect_err(pre + "x < ;" + post, "pred cmp rhs");
    expect_err(pre + "x << ;" + post, "pred shift rhs");
    expect_err(pre + "x + ;" + post, "pred add rhs");
    expect_err(pre + "x * ;" + post, "pred mul rhs");
    expect_err(pre + "-;" + post, "pred unary rhs");
    expect_err(pre + "!;" + post, "pred not rhs");
    expect_err(pre + "(x;" + post, "pred group open");
    expect_err(pre + "old(x;" + post, "pred old open");
    expect_err(pre + "old(;" + post, "pred old empty");
    expect_err(pre + "f(;" + post, "pred call arg");
    expect_err(pre + "f(x;" + post, "pred call open");
    expect_err(pre + "a[;" + post, "pred index empty");
    expect_err(pre + "a[x;" + post, "pred index open");
    expect_err(pre + "x. ;" + post, "pred member no field");
    expect_err(pre + "forall v in ;" + post, "pred forall lo");
    expect_err(pre + "forall v in 0.. ;" + post, "pred forall hi");
    expect_err(pre + "forall v in 0..3: ;" + post, "pred forall body");
}

static void pred_ok_arms()
{
    expect_ok("fn f(x: Int) -> Int [ requires x > 0 || x == 0; "
              "ensures result >= 0; ] { return x; }",
              "pred or/and");
    expect_ok("fn f(x: Int) -> Int [ requires (x | 1) != 0 && "
              "(x ^ 2) >= 0 && (x & 3) >= 0; ] { return x; }",
              "pred bit ops");
    expect_ok("fn f(x: Int) -> Int [ requires x << 1 > 0 && "
              "x + 1 > 0 && x * 2 > 0 && -x < 10 && !(x == 9); ] "
              "{ return x; }",
              "pred shift add mul unary");
    expect_ok("fn f(x: Int) -> Int [ requires old(x) > 0; "
              "requires forall v in 0..3: v >= 0; ] { return x; }",
              "pred old forall");
    expect_ok("struct P { x: Int; } fn f(p: P) -> Int "
              "[ requires p.x > 0; ensures result.x == p.x; ] "
              "{ return p.x; }",
              "pred member");
    expect_ok("const K: Int = 3; fn f() -> Int [ requires K > 0; "
              "requires 1.5 > 0.0; requires true; ] { return K; }",
              "pred literals const fold");
    expect_ok("fn f(a: [Int; 3]) -> Int [ requires a[0] > 0; "
              "requires g(a[1]); ] { return a[0]; }",
              "pred index call");
    expect_ok("ghost fn g(x: Int) -> Bool { return x > 0; } "
              "fn f(x: Int) -> Int [ requires g(x, 1); ] { return x; }",
              "pred call two args");
}

static void contract_arms()
{
    expect_ok("fn f(x: Int) -> Int [ ghost let h: Int = 1; fuel h; "
              "modifies x; strict_overflow; requires x > 0; ] "
              "{ return x; }",
              "contract all clauses");
    expect_ok("fn f() -> Unit [ modifies; ] { return; }", "modifies empty");
    expect_ok("static s: Int = 0; fn f() -> Unit [ modifies s, s; ] "
              "{ return; }",
              "modifies two");
    expect_err("fn f() -> Int [ fuel 1; fuel 2; ] { return 1; }",
               "fuel dup");
    expect_err("fn f() -> Int [ fuel ; ] { return 1; }", "fuel empty");
    expect_err("fn f() -> Unit [ modifies s; modifies s; ] { return; }",
               "modifies dup");
    expect_err("fn f() -> Unit [ modifies 5; ] { return; }",
               "modifies non-name");
    expect_err("fn f() -> Unit [ modifies s t; ] { return; }",
               "modifies separator");
    expect_err("fn f() -> Unit [ strict_overflow; strict_overflow; ] "
               "{ return; }",
               "strict dup");
    expect_err("fn f() -> Unit [ bogus; ] { return; }", "contract bogus");
    expect_err("fn f() -> Int [ ghost let = 1; ] { return 1; }",
               "contract ghost no name");
    expect_err("fn f(x: Int) -> Int [ requires ; ] { return x; }",
               "requires empty");
    expect_err("fn f(x: Int) -> Int [ ensures ; ] { return x; }",
               "ensures empty");
    expect_err("fn f(5: Int) -> Int { return 1; }", "param no name");
    expect_err("fn f(x Int) -> Int { return x; }", "param no colon");
    expect_err("fn f(x: ) -> Int { return 1; }", "param no type");
    expect_err("fn 5() -> Int { return 1; }", "fn no name");
    expect_err("fn f() Int { return 1; }", "fn no arrow type");
    expect_err("fn f() -> Int { return 1; ", "fn no body close");
}

static void stmt_expr_error_arms()
{
    const std::string pre = "fn f(x: Int) -> Int { ";
    const std::string post = " }";
    expect_err(pre + "return 1 || ;" + post, "expr or rhs");
    expect_err(pre + "return 1 && ;" + post, "expr and rhs");
    expect_err(pre + "return 1 | ;" + post, "expr bitor rhs");
    expect_err(pre + "return 1 ^ ;" + post, "expr bitxor rhs");
    expect_err(pre + "return 1 & ;" + post, "expr bitand rhs");
    expect_err(pre + "return 1 == ;" + post, "expr eq rhs");
    expect_err(pre + "return 1 < ;" + post, "expr cmp rhs");
    expect_err(pre + "return 1 << ;" + post, "expr shift rhs");
    expect_err(pre + "return 1 + ;" + post, "expr add rhs");
    expect_err(pre + "return 1 * ;" + post, "expr mul rhs");
    expect_err(pre + "return -;" + post, "expr unary rhs");
    expect_err(pre + "return (1;" + post, "expr group open");
    expect_err(pre + "return x.;" + post, "expr member no field");
    expect_err(pre + "return x[;" + post, "expr index empty");
    expect_err(pre + "return f(;" + post, "expr call arg empty");
    expect_err(pre + "let y: Int = ; return y;" + post, "let no value");
    expect_err(pre + "let y Int = 1; return y;" + post, "let no colon");
    expect_err(pre + "let y: Int = 1 return y;" + post, "let no semi");
    expect_err(pre + "ghost let 5 = 1; return x;" + post, "ghost no name");
    expect_err(pre + "ghost let y = ; return x;" + post, "ghost empty");
    expect_err(pre + "ghost let y = 1 return x;" + post, "ghost no semi");
    expect_err(pre + "while (x > 0 { x = x - 1; } return x;" + post,
               "while no rparen");
    expect_err(pre + "if (x > 0 { return 1; } return 0;" + post,
               "if no rparen");
    expect_err(pre + "if x > 0) { return 1; } return 0;" + post,
               "if no lparen");
    expect_ok(pre + "break; return x;" + post, "break stmt parse");
    expect_ok(pre + "continue; return x;" + post, "continue parse");
    expect_err(pre + "return phys_read_u32();" + post, "phys read empty");
    expect_err(pre + "return phys_read_u32(1;" + post, "phys read open");
    expect_err(pre + "phys_write_u32(1);" + post, "phys write one arg");
    expect_err(pre + "phys_write_u32(1, );" + post, "phys write empty");
    expect_err(pre + "return port_inb();" + post, "port in empty");
    expect_err(pre + "port_outb(1 2); return x;" + post, "port no comma");
    expect_err(pre + "port_outb(1, ); return x;" + post, "port empty val");
    expect_err(pre + "return [1, ;" + post, "array list bad");
    expect_err(pre + "return [1; ;" + post, "array repeat bad count");
    expect_err(pre + "return P { x: 1, x: 2 };" + post, "struct lit dup");
    expect_err(pre + "return a::;" + post, "scoped no rhs");
    expect_err(pre + "return a::b(;" + post, "scoped call bad");
}

static void stmt_expr_ok_arms()
{
    expect_ok("fn f(x: Int) -> Int { let y: Int = (x + 1) * 2; "
              "if (y > 3) { return y << 1; } else if (y > 1) "
              "{ return y >> 1; } else { return -y; } }",
              "expr precedence else-if");
    expect_ok("fn f(x: Int) -> Int { let a: [Int; 3] = [1, 2, 3]; "
              "let b: [Int; 2] = [7; 2]; ghost let g = x; "
              "return a[0] + b[1] + g; }",
              "array literals ghost let");
    expect_ok("struct P { x: Int; } fn f() -> Int { "
              "let p: P = P { x: 4 }; return p.x; }",
              "struct literal");
    expect_ok("fn f(x: Int) -> Int { let i: Int = 0; "
              "while (i < x) [ invariant i >= 0; decreases x - i; ] "
              "{ if (i == 2) { i = i + 1; continue; } "
              "if (i > 5) { break; } i = i + 1; } return i; }",
              "while contract break continue");
    expect_ok("fn f() -> Int { for (i in 0..3) { print(i); } return 0; }",
              "for range");
    expect_ok("enum E { A; B(Int); } fn f(e: E) -> Int { match (e) { "
              "E::A => { return 1; } E::B(v) => { return v; } } }",
              "match arms");
    expect_ok("fn f() -> Int { let fb: Phys<U32> = phys<U32>(4096); "
              "fb.write(9); return fb.read(); }",
              "phys member read write");
    expect_ok("fn main(a: Int) -> Int { let v: U32 = phys_read_u32(a); "
              "phys_write_u32(a, v); port_outb(1, 2); "
              "return port_inb(1); }",
              "runtime phys port");
    expect_err("fn f() -> Int { for (i in 0..3) { i = 5; } return 0; }",
               "for assign induction");
    expect_err("fn f() -> Int { for (i in 0 3) { return 0; } return 0; }",
               "for no dotdot");
    expect_err("fn f() -> Int { for (5 in 0..3) { return 0; } return 0; }",
               "for no var");
    expect_err("fn f(e: Int) -> Int { match (e) { => { return 1; } } }",
               "match no pattern");
    expect_err("fn f(e: Int) -> Int { match (e) { 1 { return 1; } } }",
               "match no arrow");
    expect_err("fn f() -> Int { let p: P = P { x 1 }; return 0; }",
               "struct lit no colon");
}

static void extra_shadowed_arms()
{
    expect_ok("static x: Int = ingest; fn f() -> Int { return x; }",
              "ingest plain name no paren");
    expect_ok("fn f() -> Int { let ingest: Int = 2; return ingest; }",
              "ingest as variable");
    expect_ok("fn f() -> Int { let a: [Int; 2] = [1, 2]; "
              "return addr_of(a); }",
              "addr_of builtin");
    expect_err("fn f() -> Int { for (i in 0..3) { if (i > 0) "
               "{ i = 1; } else { i = 2; } } return 0; }",
               "for if-else assign induction");
    expect_err("fn f(x: Int) -> Int { { let y: Int = ; } return x; }",
               "standalone block diagnostic");
    expect_err("fn f(x: Int) -> Int { x = ; return x; }",
               "assignment rhs diagnostic");
    expect_err("const A: [Int; 2] = [1; 2]", "const array no semi");
    expect_ok("const A: [Int; 2] = [1; 2]; fn f() -> Int "
              "{ return A[0]; }",
              "const array ok");
    expect_err("fn f() -> Int { let a: [Int; 2] = [1, 2]; "
               "return addr_of(a, 1); }",
               "addr_of extra arg");
    expect_err("fn f() -> Int { return addr_of(); }", "addr_of empty");
}

int main()
{
    type_arms();
    import_struct_enum_arms();
    static_const_arms();
    pred_error_arms();
    pred_ok_arms();
    contract_arms();
    stmt_expr_error_arms();
    stmt_expr_ok_arms();
    extra_shadowed_arms();
    std::cout << "coverage_r7_branch_1_tests: all passed\n";
    return 0;
}
