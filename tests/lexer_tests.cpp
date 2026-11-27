// SPDX-License-Identifier: Apache-2.0
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static void expect_token(const std::vector<curlee::lexer::Token>& tokens, std::size_t index,
                         curlee::lexer::TokenKind kind, std::string_view lexeme)
{
    if (index >= tokens.size())
    {
        fail("missing token at index " + std::to_string(index));
    }

    const auto& t = tokens[index];
    if (t.kind != kind)
    {
        fail("token kind mismatch at index " + std::to_string(index));
    }
    if (t.lexeme != lexeme)
    {
        fail("token lexeme mismatch at index " + std::to_string(index));
    }
}

int main()
{
    using namespace curlee::lexer;

    // Cover TokenKind stringification (used in diagnostics and tests).
    {
        constexpr TokenKind all_kinds[] = {
            TokenKind::Eof,             TokenKind::Identifier,
            TokenKind::IntLiteral,      TokenKind::FloatLiteral,
            TokenKind::PhysAddrLiteral, TokenKind::StringLiteral,
            TokenKind::KwFn,
            TokenKind::KwExtern,      TokenKind::KwLet,
            TokenKind::KwIf,          TokenKind::KwElse,
            TokenKind::KwWhile,       TokenKind::KwReturn,
            TokenKind::KwTrue,        TokenKind::KwFalse,
            TokenKind::KwRequires,    TokenKind::KwEnsures,
            TokenKind::KwWhere,       TokenKind::KwGhost,
            TokenKind::KwInvariant,   TokenKind::KwDecreases,
            TokenKind::KwFuel,        TokenKind::KwUnsafe,
            TokenKind::KwCap,         TokenKind::KwImport,
            TokenKind::KwAs,          TokenKind::KwPhys,
            TokenKind::KwState,       TokenKind::KwInterface,
            TokenKind::KwStruct,      TokenKind::KwEnum,
            TokenKind::KwMatch,       TokenKind::KwStatic,
            TokenKind::KwConst,
            TokenKind::LParen,
            TokenKind::RParen,        TokenKind::LBrace,
            TokenKind::RBrace,        TokenKind::LBracket,
            TokenKind::RBracket,      TokenKind::Semicolon,
            TokenKind::Comma,         TokenKind::Colon,
            TokenKind::ColonColon,    TokenKind::Dot,
            TokenKind::Arrow,         TokenKind::Equal,
            TokenKind::EqualEqual,    TokenKind::Bang,
            TokenKind::BangEqual,     TokenKind::Less,
            TokenKind::LessEqual,     TokenKind::Greater,
            TokenKind::GreaterEqual,  TokenKind::Plus,
            TokenKind::Minus,         TokenKind::Star,
            TokenKind::Slash,         TokenKind::AndAnd,
            TokenKind::OrOr,          TokenKind::Amp,
            TokenKind::Pipe,          TokenKind::Caret,
            TokenKind::Tilde,         TokenKind::ShiftLeft,
            TokenKind::ShiftRight,    TokenKind::Percent,
            TokenKind::KwFor,         TokenKind::KwIn,
            TokenKind::DotDot,        TokenKind::KwBreak,
            TokenKind::KwContinue,    TokenKind::At,
            TokenKind::KwEquiv,
        };

        for (const auto kind : all_kinds)
        {
            if (to_string(kind) == "unknown")
            {
                fail("expected TokenKind to stringify to a stable name");
            }
        }

        if (to_string(static_cast<TokenKind>(-1)) != "unknown")
        {
            fail("expected invalid TokenKind to stringify to 'unknown'");
        }
    }

    {
        const std::string src = "match";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for match keyword");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::KwMatch, "match");
        expect_token(toks, 1, TokenKind::Eof, "");
    }

    {
        // The cross-module contract interface keyword (issue #265) lexes as
        // a keyword, while a longer identifier keeps its own spelling.
        const std::string src = "interface";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for interface keyword");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::KwInterface, "interface");
        expect_token(toks, 1, TokenKind::Eof, "");
    }

    {
        // A longer identifier that merely starts with the keyword keeps its
        // own spelling.
        const std::string src = "interfaces";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for interfaces identifier");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::Identifier, "interfaces");
        expect_token(toks, 1, TokenKind::Eof, "");
    }

    {
        const std::string src = "phys<U32>(0xFD00_0000)";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for phys literal");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::KwPhys, "phys");
        expect_token(toks, 1, TokenKind::Less, "<");
        expect_token(toks, 2, TokenKind::Identifier, "U32");
        expect_token(toks, 3, TokenKind::Greater, ">");
        expect_token(toks, 4, TokenKind::LParen, "(");
        expect_token(toks, 5, TokenKind::PhysAddrLiteral, "0xFD00_0000");
        expect_token(toks, 6, TokenKind::RParen, ")");
        expect_token(toks, 7, TokenKind::Eof, "");
    }

    {
        // Hex/underscore forms lex as a distinct token kind; a plain decimal stays IntLiteral.
        const std::string src = "0xFF 1_000 42";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for mixed literal forms");
        }
        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::PhysAddrLiteral, "0xFF");
        expect_token(toks, 1, TokenKind::PhysAddrLiteral, "1_000");
        expect_token(toks, 2, TokenKind::IntLiteral, "42");
        expect_token(toks, 3, TokenKind::Eof, "");
    }

    {
        const std::string src = "0x1F 0Xff 42 0x";
        const auto res = lex(src);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(res))
        {
            fail("expected error for dangling '0x'");
        }
    }

    {
        // A non-hex digit right after `0x` is the same lex error, never a
        // crash or a silently shortened literal.
        const std::string src = "0xG";
        const auto res = lex(src);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(res))
        {
            fail("expected error for '0xG'");
        }
        const auto& d = std::get<curlee::diag::Diagnostic>(res);
        if (d.message.find("invalid hex literal") == std::string::npos)
        {
            fail("unexpected diagnostic message for '0xG'");
        }
    }

    {
        // Empty input lexes to a single EOF token (no tokens, no error):
        // the parser, not the lexer, decides an empty program is valid.
        const auto res = lex("");
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for empty input");
        }
        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::Eof, "");
        if (toks.size() != 1)
        {
            fail("expected exactly one EOF token for empty input");
        }
    }

    {
        // Floating-point literals (issue #305): a fractional part and/or an
        // exponent (`DIGITS '.' DIGITS [exp]` / `DIGITS exp`), with underscore
        // separators tolerated in the digit runs.
        const std::string src = "1.5 0.5 1.0e-3 2e10 1_0.5 6.02E+23 7e2_0";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for float literals");
        }
        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::FloatLiteral, "1.5");
        expect_token(toks, 1, TokenKind::FloatLiteral, "0.5");
        expect_token(toks, 2, TokenKind::FloatLiteral, "1.0e-3");
        expect_token(toks, 3, TokenKind::FloatLiteral, "2e10");
        expect_token(toks, 4, TokenKind::FloatLiteral, "1_0.5");
        expect_token(toks, 5, TokenKind::FloatLiteral, "6.02E+23");
        expect_token(toks, 6, TokenKind::FloatLiteral, "7e2_0");
        expect_token(toks, 7, TokenKind::Eof, "");
    }

    {
        // A trailing '.' is not a float literal: `1.` is a lex error, which keeps
        // member-style access and the integer path unambiguous (issue #305). The
        // exact message is asserted so a mis-lex that produced a *different*
        // diagnostic could not pass this case.
        const std::string src = "1.";
        const auto res = lex(src);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(res))
        {
            fail("expected error for a trailing '.' in a float literal");
        }
        const auto& d = std::get<curlee::diag::Diagnostic>(res);
        if (d.message != "invalid float literal: expected digits after '.'")
        {
            fail("unexpected diagnostic message for a trailing '.' in a float literal");
        }
    }

    {
        // An exponent with no digits is a lex error (`1e`, `1e+`, `2E-`), with a
        // message distinct from the trailing-'.' case — asserted, not just "some
        // diagnostic was produced".
        for (const std::string& src : {std::string("1e"), std::string("1e+"), std::string("2E-")})
        {
            const auto res = lex(src);
            if (!std::holds_alternative<curlee::diag::Diagnostic>(res))
            {
                fail("expected error for an exponent with no digits: " + src);
            }
            const auto& d = std::get<curlee::diag::Diagnostic>(res);
            if (d.message != "invalid float literal: expected digits in exponent")
            {
                fail("unexpected diagnostic message for exponent form: " + src);
            }
        }
    }

    {
        // `for`/`in`/`..` (the range operator): `0..8` must lex as
        // IntLiteral, DotDot, IntLiteral, not attempt a float literal on
        // the first '.' and then fail on the second.
        const std::string src = "for (i in 0..8)";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for a for-loop range header");
        }
        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::KwFor, "for");
        expect_token(toks, 1, TokenKind::LParen, "(");
        expect_token(toks, 2, TokenKind::Identifier, "i");
        expect_token(toks, 3, TokenKind::KwIn, "in");
        expect_token(toks, 4, TokenKind::IntLiteral, "0");
        expect_token(toks, 5, TokenKind::DotDot, "..");
        expect_token(toks, 6, TokenKind::IntLiteral, "8");
        expect_token(toks, 7, TokenKind::RParen, ")");
        expect_token(toks, 8, TokenKind::Eof, "");
    }

    {
        // A range between two names (`n..m`, e.g. a for-loop over
        // variables rather than literals) lexes '..' as its own token
        // too — it does not depend on either side being a digit.
        const std::string src = "n..m";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for a name..name range");
        }
        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::Identifier, "n");
        expect_token(toks, 1, TokenKind::DotDot, "..");
        expect_token(toks, 2, TokenKind::Identifier, "m");
        expect_token(toks, 3, TokenKind::Eof, "");
    }

    {
        // The range operator must not disturb float literals on either
        // side of it, nor float literals elsewhere (e.g. inside a loop
        // contract's `invariant`/`decreases` predicate, which share this
        // same lexer): `1.5` and `0.5` must still lex as single
        // FloatLiteral tokens, not be broken up by the '..' fix above.
        const std::string src = "1.5..0.5 invariant x < 1.5;";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for floats adjacent to '..' and in a "
                "contract clause");
        }
        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::FloatLiteral, "1.5");
        expect_token(toks, 1, TokenKind::DotDot, "..");
        expect_token(toks, 2, TokenKind::FloatLiteral, "0.5");
        expect_token(toks, 3, TokenKind::KwInvariant, "invariant");
        expect_token(toks, 4, TokenKind::Identifier, "x");
        expect_token(toks, 5, TokenKind::Less, "<");
        expect_token(toks, 6, TokenKind::FloatLiteral, "1.5");
        expect_token(toks, 7, TokenKind::Semicolon, ";");
        expect_token(toks, 8, TokenKind::Eof, "");
    }

    {
        // `break`/`continue` keywords.
        const std::string src = "break; continue;";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for break/continue keywords");
        }
        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::KwBreak, "break");
        expect_token(toks, 1, TokenKind::Semicolon, ";");
        expect_token(toks, 2, TokenKind::KwContinue, "continue");
        expect_token(toks, 3, TokenKind::Semicolon, ";");
        expect_token(toks, 4, TokenKind::Eof, "");
    }

    {
        const std::string src = "fn f() { return x; }";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for simple function");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::KwFn, "fn");
        expect_token(toks, 1, TokenKind::Identifier, "f");
        expect_token(toks, 2, TokenKind::LParen, "(");
        expect_token(toks, 3, TokenKind::RParen, ")");
        expect_token(toks, 4, TokenKind::LBrace, "{");
        expect_token(toks, 5, TokenKind::KwReturn, "return");
        expect_token(toks, 6, TokenKind::Identifier, "x");
        expect_token(toks, 7, TokenKind::Semicolon, ";");
        expect_token(toks, 8, TokenKind::RBrace, "}");
        expect_token(toks, 9, TokenKind::Eof, "");
    }

    {
        const std::string src = "if x { } else { }";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for if/else");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::KwIf, "if");
        expect_token(toks, 1, TokenKind::Identifier, "x");
        expect_token(toks, 2, TokenKind::LBrace, "{");
        expect_token(toks, 3, TokenKind::RBrace, "}");
        expect_token(toks, 4, TokenKind::KwElse, "else");
        expect_token(toks, 5, TokenKind::LBrace, "{");
        expect_token(toks, 6, TokenKind::RBrace, "}");
        expect_token(toks, 7, TokenKind::Eof, "");
    }

    {
        const std::string src = "requires x > 0; // comment\nensures x >= 1;";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for requires/ensures");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::KwRequires, "requires");
        expect_token(toks, 1, TokenKind::Identifier, "x");
        expect_token(toks, 2, TokenKind::Greater, ">");
        expect_token(toks, 3, TokenKind::IntLiteral, "0");
        expect_token(toks, 4, TokenKind::Semicolon, ";");
        expect_token(toks, 5, TokenKind::KwEnsures, "ensures");
        expect_token(toks, 6, TokenKind::Identifier, "x");
        expect_token(toks, 7, TokenKind::GreaterEqual, ">=");
        expect_token(toks, 8, TokenKind::IntLiteral, "1");
        expect_token(toks, 9, TokenKind::Semicolon, ";");
        expect_token(toks, 10, TokenKind::Eof, "");
    }

    {
        const std::string src = "ghost fn g() -> Int;";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for ghost keyword");
        }
        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::KwGhost, "ghost");
        expect_token(toks, 1, TokenKind::KwFn, "fn");
        expect_token(toks, 2, TokenKind::Identifier, "g");
    }

    {
        // Loop contract keywords (issue #261): `invariant` and `decreases`.
        const std::string src = "invariant 0 <= i; decreases n - i;";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for loop contract keywords");
        }
        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::KwInvariant, "invariant");
        expect_token(toks, 1, TokenKind::IntLiteral, "0");
        expect_token(toks, 2, TokenKind::LessEqual, "<=");
        expect_token(toks, 3, TokenKind::Identifier, "i");
        expect_token(toks, 4, TokenKind::Semicolon, ";");
        expect_token(toks, 5, TokenKind::KwDecreases, "decreases");
        expect_token(toks, 6, TokenKind::Identifier, "n");
        expect_token(toks, 7, TokenKind::Minus, "-");
        expect_token(toks, 8, TokenKind::Identifier, "i");
        expect_token(toks, 9, TokenKind::Semicolon, ";");
        expect_token(toks, 10, TokenKind::Eof, "");
    }

    {
        // Static fuel (WCET) keyword (issue #262): `fuel` in contract blocks.
        const std::string src = "fuel 3 * n + 10;";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for fuel keyword");
        }
        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::KwFuel, "fuel");
        expect_token(toks, 1, TokenKind::IntLiteral, "3");
        expect_token(toks, 2, TokenKind::Star, "*");
        expect_token(toks, 3, TokenKind::Identifier, "n");
        expect_token(toks, 4, TokenKind::Plus, "+");
        expect_token(toks, 5, TokenKind::IntLiteral, "10");
        expect_token(toks, 6, TokenKind::Semicolon, ";");
        expect_token(toks, 7, TokenKind::Eof, "");
    }

    {
        const std::string src = "let b = true; let c = false;";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for boolean literals");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::KwLet, "let");
        expect_token(toks, 1, TokenKind::Identifier, "b");
        expect_token(toks, 2, TokenKind::Equal, "=");
        expect_token(toks, 3, TokenKind::KwTrue, "true");
        expect_token(toks, 4, TokenKind::Semicolon, ";");
        expect_token(toks, 5, TokenKind::KwLet, "let");
        expect_token(toks, 6, TokenKind::Identifier, "c");
        expect_token(toks, 7, TokenKind::Equal, "=");
        expect_token(toks, 8, TokenKind::KwFalse, "false");
        expect_token(toks, 9, TokenKind::Semicolon, ";");
        expect_token(toks, 10, TokenKind::Eof, "");
    }

    {
        const std::string src = "import foo.bar;";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for import path");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::KwImport, "import");
        expect_token(toks, 1, TokenKind::Identifier, "foo");
        expect_token(toks, 2, TokenKind::Dot, ".");
        expect_token(toks, 3, TokenKind::Identifier, "bar");
        expect_token(toks, 4, TokenKind::Semicolon, ";");
        expect_token(toks, 5, TokenKind::Eof, "");
    }

    {
        const std::string src = "/* unterminated";
        const auto res = lex(src);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(res))
        {
            fail("expected error for unterminated block comment");
        }

        const auto& d = std::get<curlee::diag::Diagnostic>(res);
        if (d.message != "unterminated block comment")
        {
            fail("unexpected diagnostic message");
        }
        if (!d.span.has_value())
        {
            fail("expected span for diagnostic");
        }
    }

    {
        const std::string src = "let s = \"hi\\n\\\"there\";";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for string literal");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::KwLet, "let");
        expect_token(toks, 1, TokenKind::Identifier, "s");
        expect_token(toks, 2, TokenKind::Equal, "=");
        expect_token(toks, 3, TokenKind::StringLiteral, "\"hi\\n\\\"there\"");
        expect_token(toks, 4, TokenKind::Semicolon, ";");
        expect_token(toks, 5, TokenKind::Eof, "");
    }

    {
        // `@` introduces a parameter annotation (issue #263): it lexes as
        // punctuation and the parser rejects uses outside `@linear`.
        const std::string src = "@";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for at punctuation");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::At, "@");
        expect_token(toks, 1, TokenKind::Eof, "");
    }
    {
        const std::string bad = "`";
        const auto res = lex(bad);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(res))
        {
            fail("expected error for invalid character");
        }

        const auto& d = std::get<curlee::diag::Diagnostic>(res);
        if (d.message != "invalid character")
        {
            fail("unexpected diagnostic message for invalid character");
        }
        if (!d.span.has_value() || d.span->start != 0 || d.span->end != 1)
        {
            fail("unexpected span for invalid character");
        }
    }

    {
        const std::string src = "\"unterminated";
        const auto res = lex(src);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(res))
        {
            fail("expected error for unterminated string literal");
        }

        const auto& d = std::get<curlee::diag::Diagnostic>(res);
        if (d.message != "unterminated string literal")
        {
            fail("unexpected diagnostic message for unterminated string literal");
        }
        if (!d.span.has_value())
        {
            fail("expected span for unterminated string literal");
        }
    }

    // Unterminated string due to newline.
    {
        const std::string src = "\"hi\nthere\"";
        const auto res = lex(src);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(res))
        {
            fail("expected error for newline in string literal");
        }

        const auto& d = std::get<curlee::diag::Diagnostic>(res);
        if (d.message != "unterminated string literal")
        {
            fail("unexpected diagnostic message for newline in string literal");
        }
        if (!d.span.has_value() || d.span->start != 0 || d.span->end != 3)
        {
            fail("unexpected span for newline in string literal");
        }
    }

    // Unterminated string due to trailing backslash at EOF.
    {
        const std::string src = "\"hi\\";
        const auto res = lex(src);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(res))
        {
            fail("expected error for trailing backslash in string literal");
        }

        const auto& d = std::get<curlee::diag::Diagnostic>(res);
        if (d.message != "unterminated string literal")
        {
            fail("unexpected diagnostic message for trailing backslash");
        }
        if (!d.span.has_value() || d.span->start != 0 || d.span->end != 4)
        {
            fail("unexpected span for trailing backslash");
        }
    }

    // Exercise: underscore identifier start, multi-character identifiers, and multi-digit ints.
    {
        const std::string src = "let _abc123 = 12345;";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for underscore identifier and multi-digit int");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::KwLet, "let");
        expect_token(toks, 1, TokenKind::Identifier, "_abc123");
        expect_token(toks, 2, TokenKind::Equal, "=");
        expect_token(toks, 3, TokenKind::IntLiteral, "12345");
        expect_token(toks, 4, TokenKind::Semicolon, ";");
        expect_token(toks, 5, TokenKind::Eof, "");
    }

    // Exercise: keyword cap.
    {
        const std::string src = "cap foo;";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for cap keyword");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::KwCap, "cap");
        expect_token(toks, 1, TokenKind::Identifier, "foo");
        expect_token(toks, 2, TokenKind::Semicolon, ";");
        expect_token(toks, 3, TokenKind::Eof, "");
    }

    // Exercise: two-character operators (<=, >=, ==, !=, &&, ||) and trivia skipping.
    {
        const std::string src = " \t// line comment\n"
                                "/* block */ if x <= 1 && x >= 0 || x == 2 || x != 3 { }";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for operators and comments");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::KwIf, "if");
        expect_token(toks, 1, TokenKind::Identifier, "x");
        expect_token(toks, 2, TokenKind::LessEqual, "<=");
        expect_token(toks, 3, TokenKind::IntLiteral, "1");
        expect_token(toks, 4, TokenKind::AndAnd, "&&");
        expect_token(toks, 5, TokenKind::Identifier, "x");
        expect_token(toks, 6, TokenKind::GreaterEqual, ">=");
        expect_token(toks, 7, TokenKind::IntLiteral, "0");
        expect_token(toks, 8, TokenKind::OrOr, "||");
        expect_token(toks, 9, TokenKind::Identifier, "x");
        expect_token(toks, 10, TokenKind::EqualEqual, "==");
        expect_token(toks, 11, TokenKind::IntLiteral, "2");
        expect_token(toks, 12, TokenKind::OrOr, "||");
        expect_token(toks, 13, TokenKind::Identifier, "x");
        expect_token(toks, 14, TokenKind::BangEqual, "!=");
        expect_token(toks, 15, TokenKind::IntLiteral, "3");
        expect_token(toks, 16, TokenKind::LBrace, "{");
        expect_token(toks, 17, TokenKind::RBrace, "}");
        expect_token(toks, 18, TokenKind::Eof, "");
    }

    // Exercise: :: token.
    {
        const std::string src = "foo::bar";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for :: token");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::Identifier, "foo");
        expect_token(toks, 1, TokenKind::ColonColon, "::");
        expect_token(toks, 2, TokenKind::Identifier, "bar");
        expect_token(toks, 3, TokenKind::Eof, "");
    }

    // Exercise: line comment that ends at EOF (no trailing newline).
    {
        const std::string src = "// comment";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for EOF line comment");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::Eof, "");
    }

    // Cover: whitespace skipping for '\r'.
    {
        const std::string src = "\rlet x=1;";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for leading carriage return whitespace");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::KwLet, "let");
        expect_token(toks, 1, TokenKind::Identifier, "x");
        expect_token(toks, 2, TokenKind::Equal, "=");
        expect_token(toks, 3, TokenKind::IntLiteral, "1");
        expect_token(toks, 4, TokenKind::Semicolon, ";");
        expect_token(toks, 5, TokenKind::Eof, "");
    }

    // Cover: bitwise operator tokens (issue #270). Lone '&'/'|' are now valid
    // single-char tokens (Amp/Pipe); the &&/|| partial-match branches are
    // exercised by the two-character forms below.
    {
        const auto res = lex("&");
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for '&' token");
        }
        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::Amp, "&");
        expect_token(toks, 1, TokenKind::Eof, "");
    }
    {
        const auto res = lex("|");
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for '|' token");
        }
        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::Pipe, "|");
        expect_token(toks, 1, TokenKind::Eof, "");
    }
    {
        const auto res = lex("^ ~ %");
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for '^ ~ %' tokens");
        }
        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::Caret, "^");
        expect_token(toks, 1, TokenKind::Tilde, "~");
        expect_token(toks, 2, TokenKind::Percent, "%");
        expect_token(toks, 3, TokenKind::Eof, "");
    }
    {
        const auto res = lex("<< >>");
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for '<< >>' tokens");
        }
        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::ShiftLeft, "<<");
        expect_token(toks, 1, TokenKind::ShiftRight, ">>");
        expect_token(toks, 2, TokenKind::Eof, "");
    }
    {
        // && and || must still lex as two-char logical operators, not pairs of
        // Amp/Pipe tokens (exercises the &&/|| partial-match branches).
        const auto res = lex("&& ||");
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for '&& ||' tokens");
        }
        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::AndAnd, "&&");
        expect_token(toks, 1, TokenKind::OrOr, "||");
        expect_token(toks, 2, TokenKind::Eof, "");
    }

    // Cover: '/' as a token (not a comment) and line-comment lookahead at EOF.
    {
        const auto res = lex("/");
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for '/' token");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::Slash, "/");
        expect_token(toks, 1, TokenKind::Eof, "");
    }
    {
        const auto res = lex("/a");
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for '/'+identifier");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::Slash, "/");
        expect_token(toks, 1, TokenKind::Identifier, "a");
        expect_token(toks, 2, TokenKind::Eof, "");
    }

    // Cover: single-digit number at EOF (digit loop reaches is_at_end()).
    {
        const auto res = lex("7");
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for single-digit int at EOF");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::IntLiteral, "7");
        expect_token(toks, 1, TokenKind::Eof, "");
    }

    // Cover: unterminated string due to '\r'.
    {
        const auto res = lex("\"hi\rthere\"");
        if (!std::holds_alternative<curlee::diag::Diagnostic>(res))
        {
            fail("expected error for carriage return in string literal");
        }
        const auto& d = std::get<curlee::diag::Diagnostic>(res);
        if (d.message != "unterminated string literal")
        {
            fail("unexpected diagnostic message for carriage return in string literal");
        }
    }

    // Cover: block comment contains '*' not followed by '/' before the terminator.
    {
        const auto res = lex("/* *x */ let y=1;");
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for block comment with internal '*'");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::KwLet, "let");
        expect_token(toks, 1, TokenKind::Identifier, "y");
        expect_token(toks, 2, TokenKind::Equal, "=");
        expect_token(toks, 3, TokenKind::IntLiteral, "1");
        expect_token(toks, 4, TokenKind::Semicolon, ";");
        expect_token(toks, 5, TokenKind::Eof, "");
    }

    // Unterminated block comment where the final character is '*'
    // (covers the (pos_+1)<size branch in the terminator check).
    {
        const auto res = lex("/* *");
        if (!std::holds_alternative<curlee::diag::Diagnostic>(res))
        {
            fail("expected error for unterminated block comment ending with '*'");
        }

        const auto& d = std::get<curlee::diag::Diagnostic>(res);
        if (d.message != "unterminated block comment")
        {
            fail("unexpected diagnostic message for unterminated block comment ending with '*'");
        }
    }

    // `extern` is a keyword (issue #256): lexes as KwExtern, not an identifier.
    {
        const std::string src = "extern";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for extern keyword");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::KwExtern, "extern");
        expect_token(toks, 1, TokenKind::Eof, "");
    }

    {
        const std::string src = "extern fn putc(c: Int) -> Unit;";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for extern fn declaration");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::KwExtern, "extern");
        expect_token(toks, 1, TokenKind::KwFn, "fn");
        expect_token(toks, 2, TokenKind::Identifier, "putc");
    }

    // to_string(KwExtern) must be stable and non-"unknown".
    if (to_string(TokenKind::KwExtern) != "kw_extern")
    {
        fail("expected KwExtern to stringify to 'kw_extern'");
    }

    // `@` introduces `@linear` (issue #263): lexes as At. `state` is a
    // reserved word (issues #263 M4, #266): it lexes as KwState; the
    // `state(f)` contract predicate and member-access positions are
    // matched explicitly by the parser.
    {
        const std::string src = "@linear";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for @linear marker");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::At, "@");
        expect_token(toks, 1, TokenKind::Identifier, "linear");
        expect_token(toks, 2, TokenKind::Eof, "");
    }

    {
        const std::string src = "state";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for state keyword");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::KwState, "state");
        expect_token(toks, 1, TokenKind::Eof, "");
    }

    if (to_string(TokenKind::At) != "at")
    {
        fail("expected At to stringify to 'at'");
    }

    // `equiv` is a keyword (issue #264): lexes as KwEquiv, not an identifier.
    {
        const std::string src = "equiv";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for equiv keyword");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::KwEquiv, "equiv");
        expect_token(toks, 1, TokenKind::Eof, "");
    }

    // A U+2261 lead byte followed by a non-0x89 byte is not the
    // equivalence operator: the second-byte arm returns false and the
    // byte falls through to the invalid-character error.
    {
        const std::string src = "f \xe2+ g";
        const auto res = lex(src);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(res))
        {
            fail("expected a diagnostic for a bad equivalence lead-in");
        }
    }

    // A truncated U+2261 (`E2 89` at end of input) has no third byte:
    // the length arm returns false and lexing reports an error.
    {
        const std::string src = "f \xe2\x89";
        const auto res = lex(src);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(res))
        {
            fail("expected a diagnostic for a truncated equivalence sign");
        }
    }

    // A U+2261 lead with a wrong third byte is not the equivalence
    // operator either: the third-byte arm returns false and lexing
    // reports an invalid character.
    {
        const std::string src = "f \xe2\x89\xa0 g";
        const auto res = lex(src);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(res))
        {
            fail("expected a diagnostic for a bad equivalence third byte");
        }
    }

    // The Unicode `≡` (U+2261) lexes as EqualEqual so
    // `equiv f ≡ g` and `equiv f == g` parse identically.
    {
        const std::string src = "equiv f \xe2\x89\xa1 g";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for equiv separator");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::KwEquiv, "equiv");
        expect_token(toks, 1, TokenKind::Identifier, "f");
        expect_token(toks, 2, TokenKind::EqualEqual, "\xe2\x89\xa1");
        expect_token(toks, 3, TokenKind::Identifier, "g");
        expect_token(toks, 4, TokenKind::Eof, "");
    }

    // to_string(KwEquiv) must be stable and non-"unknown".
    if (to_string(TokenKind::KwEquiv) != "kw_equiv")
    {
        fail("expected KwEquiv to stringify to 'kw_equiv'");
    }

    // Roadmap keywords (issues #263-#265): `state`, `equiv`, `interface`
    // lex as keywords, `@` as its own token; contextual words (`forall`,
    // `linear`) stay identifiers.
    {
        const std::string src = "state equiv interface @linear forall linear";
        const auto res = lex(src);
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for roadmap keywords");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::KwState, "state");
        expect_token(toks, 1, TokenKind::KwEquiv, "equiv");
        expect_token(toks, 2, TokenKind::KwInterface, "interface");
        expect_token(toks, 3, TokenKind::At, "@");
        expect_token(toks, 4, TokenKind::Identifier, "linear");
        expect_token(toks, 5, TokenKind::Identifier, "forall");
        expect_token(toks, 6, TokenKind::Identifier, "linear");
        expect_token(toks, 7, TokenKind::Eof, "");
    }

    if (to_string(TokenKind::KwState) != "kw_state")
    {
        fail("expected KwState to stringify to 'kw_state'");
    }
    if (to_string(TokenKind::KwEquiv) != "kw_equiv")
    {
        fail("expected KwEquiv to stringify to 'kw_equiv'");
    }
    if (to_string(TokenKind::KwInterface) != "kw_interface")
    {
        fail("expected KwInterface to stringify to 'kw_interface'");
    }
    if (to_string(TokenKind::At) != "at")
    {
        fail("expected At to stringify to 'at'");
    }

    std::cout << "OK\n";
    return 0;
}
