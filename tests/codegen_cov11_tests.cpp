// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Rank-16 coverage for src/codegen/codegen.cpp: the len() sizeof
// fallback for a static array (not a reference-array length
// entry), and the over-cap array-repeat let length guard.
#include <curlee/codegen/codegen.h>
#include <curlee/diag/diagnostic.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <cstdlib>
#include <iostream>
#include <string>
#include <variant>
#include <vector>

namespace
{

[[noreturn]] void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

curlee::parser::Program parse_src(const std::string& src)
{
    const auto lexed = curlee::lexer::lex(src);
    if (!std::holds_alternative<std::vector<curlee::lexer::Token>>(
            lexed))
    {
        fail("fixture did not lex");
    }
    const auto& tokens =
        std::get<std::vector<curlee::lexer::Token>>(lexed);
    auto parsed = curlee::parser::parse(tokens);
    if (!std::holds_alternative<curlee::parser::Program>(parsed))
    {
        fail("fixture did not parse");
    }
    return std::get<curlee::parser::Program>(std::move(parsed));
}

std::string codegen_ok(const std::string& src)
{
    auto program = parse_src(src);
    auto result = curlee::codegen::codegen_freestanding_c(program);
    if (!std::holds_alternative<std::string>(result))
    {
        fail("expected codegen to succeed");
    }
    return std::get<std::string>(std::move(result));
}

void expect_diag(const std::string& src, const std::string& needle)
{
    auto program = parse_src(src);
    auto result = curlee::codegen::codegen_freestanding_c(program);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            result))
    {
        fail("expected codegen diagnostic containing: " + needle);
    }
    const auto& diags =
        std::get<std::vector<curlee::diag::Diagnostic>>(result);
    for (const auto& diag : diags)
    {
        if (diag.message.find(needle) != std::string::npos)
        {
            return;
        }
    }
    fail("missing codegen diagnostic: " + needle);
}

void check_len_static_array()
{
    const std::string out = codegen_ok(
        "static values: [Int; 4] = [0; 4];\n"
        "fn main() -> Int { return len(values); }\n");
    if (out.find("sizeof(values) / sizeof((values)[0])") ==
        std::string::npos)
    {
        fail("len(static array) did not use the sizeof fallback");
    }
}

void check_oversized_repeat_length()
{
    // 5000 > 4096 cap: rejected by the array-length guard. (The
    // stoull catch above it is defense in depth for a malformed
    // lexeme; the parser rejects non-literal lengths and folds
    // named constants before codegen, so it is not reachable
    // from parser-accepted source.)
    expect_diag(
        "fn main() -> Int {\n"
        "  let a: [U8; 5000] = [1; 5000];\n"
        "  return 0;\n"
        "}\n",
        "invalid length");
}

} // namespace

int main()
{
    check_len_static_array();
    check_oversized_repeat_length();
    std::cout << "codegen_cov11_tests: all passed\n";
    return 0;
}
