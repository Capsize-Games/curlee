// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

// Shared dotted-path helpers over parser AST nodes, extracted from the
// identical copies in the emitter and type-checker detail headers.
// Re-exported (via using-declarations) by those detail namespaces so
// existing call sites and tests keep working unmodified.
#include <cstddef>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <curlee/parser/ast.h>

namespace curlee::parser::ast_detail
{

inline std::string join_path(const std::vector<std::string_view>& parts)
{
    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i)
    {
        out += std::string(parts[i]);
        if (i + 1 < parts.size())
        {
            out += '.';
        }
    }
    return out;
} // GCOVR_EXCL_LINE

inline bool collect_member_chain(const Expr& expr,
                                 std::vector<std::string_view>& out)
{
    if (const auto* name = std::get_if<NameExpr>(&expr.node))
    {
        out.push_back(name->name);
        return true;
    }

    if (const auto* mem = std::get_if<MemberExpr>(&expr.node))
    {
        if (mem->base == nullptr)
        {
            return false;
        }
        if (!collect_member_chain(*mem->base, out))
        {
            return false;
        }
        out.push_back(mem->member);
        return true;
    }

    return false;
}

} // namespace curlee::parser::ast_detail
