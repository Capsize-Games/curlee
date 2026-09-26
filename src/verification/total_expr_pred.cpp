// SPDX-License-Identifier: MIT
#include <charconv>
#include <cstdint>
#include <curlee/lexer/token.h>
#include <curlee/verification/total_expr_pred.h>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace curlee::verification
{
namespace
{

using curlee::lexer::TokenKind;
using curlee::parser::BinaryExpr;
using curlee::parser::Expr;
using curlee::parser::Pred;

struct Scope
{
    const NameSet& params;
    const NameSet& ghosts;
};

std::optional<Pred> to_pred(const Expr& e, const Scope& scope);

Pred make_pred(curlee::source::Span span, auto node)
{
    Pred pred;
    pred.span = span;
    pred.node = std::move(node);
    return pred;
}

std::optional<std::string> decimal_of(std::string_view lexeme)
{
    std::string digits;
    for (const char c : lexeme)
    {
        if (c != '_')
        {
            digits.push_back(c);
        }
    }
    int base = 10;
    if (digits.size() > 2 && digits[0] == '0' &&
        (digits[1] == 'x' || digits[1] == 'X'))
    {
        base = 16;
        digits.erase(0, 2);
    }
    std::uint64_t value = 0;
    const char* end = digits.data() + digits.size();
    const auto res = std::from_chars(digits.data(), end, value, base);
    if (digits.empty() || res.ec != std::errc{} || res.ptr != end)
    {
        return std::nullopt;
    }
    return std::to_string(value);
}

bool is_free_of_params(const Expr& e)
{
    if (std::holds_alternative<curlee::parser::IntExpr>(e.node))
    {
        return true;
    }
    if (const auto* g = std::get_if<curlee::parser::GroupExpr>(&e.node))
    {
        return is_free_of_params(*g->inner);
    }
    if (const auto* u = std::get_if<curlee::parser::UnaryExpr>(&e.node))
    {
        return u->op == TokenKind::Minus && is_free_of_params(*u->rhs);
    }
    return false;
}

bool is_nonzero_literal(const Expr& e)
{
    if (const auto* g = std::get_if<curlee::parser::GroupExpr>(&e.node))
    {
        return is_nonzero_literal(*g->inner);
    }
    const auto* lit = std::get_if<curlee::parser::IntExpr>(&e.node);
    const auto value = lit != nullptr ? decimal_of(lit->lexeme) : std::nullopt;
    return value.has_value() && *value != "0";
}

bool operator_is_total(const BinaryExpr& b)
{
    switch (b.op)
    {
    case TokenKind::Star:
        return is_free_of_params(*b.lhs) || is_free_of_params(*b.rhs);
    case TokenKind::Slash:
    case TokenKind::Percent:
        return is_nonzero_literal(*b.rhs);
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

std::optional<Pred> binary_to_pred(const Expr& e, const BinaryExpr& b,
                                   const Scope& scope)
{
    auto lhs = to_pred(*b.lhs, scope);
    auto rhs = to_pred(*b.rhs, scope);
    if (!operator_is_total(b) || !lhs.has_value() || !rhs.has_value())
    {
        return std::nullopt;
    }
    return make_pred(e.span,
                     curlee::parser::PredBinary{
                         .op = b.op,
                         .lhs = std::make_unique<Pred>(std::move(*lhs)),
                         .rhs = std::make_unique<Pred>(std::move(*rhs))});
}

std::optional<Pred> unary_to_pred(const Expr& e,
                                  const curlee::parser::UnaryExpr& u,
                                  const Scope& scope)
{
    auto rhs = to_pred(*u.rhs, scope);
    if ((u.op != TokenKind::Bang && u.op != TokenKind::Minus) ||
        !rhs.has_value())
    {
        return std::nullopt;
    }
    return make_pred(
        e.span,
        curlee::parser::PredUnary{
            .op = u.op, .rhs = std::make_unique<Pred>(std::move(*rhs))});
}

std::optional<Pred> call_to_pred(const Expr& e,
                                 const curlee::parser::CallExpr& call,
                                 const Scope& scope)
{
    const auto* callee =
        std::get_if<curlee::parser::NameExpr>(&call.callee->node);
    if (callee == nullptr || !scope.ghosts.contains(callee->name))
    {
        return std::nullopt;
    }
    std::vector<Pred> args;
    for (const auto& arg : call.args)
    {
        auto lowered = to_pred(arg, scope);
        if (!lowered.has_value())
        {
            return std::nullopt;
        }
        args.push_back(std::move(*lowered));
    }
    return make_pred(e.span,
                     curlee::parser::PredCall{.callee = callee->name,
                                              .args = std::move(args)});
}

std::optional<Pred> to_pred(const Expr& e, const Scope& scope)
{
    if (const auto* i = std::get_if<curlee::parser::IntExpr>(&e.node))
    {
        auto value = decimal_of(i->lexeme);
        return value ? std::optional(
                           make_pred(e.span, curlee::parser::PredInt{*value}))
                     : std::nullopt;
    }
    if (const auto* b = std::get_if<curlee::parser::BoolExpr>(&e.node))
    {
        return make_pred(e.span, curlee::parser::PredBool{b->value});
    }
    if (const auto* n = std::get_if<curlee::parser::NameExpr>(&e.node))
    {
        return scope.params.contains(n->name)
                   ? std::optional(
                         make_pred(e.span, curlee::parser::PredName{n->name}))
                   : std::nullopt;
    }
    if (const auto* g = std::get_if<curlee::parser::GroupExpr>(&e.node))
    {
        auto inner = to_pred(*g->inner, scope);
        return inner ? std::optional(make_pred(
                           e.span,
                           curlee::parser::PredGroup{
                               std::make_unique<Pred>(std::move(*inner))}))
                     : std::nullopt;
    }
    if (const auto* u = std::get_if<curlee::parser::UnaryExpr>(&e.node))
    {
        return unary_to_pred(e, *u, scope);
    }
    if (const auto* b = std::get_if<BinaryExpr>(&e.node))
    {
        return binary_to_pred(e, *b, scope);
    }
    if (const auto* c = std::get_if<curlee::parser::CallExpr>(&e.node))
    {
        return call_to_pred(e, *c, scope);
    }
    return std::nullopt;
}

} // namespace

std::optional<curlee::parser::Pred>
total_expr_to_pred(const curlee::parser::Expr& e, const NameSet& params,
                   const NameSet& ghost_fns)
{
    return to_pred(e, Scope{params, ghost_fns});
}

} // namespace curlee::verification
