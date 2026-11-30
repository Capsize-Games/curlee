// SPDX-License-Identifier: Apache-2.0
// Coverage round 9 for parser.cpp, targeting the top uncovered
// functions in /tmp/r4/targets.md: Parser::parse_stmt (L3389),
// Parser::parse_primary (L4735), Parser::parse_call (L4257),
// Parser::parse_function (L2323), Parser::parse_pred_primary
// (L2133), Parser::parse_static_decl (L1220), Parser::parse_type
// (L790) and Parser::parse_import (L904). Each check cites the
// line(s) it exercises.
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

// parse_type L798-L837: slice and fixed-array type forms.
static void type_slice_and_array()
{
    expect_ok("fn f(a: [Int]) -> Int { return 0; }",
              "parse_type L806 slice type");
    expect_ok("fn f(a: [U8; 4]) -> Int { return 0; }",
              "parse_type L832 fixed array type");
    expect_err("fn f(a: [; 4]) -> Int { return 0; }",
               "expected element type name after '[' in array type",
               "parse_type L803 no element type");
    expect_err("fn f(a: [Int 4]) -> Int { return 0; }",
               "expected ';' after array element type",
               "parse_type L816 missing array semi");
    expect_err("fn f(a: [Int; x]) -> Int { return 0; }",
               "array length", "parse_type L821 bad array length");
    expect_err("fn f(a: [Int; 4) -> Int { return 0; }",
               "expected ']' after array length",
               "parse_type L826 missing array bracket");
}

// parse_type L840-L886: capability types, qualified and bad.
static void type_capability()
{
    expect_ok("fn f(p: cap io.stdout) -> Unit { return; }",
              "parse_type L854 qualified capability");
    expect_ok("fn f(p: cap phys.mem) -> Unit { return; }",
              "parse_type L843 capability with phys segment");
    expect_ok("fn f(p: cap foo) -> Unit { return; }",
              "parse_type L873 plain capability");
    expect_err("fn f(p: cap) -> Unit { return; }",
               "expected capability name after 'cap'",
               "parse_type L845 missing capability name");
    expect_err("fn f(p: cap io.) -> Unit { return; }",
               "expected identifier after '.' in capability name",
               "parse_type L858 capability trailing dot");
    expect_err("fn f(p: cap io .stdout) -> Unit { return; }",
               "whitespace is not allowed in qualified capability names",
               "parse_type L865 capability whitespace");
    expect_err("fn f(p: cap io. stdout) -> Unit { return; }",
               "whitespace is not allowed in qualified capability names",
               "parse_type L865 capability whitespace after dot");
}

// parse_type L888-L911: generic and plain type tails, bad types.
static void type_generic_and_bad()
{
    expect_ok("fn f() -> Int { let v: Phys<U32> = phys<U32>(4096); return 0; }",
              "parse_type L894 generic type argument");
    expect_err("fn f() -> Int { let v: Phys<> = phys<U32>(4096); return 0; }",
               "expected type name after '<'", "parse_type L890 empty generic");
    expect_err("fn f() -> Int { let v: Phys<U32 = phys<U32>(4096); return 0; }",
               "expected '>' after type argument",
               "parse_type L895 missing generic close");
    expect_err("fn f(x: Foo<Bar) -> Int { return 0; }",
               "expected '>' after type argument",
               "parse_type state-args missing type close");
    expect_err("fn f() -> Int { let v: 123 = 1; return 0; }", "expected type",
               "parse_type L883 non-name type");
}

// parse_import L914-L960: dotted path, alias, and error forms.
static void import_forms()
{
    expect_ok("import foo.bar.baz as qux;\nfn main() -> Int { return 0; }",
              "parse_import L931 dotted path with alias");
    expect_ok("import foo;\nfn main() -> Int { return 0; }",
              "parse_import L927 plain import");
    expect_err("import ;\nfn main() -> Int { return 0; }",
               "expected module name after 'import'",
               "parse_import L922 missing module name");
    expect_err("import foo.;\nfn main() -> Int { return 0; }",
               "expected identifier after '.' in import path",
               "parse_import L933 import trailing dot");
    expect_err("import foo as ;\nfn main() -> Int { return 0; }",
               "expected identifier after 'as' in import declaration",
               "parse_import L944 missing import alias");
    expect_err("import foo\nfn main() -> Int { return 0; }",
               "expected ';' after import declaration",
               "parse_import L952 missing import semi");
}

