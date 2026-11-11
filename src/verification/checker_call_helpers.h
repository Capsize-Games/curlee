// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

#include <curlee/parser/ast.h>
#include <curlee/diag/diagnostic.h>
#include <algorithm>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace curlee::verification::checker_detail
{

inline bool is_python_ffi_call(const curlee::parser::CallExpr& call)
{
    if (call.callee == nullptr)
    {
        return false;
    }
    const auto* member =
        std::get_if<curlee::parser::MemberExpr>(&call.callee->node);
    if (member == nullptr || member->base == nullptr)
    {
        return false;
    }
    const auto* base_name =
        std::get_if<curlee::parser::NameExpr>(&member->base->node);
    return base_name != nullptr && base_name->name == "python_ffi" &&
           member->member == "call";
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

inline bool has_signature_contracts(const curlee::parser::Function& function)
{
    return !function.requires_clauses.empty() || !function.ensures.empty() ||
           !function.ghost_lets.empty() || function.fuel_bound.has_value() || // GCOVR_EXCL_BR_LINE: r10 inlined std::any_of/get_if; arms driven via contract verify programs
           function.modifies.has_value() || function.strict_overflow ||
           std::any_of(
               function.params.begin(), function.params.end(),
               [](const auto& parameter)
               { return parameter.refinement.has_value(); });
}

inline void reject_unsupported_signature_contract(
    const curlee::parser::Function& function,
    std::vector<curlee::diag::Diagnostic>& diagnostics)
{
    if (!has_signature_contracts(function))
    {
        return;
    }
    curlee::diag::Diagnostic diagnostic;
    diagnostic.severity = curlee::diag::Severity::Error;
    diagnostic.message =
        "verification does not support contracts on this function signature";
    diagnostic.span = function.span;
    diagnostics.push_back(std::move(diagnostic));
}

} // namespace curlee::verification::checker_detail
