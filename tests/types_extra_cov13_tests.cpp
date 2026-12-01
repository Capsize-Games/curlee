// SPDX-License-Identifier: Apache-2.0
// Coverage round 13 for type_check.cpp: exact uncovered lines in
// /tmp/uncovered/type_check.txt -- collect_globals (43 lines:
// 354,356,359,361,364,366,371-373,378,385,390-392,397,400,409,411-412,
// 422,425,428,430,433,439,451,453,456,461-462,464-465,468,472,476,
// 484-485,492,494,499,501,509-510), type_from_ast (32 lines: 664,671,
// 673,675,677-678,680-682,684-686,688,691-692,695-696,698,707,711,713,
// 717,719,721,724,726,728,730,741,743,745,751),
// collect_structs_and_enums (28 lines: 223,225-226,228,231,233,236,238,
// 244-245,247,250,253,260,262,267,269,272,274,277,280,283,288,290-291,
// 293,296,299) and CallExpr check_expr_node (20 lines: 2755,2784,2792,
// 2802,2809,2815,2824,2864-2865,2869,2872-2873,2875,2878,2887-2889,
// 2891,2901,2908).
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

// collect_globals: 353-522
static void check_globals()
{
    expect_ok("static c: Int = 1;\nfn main() -> Int { c = 9; return c; }", "g354-512 scalar");
    expect_ok("static f: Bool = false;\nfn main() -> Bool { return f; }", "g bool");
    expect_ok("static u: U64 = 42;\nfn main() -> Int { return 0; }", "g492 u64 widen ok");
    expect_ok("static b: [U8; 4] = [0; 4];\nfn main() -> Int { return 0; }", "g u8 repeat adapt");
    expect_ok("static b: [U8; 2] = [1, 2];\nfn main() -> Int { return 0; }", "g472 list adapt");
    expect_ok("static b: [U16; 2] = [3; 2];\nfn main() -> Int { return 0; }", "g u16 repeat");
    expect_ok("const a: [Int; 3] = [1, 2, 3];\nfn main() -> Int { return a[2]; }", "g const list");
    expect_ok("static n: Int = -7;\nfn main() -> Int { return n; }", "g neg");
    expect_diag("static x: Int = 1;\nstatic x: Int = 2;\nfn main() -> Int { return x; }", "g365 dup");
    expect_diag("static helper: Int = 1;\nfn helper() -> Int { return 1; }\nfn main() -> Int { return helper(); }",
        "g371 fn collision");
    expect_diag("static print: Int = 1;\nfn main() -> Int { return 0; }", "g379 reserved print");
    expect_diag("static len: Int = 1;\nfn main() -> Int { return 0; }", "g reserved len");
    expect_diag("static x: Foo = 1;\nfn main() -> Int { return 0; }", "g387 unknown type");
    expect_diag("static s: String = \"hi\";\nfn main() -> Int { return 0; }", "g397 string kind");
    expect_diag("struct S { x: Int; }\nstatic s: S = 1;\nfn main() -> Int { return 0; }", "g397 struct kind");
    expect_diag("static f: F32 = 1;\nfn main() -> Int { return 0; }", "g397 float kind");
    expect_diag("static a: [Int; 2] = 5;\nfn main() -> Int { return 0; }", "g419 array scalar init");
    expect_diag("static a: [Int; 2] = nosuch;\nfn main() -> Int { return 0; }", "g419 array name init");
    expect_diag("const a: [Int; 2] = [1, nosuch];\nfn main() -> Int { return 0; }", "g427 const nonconst elem");
    expect_diag("static x: Int = 1 + 2;\nfn main() -> Int { return 0; }", "g433 nonconst scalar");
    expect_diag("static x: Int = nosuch;\nfn main() -> Int { return 0; }", "g433 name scalar");
    expect_diag("static a: [Int; 2] = [nosuch; 2];\nfn main() -> Int { return 0; }", "g441 array check fail");
    expect_diag("static a: [Int; 3] = [1, 2];\nfn main() -> Int { return 0; }", "g array len mismatch");
    expect_diag("static a: [Int; 2] = [true; 2];\nfn main() -> Int { return 0; }", "g456 elem mismatch");
    expect_diag("static a: [Bool; 2] = [1; 2];\nfn main() -> Int { return 0; }", "g elem int-to-bool");
    expect_diag("static x: Bool = 1;\nfn main() -> Int { return 0; }", "g scalar mismatch literal");
    expect_diag("static x: Int = true;\nfn main() -> Int { return 0; }", "g504 scalar mismatch");
    expect_diag("static b: U64 = -1;\nfn main() -> Int { return 0; }", "g498 u64 neg range");
    expect_diag("static b: U64 = 4294967296;\nfn main() -> Int { return 0; }", "g498 u64 big range");
}

