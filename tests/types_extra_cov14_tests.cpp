// SPDX-License-Identifier: Apache-2.0
// Coverage round 14 for src/types/type_check.cpp, citing /tmp/r4/targets.md:
// collect_globals (44 uncovered: 349,354,356,359,361,364,366,371-373,378,
// 385,390-392,397,400,409,411-412,422,425,428,430,433,439,451,453,456,
// 461-462,464-465,468,472,476,484-485,492,494,499,501,509-510),
// collect_structs_and_enums (30: 217,220,223,225-226,228,231,233,236,238,
// 244-245,247,250,253,260,262,267,269,272,274,277,280,283,288,290-291,
// 293,296,299), type_from_ast (23: 654,660,664,681-682,691-692,696,698,
// 707,711,713,717,719,721,724,726,728,730,741,743,745,751),
// LetStmt (24), GhostLetStmt (18), AssignStmt (14),
// check_constant_index_bounds (12), CallExpr lambda (37).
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
        fail("lex failed");
    const auto toks = std::get<std::vector<curlee::lexer::Token>>(lexed);
    const auto parsed = curlee::parser::parse(toks);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(parsed))
        fail("parse failed");
    return curlee::types::type_check(std::get<curlee::parser::Program>(parsed));
}
static void expect_ok(const std::string& src, const char* what)
{
    const auto res = run_tc(src);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(res))
    {
        for (const auto& d : std::get<std::vector<curlee::diag::Diagnostic>>(res))
            std::cerr << "  diag: " << d.message << "\n";
        fail(std::string("expected ok for ") + what);
    }
}
static void expect_diag(const std::string& src, const char* what)
{
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(run_tc(src)))
        fail(std::string("expected diagnostic for ") + what);
}

static void check_globals()
{
    expect_ok("static c: Int = 1;\nfn main() -> Int { return c; }", "scalar ok");
    expect_ok("static c: Bool = true;\nfn main() -> Int { return 0; }", "bool ok");
    expect_ok("static c: U64 = 7;\nfn main() -> Int { return 0; }", "u64 widen");
    expect_ok("static a: [Int; 3] = [1, 2, 3];\nfn main() -> Int { return a[1]; }", "list ok");
    expect_ok("static a: [U8; 3] = [1; 3];\nfn main() -> Int { return 0; }", "repeat adapt");
    expect_ok("static a: [U16; 2] = [1, 2];\nfn main() -> Int { return 0; }", "list adapt");
    expect_ok("const a: [Int; 2] = [1, -2];\nfn main() -> Int { return a[0]; }", "const list");
    expect_ok("static n: Int = -3;\nfn main() -> Int { return n; }", "neg ok");
    expect_diag("static x: Int = 1;\nstatic x: Int = 2;\nfn main() -> Int { return 0; }", "dup");
    expect_diag("static f: Int = 1;\nfn f() -> Int { return 1; }\nfn main() -> Int { return 0; }", "fn clash");
    expect_diag("static print: Int = 1;\nfn main() -> Int { return 0; }", "reserved print");
    expect_diag("static len: Int = 1;\nfn main() -> Int { return 0; }", "reserved len");
    expect_diag("static x: Foo = 1;\nfn main() -> Int { return 0; }", "unknown type");
    expect_diag("static x: String = \"hi\";\nfn main() -> Int { return 0; }", "string kind");
    expect_diag("static x: F64 = 1;\nfn main() -> Int { return 0; }", "float kind");
    expect_diag("struct S { x: Int; }\nstatic x: S = 1;\nfn main() -> Int { return 0; }", "struct kind");
    expect_diag("static a: [Int; 2] = 5;\nfn main() -> Int { return 0; }", "array scalar");
    expect_diag("static a: [Int; 2] = nosuch;\nfn main() -> Int { return 0; }", "array name");
    expect_diag("const a: [Int; 2] = [1, nosuch];\nfn main() -> Int { return 0; }", "const elem");
    expect_diag("static x: Int = 1 + 2;\nfn main() -> Int { return 0; }", "nonconst");
    expect_diag("static x: Int = nosuch;\nfn main() -> Int { return 0; }", "name init");
    expect_diag("static a: [Int; 2] = [nosuch; 2];\nfn main() -> Int { return 0; }", "repeat bad");
    expect_diag("static a: [Int; 3] = [1, 2];\nfn main() -> Int { return 0; }", "len mismatch");
    expect_diag("static a: [Int; 2] = [true; 2];\nfn main() -> Int { return 0; }", "elem mismatch");
    expect_diag("static a: [Bool; 2] = [1; 2];\nfn main() -> Int { return 0; }", "bool elem");
    expect_diag("static x: Bool = 1;\nfn main() -> Int { return 0; }", "scalar mismatch");
    expect_diag("static x: Int = true;\nfn main() -> Int { return 0; }", "int mismatch");
    expect_diag("static x: U64 = -1;\nfn main() -> Int { return 0; }", "u64 neg");
    expect_diag("static x: U64 = 4294967296;\nfn main() -> Int { return 0; }", "u64 big");
    expect_diag("static a: [Int; 2] = ingest(\"x\");\nfn main() -> Int { return a[0]; }", "ingest shape");
}

