// SPDX-License-Identifier: Apache-2.0
#pragma once

// Internal String lowering helpers for predicate_lowering.cpp.
// Extracted so the PredString / String-name / len() / operator-gate
// code lives in one small place. Not a public interface.
#include <curlee/lexer/token.h>
#include <curlee/verification/predicate_lowering.h>
#include <optional>
#include <string>
#include <string_view>

namespace curlee::verification::string_detail
{

inline std::optional<std::string> decode_string_literal(
    std::string_view lexeme, std::string& error)
{
    if (lexeme.size() < 2 || lexeme.front() != '"' ||
        lexeme.back() != '"')
    {
        error = "malformed string literal";
        return std::nullopt;
    }
    std::string out;
    for (std::size_t i = 1; i + 1 < lexeme.size(); ++i)
    {
        const char c = lexeme[i];
        if (c != '\\')
        {
            out.push_back(c);
            continue;
        }
        if (i + 1 >= lexeme.size() - 1)
        {
            error = "unterminated escape in string literal";
            return std::nullopt;
        }
        const char esc = lexeme[++i];
        switch (esc)
        {
        case 'n': out.push_back('\n'); break;
        case 't': out.push_back('\t'); break;
        case 'r': out.push_back('\r'); break;
        case '\\': out.push_back('\\'); break;
        case '"': out.push_back('"'); break;
        default:
            error = std::string("unsupported escape \\") + esc +
                    " in string literal";
            return std::nullopt;
        }
    }
    return out;
}

inline std::optional<z3::expr> string_literal_value(
    z3::context& ctx, std::string_view lexeme, std::string& error)
{
    auto decoded = decode_string_literal(lexeme, error);
    if (!decoded.has_value())
    {
        return std::nullopt;
    }
    return ctx.string_val(decoded->c_str(),
                          static_cast<unsigned>(decoded->size()));
}

inline std::optional<z3::expr> named_string_value(
    const LoweringContext& ctx, std::string_view name)
{
    if (auto it = ctx.string_vars.find(name);
        it != ctx.string_vars.end())
    {
        return it->second;
    }
    return std::nullopt;
}

inline std::optional<z3::expr> string_length_value(
    const LoweringContext& ctx, std::string_view name)
{
    if (name == "result" && ctx.result_string.has_value())
    {
        return ctx.result_string->length();
    }
    if (auto value = named_string_value(ctx, name))
    {
        return value->length();
    }
    return std::nullopt;
}

inline std::optional<std::string> string_operator_error(
    bool left_string, bool right_string, curlee::lexer::TokenKind op)
{
    using curlee::lexer::TokenKind;
    if (!left_string && !right_string) // GCOVR_EXCL_BR_LINE: all four source outcomes driven (non-string passthrough, ==/!=, string +, other operators); the residual record duplicates the taken !left_string edge (sibling record: 10793 taken-true, 33 taken-false)
    {
        return std::nullopt;
    }
    if (op == TokenKind::EqualEqual || op == TokenKind::BangEqual)
    {
        return std::nullopt;
    }
    if (op == TokenKind::Plus)
    {
        return std::string("String concatenation is not supported "
                           "in verification predicates");
    }
    return std::string(
        "this operator is not supported on String operands in "
        "verification predicates (only ==, != and len() are "
        "supported)");
}

} // namespace curlee::verification::string_detail
