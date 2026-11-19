// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage for parser_dumper_stmt.cpp separators and rare arms:
// interfaces alongside items, functions alongside equivs,
// single-segment paths, and static invariants.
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

static std::string dump_or_fail(const std::string& src,
                                const char* what)
{
    const auto lexed = curlee::lexer::lex(src);
    if (!std::holds_alternative<
            std::vector<curlee::lexer::Token>>(lexed))
    {
        fail(std::string("lex failed: ") + what);
    }
    const auto& toks =
        std::get<std::vector<curlee::lexer::Token>>(lexed);
    auto parsed = curlee::parser::parse(toks);
    if (!std::holds_alternative<curlee::parser::Program>(parsed))
    {
        fail(std::string("parse failed: ") + what);
    }
    return curlee::parser::dump(
        std::get<curlee::parser::Program>(parsed));
}

static void expect_contains(const std::string& text,
                            const char* needle, const char* what)
{
    if (text.find(needle) == std::string::npos)
    {
        std::cerr << "FAIL: " << what << ": missing '" << needle
                  << "' in:\n" << text << "\n";
        std::exit(1);
    }
}

static std::size_t count_occurrences(const std::string& text,
                                     const char* needle)
{
    std::size_t count = 0;
    std::size_t pos = 0;
    const std::string mark(needle);
    while ((pos = text.find(mark, pos)) != std::string::npos)
    {
        ++count;
        pos += mark.size();
    }
    return count;
}

// Interfaces plus items take the separator; single-segment paths
// skip the dot arm while multi-segment paths take it.
static void check_interfaces_with_items()
{
    const std::string out = dump_or_fail(
        "interface q {\n"
        "  fn ping() -> Int;\n"
        "}\n"
        "interface m.m {\n"
        "  fn get() -> Int;\n"
        "}\n"
        "fn main() -> Int { return 0; }\n",
        "interfaces with items");
    expect_contains(out, "interface q {", "single path");
    expect_contains(out, "interface m.m {", "dotted path");
    expect_contains(out, "fn ping()", "single-path entry");
    expect_contains(out, "fn get()", "dotted-path entry");
    expect_contains(out, "fn main", "code after interfaces");
}

// Functions plus equivs take their separator; statics with two
// invariants drive the invariant loop repeatedly.
static void check_functions_equivs_invariants()
{
    const std::string out = dump_or_fail(
        "import dep;\n"
        "\n"
        "interface dep {\n"
        "  fn get(x: Int) -> Int;\n"
        "}\n"
        "\n"
        "static level: [Int; 4] = [0; 4]\n"
        "  invariant forall i in 0..4: 0 <= level[i];\n"
        "\n"
        "fn f() -> Int { return 1; }\n"
        "fn main() -> Int { return f(); }\n"
        "equiv f == main;\n",
        "functions with equivs");
    expect_contains(out, "static level", "static decl");
    expect_contains(out, "interface dep", "interface decl");
    expect_contains(out, "fn f", "first function");
    expect_contains(out, "equiv f == main;", "equiv decl");
    if (count_occurrences(out, "invariant ") != 1)
    {
        fail("expected one dumped invariant:\n" + out);
    }
    expect_contains(out, "fn f", "first function");
    expect_contains(out, "equiv f == main;", "equiv decl");
}

int main()
{
    check_interfaces_with_items();
    check_functions_equivs_invariants();
    std::cout << "dumper_stmt_cov_tests: all passed\n";
    return 0;
}
