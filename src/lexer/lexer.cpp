// SPDX-License-Identifier: Apache-2.0
#include <cctype>
#include <cstddef>
#include <curlee/lexer/lexer.h>
#include <optional>

namespace curlee::lexer
{
namespace
{

class Lexer
{
  public:
    explicit Lexer(std::string_view input) : input_(input) {}

    [[nodiscard]] LexResult lex_all()
    {
        std::vector<Token> tokens;
        while (true)
        {
            if (auto err = skip_trivia())
            {
                return *err;
            }

            const std::size_t start = pos_;
            if (is_at_end())
            {
                tokens.push_back(make_token(TokenKind::Eof, start, start));
                return tokens;
            }

            const char c = peek();
            const char next = peek_next();

            if (is_ident_start(c))
            {
                lex_identifier(tokens, start);
                continue;
            }
            if (std::isdigit(static_cast<unsigned char>(c)) != 0)
            {
                if (auto err = lex_number(start, tokens))
                {
                    return *err;
                }
                continue;
            }
            if (c == '"')
            {
                if (auto err = lex_string(tokens, start))
                {
                    return *err;
                }
                continue;
            }
            if (lex_two_char_operator(c, next, tokens, start))
            {
                continue;
            }
            if (lex_equiv_operator(c, next, tokens, start))
            {
                continue;
            }
            if (auto err = lex_single_char_operator(c, tokens, start))
            {
                return *err;
            }
        }
    }

  private:

    void lex_identifier(std::vector<Token>& tokens, std::size_t start)
    {
        advance();
        while (!is_at_end() && is_ident_continue(peek()))
        {
            advance();
        }
        const std::string_view lexeme = input_.substr(start, pos_ - start);
        tokens.push_back(make_token(keyword_or_ident(lexeme), start, pos_));
    }

    [[nodiscard]] std::optional<curlee::diag::Diagnostic>
    lex_string(std::vector<Token>& tokens, std::size_t start)
    {
        advance();
        while (!is_at_end())
        {
            const char ch = peek();
            if (ch == '"')
            {
                advance();
                tokens.push_back(
                    make_token(TokenKind::StringLiteral, start, pos_));
                return std::nullopt;
            }
            if (ch == '\n' || ch == '\r')
            {
                return make_error(start, pos_, "unterminated string literal");
            }
            if (ch == '\\')
            {
                advance();
                if (is_at_end())
                {
                    return make_error(
                        start, pos_, "unterminated string literal");
                }
                advance();
                continue;
            }
            advance();
        }
        return make_error(start, pos_, "unterminated string literal");
    }

    // The Unicode equivalence sign `≡` (U+2261, UTF-8 bytes E2 89 A1)
    // lexes as EqualEqual, so `equiv f ≡ g` and `equiv f == g` parse
    // identically. Byte-compared (never whitespace-folded): any other
    // non-ASCII byte still falls through to the invalid-character error.
    bool lex_equiv_operator(char c, char next, std::vector<Token>& tokens,
                            std::size_t start)
    {
        if (static_cast<unsigned char>(c) != 0xE2u ||
            static_cast<unsigned char>(next) != 0x89u)
        {
            return false;
        }
        const std::size_t third = pos_ + 2;
        if (third >= input_.size() ||
            static_cast<unsigned char>(input_[third]) != 0xA1u)
        {
            return false;
        }
        pos_ += 3;
        tokens.push_back(make_token(TokenKind::EqualEqual, start,
                                    pos_));
        return true;
    }

