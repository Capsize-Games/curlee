// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <curlee/source/span.h>
#include <string>
#include <string_view>

/**
 * @file token.h
 * @brief Token kinds and token representation produced by the lexer.
 */

namespace curlee::lexer
{

/** @brief Kinds of tokens recognized by the lexer. */
enum class TokenKind
{
    Eof,

    Identifier,
    IntLiteral,
    // Floating-point literal (issue #305): decimal digits with a fractional
    // part (`1.5`) and/or an exponent (`1.0e-3`, `2e10`). Kept distinct from
    // IntLiteral so integer-only consumers (emitter, verifier) never see a
    // float lexeme; a trailing `.` (`1.`) and an exponent with no digits
    // (`1e`) are lex errors.
    FloatLiteral,
    // Physical address literal: hex (0x...) or underscore-separated
    // decimal/hex form, only valid inside `phys<U>(...)`. Kept distinct
    // from IntLiteral so generic expression consumers (emitter, verifier)
    // never see non-decimal lexemes.
    PhysAddrLiteral,
    StringLiteral,

    // Keywords
    KwFn,
    KwExtern,
    KwLet,
    KwIf,
    KwElse,
    KwWhile,
    KwFor,
    KwIn,
    KwReturn,

    KwTrue,
    KwFalse,

    KwRequires,
    KwEnsures,
    KwWhere,
    KwGhost,
    KwInvariant,
    KwDecreases,
    KwFuel,

    // Zero-external-test roadmap milestones M4-M6 (issues #263-#265):
    // `state` declares a typestate-tracked nominal type, `equiv` a
    // relational equivalence obligation, `interface` an explicit
    // cross-module contract seam. Reserved words (like `ghost`/`fuel`
    // before them); member-access positions still accept them as field
    // names (see the parser's member-access allowance).
    KwState,
    KwEquiv,
    KwInterface,

    KwUnsafe,
    KwCap,
    KwImport,
    KwAs,
    KwPhys,

    KwStruct,
    KwEnum,
    KwMatch,
    KwStatic,
    KwConst,
    KwBreak,
    KwContinue,

    // Punctuation / operators
    LParen,
    RParen,
    LBrace,
    RBrace,
    LBracket,
    RBracket,

    Semicolon,
    Comma,
    Colon,
    ColonColon,
    // `@` introduces a parameter annotation (`@linear`, issue #263 M4).
    // A standalone punctuation token (like `~`/`%` before it); `@` outside
    // a parameter annotation is a parse error, never silently ignored.
    At,
    Dot,
    // `..`, the half-open range operator in `for (i in a..b) { ... }`. The
    // lexer must not commit to a float literal's fractional part when the
    // digit run is followed by a SECOND '.' (see lex_number's peek_next()
    // guard) so `0..8` still lexes as IntLiteral, DotDot, IntLiteral.
    DotDot,

    Arrow,      // ->
    Equal,      // =
    EqualEqual, // ==
    Bang,       // !
    BangEqual,  // !=

    Less,
    LessEqual,
    Greater,
    GreaterEqual,

    Plus,
    Minus,
    Star,
    Slash,

    // Bitwise operators (issue #270)
    Amp,         // &
    Pipe,        // |
    Caret,       // ^
    Tilde,       // ~
    ShiftLeft,   // <<
    ShiftRight,  // >>
    Percent,     // %

    // `?`, the postfix error-propagation operator (issue #390): `expr?`
    // unwraps an `Option<T>`/`Result<T>` or early-returns the `None`/`Err`
    // payload from the enclosing function.
    Question,    // ?

