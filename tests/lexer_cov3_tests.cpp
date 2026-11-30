// SPDX-License-Identifier: Apache-2.0
//
// Coverage round 3 for src/lexer/lexer.cpp: lex every two-character
// operator, every single-character operator/punctuation, every keyword,
// string escape/termination edges, number-form edges (hex/phys,
// underscores, range dots, float/exponent errors), the Unicode `≡`
// operator (full and truncated), comments (line/block/unterminated)
// and the invalid-character diagnostic.
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/lexer/token.h>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{

[[noreturn]] void fail(const std::string& message)
{
    std::cerr << "FAIL: " << message << "\n";
    std::exit(1);
}

void expect(bool condition, const std::string& what)
{
    if (!condition)
    {
        fail(what);
    }
}

using curlee::lexer::LexResult;
using curlee::lexer::Token;
using curlee::lexer::TokenKind;

std::vector<Token> lex_ok(std::string_view src, const std::string& what)
{
    const LexResult res = curlee::lexer::lex(src);
    if (!std::holds_alternative<std::vector<Token>>(res))
    {
        const auto& d = std::get<curlee::diag::Diagnostic>(res);
        fail("expected lex ok for " + what + ": " + d.message);
    }
    return std::get<std::vector<Token>>(res);
}

void lex_err(std::string_view src, const std::string& what)
{
    const LexResult res = curlee::lexer::lex(src);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(res))
    {
        fail("expected lex error for " + what);
    }
}

void check_two_char_operators()
{
    const std::vector<std::pair<std::string, TokenKind>> cases = {
        {"->", TokenKind::Arrow},
        {"==", TokenKind::EqualEqual},
        {"!=", TokenKind::BangEqual},
        {"<=", TokenKind::LessEqual},
        {">=", TokenKind::GreaterEqual},
        {"&&", TokenKind::AndAnd},
        {"||", TokenKind::OrOr},
        {"<<", TokenKind::ShiftLeft},
        {">>", TokenKind::ShiftRight},
        {"::", TokenKind::ColonColon},
        {"..", TokenKind::DotDot},
    };
    for (const auto& [text, kind] : cases)
    {
        const auto toks = lex_ok(text, "two-char op '" + text + "'");
        expect(toks.size() == 2 && toks[0].kind == kind &&
                   toks[1].kind == TokenKind::Eof,
               "two-char op kind '" + text + "'");
    }
}

void check_single_char_operators()
{
    const std::vector<std::pair<std::string, TokenKind>> cases = {
        {"(", TokenKind::LParen},   {")", TokenKind::RParen},
        {"{", TokenKind::LBrace},   {"}", TokenKind::RBrace},
        {"[", TokenKind::LBracket}, {"]", TokenKind::RBracket},
        {";", TokenKind::Semicolon}, {",", TokenKind::Comma},
        {"@", TokenKind::At},       {":", TokenKind::Colon},
        {".", TokenKind::Dot},      {"+", TokenKind::Plus},
        {"-", TokenKind::Minus},    {"*", TokenKind::Star},
        {"/", TokenKind::Slash},    {"=", TokenKind::Equal},
        {"!", TokenKind::Bang},     {"<", TokenKind::Less},
        {">", TokenKind::Greater},  {"&", TokenKind::Amp},
        {"|", TokenKind::Pipe},     {"^", TokenKind::Caret},
        {"~", TokenKind::Tilde},    {"%", TokenKind::Percent},
    };
    for (const auto& [text, kind] : cases)
    {
        const auto toks = lex_ok(text, "single-char op '" + text + "'");
        expect(toks.size() == 2 && toks[0].kind == kind &&
                   toks[1].kind == TokenKind::Eof,
               "single-char op kind '" + text + "'");
    }
    lex_err("`", "backtick is an invalid character");
}

void check_all_keywords()
{
    const std::vector<std::pair<std::string, TokenKind>> cases = {
        {"fn", TokenKind::KwFn},         {"extern", TokenKind::KwExtern},
        {"let", TokenKind::KwLet},       {"if", TokenKind::KwIf},
        {"else", TokenKind::KwElse},     {"while", TokenKind::KwWhile},
        {"for", TokenKind::KwFor},       {"in", TokenKind::KwIn},
        {"return", TokenKind::KwReturn}, {"true", TokenKind::KwTrue},
        {"false", TokenKind::KwFalse},   {"requires", TokenKind::KwRequires},
        {"ensures", TokenKind::KwEnsures}, {"where", TokenKind::KwWhere},
        {"ghost", TokenKind::KwGhost},   {"invariant", TokenKind::KwInvariant},
        {"decreases", TokenKind::KwDecreases}, {"fuel", TokenKind::KwFuel},
        {"state", TokenKind::KwState},   {"equiv", TokenKind::KwEquiv},
        {"interface", TokenKind::KwInterface}, {"unsafe", TokenKind::KwUnsafe},
        {"cap", TokenKind::KwCap},       {"import", TokenKind::KwImport},
        {"as", TokenKind::KwAs},         {"struct", TokenKind::KwStruct},
        {"enum", TokenKind::KwEnum},     {"match", TokenKind::KwMatch},
        {"static", TokenKind::KwStatic}, {"const", TokenKind::KwConst},
        {"break", TokenKind::KwBreak},   {"continue", TokenKind::KwContinue},
        {"phys", TokenKind::KwPhys},
    };
    for (const auto& [text, kind] : cases)
    {
        const auto toks = lex_ok(text, "keyword '" + text + "'");
        expect(toks.size() == 2 && toks[0].kind == kind &&
                   toks[1].kind == TokenKind::Eof,
               "keyword kind '" + text + "'");
    }
    // Near-misses stay identifiers.
    const auto id = lex_ok("iffy", "identifier");
    expect(id[0].kind == TokenKind::Identifier, "iffy is an identifier");
    const auto id2 = lex_ok("letter", "identifier with keyword prefix");
    expect(id2[0].kind == TokenKind::Identifier, "letter is an identifier");
}