    bool lex_two_char_operator(char c, char next, std::vector<Token>& tokens,
                               std::size_t start)
    {
        static constexpr struct
        {
            char first;
            char second;
            TokenKind kind;
        } kTwoChar[] = {
            {'-', '>', TokenKind::Arrow},
            {'=', '=', TokenKind::EqualEqual},
            {'!', '=', TokenKind::BangEqual},
            {'<', '=', TokenKind::LessEqual},
            {'>', '=', TokenKind::GreaterEqual},
            {'&', '&', TokenKind::AndAnd},
            {'|', '|', TokenKind::OrOr},
            {'<', '<', TokenKind::ShiftLeft},
            {'>', '>', TokenKind::ShiftRight},
            {':', ':', TokenKind::ColonColon},
            {'.', '.', TokenKind::DotDot},
        };
        for (const auto& op : kTwoChar)
        {
            if (c == op.first && next == op.second)
            {
                pos_ += 2;
                tokens.push_back(make_token(op.kind, start, pos_));
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] std::optional<curlee::diag::Diagnostic>
    lex_single_char_operator(char c, std::vector<Token>& tokens,
                             std::size_t start)
    {
        static constexpr struct
        {
            char ch;
            TokenKind kind;
        } kSingle[] = {
            {'(', TokenKind::LParen},    {')', TokenKind::RParen},
            {'{', TokenKind::LBrace},    {'}', TokenKind::RBrace},
            {'[', TokenKind::LBracket},  {']', TokenKind::RBracket},
            {';', TokenKind::Semicolon}, {',', TokenKind::Comma},
            {'@', TokenKind::At},
            {':', TokenKind::Colon},     {'.', TokenKind::Dot},
            {'+', TokenKind::Plus},      {'-', TokenKind::Minus},
            {'*', TokenKind::Star},      {'/', TokenKind::Slash},
            {'=', TokenKind::Equal},     {'!', TokenKind::Bang},
            {'<', TokenKind::Less},      {'>', TokenKind::Greater},
            {'&', TokenKind::Amp},       {'|', TokenKind::Pipe},
            {'^', TokenKind::Caret},     {'~', TokenKind::Tilde},
            {'%', TokenKind::Percent},
        };
        for (const auto& op : kSingle)
        {
            if (c == op.ch)
            {
                advance();
                tokens.push_back(make_token(op.kind, start, pos_));
                return std::nullopt;
            }
        }
        advance();
        return make_error(start, pos_, "invalid character");
    }
    std::string_view input_;
    std::size_t pos_ = 0;

    // Scan the exponent part of a float literal (`e`/`E`, optional sign,
    // digits). `pos_` is at the `e`. Returns a diagnostic when no
    // exponent digits follow.
    [[nodiscard]] std::optional<curlee::diag::Diagnostic> lex_exponent(
        std::size_t start)
    {
        advance(); // 'e' | 'E'
        if (!is_at_end() && (peek() == '+' || peek() == '-'))
        {
            advance();
        }
        if (is_at_end() || !is_dec_digit(peek()))
        {
            return make_error(
                start, pos_,
                "invalid float literal: expected digits in exponent");
        }
        while (!is_at_end() &&
               (is_dec_digit(peek()) || peek() == '_'))
        {
            advance();
        }
        return std::nullopt;
    }

    // Scan one number starting at `start` (its first digit) and append the
    // token: a decimal integer (IntLiteral), a hex/underscore
    // physical-address form (PhysAddrLiteral), or a floating-point
    // literal (FloatLiteral, issue #305).
    [[nodiscard]] std::optional<curlee::diag::Diagnostic> lex_number(
        std::size_t start, std::vector<Token>& tokens);

    [[nodiscard]] bool is_at_end() const { return pos_ >= input_.size(); }
    [[nodiscard]] char peek() const;

    [[nodiscard]] char peek_next() const
    {
        const std::size_t n = pos_ + 1;
        return (n < input_.size()) ? input_[n] : '\0';
    }

    void advance() { ++pos_; }

    static bool is_space_char(char c)
    {
        return c == ' ' || c == '\t' || c == '\n' || c == '\r';
    }

    [[nodiscard]] bool next_is(char expected) const
    {
        return (pos_ + 1) < input_.size() && input_[pos_ + 1] == expected;
    }

    static bool is_dec_digit(char c)
    {
        return std::isdigit(static_cast<unsigned char>(c)) != 0;
    }

    static bool is_hex_digit(char c)
    {
        return std::isxdigit(static_cast<unsigned char>(c)) != 0;
    }

    static bool is_ident_start(char c)
    {
        const unsigned char uc = static_cast<unsigned char>(c);
        return (std::isalpha(uc) != 0) || c == '_';
    }

    static bool is_ident_continue(char c)
    {
        const unsigned char uc = static_cast<unsigned char>(c);
        return (std::isalnum(uc) != 0) || c == '_';
    }

    static TokenKind keyword_or_ident(std::string_view lexeme)
    {
        static constexpr struct
        {
            std::string_view name;
            TokenKind kind;
        } kKeywords[] = {
            {"fn", TokenKind::KwFn},
            {"extern", TokenKind::KwExtern},
            {"let", TokenKind::KwLet},
            {"if", TokenKind::KwIf},
            {"else", TokenKind::KwElse},
            {"while", TokenKind::KwWhile},
            {"for", TokenKind::KwFor},
            {"in", TokenKind::KwIn},
            {"return", TokenKind::KwReturn},
            {"true", TokenKind::KwTrue},
            {"false", TokenKind::KwFalse},
            {"requires", TokenKind::KwRequires},
            {"ensures", TokenKind::KwEnsures},
            {"where", TokenKind::KwWhere},
            {"ghost", TokenKind::KwGhost},
            {"invariant", TokenKind::KwInvariant},
            {"decreases", TokenKind::KwDecreases},
            {"fuel", TokenKind::KwFuel},
            {"state", TokenKind::KwState},
            {"equiv", TokenKind::KwEquiv},
            {"interface", TokenKind::KwInterface},
            {"unsafe", TokenKind::KwUnsafe},
            {"cap", TokenKind::KwCap},
            {"import", TokenKind::KwImport},
            {"as", TokenKind::KwAs},
            {"struct", TokenKind::KwStruct},
            {"enum", TokenKind::KwEnum},
            {"match", TokenKind::KwMatch},
            {"static", TokenKind::KwStatic},
            {"const", TokenKind::KwConst},
            {"break", TokenKind::KwBreak},
            {"continue", TokenKind::KwContinue},
            {"phys", TokenKind::KwPhys},
        };
        for (const auto& kw : kKeywords)
        {
            if (lexeme == kw.name)
            {
                return kw.kind;
            }
        }
        return TokenKind::Identifier;
    }

    [[nodiscard]] Token make_token(TokenKind kind, std::size_t start,
                                 std::size_t end) const
    {
        return Token{.kind = kind,
                     .lexeme = input_.substr(start, end - start),
                     .span = {start, end}};
    }

    [[nodiscard]] curlee::diag::Diagnostic make_error(
        std::size_t start, std::size_t end, std::string_view message) const
    {
        curlee::diag::Diagnostic d;
        d.severity = curlee::diag::Severity::Error;
        d.message = std::string(message);
        d.span = curlee::source::Span{start, end};
        return d;
    }

    // Skips whitespace and comments. Returns a diagnostic on unterminated
    // block comment.
    [[nodiscard]] std::optional<curlee::diag::Diagnostic> skip_trivia()
    {
        while (!is_at_end())
        {
            const char c = peek();

            // whitespace
            if (is_space_char(c))
            {
                advance();
                continue;
            }

            // line comment
            if (c == '/' && next_is('/'))
            {
                pos_ += 2;
                while (!is_at_end() && peek() != '\n')
                {
                    advance();
                }
                continue;
            }

            // block comment
            if (c == '/' && next_is('*'))
            {
                const std::size_t start = pos_;
                pos_ += 2;
                while (!is_at_end())
                {
                    if (peek() == '*' && next_is('/'))
                    {
                        pos_ += 2;
                        break;
                    }
                    advance();
                }
                if (is_at_end())
                {
                    return make_error(
                        start, pos_, "unterminated block comment");
                }
                continue;
            }

            break;
        }

        return std::nullopt;
    }
};

[[nodiscard]] std::optional<curlee::diag::Diagnostic> Lexer::lex_number(
    std::size_t start, std::vector<Token>& tokens)
{
        const char first = peek();
        advance();

        // Physical-address literals may be hex (0x...) or
        // underscore-separated (e.g. 0xFD00_0000). They are lexed as a
        // distinct token kind so generic expression consumers (emitter,
        // verifier) never see non-decimal lexemes.
        bool phys_addr_form = false;
        bool hex_form = false;
        if (first == '0' && (peek() == 'x' || peek() == 'X'))
        {
            phys_addr_form = true;
            hex_form = true;
            advance();
            if (is_at_end() || !is_hex_digit(peek()))
            {
                return make_error(start, pos_, "invalid hex literal");
            }
        }
        while (!is_at_end())
        {
            const char ch = peek();
            const bool is_dec = is_dec_digit(ch);
            const bool is_hex = phys_addr_form && is_hex_digit(ch);
            if (ch == '_')
            {
                phys_addr_form = true;
                advance();
                continue;
            }
            if (is_dec || is_hex)
            {
                advance();
                continue;
            }
            break;
        }

        // Floating point (issue #305): `DIGITS '.' DIGITS [exp]` or
        // `DIGITS exp`, with underscore separators tolerated in the digit
        // runs (matching the existing integer tolerance). Hex floats are
        // out of scope, so the hex form never takes the float path. A
        // trailing '.' (`1.`) and an exponent with no digits (`1e`, `1e+`)
        // are lex errors, never floats — that keeps member-style access
        // and the integer path unambiguous.
        //
        // A digit run followed by TWO dots (`0..8`, the `for` range operator)
        // must not commit to the float path on the first '.': peek_next()
        // guards against that so `0..8` lexes as IntLiteral, DotDot,
        // IntLiteral instead of failing as "expected digits after '.'" (the
        // second '.' is not a digit). Float literals like `1.5`/`0.5`, with
        // exactly one dot, are unaffected.
        if (!hex_form)
        {
            bool float_form = false;
            if (!is_at_end() && peek() == '.' && peek_next() != '.')
            {
                float_form = true;
                advance();
                if (is_at_end() || !is_dec_digit(peek()))
                {
                    return make_error(
                        start, pos_,
                        "invalid float literal: expected digits after '.'");
                }
                while (!is_at_end() &&
                       (is_dec_digit(peek()) || peek() == '_'))
                {
                    advance();
                }
            }
            if (!is_at_end() && (peek() == 'e' || peek() == 'E'))
            {
                float_form = true;
                if (auto err = lex_exponent(start))
                {
                    return *err;
                }
            }
            if (float_form)
            {
                tokens.push_back(
                    make_token(TokenKind::FloatLiteral, start, pos_));
                return std::nullopt;
            }
        }

        const TokenKind num_kind = phys_addr_form
                                         ? TokenKind::PhysAddrLiteral
                                         : TokenKind::IntLiteral;
        tokens.push_back(make_token(num_kind, start, pos_));
        return std::nullopt;
}

[[nodiscard]] char Lexer::peek() const
{
    return input_[pos_];
}

} // namespace

LexResult lex(std::string_view input)
{
    return Lexer(input).lex_all();
}

} // namespace curlee::lexer
