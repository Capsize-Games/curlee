// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage round 12 for type_check.cpp (364 uncovered): top clusters
// collect_globals, type_from_ast, collect_structs_and_enums,
// CallExpr, GhostLet/Assign/Let and constant index bounds.
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include <iostream>
#include <string>
#include <vector>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static curlee::types::TypeCheckResult run_tc(const std::string& src)
{
    const auto lexed = curlee::lexer::lex(src);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        fail("lex failed");
    }
    const auto toks = std::get<std::vector<curlee::lexer::Token>>(lexed);
    const auto parsed = curlee::parser::parse(toks);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            parsed))
    {
        fail("parse failed");
    }
    return curlee::types::type_check(
        std::get<curlee::parser::Program>(parsed));
}

static void expect_ok(const std::string& src, const char* what)
{
    const auto res = run_tc(src);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            res))
    {
        const auto& d =
            std::get<std::vector<curlee::diag::Diagnostic>>(res);
        for (const auto& diag : d)
        {
            std::cerr << "  diag: " << diag.message << "\n";
        }
        fail(std::string("expected type-check ok for ") + what);
    }
}

static void expect_diag(const std::string& src, const char* what)
{
    const auto res = run_tc(src);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            res))
    {
        fail(std::string("expected diagnostic for ") + what);
    }
}

static void check_happy_globals()
{
    expect_ok("static counter: Int = 1;\n"
              "fn main() -> Int { counter = 2; return counter; }",
              "mutable static assign/read");
    expect_ok("static flag: Bool = true;\n"
              "fn main() -> Bool { return flag; }", "bool static");
    expect_ok("static big: U64 = 5;\n"
              "fn main() -> Int { return 0; }", "u64 static widening");
    expect_ok("static buf: [U8; 4] = [0; 4];\n"
              "fn main() -> Int { return 0; }", "static u8 array repeat");
    expect_ok("const arr: [Int; 2] = [1, 2];\n"
              "fn main() -> Int { return arr[1]; }", "const array list");
    expect_ok("static neg: Int = -3;\n"
              "fn main() -> Int { return neg; }", "negated static");
    expect_ok("const limit: Int = 3;\n"
              "static vals: [Int; 3] = [7; 3];\n"
              "fn main() -> Int { return vals[0] + limit; }",
              "const + static array");
}

static void check_happy_types_and_calls()
{
    expect_ok("struct S { a: U8; b: U16; c: U32; d: U64; e: Bool; "
              "f: Int; }\n"
              "fn main(s: S) -> Int { return s.f; }",
              "struct scalar fields");
    expect_ok("struct T { x: Int; b: Bool; s: String; }\n"
              "fn main() -> Int { let t: T = T { x: 1, b: true, "
              "s: \"hi\" }; return t.x; }",
              "struct literal fields");
    expect_ok("enum E { A(Int); B(Bool); C; }\n"
              "fn main() -> Int { let e: E = E::A(4); return 0; }",
              "enum payloads");
    expect_ok("fn f(a: F32, b: F64) -> F64 { return b; }\n"
              "fn g(s: String, b: Bool) -> Bool { return b; }\n"
              "fn main() -> Bool { return g(\"x\", true); }",
              "float/string/bool params");
    expect_ok("fn add(a: Int, b: Int) -> Int { return a + b; }\n"
              "fn main() -> Int { return add(add(1, 2), add(3, 4)); }",
              "nested calls");
    expect_ok("fn f(a: &[Int; 2]) -> Int { return a[0]; }\n"
              "fn main() -> Int { let m: [Int; 2] = [1, 2]; "
              "return f(&m); }",
              "shared array ref param");
    expect_ok("fn f(a: &mut [Int; 2]) -> Int { a[0] = 9; "
              "return a[0]; }\n"
              "fn main() -> Int { let m: [Int; 2] = [1, 2]; "
              "return f(&mut m); }",
              "mut array ref param");
    expect_ok("fn main(pm: cap phys.mem) -> Int {\n"
              "  let p: Phys<U16> = phys<U16>(0x4000);\n"
              "  return 0;\n}",
              "phys + capability types");
}

