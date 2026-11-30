// SPDX-License-Identifier: Apache-2.0
//
// Coverage for include/curlee/lexer/token.h: drive every TokenKind
// through each stringify helper (literal/keyword-decl/keyword-contract/
// keyword-mod/punct/operator/all) plus token_operator_spelling and
// strip_underscores, so every switch arm and every empty/non-empty
// if-chain arm executes at runtime (not just the kinds the
// lexer/parser incidentally stringify).
#include <cstdlib>
#include <curlee/lexer/token.h>
#include <iostream>
#include <string>
#include <string_view>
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

void expect_eq(std::string_view got, std::string_view expected,
               const std::string& what)
{
    if (got != expected)
    {
        fail(what + ": got '" + std::string(got) + "' expected '" +
             std::string(expected) + "'");
    }
}

const std::vector<curlee::lexer::TokenKind>& all_kinds()
{
    using K = curlee::lexer::TokenKind;
    static const std::vector<K> kinds = {
        K::Eof,          K::Identifier,  K::IntLiteral,   K::FloatLiteral,
        K::PhysAddrLiteral, K::StringLiteral,
        K::KwFn,         K::KwExtern,    K::KwLet,        K::KwIf,
        K::KwElse,       K::KwWhile,     K::KwFor,        K::KwIn,
        K::KwReturn,     K::KwTrue,      K::KwFalse,      K::KwRequires,
        K::KwEnsures,    K::KwWhere,     K::KwGhost,      K::KwInvariant,
        K::KwDecreases,  K::KwFuel,      K::KwState,      K::KwEquiv,
        K::KwInterface,  K::KwUnsafe,    K::KwCap,        K::KwImport,
        K::KwAs,         K::KwPhys,      K::KwStruct,     K::KwEnum,
        K::KwMatch,      K::KwStatic,    K::KwConst,      K::KwBreak,
        K::KwContinue,   K::LParen,      K::RParen,       K::LBrace,
        K::RBrace,       K::LBracket,    K::RBracket,     K::Semicolon,
        K::Comma,        K::Colon,       K::ColonColon,   K::At,
        K::Dot,          K::DotDot,      K::Arrow,        K::Equal,
        K::EqualEqual,   K::Bang,        K::BangEqual,    K::Less,
        K::LessEqual,    K::Greater,     K::GreaterEqual, K::Plus,
        K::Minus,        K::Star,        K::Slash,        K::Amp,
        K::Pipe,         K::Caret,       K::Tilde,        K::ShiftLeft,
        K::ShiftRight,   K::Percent,     K::AndAnd,       K::OrOr,
    };
    return kinds;
}

// `which` selects the helper at runtime so no call constant-folds away.
std::string_view call_helper(int which, curlee::lexer::TokenKind kind)
{
    using namespace curlee::lexer;
    switch (which)
    {
    case 0:
        return to_string_literal(kind);
    case 1:
        return to_string_keyword_decl(kind);
    case 2:
        return to_string_keyword_contract(kind);
    case 3:
        return to_string_keyword_mod(kind);
    case 4:
        return to_string_punct(kind);
    case 5:
        return to_string_operator(kind);
    default:
        break;
    }
    return to_string(kind);
}

void check_every_kind_stringifies()
{
    for (const auto kind : all_kinds())
    {
        // The aggregate stringifier names every kind (never "unknown").
        const std::string_view s = call_helper(99, kind);
        expect(!s.empty() && s != "unknown", "to_string names every kind");
        // Each category helper runs over every kind too (empty outside
        // its own category), covering every switch arm at runtime.
        for (int which = 0; which < 6; ++which)
        {
            const std::string sink(call_helper(which, kind));
            expect(sink.size() <= 32, "category string is short");
        }
    }
}

void check_literal_names()
{
    using K = curlee::lexer::TokenKind;
    expect_eq(call_helper(0, K::Eof), "eof", "literal eof");
    expect_eq(call_helper(0, K::Identifier), "identifier", "literal ident");
    expect_eq(call_helper(0, K::IntLiteral), "int", "literal int");
    expect_eq(call_helper(0, K::FloatLiteral), "float", "literal float");
    expect_eq(call_helper(0, K::PhysAddrLiteral), "phys_addr", "literal phys");
    expect_eq(call_helper(0, K::StringLiteral), "string", "literal string");
    expect(call_helper(0, K::KwFn).empty(), "literal rejects keyword");
    expect(call_helper(0, K::Plus).empty(), "literal rejects operator");
    expect(call_helper(0, K::LParen).empty(), "literal rejects punct");
}

