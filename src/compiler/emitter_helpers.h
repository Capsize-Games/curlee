// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

// Internal helper functions for the compiler emitter, extracted from
// emitter.cpp to keep that translation unit focused. Not a public
// interface.
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <curlee/diag/diagnostic.h>
#include <curlee/lexer/token.h>
#include <curlee/parser/ast.h>
#include <curlee/parser/ast_helpers.h>
#include <curlee/source/span.h>

namespace curlee::compiler::emitter_detail
{

using curlee::diag::Diagnostic;
using curlee::diag::Severity;
using curlee::parser::ast_detail::collect_member_chain;
using curlee::parser::ast_detail::join_path;
using curlee::parser::Expr;
using curlee::parser::MemberExpr;
using curlee::parser::NameExpr;
using curlee::source::Span;

inline Diagnostic error_at(Span span, std::string message)
{
    return curlee::diag::make_error(span, std::move(message));
}

// Strips the `_` digit separators the float lexeme tolerates (issue #305
// 5.2) so the text handed to strtof/strtod is plain decimal.
inline std::string strip_float_underscores(std::string_view lexeme)
{
    return curlee::lexer::strip_underscores(lexeme);
} // GCOVR_EXCL_LINE: lone closing brace (non-code line)

} // namespace curlee::compiler::emitter_detail