void check_strings()
{
    {
        const auto toks = lex_ok("\"hi\"", "plain string");
        expect(toks[0].kind == TokenKind::StringLiteral, "string kind");
    }
    lex_ok("\"\"", "empty string");
    lex_ok("\"a\\\\b\"", "backslash escape");
    lex_ok("\"a\\\"b\"", "quote escape");
    lex_ok("\"tab\\there\"", "escape mid-string");
    lex_err("\"abc", "unterminated string at EOF");
    lex_err("\"ab\\", "escape at EOF");
    lex_err("\"a\nb\"", "newline in string");
    lex_err("\"a\rb\"", "carriage return in string");
}

void check_numbers()
{
    const auto int_kind = [](std::string_view src, const char* what)
    {
        const auto toks = lex_ok(src, what);
        expect(toks[0].kind == TokenKind::IntLiteral,
               std::string("int kind: ") + what);
    };
    const auto phys_kind = [](std::string_view src, const char* what)
    {
        const auto toks = lex_ok(src, what);
        expect(toks[0].kind == TokenKind::PhysAddrLiteral,
               std::string("phys kind: ") + what);
    };
    const auto float_kind = [](std::string_view src, const char* what)
    {
        const auto toks = lex_ok(src, what);
        expect(toks[0].kind == TokenKind::FloatLiteral,
               std::string("float kind: ") + what);
    };
    int_kind("0", "zero");
    int_kind("42", "int");
    phys_kind("1_000", "underscored phys form");
    phys_kind("0xFD00_0000", "hex phys");
    phys_kind("0X1F", "upper hex phys");
    phys_kind("0x1", "short hex");
    phys_kind("1_0", "underscore makes phys form");
    float_kind("1.5", "fraction");
    float_kind("1.5_0", "fraction underscore");
    float_kind("2e10", "exponent");
    float_kind("1E5", "upper exponent");
    float_kind("1.5e-3", "signed exponent");
    float_kind("1e+2", "plus exponent");
    float_kind("1e1_0", "underscored exponent");
    // Once `_` appears the form is physical, so a following `e` is a hex
    // digit, never an exponent.
    phys_kind("1_0e1", "underscore makes exponent hex");
    lex_err("0x", "bare hex prefix");
    lex_err("0xZZ", "non-hex after prefix");
    lex_err("1.", "trailing dot");
    lex_err("1e", "bare exponent");
    lex_err("1e+", "sign without digits");
    lex_err("1.5e", "fraction then bare exponent");
    // Range dots never commit to a float.
    {
        const auto toks = lex_ok("0..8", "range");
        expect(toks.size() == 4 && toks[0].kind == TokenKind::IntLiteral &&
                   toks[1].kind == TokenKind::DotDot &&
                   toks[2].kind == TokenKind::IntLiteral,
               "range lexes as int..int");
    }
}

void check_equiv_operator()
{
    // U+2261 in UTF-8: E2 89 A1.
    const std::string equiv = "\xE2\x89\xA1";
    const auto toks = lex_ok(equiv, "equiv operator");
    expect(toks[0].kind == TokenKind::EqualEqual, "equiv is EqualEqual");
    lex_err("\xE2\x89", "truncated equiv");
    lex_err(std::string_view("\xE2\x00", 2), "equiv prefix then NUL byte");
    lex_err("\xE2", "lone equiv lead byte");
}

void check_comments_and_trivia()
{
    lex_ok("// line comment\n42", "line comment");
    lex_ok("// no trailing newline", "line comment at EOF");
    lex_ok("/* block */42", "block comment");
    lex_ok("/***/42", "empty-ish block");
    lex_ok("/* multi\nline */42", "multiline block");
    lex_err("/* unterminated", "unterminated block comment");
    {
        const auto toks = lex_ok("  \t\r\n 42 ", "whitespace");
        expect(toks[0].kind == TokenKind::IntLiteral, "trivia skipped");
    }
    lex_ok("", "empty input");
}

} // namespace

int main()
{
    check_two_char_operators();
    check_single_char_operators();
    check_all_keywords();
    check_strings();
    check_numbers();
    check_equiv_operator();
    check_comments_and_trivia();
    std::cout << "lexer_cov3_tests: all passed\n";
    return 0;
}
