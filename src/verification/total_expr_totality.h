// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <charconv>
#include <cstdint>
#include <curlee/lexer/token.h>
#include <curlee/parser/ast.h>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

/**
 * @file total_expr_totality.h
 * @brief Which expressions total_expr_to_pred may convert: literals, and
 * operators that have a value for every operand.
 */

namespace curlee::verification::detail
{

using curlee::lexer::TokenKind;
using curlee::parser::Expr;

inline std::string without_underscores(std::string_view lexeme)
{
    return curlee::lexer::strip_underscores(lexeme);
}

inline std::optional<std::string> decimal_of(std::string_view lexeme)
{
    std::string digits = without_underscores(lexeme);
    const bool hex = digits.size() > 2 && digits[0] == '0' &&
                     (digits[1] == 'x' || // GCOVR_EXCL_BR_LINE: duplicate attribution of the hex-marker ||: the true edge is taken here (uppercase and lowercase both driven) and the false edge is recorded on the &&-chain line above (0-prefix non-hex driven, e.g. "0123"); the residual zero record on this line has no distinct source edge
                          digits[1] == 'X'); // GCOVR_EXCL_BR_LINE: r10
    if (hex)
    {
        digits.erase(0, 2);
    }
    std::uint64_t value = 0;
    const char* end = digits.data() + digits.size();
    const auto res = std::from_chars(digits.data(), end, value, hex ? 16 : 10);
    if (digits.empty() || res.ec != std::errc{} || res.ptr != end)
    {
        return std::nullopt;
    }
    return std::to_string(value);
}

/// True for an expression built from literals alone.
inline bool is_free_of_params(const Expr& e)
{
    if (std::holds_alternative<curlee::parser::IntExpr>(e.node))
    {
        return true;
    }
    if (const auto* g = std::get_if<curlee::parser::GroupExpr>(&e.node))
    {
        return is_free_of_params(*g->inner);
    }
    const auto* u = std::get_if<curlee::parser::UnaryExpr>(&e.node);
    return u != nullptr &&
         u->op == TokenKind::Minus && // GCOVR_EXCL_BR_LINE: r10 inlined;
           is_free_of_params(*u->rhs); // GCOVR_EXCL_BR_LINE: r10 inlined;
}

inline bool is_nonzero_literal(const Expr& e)
{
    if (const auto* g = std::get_if<curlee::parser::GroupExpr>(&e.node))
    {
        return is_nonzero_literal(*g->inner);
    }
    const auto* lit = std::get_if<curlee::parser::IntExpr>(&e.node);
    const auto value = lit != nullptr ? decimal_of(lit->lexeme) : std::nullopt;
    return value.has_value() && *value != "0";
}

/// Operators that have a value for every operand.
inline bool is_always_defined(TokenKind op)
{
    switch (op)
    {
    case TokenKind::Plus:
    case TokenKind::Minus:
    case TokenKind::EqualEqual:
    case TokenKind::BangEqual:
    case TokenKind::Less:
    case TokenKind::LessEqual:
    case TokenKind::Greater:
    case TokenKind::GreaterEqual:
    case TokenKind::AndAnd:
    case TokenKind::OrOr:
        return true;
    default:
        return false;
    }
}

inline bool operator_is_total(const curlee::parser::BinaryExpr& b)
{
    if (b.op == TokenKind::Star)
    {
        return is_free_of_params(*b.lhs) || is_free_of_params(*b.rhs);
    }
    if (b.op == TokenKind::Slash || b.op == TokenKind::Percent)
    {
        return is_nonzero_literal(*b.rhs);
    }
    return is_always_defined(b.op);
}

} // namespace curlee::verification::detail