// parse_type L806 slice used outside a parameter is rejected by
// parse_static_decl L1265 and parse_const_decl L1497 (retry inputs).
static void slice_outside_parameter()
{
    expect_err("static x: [Int] = [1];\nfn main() -> Int { return 0; }",
               "slices are only supported as function parameters",
               "parse_static_decl L1265 static slice");
    expect_err("const x: [Int] = [1];\nfn main() -> Int { return 0; }",
               "slices are only supported as function parameters",
               "parse_const_decl L1497 const slice");
    expect_ok("fn main() -> Int { let x: [Int] = [1]; return x[0]; }",
              "parse_type L806 let slice parses (no rejection site)");
}

// parse_static_decl L1198-L1325: invariants and ingest rules.
static void static_decl_forms()
{
    expect_ok("static a: [Int; 2] = [1, 2] invariant a[0] > 0;\n"
              "fn main() -> Int { return a[0]; }",
              "parse_static_decl L1198 array static invariant");
    expect_ok("extern static s: Int = 1;\nfn main() -> Int { return s; }",
              "parse_static_decl L1324 extern static");
    expect_err("static x: Int = 1 invariant x > 0;\n"
               "fn main() -> Int { return x; }",
               "an invariant can only be declared on an array",
               "parse_static_decl L1200 scalar static invariant");
    expect_err("extern static a: [U8; 2] = ingest(\"a.bin\");\n"
               "fn main() -> Int { return 0; }",
               "ingest is only allowed as a module-level static array",
               "parse_static_decl L1289 extern ingest");
    expect_err("static s: Int = ingest(\"a.bin\");\n"
               "fn main() -> Int { return 0; }",
               "ingest is only allowed as a module-level static array",
               "parse_static_decl L1289 scalar ingest");
    expect_err("static a: [Int; 2] = [1, 2] invariant ;\n"
               "fn main() -> Int { return 0; }",
               "expected", "parse_static_decl L1208 bad invariant pred");
}

// parse_pred_primary L2137-L2280 via contracts: index, old, forall.
static void pred_index_old_forall()
{
    expect_ok("fn f(a: [Int; 3], i: Int) -> Int "
              "[ requires a[i] > 0; ensures old(a[i]) > 0; ] "
              "{ return a[i]; }",
              "parse_pred_primary L2141 pred index and L2089 old");
    expect_ok("fn f(n: Int) -> Int "
              "[ requires forall i in 0..n: i >= 0; ] { return n; }",
              "parse_pred_primary L2113 forall range");
    expect_err("fn f(a: [Int; 3]) -> Int [ requires a[; ] { return 0; }",
               "expected", "parse_pred_primary L2141 bad pred index");
    expect_err("fn f(x: Int) -> Int [ ensures old(; ] { return x; }",
               "expected", "parse_pred_primary L2089 bad old pred");
    expect_err("fn f(x: Int) -> Int [ ensures old(x; ] { return x; }",
               "expected ')' after old(...)", "parse_pred_primary L2092 old close");
    expect_err("fn f(n: Int) -> Int [ requires forall i in 0..n; ] "
               "{ return n; }",
               "expected ':' after forall range",
               "parse_pred_primary L2113 forall missing colon");
}

// parse_function L2323-L2536: contract clauses and extern forms.
static void function_contract_forms()
{
    expect_ok("extern fn g(x: Int) -> Int;\nfn main() -> Int { return g(1); }",
              "parse_function L2537 extern fn no body");
    expect_ok("fn f(x: Int) -> Int [ strict_overflow; modifies; ] "
              "{ return x; }",
              "parse_function L2484 strict_overflow and empty modifies");
    expect_err("fn f(x: Int) -> Int [ strict_overflow; strict_overflow; ] "
               "{ return x; }",
               "duplicate 'strict_overflow' clause in contract block",
               "parse_function L2487 duplicate strict_overflow");
    expect_err("fn f(x: Int) -> Int [ bogus; ] { return x; }",
               "expected 'requires', 'ensures', 'ghost let', 'modifies'",
               "parse_function L2496 unknown contract clause");
    expect_err("extern fn g(x: Int) -> Int { return x; }\n"
               "fn main() -> Int { return 0; }",
               "expected ';'", "parse_function L2523 extern with body");
}

// parse_stmt L3389-L3873: while construction, index-field assign.
static void stmt_while_and_assign()
{
    expect_ok("fn main(v: Int) -> Unit { while (v > 0) "
              "[ invariant v >= 0; decreases v; ] { v = v - 1; } return; }",
              "parse_stmt L3614 while stmt construction");
    expect_ok("struct P { x: Int; } fn main() -> Unit { "
              "let a: [P; 2] = [P { x: 0 }; 2]; a[1].x = 7; return; }",
              "parse_stmt L3852 index-field assign construction");
    expect_ok("fn main() -> Unit { let x: Int = 1; x = 9; return; }",
              "parse_stmt L3889 plain assign construction");
    expect_ok("fn f() -> Unit { return; } fn main() -> Unit { f(); return; }",
              "parse_stmt L3906 expression statement construction");
    expect_ok("enum E { A(Int); B; } fn main(v: E) -> Int { match (v) { "
              "E::A(n) => { return n; } E::B => { return 3; } } return 0; }",
              "parse_stmt L3716 match payload construction");
    expect_ok("fn main() -> Unit { ghost let snap: Int = 3; return; }",
              "parse_stmt L3479 ghost let construction");
}