void check_keyword_names()
{
    using K = curlee::lexer::TokenKind;
    expect_eq(call_helper(1, K::KwFn), "kw_fn", "decl kw_fn");
    expect_eq(call_helper(1, K::KwReturn), "kw_return", "decl kw_return");
    expect_eq(call_helper(2, K::KwRequires), "kw_requires", "contract req");
    expect_eq(call_helper(2, K::KwState), "kw_state", "contract state");
    expect_eq(call_helper(2, K::KwInterface), "kw_interface", "contract iface");
    expect_eq(call_helper(3, K::KwImport), "kw_import", "mod import");
    expect_eq(call_helper(3, K::KwBreak), "kw_break", "mod break");
    expect_eq(call_helper(3, K::KwPhys), "kw_phys", "mod phys");
    expect(call_helper(1, K::IntLiteral).empty(), "decl rejects literal");
    expect(call_helper(2, K::KwFn).empty(), "contract rejects decl kw");
    expect(call_helper(3, K::KwFn).empty(), "mod rejects decl kw");
}

void check_punct_and_operator_names()
{
    using K = curlee::lexer::TokenKind;
    expect_eq(call_helper(4, K::LParen), "l_paren", "punct lparen");
    expect_eq(call_helper(4, K::ColonColon), "colon_colon", "punct coloncol");
    expect_eq(call_helper(4, K::DotDot), "dot_dot", "punct dotdot");
    expect_eq(call_helper(4, K::At), "at", "punct at");
    expect_eq(call_helper(5, K::Arrow), "arrow", "op arrow");
    expect_eq(call_helper(5, K::Less), "less", "op less");
    expect_eq(call_helper(5, K::GreaterEqual), "greater_equal", "op ge");
    expect_eq(call_helper(5, K::ShiftLeft), "shift_left", "op shl");
    expect_eq(call_helper(5, K::ShiftRight), "shift_right", "op shr");
    expect_eq(call_helper(5, K::Percent), "percent", "op percent");
    expect_eq(call_helper(5, K::AndAnd), "and_and", "op andand");
    expect_eq(call_helper(5, K::OrOr), "or_or", "op oror");
    expect(call_helper(4, K::Plus).empty(), "punct rejects operator");
    expect(call_helper(5, K::Comma).empty(), "operator rejects punct");
}

void check_operator_spellings()
{
    using K = curlee::lexer::TokenKind;
    const std::vector<std::pair<K, std::string>> cases = {
        {K::Plus, "+"},   {K::Minus, "-"}, {K::Star, "*"},
        {K::Slash, "/"},  {K::Percent, "%"}, {K::EqualEqual, "=="},
        {K::BangEqual, "!="}, {K::Less, "<"}, {K::LessEqual, "<="},
        {K::Greater, ">"}, {K::GreaterEqual, ">="}, {K::AndAnd, "&&"},
        {K::OrOr, "||"},  {K::Bang, "!"},  {K::Amp, "&"},
        {K::Pipe, "|"},   {K::Caret, "^"}, {K::Tilde, "~"},
        {K::ShiftLeft, "<<"}, {K::ShiftRight, ">>"},
    };
    for (const auto& [kind, spelling] : cases)
    {
        if (curlee::lexer::token_operator_spelling(kind) != spelling)
        {
            fail("operator spelling for '" + spelling + "'");
        }
    }
    expect_eq(curlee::lexer::token_operator_spelling(K::Eof), "<op>",
              "spelling default eof");
    expect_eq(curlee::lexer::token_operator_spelling(K::Identifier), "<op>",
              "spelling default ident");
    expect_eq(curlee::lexer::token_operator_spelling(K::KwFn), "<op>",
              "spelling default keyword");
    expect_eq(curlee::lexer::token_operator_spelling(K::LParen), "<op>",
              "spelling default punct");
    expect_eq(curlee::lexer::token_operator_spelling(K::Equal), "<op>",
              "spelling default equal");
}

void check_strip_underscores()
{
    using curlee::lexer::strip_underscores;
    expect_eq(strip_underscores("1_000_000"), "1000000", "strip digits");
    expect_eq(strip_underscores("0xFD_00"), "0xFD00", "strip hex");
    expect_eq(strip_underscores("abc"), "abc", "strip plain");
    expect_eq(strip_underscores(""), "", "strip empty");
    expect_eq(strip_underscores("_"), "", "strip only sep");
    expect_eq(strip_underscores("1__2"), "12", "strip doubled");
}

} // namespace

int main()
{
    check_every_kind_stringifies();
    check_literal_names();
    check_keyword_names();
    check_punct_and_operator_names();
    check_operator_spellings();
    check_strip_underscores();
    std::cout << "token_cov_tests: all passed\n";
    return 0;
}
