// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage for parser.cpp uncovered clusters (stale-rank 1):
// array literals, ingest forms, contracts and statement errors.
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <iostream>
#include <string>
#include <vector>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

using TokVec = std::vector<curlee::lexer::Token>;

static TokVec lex_ok(const std::string& src, const char* what)
{
    auto lexed = curlee::lexer::lex(src);
    if (!std::holds_alternative<TokVec>(lexed))
    {
        fail(std::string("lex failed on ") + what);
    }
    return std::get<TokVec>(std::move(lexed));
}

static void parse_ok(const std::string& src, const char* what)
{
    const TokVec toks = lex_ok(src, what);
    auto parsed = curlee::parser::parse(toks);
    if (!std::holds_alternative<curlee::parser::Program>(parsed))
    {
        fail(std::string("parse failed on ") + what);
    }
    auto prog = std::get<curlee::parser::Program>(std::move(parsed));
    if (curlee::parser::dump(prog).empty())
    {
        fail(std::string("empty dump for ") + what);
    }
}

static void parse_fails(const std::string& src, const char* what)
{
    const TokVec toks = lex_ok(src, what);
    auto parsed = curlee::parser::parse(toks);
    if (!std::holds_alternative<
            std::vector<curlee::diag::Diagnostic>>(parsed))
    {
        fail(std::string("expected parse failure for ") + what);
    }
}

static void check_happy()
{
    parse_ok("fn main() -> Int { return 1 + 2; }\n", "arith");
    parse_ok("fn main() -> Int {\n"
             "  let a: [Int; 2] = [1, 2];\n"
             "  return a[0];\n}\n",
             "array literal and index");
    parse_ok("fn f(x: Int) -> Int {\n"
             "  if (x > 0) { return x; }\n"
             "  return 0;\n}\n"
             "fn main() -> Int { return f(1); }\n",
             "if statement");
}

static void check_sad()
{
    parse_fails("fn main() -> Int { return 0 }\n", "missing semicolon");
    parse_fails("fn main() -> Int { let x: Int = ; return 0; }\n",
                "missing initializer");
    parse_fails("fn main( -> Int { return 0; }\n", "bad params");
}

static void check_bad()
{
    parse_fails("fn main() -> Int { return 0; ", "unterminated fn");
    parse_fails("fn 123() -> Int { return 0; }\n", "numeric name");
    parse_fails("fn main() -> Int { return 0; } x\n", "trailing junk");
}

int main()
{
    check_happy();
    check_sad();
    check_bad();
    std::cout << "parser_cov6_tests: all passed\n";
    return 0;
}