// parse_call L4257-L4495: phys read/write loop, chained postfix.
static void call_phys_and_chains()
{
    expect_ok("fn main() -> Int { let fb: Phys<U32> = phys<U32>(4096); "
              "fb.write(0xFF); fb.write(7); let v: U32 = fb.read(); return 0; }",
              "parse_call L4318/L4336 phys read and write, L4330/L4368");
    expect_ok("struct P { x: Int; } struct Q { p: P; } "
              "fn main(q: Q) -> Int { return q.p.x; }",
              "parse_call L4373 chained member access L4306");
    expect_ok("fn main() -> Int { let a: [Int; 2] = [1, 2]; "
              "return a[0] + a[1]; }",
              "parse_call L4387 chained index L4306");
    expect_ok("fn main(a: Int) -> Int { let v: U8 = phys_read_u8(a); "
              "phys_write_u8(a, v); return addr_of(a); }",
              "parse_call L4421/L4438/L4452 builtin dispatch");
    expect_err("fn main() -> Int { return addr_of(;); }", "expected expression",
               "parse_call L4568 addr_of bad target");
    expect_err("fn main(a: Int) -> Int { return addr_of(a; }",
               "expected ')' after addr_of argument",
               "parse_call L4578 addr_of missing close, L4586 tail");
    expect_err("fn main() -> Int { let fb: Phys<U32> = phys<U32>(4096); "
               "return fb.read(1); }",
               "read() expects no arguments", "parse_call L4321 read args");
}

// parse_primary L4735-L4970: struct literals and define folding.
static void primary_struct_and_define()
{
    expect_ok("struct P { x: Int; y: Int; } fn main() -> Int { "
              "let p: P = P { x: 1, y: 2 }; return p.x + p.y; }",
              "parse_primary L4739 struct literal fields");
    expect_err("struct P { x: Int; } fn main() -> Int { "
               "let p: P = P { : 1 }; return 0; }",
               "expected", "parse_primary L4735 bad struct field");
    expect_ok("fn main() -> Int { let a: [Int; 3] = [0; 3]; return a[0]; }",
              "parse_primary L4829 repeat literal (plain length)");
    const std::string collision_src =
        "const W: Int = 1;\nfn main() -> Int { return W; }";
    const TokenVec toks = lex_ok(collision_src, "const define collision");
    const std::vector<curlee::parser::BuildDefine> defs{{"W", 7}};
    const auto parsed = curlee::parser::parse(toks, defs);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(parsed))
        fail("parse_const_decl L1470 const/define collision not rejected");
    bool found = false;
    for (const auto& d : std::get<std::vector<curlee::diag::Diagnostic>>(parsed))
        found = found || d.message.find("collides with a --define") !=
                             std::string::npos;
    if (!found)
    {
        for (const auto& d :
             std::get<std::vector<curlee::diag::Diagnostic>>(parsed))
            std::cerr << "diag: " << d.message << "\n";
        fail("parse_const_decl L1472 collision diagnostic text missing");
    }
}

// for-loop desugaring helpers L2758-L3286 reachable via parse_stmt.
static void stmt_for_desugar()
{
    expect_ok("fn main() -> Int { let r: Int = 0; "
              "for (i in 0..3) { r = r + i; } return r; }",
              "parse_for L3208/L3250 for desugar construction");
    expect_err("fn main() -> Int { for (i in 0..3) [ decreases i; ] "
               "{ return i; } return 0; }",
               "'for' already generates a 'decreases' clause",
               "parse_for L3282 user decreases rejected");
    expect_ok("fn main() -> Int { let r: Int = 0; "
              "for (i in 5..2) { r = r + 1; } return r; }",
              "parse_for L3253 empty-range for desugar");
}

int main()
{
    slice_outside_parameter();
    type_slice_and_array();
    type_capability();
    type_generic_and_bad();
    import_forms();
    static_decl_forms();
    pred_index_old_forall();
    function_contract_forms();
    stmt_while_and_assign();
    call_phys_and_chains();
    primary_struct_and_define();
    stmt_for_desugar();
    std::cout << "parser_cov9_tests: all passed\n";
    return 0;
}