// type_from_ast: 661-751 + collect_structs_and_enums: 221-305
static void check_types_and_decls()
{
    expect_ok("struct S { a: U8; b: U16; c: U32; d: U64; e: Bool; f: Int; g: F32; h: String; }\n"
        "fn main(s: S) -> Int { return s.f; }",
        "t struct fields");
    expect_ok("struct B { x: Int; }\nstruct A { b: B; }\nfn main(a: A) -> Int { return a.b.x; }",
        "t forward/nested struct");
    expect_ok("enum E { A(Int); B(Bool); C(String); D; }\nfn main() -> Int { let e: E = E::B(true); return 0; }",
        "t enum payloads");
    expect_ok("enum E { A(S); }\nstruct S { x: Int; }\nfn main() -> Int { return 0; }", "t enum struct payload fwd");
    expect_diag("struct S { x: Int; }\nstruct S { y: Int; }\nfn main() -> Int { return 0; }", "t228 dup struct");
    expect_diag("enum E { A; }\nenum E { B; }\nfn main() -> Int { return 0; }", "t237 dup enum");
    expect_diag("struct S { x: Int; }\nenum S { A; }\nfn main() -> Int { return 0; }", "t237 struct-enum clash");
    expect_diag("enum S { A; }\nstruct S { x: Int; }\nfn main() -> Int { return 0; }", "t228 enum-struct clash");
    expect_diag("struct S { x: [Int; 2]; }\nfn main() -> Int { return 0; }", "t259 array field");
    expect_diag("struct S { x: Foo; }\nfn main() -> Int { return 0; }", "t264 unknown field");
    expect_diag("enum E { A([Int; 2]); }\nfn main() -> Int { return 0; }", "t288 array payload");
    expect_diag("enum E { A(Foo); }\nfn main() -> Int { return 0; }", "t294 unknown payload");
    // array element kinds (699-741)
    expect_ok("fn main() -> Int { let a: [Int; 2] = [1, 2]; return a[0]; }", "t array int");
    expect_ok("struct P { x: Int; y: Bool; }\n"
        "fn main() -> Int { let a: [P; 2] = [P { x: 1, y: true }; 2]; return a[0].x; }",
        "t714 struct array");
    expect_diag("fn main() -> Int { let a: [F32; 2] = [1, 2]; return 0; }", "t703 float array");
    expect_diag("struct B { s: String; }\nfn main() -> Int { let a: [B; 2] = [1; 2]; return 0; }",
        "t717 bad struct array");
    expect_diag("struct B { f: F32; }\nfn main() -> Int { let a: [B; 1] = [1; 1]; return 0; }",
        "t717 float-field struct array");
    expect_diag("fn main() -> Int { let a: [Foo; 2] = [1, 2]; return 0; }", "t729 unknown array");
    expect_diag("fn main() -> Int { let a: [String; 2] = [1, 2]; return 0; }", "t729 string array");
    expect_diag("fn main() -> Int { let a: [Int; 0] = [1]; return 0; }", "t738 zero len");
    // scalar / Phys / capability / struct / enum returns (751-793)
    expect_ok("fn f(a: F32, b: F64, c: String, d: Bool, e: U8) -> F64 { return b; }\nfn main() -> Int { return 0; }",
        "t core types");
    expect_ok("fn f(p: Phys<U8>) -> Int { return 0; }\nfn main() -> Int { return 0; }", "t phys ok");
    expect_diag("fn f(p: Phys) -> Int { return 0; }\nfn main() -> Int { return 0; }", "t762 phys no arg");
    expect_diag("fn f(p: Phys<Int>) -> Int { return 0; }\nfn main() -> Int { return 0; }", "t769 phys bad elem");
    expect_diag("fn f(p: Phys<String>) -> Int { return 0; }\nfn main() -> Int { return 0; }", "t769 phys string");
    expect_diag("fn f(a: Foo) -> Int { return 0; }\nfn main() -> Int { return 0; }", "t790 unknown type");
    expect_ok("fn main(pm: cap phys.mem) -> Int { let p: Phys<U32> = phys<U32>(0x4000); return 0; }",
        "t753 cap + phys");
    // slices (663-696): &[T] param syntax
    expect_ok("fn f(a: &[Int]) -> Int { return len(a); }\n"
        "fn main() -> Int { let m: [Int; 2] = [1, 2]; return f(&m); }",
        "t664 slice int");
    expect_ok("fn f(a: &[U8]) -> Int { return len(a); }\nfn main() -> Int { let m: [U8; 2] = [1; 2]; return f(&m); }",
        "t slice u8");
    expect_ok("struct P { x: Int; }\nfn f(a: &[P]) -> Int { return len(a); }\nfn main() -> Int { return 0; }",
        "t677 slice struct ok");
    expect_ok("fn f(a: &mut [Int]) -> Int { return len(a); }\nfn main() -> Int { return 0; }", "t665 mut slice");
    expect_ok("fn f(a: &[F32]) -> Int { return len(a); }\nfn main() -> Int { return 0; }", "t684 slice float");
    expect_diag("fn f(a: &[Foo]) -> Int { return 0; }\nfn main() -> Int { return 0; }", "t684 slice unknown");
    expect_diag("struct B { s: String; }\nfn f(a: &[B]) -> Int { return 0; }\nfn main() -> Int { return 0; }",
        "t684 slice bad struct");
    expect_ok("fn f(a: &[Int; 2]) -> Int { return a[0]; }\n"
        "fn main() -> Int { let m: [Int; 2] = [1, 2]; return f(&m); }",
        "t ref array");
    expect_ok("fn f(a: &mut [Int; 2]) -> Int { a[0] = 9; return a[0]; }\n"
        "fn main() -> Int { let m: [Int; 2] = [1, 2]; return f(&mut m); }",
        "t mut ref array");
}