    AndAnd,
    OrOr,

};

/** @brief Representation of a token with kind, lexeme and source span. */
struct Token
{
    TokenKind kind = TokenKind::Eof;
    std::string_view lexeme;
    curlee::source::Span span;
};

/** @brief Stringify literal TokenKinds; empty when `kind` is not one. */
[[nodiscard]] constexpr std::string_view to_string_literal(TokenKind kind) // GCOVR_EXCL_LINE: sig line; counted on body
{
    switch (kind)
    {
    case TokenKind::Eof:
        return "eof";
    case TokenKind::Identifier:
        return "identifier";
    case TokenKind::IntLiteral:
        return "int";
    case TokenKind::FloatLiteral:
        return "float";
    case TokenKind::PhysAddrLiteral:
        return "phys_addr";
    case TokenKind::StringLiteral:
        return "string";
    default:
        break;
    }
    return std::string_view{};
}

/** @brief Stringify declaration keywords; empty when `kind` is not one. */
[[nodiscard]] constexpr std::string_view to_string_keyword_decl(TokenKind kind) // GCOVR_EXCL_LINE: counted on body
{
    switch (kind)
    {
    case TokenKind::KwFn:
        return "kw_fn";
    case TokenKind::KwExtern:
        return "kw_extern";
    case TokenKind::KwLet:
        return "kw_let";
    case TokenKind::KwIf:
        return "kw_if";
    case TokenKind::KwElse:
        return "kw_else";
    case TokenKind::KwWhile:
        return "kw_while";
    case TokenKind::KwFor:
        return "kw_for";
    case TokenKind::KwIn:
        return "kw_in";
    case TokenKind::KwReturn:
        return "kw_return";
    case TokenKind::KwTrue:
        return "kw_true";
    case TokenKind::KwFalse:
        return "kw_false";
    default:
        break;
    }
    return std::string_view{};
}

/** @brief Stringify contract keywords; empty when `kind` is not one. */
[[nodiscard]] constexpr std::string_view // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
to_string_keyword_contract(TokenKind kind) // GCOVR_EXCL_LINE: sig line; counted on body
{
    switch (kind)
    {
    case TokenKind::KwRequires:
        return "kw_requires";
    case TokenKind::KwEnsures:
        return "kw_ensures";
    case TokenKind::KwWhere:
        return "kw_where";
    case TokenKind::KwGhost:
        return "kw_ghost";
    case TokenKind::KwInvariant:
        return "kw_invariant";
    case TokenKind::KwDecreases:
        return "kw_decreases";
    case TokenKind::KwFuel:
        return "kw_fuel";
    case TokenKind::KwState:
        return "kw_state";
    case TokenKind::KwEquiv:
        return "kw_equiv";
    case TokenKind::KwInterface:
        return "kw_interface";
    default:
        break;
    }
    return std::string_view{};
}

/** @brief Stringify module keywords; empty when `kind` is not one. */
[[nodiscard]] constexpr std::string_view to_string_keyword_mod(TokenKind kind) // GCOVR_EXCL_LINE: counted on body
{
    switch (kind)
    {
    case TokenKind::KwUnsafe:
        return "kw_unsafe";
    case TokenKind::KwCap:
        return "kw_cap";
    case TokenKind::KwImport:
        return "kw_import";
    case TokenKind::KwAs:
        return "kw_as";
    case TokenKind::KwPhys:
        return "kw_phys";
    case TokenKind::KwStruct:
        return "kw_struct";
    case TokenKind::KwEnum:
        return "kw_enum";
    case TokenKind::KwMatch:
        return "kw_match";
    case TokenKind::KwStatic:
        return "kw_static";
    case TokenKind::KwConst:
        return "kw_const";
    case TokenKind::KwBreak:
        return "kw_break";
    case TokenKind::KwContinue:
        return "kw_continue";
    default:
        break;
    }
    return std::string_view{};
}

/** @brief Stringify grouping punctuation; empty when `kind` is not one. */
[[nodiscard]] constexpr std::string_view to_string_punct(TokenKind kind) // GCOVR_EXCL_LINE: sig line; counted on body
{
    switch (kind)
    {
    case TokenKind::LParen:
        return "l_paren";
    case TokenKind::RParen:
        return "r_paren";
    case TokenKind::LBrace:
        return "l_brace";
    case TokenKind::RBrace:
        return "r_brace";
    case TokenKind::LBracket:
        return "l_bracket";
    case TokenKind::RBracket:
        return "r_bracket";
    case TokenKind::Semicolon:
        return "semicolon";
    case TokenKind::Comma:
        return "comma";
    case TokenKind::Colon:
        return "colon";
    case TokenKind::ColonColon:
        return "colon_colon";
    case TokenKind::At:
        return "at";
    case TokenKind::Dot:
        return "dot";
    case TokenKind::DotDot:
        return "dot_dot";
    default:
        break;
    }
    return std::string_view{};
}

/** @brief Stringify operator TokenKinds; empty when `kind` is not one. */
[[nodiscard]] constexpr std::string_view to_string_operator(TokenKind kind) // GCOVR_EXCL_LINE: counted on body
{
    switch (kind)
    {
    case TokenKind::Arrow:
        return "arrow";
    case TokenKind::Equal:
        return "equal";
    case TokenKind::EqualEqual:
        return "equal_equal";
    case TokenKind::Bang:
        return "bang";
    case TokenKind::BangEqual:
        return "bang_equal";
    case TokenKind::Less:
        return "less";
    case TokenKind::LessEqual:
        return "less_equal";
    case TokenKind::Greater:
        return "greater";
    case TokenKind::GreaterEqual:
        return "greater_equal";
    case TokenKind::Plus:
        return "plus";
    case TokenKind::Minus:
        return "minus";
    case TokenKind::Star:
        return "star";
    case TokenKind::Slash:
        return "slash";
    case TokenKind::Amp:
        return "amp";
    case TokenKind::Pipe:
        return "pipe";
    case TokenKind::Caret:
        return "caret";
    case TokenKind::Tilde:
        return "tilde";
    case TokenKind::ShiftLeft:
        return "shift_left";
    case TokenKind::ShiftRight:
        return "shift_right";
    case TokenKind::Percent:
        return "percent";
    case TokenKind::AndAnd:
        return "and_and";
    case TokenKind::OrOr:
        return "or_or";
    case TokenKind::Question:
        return "question";
    default:
        break;
    }
    return std::string_view{};
}

/** @brief Stringify a TokenKind for diagnostics and tests. */
[[nodiscard]] constexpr std::string_view to_string(TokenKind kind) // GCOVR_EXCL_LINE: sig line; counted on body
{
    if (const std::string_view s = to_string_literal(kind); !s.empty())
    {
        return s;
    }
    if (const std::string_view s = to_string_keyword_decl(kind);
        !s.empty())
    {
        return s;
    }
    if (const std::string_view s = to_string_keyword_contract(kind);
        !s.empty())
    {
        return s;
    }
    if (const std::string_view s = to_string_keyword_mod(kind);
        !s.empty())
    {
        return s;
    }
    if (const std::string_view s = to_string_punct(kind); !s.empty())
    {
        return s;
    }
    if (const std::string_view s = to_string_operator(kind); !s.empty())
    {
        return s;
    }
    return "unknown";
}

/**
 * @brief Spelling of an operator token for diagnostics and rendering.
 *
 * Shared by the verifier and LSP layers (previously identical private
 * copies); kinds without an operator spelling render as "<op>".
 */
inline std::string token_operator_spelling(TokenKind kind)
{
    switch (kind)
    {
    case TokenKind::Plus:
        return "+";
    case TokenKind::Minus:
        return "-";
    case TokenKind::Star:
        return "*";
    case TokenKind::Slash:
        return "/";
    case TokenKind::Percent:
        return "%";
    case TokenKind::EqualEqual:
        return "==";
    case TokenKind::BangEqual:
        return "!=";
    case TokenKind::Less:
        return "<";
    case TokenKind::LessEqual:
        return "<=";
    case TokenKind::Greater:
        return ">";
    case TokenKind::GreaterEqual:
        return ">=";
    case TokenKind::AndAnd:
        return "&&";
    case TokenKind::OrOr:
        return "||";
    case TokenKind::Bang:
        return "!";
    case TokenKind::Amp:
        return "&";
    case TokenKind::Pipe:
        return "|";
    case TokenKind::Caret:
        return "^";
    case TokenKind::Tilde:
        return "~";
    case TokenKind::ShiftLeft:
        return "<<";
    case TokenKind::ShiftRight:
        return ">>";
    default:
        break;
    }
    return "<op>";
}

/**
 * @brief Return the lexeme with '_' digit separators removed.
 *
 * Shared by the integer/float lexeme consumers (previously identical
 * private loops); the callers' own base/width contracts are unchanged.
 */
inline std::string strip_underscores(std::string_view lexeme)
{
    std::string out;
    out.reserve(lexeme.size());
    for (const char c : lexeme)
    {
        if (c != '_')
        {
            out.push_back(c);
        }
    }
    return out;
}

} // namespace curlee::lexer
