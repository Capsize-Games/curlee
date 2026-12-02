// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <cstdlib>
#include <curlee/diag/diagnostic.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <iostream>
#include <string>
#include <utility>
#include <variant>
#include <vector>
namespace parser_test_support
{
inline void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}
using TokenVec = std::vector<curlee::lexer::Token>;
// Lifetime contract (issue #393): tokens borrow their lexemes from `src`
// and Programs borrow their views from the tokens, so the caller must keep
// the source string alive as long as the tokens or Program are used. Never
// pass a temporary: bind the source to a named local first.
inline TokenVec lex_ok(const std::string& src, const char* what)
{
    auto lexed = curlee::lexer::lex(src);
    if (!std::holds_alternative<TokenVec>(lexed))
        fail(std::string("lex failed on ") + what);
    return std::get<TokenVec>(std::move(lexed));
}
inline curlee::parser::Program parse_ok(const std::string& src,
                                        const char* what)
{
    const TokenVec toks = lex_ok(src, what);
    auto parsed = curlee::parser::parse(toks);
    if (!std::holds_alternative<curlee::parser::Program>(parsed))
        fail(std::string("parse failed on ") + what);
    return std::move(std::get<curlee::parser::Program>(parsed));
}
inline bool parse_fails_with(const std::string& src, const std::string& needle)
{
    const TokenVec toks = lex_ok(src, "the program under test");
    const auto parsed = curlee::parser::parse(toks);
    const auto* diags =
        std::get_if<std::vector<curlee::diag::Diagnostic>>(&parsed);
    if (diags == nullptr)
        return false;
    for (const auto& d : *diags)
        if (d.message.find(needle) != std::string::npos)
            return true;
    return false;
}
} // namespace parser_test_support