static void check_decls_types()
{
    expect_ok("struct S { a: U8; b: Bool; c: String; }\nfn main() -> Int { return 0; }", "fields");
    expect_ok("enum E { A(Int); B(Bool); C; }\nfn main() -> Int { return 0; }", "variants");
    expect_ok("struct A { x: Int; }\nstruct B { a: A; }\nfn main() -> Int { return 0; }", "nested");
    expect_diag("struct S { x: Int; }\nstruct S { y: Int; }\nfn main() -> Int { return 0; }", "dup struct");
    expect_diag("enum E { A; }\nenum E { B; }\nfn main() -> Int { return 0; }", "dup enum");
    expect_diag("struct S { x: Int; }\nenum S { A; }\nfn main() -> Int { return 0; }", "clash1");
    expect_diag("enum S { A; }\nstruct S { x: Int; }\nfn main() -> Int { return 0; }", "clash2");
    expect_diag("struct S { x: [Int; 2]; }\nfn main() -> Int { return 0; }", "array field");
    expect_diag("struct S { x: Foo; }\nfn main() -> Int { return 0; }", "unknown field");
    expect_diag("enum E { A([Int; 2]); }\nfn main() -> Int { return 0; }", "array payload");
    expect_diag("enum E { A(Foo); }\nfn main() -> Int { return 0; }", "unknown payload");
    expect_ok("fn f(a: &[Int]) -> Int { return len(a); }\nfn main() -> Int { return 0; }", "slice int");
    expect_ok("fn f(a: &[U8]) -> Int { return len(a); }\nfn main() -> Int { return 0; }", "slice u8");
    expect_ok("fn f(a: &mut [Int]) -> Int { return len(a); }\nfn main() -> Int { return 0; }", "mut slice");
    expect_ok("fn f(a: &[F32]) -> Int { return len(a); }\nfn main() -> Int { return 0; }", "slice float");
    expect_diag("fn f(a: &[Foo]) -> Int { return 0; }\nfn main() -> Int { return 0; }", "slice unknown");
    expect_diag("fn f(a: &[String]) -> Int { return 0; }\nfn main() -> Int { return 0; }", "slice string");
    expect_ok("fn f(a: &[Int; 2]) -> Int { return a[0]; }\nfn main() -> Int { return 0; }", "ref array");
    expect_ok("fn f(a: &mut [Int; 2]) -> Int { return a[0]; }\nfn main() -> Int { return 0; }", "mut ref");
    expect_diag("fn main() -> Int { let a: [F32; 2] = [1, 2]; return 0; }", "float array");
    expect_diag("fn main() -> Int { let a: [String; 2] = [1, 2]; return 0; }", "string array");
    expect_diag("fn main() -> Int { let a: [Foo; 2] = [1, 2]; return 0; }", "unknown array");
    expect_diag("fn main() -> Int { let a: [Int; 0] = [1]; return 0; }", "zero len");
    expect_ok("struct P { x: Int; }\nfn main() -> Int { let a: [P; 2] = [P { x: 1 }; 2]; return a[0].x; }",
        "struct array");
    expect_diag("struct B { s: String; }\nfn main() -> Int { let a: [B; 2] = [1; 2]; return 0; }", "bad struct array");
    expect_ok("fn f(p: Phys<U8>) -> Int { return 0; }\nfn main() -> Int { return 0; }", "phys ok");
    expect_diag("fn f(p: Phys) -> Int { return 0; }\nfn main() -> Int { return 0; }", "phys no arg");
    expect_diag("fn f(p: Phys<Int>) -> Int { return 0; }\nfn main() -> Int { return 0; }", "phys bad");
    expect_diag("fn f(a: Foo) -> Int { return 0; }\nfn main() -> Int { return 0; }", "unknown param");
}