static void check_happy_stmts()
{
    expect_ok("fn main() -> Int {\n"
              "  let q: [Int; 2] = [1, 2];\n"
              "  let i: Int = 0;\n"
              "  q[i] = 3;\n"
              "  ghost let g: Int = q[0];\n"
              "  ghost let h = g;\n"
              "  return q[i] + h;\n}",
              "ghost/let/index-assign");
    expect_ok("fn main() -> Int {\n"
              "  let x: Int = 1;\n"
              "  x = x + 41;\n"
              "  return x;\n}",
              "plain assignment");
    expect_ok("fn main() -> Int {\n"
              "  let q: [Int; 8] = [0; 8];\n"
              "  return q[0x1] + q[7];\n}",
              "constant indexes in bounds");
    expect_ok("struct P { x: Int; }\n"
              "fn main() -> Int {\n"
              "  let a: [P; 2] = [P { x: 1 }; 2];\n"
              "  return a[0].x;\n}",
              "struct array element");
}

static void check_sad()
{
    expect_diag("static x: Int = 1;\nstatic x: Int = 2;\n"
                "fn main() -> Int { return x; }", "duplicate static");
    expect_diag("static main2: Int = nosuch;\n"
                "fn main() -> Int { return 0; }",
                "static non-literal init");
    expect_diag("static x: Bool = 1;\n"
                "fn main() -> Int { return 0; }", "static type mismatch");
    expect_diag("static a: [Int; 3] = [1, 2];\n"
                "fn main() -> Int { return 0; }", "static array length");
    expect_diag("struct S { x: Int; }\nstruct S { y: Int; }\n"
                "fn main() -> Int { return 0; }", "duplicate struct");
    expect_diag("struct S { x: Int; }\nenum S { A; }\n"
                "fn main() -> Int { return 0; }",
                "struct/enum name clash");
    expect_diag("struct S { x: [Int; 2]; }\n"
                "fn main() -> Int { return 0; }",
                "array as struct field");
    expect_diag("enum E { A([Int; 2]); }\n"
                "fn main() -> Int { return 0; }",
                "array as enum payload");
    expect_diag("fn f(a: Foo) -> Int { return 0; }\n"
                "fn main() -> Int { return f(0); }", "unknown param type");
    expect_diag("fn main() -> Foo { return 0; }", "unknown return type");
    expect_diag("fn main() -> Int { return nosuchfn(1); }",
                "unknown callee");
    expect_diag("fn f(a: Int) -> Int { return a; }\n"
                "fn main() -> Int { return f(); }", "too few args");
    expect_diag("fn f(a: Int) -> Int { return a; }\n"
                "fn main() -> Int { return f(true); }", "arg type mismatch");
    expect_diag("fn main() -> Int { let x: Int = 1; return x(2); }",
                "call non-function");
}

static void check_bad()
{
    expect_diag("fn main() -> Int {\n"
                "  let q: [Int; 2] = [1, 2];\n"
                "  return q[5];\n}",
                "constant index out of bounds");
    expect_diag("fn main() -> Int {\n"
                "  let q: [Int; 2] = [1, 2];\n"
                "  return q[-1];\n}",
                "negative constant index");
    expect_diag("fn main() -> Int {\n"
                "  let a: [F32; 2] = [1, 2];\n"
                "  return 0;\n}",
                "float array element");
    expect_diag("fn main() -> Int {\n"
                "  let a: [Foo; 2] = [1, 2];\n"
                "  return 0;\n}",
                "unknown array element");
    expect_diag("fn main() -> Int {\n"
                "  let a: [Int; 0] = [1];\n"
                "  return 0;\n}",
                "zero array length");
    expect_diag("fn f(x: Int) -> Int { x = 2; return x; }\n"
                "fn main() -> Int { return f(1); }",
                "assign to parameter");
    expect_diag("fn main() -> Int {\n"
                "  ghost let g: Int = 0;\n"
                "  g = 2;\n"
                "  return g;\n}",
                "assign to ghost");
    expect_diag("fn main() -> Int { nosuch = 1; return 0; }",
                "assign unknown name");
    expect_diag("fn main() -> Int { let x: Int = 1; x = true; "
                "return x; }",
                "assign type mismatch");
    expect_diag("const arr: [Int; 2] = [1, 2];\n"
                "fn main() -> Int { arr[0] = 9; return arr[0]; }",
                "assign to const array element");
    expect_diag("fn main() -> Int {\n"
                "  ghost let g: Bool = 1;\n"
                "  return 0;\n}",
                "ghost type mismatch");
}

int main()
{
    check_happy_globals();
    check_happy_types_and_calls();
    check_happy_stmts();
    check_sad();
    check_bad();
    std::cout << "types_extra_cov12_tests: all passed\n";
    return 0;
}
