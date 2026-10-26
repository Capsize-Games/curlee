// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Coverage for float-literal edge arms in the lexer: a float at end
// of input, a '.' followed by a non-digit, an exponent with no
// digits, an underscore inside the fraction, and a bare '0x' prefix.
#include <cstddef>
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <iostream>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static void expect_token(const std::vector<curlee::lexer::Token>& tokens,
                         std::size_t index,
                         curlee::lexer::TokenKind kind,
                         std::string_view lexeme)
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

static void check_float_edges_at_end_of_input()
{
    using namespace curlee::lexer;

    // A float literal at end of input: the fraction loop exits on
    // `is_at_end()`, not on a delimiter.
    {
        const auto res = lex("1.5");
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for a float at end of input");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::FloatLiteral, "1.5");
        expect_token(toks, 1, TokenKind::Eof, "");
    }

    // `1.x`: the '.' is followed by a non-digit with input remaining,
    // the same diagnostic as the end-of-input `1.` case.
    {
        const auto res = lex("1.x");
        if (!std::holds_alternative<curlee::diag::Diagnostic>(res))
        {
            fail("expected error for '.' followed by a non-digit");
        }

        const auto& d = std::get<curlee::diag::Diagnostic>(res);
        if (d.message != "invalid float literal: expected digits after '.'")
        {
            fail("unexpected diagnostic message for '1.x'");
        }
    }

    // `1ex`: an exponent with no digits and input remaining.
    {
        const auto res = lex("1ex");
        if (!std::holds_alternative<curlee::diag::Diagnostic>(res))
        {
            fail("expected error for an exponent with no digits");
        }

        const auto& d = std::get<curlee::diag::Diagnostic>(res);
        if (d.message !=
            "invalid float literal: expected digits in exponent")
        {
            fail("unexpected diagnostic message for '1ex'");
        }
    }
}

static void check_fraction_underscore_and_bare_hex()
{
    using namespace curlee::lexer;

    // An underscore in the fraction run keeps the float literal going.
    {
        const auto res = lex("1.5_0");
        if (!std::holds_alternative<std::vector<Token>>(res))
        {
            fail("expected success for a float with '_' in the fraction");
        }

        const auto& toks = std::get<std::vector<Token>>(res);
        expect_token(toks, 0, TokenKind::FloatLiteral, "1.5_0");
        expect_token(toks, 1, TokenKind::Eof, "");
    }

    // `0xg`: `0x` followed by a non-hex digit with input remaining.
    {
        const auto res = lex("0xg");
        if (!std::holds_alternative<curlee::diag::Diagnostic>(res))
        {
            fail("expected error for '0x' with no hex digits");
        }

        const auto& d = std::get<curlee::diag::Diagnostic>(res);
        if (d.message != "invalid hex literal")
        {
            fail("unexpected diagnostic message for '0xg'");
        }
    }
}

int main()
{
    check_float_edges_at_end_of_input();
    check_fraction_underscore_and_bare_hex();
    std::cout << "OK\n";
    return 0;
}
