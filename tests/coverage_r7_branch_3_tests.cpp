// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Round-7 branch coverage for src/types/type_check.cpp.
// Reachable both-arm cases via the public type_check() API.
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
    const auto toks =
        std::get<std::vector<curlee::lexer::Token>>(lexed);
    const auto parsed = curlee::parser::parse(toks);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            parsed))
        fail(std::string("parse failed: ") + src);
    return curlee::types::type_check(
        std::get<curlee::parser::Program>(parsed));
}
static void expect_ok(const std::string& src, const char* what)
{
    const auto res = run_tc(src);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            res))
    {
        for (const auto& d :
             std::get<std::vector<curlee::diag::Diagnostic>>(res))
            std::cerr << "  diag: " << d.message << "\n";
        fail(std::string("expected ok for ") + what);
    }
}
static void expect_diag(const std::string& src, const char* what)
{
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            run_tc(src)))
        fail(std::string("expected diagnostic for ") + what);
}

static void check_happy()
{
    expect_ok("enum E { A(Int); B; }\n"
              "fn main() -> Int { let e: E = E::A(4); return 0; }",
              "enum type value");
    expect_ok("fn size(a: &[Int]) -> Int { return len(a); }\n"
              "fn main() -> Int { return 0; }",
              "read-only slice param");
    expect_ok("fn main(c: cap io.stdout) -> Unit { print(42); "
              "return; }",
              "capability present for print");
    expect_ok("fn main() -> Int { let a: [Int; 2] = [1, 2]; "
              "return a[0]; }",
              "array let init");
    expect_ok("struct P { x: Int; }\n"
              "fn f(a: &[P]) -> Int { return len(a); }\n"
              "fn main() -> Int { return 0; }",
              "struct slice elem");
}

static void check_sad()
{
    expect_diag("fn main() -> Int { let x: Foo = 1; return 0; }",
                "let unknown type");
    expect_diag("fn f(a: &[Foo]) -> Int { return 0; }\n"
                "fn main() -> Int { return 0; }",
                "slice unknown elem");
    expect_diag("fn main() -> Unit { print(1); return; }",
                "print without capability");
    expect_diag("fn main() -> Int { nosuch = 1; return 0; }",
                "assign unknown name");
    expect_diag("fn f() -> Int { return 1; }\n"
                "fn main() -> Int { f = 1; return 0; }",
                "assign to function name");
    expect_diag("fn main() -> Int { let a: [Int; 2] = [1, 2]; "
                "return a[true]; }",
                "array index bool");
    expect_diag("fn main() -> Int { return !1; }", "bang on int");
    expect_diag("fn main(c: cap io.stdout) -> Unit { print(1.5); "
                "return; }",
                "print float");
}

static void check_bad()
{
    expect_diag("enum E { A; B; C; }\n"
                "fn main() -> Int { let e: E = E::A;\n"
                "  match (e) {\n"
                "    E::A => {\n      return 1;\n    }\n"
                "  }\n  return 0;\n}",
                "non-exhaustive match plural");
    expect_diag("enum E { A; B(Int); }\n"
                "fn main() -> Int { let e: E = E::A;\n"
                "  match (e) {\n"
                "    E::A(x) => {\n      return x;\n    }\n"
                "    E::B(y) => {\n      return y;\n    }\n"
                "  }\n  return 0;\n}",
                "bind payload on payloadless variant");
    expect_diag("enum E { A; }\n"
                "fn main() -> Int { let v: Int = 1;\n"
                "  match (v) {\n"
                "    E::A => {\n      return 1;\n    }\n"
                "  }\n  return 0;\n}",
                "match on non-enum");
    expect_diag("fn main() -> Int { return __vec_new_int(true); }",
                "vec max length bool");
    expect_diag("fn main() -> Int { let x: Int = 1; x.write(1); "
                "return 0; }",
                "write on non-phys outside unsafe");
}

int main()
{
    check_happy();
    check_sad();
    check_bad();
    std::cout << "coverage_r7_branch_3_tests: all passed\n";
    return 0;
}
