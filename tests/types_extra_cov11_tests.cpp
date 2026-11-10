// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage for type_check.cpp uncovered clusters (stale-rank 4):
// signatures, fields, calls and literal checking.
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

static void check_happy()
{
    expect_ok("fn main() -> Int { return 1; }", "return int");
    expect_ok("struct P { x: Int; }\n"
              "fn main() -> Int { let p: P = P { x: 3 }; return p.x; }",
              "struct field read");
    expect_ok("fn add(a: Int, b: Int) -> Int { return a + b; }\n"
              "fn main() -> Int { return add(1, 2); }",
              "direct call");
}

static void check_sad()
{
    expect_diag("fn main() -> Int { return nosuch; }", "unknown name");
    expect_diag("fn main() -> Int { let x: Int = true; return x; }",
                "bool as int");
    expect_diag("struct P { x: Int; }\n"
                "fn main() -> Int { let p: P = P { x: 1 }; return p.y; }",
                "unknown field");
}

static void check_bad()
{
    expect_diag("fn main() -> Int { return 1 + true; }", "int+bool");
    expect_diag("fn f(a: Int) -> Int { return a; }\n"
                "fn main() -> Int { return f(1, 2); }",
                "too many args");
    expect_diag("fn main() -> Int { let a: [Int; 2] = [1, true]; "
                "return a[0]; }",
                "mixed array literal");
}

int main()
{
    check_happy();
    check_sad();
    check_bad();
    std::cout << "types_extra_cov11_tests: all passed\n";
    return 0;
}