// CallExpr check_expr_node: 2726-2915
static void check_calls()
{
    expect_ok("enum E { A(Int); B; }\nfn main() -> Int { let e: E = E::A(4); return 0; }", "c2785 enum payload ok");
    expect_diag("fn main() -> Int { return F::A(1); }", "c2751 unknown enum");
    expect_diag("enum E { A(Int); }\nfn main() -> Int { let e: E = E::Z(1); return 0; }", "c unknown variant");
    expect_diag("enum E { B; }\nfn main() -> Int { let e: E = E::B(1); return 0; }", "c2768 payloadless with arg");
    expect_ok("enum E { B; }\nfn main() -> Int { let e: E = E::B; return 0; }", "c payloadless ok");
    expect_diag("enum E { A(Int); }\nfn main() -> Int { let e: E = E::A(); return 0; }", "c2777 payload missing");
    expect_diag("enum E { A(Int); }\nfn main() -> Int { let e: E = E::A(1, 2); return 0; }", "c2777 payload extra");
    expect_diag("enum E { A(Int); }\nfn main() -> Int { let e: E = E::A(true); return 0; }", "c2792 payload mismatch");
    expect_diag("enum E { A(Int); }\nfn main() -> Int { let e: E = E::A(nosuch); return 0; }",
        "c2785 payload unknown expr");
    expect_diag("fn main() -> Int { return foo.bar(1); }", "c2824 unknown module qualifier");
    expect_diag("fn main() -> Int { return nosuchfn(1); }", "c unknown callee");
    expect_diag("fn f(a: Int) -> Int { return a; }\nfn main() -> Int { return f(); }", "c arity few");
    expect_diag("fn f(a: Int) -> Int { return a; }\nfn main() -> Int { return f(1, 2); }", "c arity many");
    expect_diag("fn f(a: Int) -> Int { return a; }\nfn main() -> Int { return f(true); }", "c arg mismatch");
    expect_ok("fn f(a: Int) -> Int { return a + 1; }\nfn main() -> Int { return f(f(1)); }", "c2809 direct nested");
    // len (2860-2888)
    expect_ok("fn main() -> Int { let a: [Int; 3] = [1, 2, 3]; return len(a); }", "c len ok");
    expect_diag("fn main() -> Int { return len(); }", "c2864 len arity 0");
    expect_diag("fn main() -> Int { let a: [Int; 2] = [1, 2]; return len(a, a); }", "c2864 len arity 2");
    expect_diag("fn main() -> Int { return len(1); }", "c2869 len non-name");
    expect_diag("fn main() -> Int { return len(nosuch); }", "c2878 len unknown");
    expect_diag("fn main() -> Int { let x: Int = 1; return len(x); }", "c2884 len non-array");
    expect_diag("fn main() -> Int { let s: String = \"hi\"; return len(s); }", "c len string");
    // print (2890-2914)
    expect_ok("fn main(c: cap io.stdout) -> Unit { print(42); return; }", "c2901 print int");
    expect_ok("fn main(c: cap io.stdout) -> Unit { print(true); print(\"hi\"); return; }", "c print bool/string");
    expect_diag("fn main(c: cap io.stdout) -> Unit { print(); return; }", "c print arity 0");
    expect_diag("fn main(c: cap io.stdout) -> Unit { print(1, 2); return; }", "c print arity 2");
    expect_diag("fn main(c: cap io.stdout) -> Unit { print(1.5); return; }", "c2908 print float");
    expect_diag("fn main(c: cap io.stdout) -> Unit { print(nosuch); return; }", "c2902 print unknown");
    expect_diag("struct P { x: Int; }\n"
        "fn main(c: cap io.stdout) -> Unit { let p: P = P { x: 1 }; print(p); return; }",
        "c2908 print struct");
}

int main()
{
    check_globals();
    check_types_and_decls();
    check_calls();
    std::cout << "types_extra_cov13_tests: all passed\n";
    return 0;
}