static void check_stmts()
{
    expect_ok("fn main() -> Int { let a: [Int; 2] = [1, 2]; return a[0] + a[1]; }", "let array");
    expect_diag("fn main() -> Int { let a: [Int; 3] = [1, 2]; return 0; }", "let len");
    expect_diag("fn main() -> Int { let a: [Int; 2] = [true, false]; return 0; }", "let elem");
    expect_diag("fn main() -> Int { let x: Int = true; return 0; }", "let mismatch");
    expect_diag("fn main() -> Int { let x: Bool = 1; return 0; }", "let bool mismatch");
    expect_ok("fn main() -> U64 { let x: U64 = 5; return x; }", "let u64 widen");
    expect_diag("fn main() -> Int { let x: U64 = -1; return 0; }", "let u64 neg");
    expect_diag("fn main() -> Int { let x: U64 = 4294967296; return 0; }", "let u64 big");
    expect_diag("fn main() -> Int { let x: Foo = 1; return 0; }", "let unknown type");
    expect_ok("fn f() -> Int { ghost let g = 1; return g; }\nfn main() -> Int { return f(); }", "ghost inferred");
    expect_diag(
        "fn f(x: Int) -> Int [ ghost let g: [Int; 2] = [1, 2]; requires x > 0; ensures result >= 0; ] { return x; }\n"
        "fn main() -> Int { return f(1); }",
        "ghost array");
    expect_diag("fn main() -> Int { let a: [Int; 2] = [1, 2]; return a[5]; }", "index oob const");
    expect_diag("fn main() -> Int { let a: [Int; 2] = [1, 2]; return a[-1]; }", "index neg");
    expect_ok("fn main() -> Int { let a: [Int; 2] = [1, 2]; let i: Int = 1; return a[i]; }", "index var");
    expect_diag("fn main() -> Int { nosuch = 1; return 0; }", "assign unknown");
    expect_diag("fn f() -> Int { return 1; }\nfn main() -> Int { f = 1; return 0; }", "assign fn");
    expect_diag("fn f(p: Int) -> Int { p = 2; return p; }\nfn main() -> Int { return f(1); }", "assign param");
    expect_diag("fn main() -> Int { let x: Int = 1; x = true; return x; }", "assign mismatch");
    expect_ok("fn main() -> Int { let x: Int = 1; x = 2; return x; }", "assign ok");
}

static void check_calls()
{
    expect_diag("fn main() -> Int { return foo.bar(1); }", "unknown qualifier");
    expect_diag("fn main() -> Int { return nosuchfn(1); }", "unknown callee");
    expect_diag("enum E { A(Int); }\nfn main() -> Int { let e: E = E::A(true); return 0; }", "payload mismatch");
    expect_diag("enum E { A(Int); }\nfn main() -> Int { let e: E = E::A(); return 0; }", "payload arity");
    expect_diag("enum E { B; }\nfn main() -> Int { let e: E = E::B(1); return 0; }", "payloadless arg");
    expect_diag("fn main() -> Int { return F::A(1); }", "unknown enum");
    expect_diag("fn main() -> Int { let a: [Int; 2] = [1, 2]; return len(a, a); }", "len arity");
    expect_diag("fn main() -> Int { return len(1); }", "len nonname");
    expect_diag("fn main() -> Int { return len(nosuch); }", "len unknown");
    expect_diag("fn main() -> Int { let x: Int = 1; return len(x); }", "len nonarray");
    expect_diag("fn main(c: cap io.stdout) -> Unit { print(1.5); return; }", "print float");
    expect_diag("fn main(c: cap io.stdout) -> Unit { print(nosuch); return; }", "print unknown");
    expect_ok("fn main(c: cap io.stdout) -> Unit { print(1); print(true); return; }", "print ok");
    expect_ok("fn main() -> Int { let a: [Int; 2] = [1, 2]; return len(a); }", "len ok");
    expect_diag("fn f(a: Int) -> Int { return a; }\nfn main() -> Int { return f(1, 2); }", "call arity");
    expect_diag("fn f(a: Int) -> Int { return a; }\nfn main() -> Int { return f(true); }", "call mismatch");
}

static void check_retry()
{
    expect_diag("fn f(x: Int) -> Int [ ghost let g: U64 = -1; requires x > 0; ensures result >= 0; ] { return x; }\n"
        "fn main() -> Int { return f(1); }",
        "ghost u64 neg");
    expect_diag("fn f(x: Int) -> Int [ ghost let g: Bool = 1; requires x > 0; ensures result >= 0; ] { return x; }\n"
        "fn main() -> Int { return f(1); }",
        "ghost mismatch");
    expect_ok("struct P { x: Int; }\nfn f(a: &[P]) -> Int { return len(a); }\nfn main() -> Int { return 0; }",
        "slice struct");
    expect_diag("struct B { f: F32; }\nfn main() -> Int { let a: [B; 2] = [1; 2]; return 0; }",
        "struct array float field");
    expect_diag("struct S { x: [Int; 2]; }\nfn main() -> Int { return 0; }", "array field retry");
    expect_diag("enum E { A([Int; 2]); }\nfn main() -> Int { return 0; }", "array payload retry");
    expect_ok("fn main() -> Int { let a: [Int; 2] = [1, 2]; let x: U64 = 3; return a[0]; }", "assign widen prep");
    expect_diag("fn main() -> Int { let x: U64 = 1; x = -1; return 0; }", "assign u64 neg");
}

int main()
{
    check_retry();
    check_globals();
    check_decls_types();
    check_stmts();
    check_calls();
    std::cout << "types_extra_cov14_tests: all passed\n";
    return 0;
}
