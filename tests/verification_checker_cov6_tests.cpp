// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage for checker.cpp uncovered clusters (stale-rank 2):
// provable contracts verify; unprovable ones are diagnosed.
#include <cstdlib>
#include <curlee/diag/diagnostic.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include <curlee/verification/checker.h>
#include <iostream>
#include <string>
#include <variant>
#include <vector>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

using VerifyResult = std::variant<curlee::verification::Verified,
                                  std::vector<curlee::diag::Diagnostic>>;

static VerifyResult verify_src(const std::string& src, const char* what)
{
    auto lexed = curlee::lexer::lex(src);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        fail(std::string("lex failed on ") + what);
    }
    const auto toks = std::get<std::vector<curlee::lexer::Token>>(lexed);
    auto parsed = curlee::parser::parse(toks);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            parsed))
    {
        fail(std::string("parse failed on ") + what);
    }
    auto prog = std::get<curlee::parser::Program>(std::move(parsed));
    const auto typed = curlee::types::type_check(prog);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            typed))
    {
        fail(std::string("type-check failed on ") + what);
    }
    const auto& info = std::get<curlee::types::TypeInfo>(typed);
    return curlee::verification::verify(prog, info);
}

static void expect_verified(const std::string& src, const char* what)
{
    const auto res = verify_src(src, what);
    if (!std::holds_alternative<curlee::verification::Verified>(res))
    {
        fail(std::string("expected verified for ") + what);
    }
}

static void expect_rejected(const std::string& src, const char* what)
{
    const auto res = verify_src(src, what);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            res))
    {
        fail(std::string("expected diagnostics for ") + what);
    }
}

static void check_happy()
{
    expect_verified("fn main() -> Int { return 0; }\n", "trivial main");
    expect_verified("fn id(x: Int) -> Int\n"
                    "  [ ensures result == x; ]\n"
                    "{ return x; }\n"
                    "fn main() -> Int { return id(1); }\n",
                    "identity ensures");
}

static void check_sad_bad()
{
    expect_rejected("fn f(x: Int) -> Int\n"
                    "  [ ensures result > x; ]\n"
                    "{ return x; }\n"
                    "fn main() -> Int { return f(1); }\n",
                    "false ensures");
    expect_rejected("fn g(x: Int) -> Int\n"
                    "  [ requires x > 0; ensures result > 0; ]\n"
                    "{ return x - 1; }\n"
                    "fn main() -> Int { return g(1); }\n",
                    "ensures not implied");
}

int main()
{
    check_happy();
    check_sad_bad();
    std::cout << "verification_checker_cov6_tests: all passed\n";
    return 0;
}
