// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

// Internal helper functions for the compiler emitter, extracted from
// emitter.cpp to keep that translation unit focused. Not a public
// interface.
#include <string>
#include <string_view>
#include <vector>

#include <curlee/diag/diagnostic.h>
#include <curlee/parser/ast.h>
#include <curlee/source/span.h>

namespace curlee::compiler::emitter_detail
{

using curlee::diag::Diagnostic;
using curlee::diag::Severity;
using curlee::parser::Expr;
using curlee::parser::MemberExpr;
using curlee::parser::NameExpr;
using curlee::source::Span;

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

inline Diagnostic error_at(Span span, std::string message)
{
    Diagnostic d;
    d.severity = Severity::Error;
    d.message = std::move(message);
    d.span = span;
    return d;
}

// Strips the `_` digit separators the float lexeme tolerates (issue #305
// 5.2) so the text handed to strtof/strtod is plain decimal.
inline std::string strip_float_underscores(std::string_view lexeme)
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
} // GCOVR_EXCL_LINE: lone closing brace (non-code line)

} // namespace curlee::compiler::emitter_detail
