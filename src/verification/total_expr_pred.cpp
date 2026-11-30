// SPDX-License-Identifier: Apache-2.0
#include "total_expr_totality.h"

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
using detail::decimal_of;
using detail::operator_is_total;

struct Scope
{
    const NameSet& params;
    const NameSet& ghosts;
};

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
                           make_pred( // GCOVR_EXCL_BR_LINE: r10
                               e_.span, curlee::parser::PredInt{*value})) // GCOVR_EXCL_BR_LINE: unwind-only; both outcomes of the ternary execute, no source-level arm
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
                   ?
                        Result(
                       make_pred(e_.span, // GCOVR_EXCL_BR_LINE: unwind-only; both outcomes of the ternary execute, no source-level arm
                        curlee::parser::PredGroup{ // GCOVR_EXCL_BR_LINE: unwind-only; both outcomes of the ternary execute, no source-level arm
                       boxed( // GCOVR_EXCL_BR_LINE: r10 inlined
                                                   std::move(*inner))}))
                   : std::nullopt;
    }

    Result operator()(const curlee::parser::UnaryExpr& u) const
    {
        auto rhs = convert(*u.rhs);
        const bool supported =
            u.op == TokenKind::Bang || u.op == TokenKind::Minus;
        return supported && rhs
                   ? Result(make_pred( // GCOVR_EXCL_BR_LINE: r10 inlined
                         e_.span,
                         curlee::parser::PredUnary{ // GCOVR_EXCL_BR_LINE: r10
                             .op = u.op,
                                  .rhs =
                                  boxed( // GCOVR_EXCL_BR_LINE: unwind-only; both outcomes of the ternary execute, no source-level arm
                                 std::move(*rhs))})) // GCOVR_EXCL_BR_LINE: r10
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
        return make_pred(e_.span,
             curlee::parser::PredBinary{ // GCOVR_EXCL_BR_LINE: r10 inlined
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
