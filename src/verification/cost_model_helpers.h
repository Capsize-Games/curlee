// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

#include <algorithm>
#include <curlee/verification/body_effects.h>
#include <curlee/verification/cost_model.h>
#include <functional>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace curlee::verification::cost_model_detail
{

inline curlee::diag::Diagnostic error_at(curlee::source::Span span,
                                          std::string message)
{
    curlee::diag::Diagnostic diagnostic;
    diagnostic.severity = curlee::diag::Severity::Error;
    diagnostic.message = std::move(message);
    diagnostic.span = span;
    return diagnostic;
}

inline std::optional<std::string_view> direct_call_name(
    const curlee::parser::Expr* callee)
{
    if (callee == nullptr)
    {
        return std::nullopt;
    }
    if (const auto* name =
            std::get_if<curlee::parser::NameExpr>(&callee->node))
    {
        return name->name;
    }
    if (const auto* member =
            std::get_if<curlee::parser::MemberExpr>(&callee->node))
    {
        return member->member;
    }
    return std::nullopt;
}

inline z3::expr z3_max(const z3::expr& lhs, const z3::expr& rhs)
{
    return z3::ite(lhs > rhs, lhs, rhs);
}

inline std::size_t binary_op_overhead(curlee::lexer::TokenKind op)
{
    return (op == curlee::lexer::TokenKind::AndAnd ||
            op == curlee::lexer::TokenKind::OrOr)
               ? 3
               : 1;
}

inline std::optional<curlee::diag::Diagnostic> recursive_call_in_fuel_graph(
    const curlee::parser::Function& root,
    const std::unordered_map<std::string_view, CostModel::FuelEntry>&
        fuel_table)
{
    using curlee::diag::Diagnostic;
    std::vector<std::string_view> active{root.name};
    std::unordered_set<std::string_view> complete;
    std::function<std::optional<Diagnostic>(const curlee::parser::Function&)>
        visit = [&](const curlee::parser::Function& function)
        -> std::optional<Diagnostic>
    {
        const auto effects = walk_body_effects(StaticNames{}, function);
        for (const auto& [callee, span] : effects.call_sites)
        {
            if (std::find(active.begin(), active.end(), callee) !=
                active.end())
            {
                // Preserve cost_call's established diagnostic for a direct
                // self-call. Report only when this root itself closes a
                // multi-function cycle; cycles contained in a callee are
                // checked when that callee is verified as its own root.
                if (callee == root.name && active.size() > 1)
                {
                    Diagnostic diagnostic;
                    diagnostic.severity = curlee::diag::Severity::Error;
                    diagnostic.message =
                        "recursive call: fuel cost is not bounded; declare a "
                        "'decreases'-based termination argument or an explicit "
                        "recursion bound";
                    diagnostic.span = span;
                    return diagnostic;
                }
                continue;
            }
            const auto entry = fuel_table.find(callee);
            if (entry == fuel_table.end() || entry->second.decl == nullptr ||
                entry->second.is_extern || complete.contains(callee))
            {
                continue;
            }
            active.push_back(callee);
            auto cycle = visit(*entry->second.decl);
            active.pop_back();
            if (cycle.has_value())
            {
                return cycle;
            }
        }
        complete.insert(function.name);
        return std::nullopt;
    };
    return visit(root);
}

} // namespace curlee::verification::cost_model_detail
