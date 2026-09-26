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
using curlee::parser::Expr;
using curlee::parser::Pred;

struct Scope
{
    const NameSet& params;
    const NameSet& ghosts;
};

std::string without_underscores(std::string_view lexeme)
{
    std::string digits;
    for (const char c : lexeme)
    {
        if (c != '_')
        {
            digits.push_back(c);
        }
    }
    return digits;
}

std::optional<std::string> decimal_of(std::string_view lexeme)
{
    std::string digits = without_underscores(lexeme);
    const bool hex = digits.size() > 2 && digits[0] == '0' &&
                     (digits[1] == 'x' || digits[1] == 'X');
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

Pred make_pred(curlee::source::Span span, auto node)
{
    Pred pred;
    pred.span = span;
    pred.node = std::move(node);
    return pred;
}

std::unique_ptr<Pred> boxed(Pred pred)
{
    return std::make_unique<Pred>(std::move(pred));
}

/// True for an expression built from literals alone.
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
    const auto* u = std::get_if<curlee::parser::UnaryExpr>(&e.node);
    return u != nullptr && u->op == TokenKind::Minus &&
           is_free_of_params(*u->rhs);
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

/// Operators that have a value for every operand.
bool is_always_defined(TokenKind op)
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

bool operator_is_total(const curlee::parser::BinaryExpr& b)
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

/// Rewrites each node of an expression as the predicate node it stands for.
class Converter
{
  public:
    Converter(const Expr& e, const Scope& scope) : e_(e), scope_(scope) {}

    using Result = std::optional<Pred>;

    Result operator()(const curlee::parser::IntExpr& i) const
    {
        auto value = decimal_of(i.lexeme);
        return value ? Result(
                           make_pred(e_.span, curlee::parser::PredInt{*value}))
                     : std::nullopt;
    }

    Result operator()(const curlee::parser::BoolExpr& b) const
    {
        return make_pred(e_.span, curlee::parser::PredBool{b.value});
    }

    Result operator()(const curlee::parser::NameExpr& n) const
    {
        return scope_.params.contains(n.name)
                   ? Result(
                         make_pred(e_.span, curlee::parser::PredName{n.name}))
                   : std::nullopt;
    }

    Result operator()(const curlee::parser::GroupExpr& g) const
    {
        auto inner = convert(*g.inner);
        return inner
                   ? Result(make_pred(e_.span, curlee::parser::PredGroup{boxed(
                                                   std::move(*inner))}))
                   : std::nullopt;
    }

    Result operator()(const curlee::parser::UnaryExpr& u) const
    {
        auto rhs = convert(*u.rhs);
        const bool supported =
            u.op == TokenKind::Bang || u.op == TokenKind::Minus;
        return supported && rhs
                   ? Result(make_pred(
                         e_.span,
                         curlee::parser::PredUnary{
                             .op = u.op, .rhs = boxed(std::move(*rhs))}))
                   : std::nullopt;
    }

    Result operator()(const curlee::parser::BinaryExpr& b) const
    {
        auto lhs = convert(*b.lhs);
        auto rhs = convert(*b.rhs);
        if (!operator_is_total(b) || !lhs || !rhs)
        {
            return std::nullopt;
        }
        return make_pred(e_.span, curlee::parser::PredBinary{
                                      .op = b.op,
                                      .lhs = boxed(std::move(*lhs)),
                                      .rhs = boxed(std::move(*rhs))});
    }

    Result operator()(const curlee::parser::CallExpr& call) const
    {
        const auto* callee =
            std::get_if<curlee::parser::NameExpr>(&call.callee->node);
        auto args = convert_all(call.args);
        if (callee == nullptr || !scope_.ghosts.contains(callee->name) ||
            !args)
        {
            return std::nullopt;
        }
        return make_pred(e_.span,
                         curlee::parser::PredCall{.callee = callee->name,
                                                  .args = std::move(*args)});
    }

    /// Every other kind of expression has no predicate counterpart.
    template <class Other> Result operator()(const Other&) const
    {
        return std::nullopt;
    }

  private:
    const Expr& e_;
    const Scope& scope_;

    /// Every argument converted, or nothing if any fails.
    std::optional<std::vector<Pred>>
    convert_all(const std::vector<Expr>& exprs) const
    {
        std::vector<Pred> out;
        for (const auto& sub : exprs)
        {
            auto converted = convert(sub);
            if (!converted)
            {
                return std::nullopt;
            }
            out.push_back(std::move(*converted));
        }
        return out;
    }

    Result convert(const Expr& sub) const
    {
        return std::visit(Converter(sub, scope_), sub.node);
    }
};

} // namespace

std::optional<curlee::parser::Pred>
total_expr_to_pred(const curlee::parser::Expr& e, const NameSet& params,
                   const NameSet& ghost_fns)
{
    const Scope scope{params, ghost_fns};
    return std::visit(Converter(e, scope), e.node);
}

} // namespace curlee::verification
