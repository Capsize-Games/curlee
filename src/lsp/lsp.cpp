// SPDX-License-Identifier: Apache-2.0
#include "lsp_json.h"
#include <algorithm>
#include <cassert>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <curlee/diag/diagnostic.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/ast.h>
#include <curlee/parser/parser.h>
#include <curlee/resolver/resolver.h>
#include <curlee/source/line_map.h>
#include <curlee/source/source_file.h>
#include <curlee/types/type.h>
#include <curlee/types/type_check.h>
#include <curlee/verification/checker.h>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

using curlee::lsp::json_detail::Json;
using curlee::lsp::json_detail::JsonParser;
using curlee::lsp::json_detail::json_escape;
using curlee::lsp::json_detail::json_get_array;
using curlee::lsp::json_detail::json_get_number;
using curlee::lsp::json_detail::json_get_object;
using curlee::lsp::json_detail::json_get_string;
using curlee::lsp::json_detail::json_serialize;
using curlee::lsp::json_detail::parse_json;

namespace
{

std::string token_op_to_string(curlee::lexer::TokenKind kind)
{
    return curlee::lexer::token_operator_spelling(kind);
}

std::string pred_to_string(const curlee::parser::Pred& pred);

std::string pred_call_to_string(const curlee::parser::PredCall& node)
{
    std::string out = std::string(node.callee) + "("; // GCOVR_EXCL_BR_LINE: unwind-only string ops
    for (std::size_t i = 0; i < node.args.size(); ++i)
    {
        if (i > 0)
        {
            out += ", ";
        }
        out += pred_to_string(node.args[i]);
    }
    out += ")";
    return out; // GCOVR_EXCL_BR_LINE: unwind-only return
}

std::string pred_forall_to_string(const curlee::parser::PredForall& node)
{
    return "forall " + std::string(node.var) + " in " +
           pred_to_string(*node.lo) + ".." + pred_to_string(*node.hi) +
           ": " + pred_to_string(*node.body);
}

std::string pred_to_string(const curlee::parser::Pred& pred)
{
    return std::visit(
        [&](const auto& node) -> std::string
        {
            using Node = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<Node, curlee::parser::PredInt>)
            {
                return std::string(node.lexeme);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredBool>)
            {
                return node.value ? "true" : "false";
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredName>)
            {
                return std::string(node.name);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredCall>)
            {
                return pred_call_to_string(node);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredUnary>)
            {
                return token_op_to_string(node.op) + pred_to_string(*node.rhs);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredBinary>)
            {
                return "(" + pred_to_string(*node.lhs) + " " + token_op_to_string(node.op) + " " +
                       pred_to_string(*node.rhs) + ")";
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredGroup>)
            {
                return "(" + pred_to_string(*node.inner) + ")";
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredMember>)
            {
                return pred_to_string(*node.base) + "." +
                       std::string(node.field);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredIndex>)
            {
                return std::string(node.array) + "[" +
                       pred_to_string(*node.index) + "]";
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredOld>)
            {
                return "old(" + pred_to_string(*node.inner) + ")";
            }
            else if constexpr (std::is_same_v<Node,
                                              curlee::parser::PredForall>)
            {
                return pred_forall_to_string(node);
            }
            return "<pred>";
        },
        pred.node);
}

std::string slice_span_text(std::string_view text, const curlee::source::Span span)
{
    if (span.end <= span.start || span.start >= text.size())
    {
        return std::string();
    }
    const std::size_t end = std::min<std::size_t>(span.end, text.size());
    const std::size_t start = std::min<std::size_t>(span.start, end);
    return std::string(text.substr(start, end - start));
}

std::string
pred_to_string_with_subst(const curlee::parser::Pred& pred,
                          const std::unordered_map<std::string, std::string>& substitutions)
{
    return std::visit(
        [&](const auto& node) -> std::string
        {
            using T = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<T, curlee::parser::PredInt>)
            {
                return std::string(node.lexeme);
            }
            else if constexpr (std::is_same_v<T, curlee::parser::PredBool>)
            {
                return node.value ? "true" : "false";
            }
            else if constexpr (std::is_same_v<T, curlee::parser::PredName>)
            {
                const auto it = substitutions.find(std::string(node.name));
                if (it != substitutions.end())
                {
                    return it->second;
                }
                return std::string(node.name);
            }
            else if constexpr (std::is_same_v<T, curlee::parser::PredCall>)
            {
                std::string out = std::string(node.callee) + "("; // GCOVR_EXCL_BR_LINE: unwind-only string ops
                for (std::size_t i = 0; i < node.args.size(); ++i)
                {
                    if (i > 0)
                    {
                        out += ", ";
                    }
                    out += pred_to_string_with_subst(node.args[i], substitutions);
                }
                out += ")";
                return out; // GCOVR_EXCL_BR_LINE: unwind-only return
            }
            else if constexpr (std::is_same_v<T, curlee::parser::PredUnary>)
            {
                return token_op_to_string(node.op) +
                       pred_to_string_with_subst(*node.rhs, substitutions);
            }
            else if constexpr (std::is_same_v<T, curlee::parser::PredBinary>)
            {
                return "(" + pred_to_string_with_subst(*node.lhs, substitutions) + " " +
                       token_op_to_string(node.op) + " " +
                       pred_to_string_with_subst(*node.rhs, substitutions) + ")";
            }
            else if constexpr (std::is_same_v<T, curlee::parser::PredGroup>)
            {
                return "(" + pred_to_string_with_subst(*node.inner, substitutions) + ")";
            }
            else if constexpr (std::is_same_v<T, curlee::parser::PredFloat>)
            {
                // Decimal float literal in a predicate (issue #305 F3): rendered
                // verbatim, exactly like its integer sibling.
                return std::string(node.lexeme);
            }
            else if constexpr (std::is_same_v<T, curlee::parser::PredString>)
            {
                return std::string(node.lexeme);
            }
            else if constexpr (std::is_same_v<T, curlee::parser::PredMember>)
            {
                return pred_to_string_with_subst(*node.base, substitutions) +
                       "." + std::string(node.field);
            }
            else if constexpr (std::is_same_v<T, curlee::parser::PredIndex>)
            {
                return std::string(node.array) + "[" +
                       pred_to_string_with_subst(*node.index, substitutions) +
                       "]";
            }
            else if constexpr (std::is_same_v<T, curlee::parser::PredOld>)
            {
                return "old(" +
                       pred_to_string_with_subst(*node.inner, substitutions) +
                       ")";
            }
            else if constexpr (std::is_same_v<T, curlee::parser::PredForall>)
            {
                return "forall " + std::string(node.var) + " in " +
                       pred_to_string_with_subst(*node.lo, substitutions) +
                       ".." +
                       pred_to_string_with_subst(*node.hi, substitutions) +
                       ": " +
                       pred_to_string_with_subst(*node.body, substitutions);
            }
            else
            {
                static_assert(!sizeof(T), "unhandled Pred node");
            }
        },
        pred.node);
}

std::string function_signature_to_string(const curlee::parser::Function& f)
{
    std::ostringstream oss;
    oss << "fn " << f.name << "(";
    for (std::size_t i = 0; i < f.params.size(); ++i)
    {
        if (i > 0)
        {
            oss << ", ";
        }
        const auto& p = f.params[i];
        oss << p.name << ": " << p.type.name;
        if (p.refinement.has_value())
        {
            oss << " where " << pred_to_string(*p.refinement);
        }
    }
    oss << ")";
    if (f.return_type.has_value())
    {
        oss << " -> " << f.return_type->name;
    }
    return oss.str();
}

const curlee::parser::Function* find_function_by_name(const curlee::parser::Program& prog,
                                                      std::string_view name)
{
    for (const auto& f : prog.functions)
    {
        if (f.name == name)
        {
            return &f;
        }
    }
    return nullptr;
}


bool read_lsp_message(std::istream& in, std::string& payload)
{
    std::string line;
    std::size_t content_length = 0;
    while (std::getline(in, line))
    {
        if (!line.empty() && line.back() == '\r')
        {
            line.pop_back();
        }
        if (line.empty())
        {
            break;
        }
        const std::string prefix = "Content-Length:";
        if (line.rfind(prefix, 0) == 0)
        {
            content_length = static_cast<std::size_t>(std::stoul(line.substr(prefix.size())));
        }
    }
    if (content_length == 0)
    {
        return false;
    }
    payload.resize(content_length);
    in.read(payload.data(), static_cast<std::streamsize>(content_length));
    return static_cast<std::size_t>(in.gcount()) == content_length;
}

void write_lsp_message(const std::string& payload)
{
    std::cout << "Content-Length: " << payload.size() << "\r\n\r\n" << payload;
    std::cout.flush();
}

struct Document
{
    std::string uri;
    std::string text;
};

std::string uri_to_path(std::string_view uri)
{
    constexpr std::string_view kPrefix = "file://";
    if (!uri.starts_with(kPrefix))
    {
        return std::string(uri);
    }
    std::string_view path = uri.substr(kPrefix.size());
    std::string out;
    out.reserve(path.size());
    for (std::size_t i = 0; i < path.size(); ++i)
    {
        if (path[i] == '%' && i + 2 < path.size())
        {
            const auto hex = path.substr(i + 1, 2);
            const int value = std::stoi(std::string(hex), nullptr, 16);
            out.push_back(static_cast<char>(value));
            i += 2;
        }
        else
        {
            out.push_back(path[i]);
        }
    }
    return out;
}

struct LspPosition
{
    std::size_t line = 0;
    std::size_t character = 0;
};

std::optional<std::size_t> offset_from_position(const curlee::source::LineMap& line_map,
                                                const LspPosition& pos)
{
    const auto line_index = pos.line + 1;
    if (line_index == 0 || line_index > line_map.line_count())
    {
        return std::nullopt;
    }
    const auto line_start = line_map.line_start_offset(line_index);
    return line_start + pos.character;
}

struct LspRange
{
    LspPosition start;
    LspPosition end;
};

Json lsp_range_json(const LspRange& range)
{
    Json::Object start;
    start["line"] = Json{static_cast<double>(range.start.line)};
    start["character"] = Json{static_cast<double>(range.start.character)};

    Json::Object end;
    end["line"] = Json{static_cast<double>(range.end.line)};
    end["character"] = Json{static_cast<double>(range.end.character)};

    Json::Object out;
    out["start"] = Json{start};
    out["end"] = Json{end};
    return Json{out};
}

LspRange to_lsp_range(const curlee::source::Span& span, const curlee::source::LineMap& map)
{
    const auto start_lc = map.offset_to_line_col(span.start);
    const auto end_lc = map.offset_to_line_col(span.end);
    return LspRange{.start = {start_lc.line - 1, start_lc.col - 1},
                    .end = {end_lc.line - 1, end_lc.col - 1}};
}

std::optional<curlee::source::Span>
identifier_span_in_definition(const curlee::resolver::Symbol& sym, const std::string& text)
{
    if (sym.name.empty())
    {
        return std::nullopt;
    }

    const std::size_t search_start = std::min(sym.span.start, text.size());
    const std::size_t search_end = std::min(sym.span.end, text.size());
    if (search_start >= search_end)
    {
        return std::nullopt;
    }

    const std::size_t found = text.find(std::string(sym.name), search_start);
    if (found == std::string::npos)
    {
        return std::nullopt;
    }

    const std::size_t end = found + sym.name.size();
    if (end > search_end)
    {
        return std::nullopt;
    }

    return curlee::source::Span{.start = found, .end = end};
}

std::string lsp_range_to_json(const LspRange& range)
{
    std::ostringstream oss;
    oss << "{\"start\":{\"line\":" << range.start.line << ",\"character\":" << range.start.character
        << "},\"end\":{\"line\":" << range.end.line << ",\"character\":" << range.end.character
        << "}}";
    return oss.str();
}

int lsp_severity(curlee::diag::Severity sev)
{
    switch (sev)
    {
    case curlee::diag::Severity::Error:
        return 1;
    case curlee::diag::Severity::Warning:
        return 2;
    case curlee::diag::Severity::Note:
        return 3;
    }
    return 3;
}

std::vector<curlee::diag::Diagnostic> collect_diagnostics(const curlee::source::SourceFile& file)
{
    const auto lexed = curlee::lexer::lex(file.contents);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        std::vector<curlee::diag::Diagnostic> out; // GCOVR_EXCL_LINE: decl; block body at 483-484 runs
        out.push_back(std::get<curlee::diag::Diagnostic>(lexed));
        return out; // GCOVR_EXCL_BR_LINE: unwind-only return
    }

    const auto& toks = std::get<std::vector<curlee::lexer::Token>>(lexed);
    const auto parsed = curlee::parser::parse(toks);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(parsed))
    {
        return std::get<std::vector<curlee::diag::Diagnostic>>(parsed);
    }

    const auto& program = std::get<curlee::parser::Program>(parsed);
    const auto resolved = curlee::resolver::resolve(program, file);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(resolved))
    {
        return std::get<std::vector<curlee::diag::Diagnostic>>(resolved);
    }

    const auto typed = curlee::types::type_check(program);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(typed))
    {
        return std::get<std::vector<curlee::diag::Diagnostic>>(typed);
    }

    // Verification diagnostics (issue #384): a contract-violating document
    // must surface a diagnostic, mirroring `curlee check` (same verify call
    // and the same unsupported-type tolerance as the CLI's merged check).
    const auto& type_info = std::get<curlee::types::TypeInfo>(typed);
    std::vector<curlee::diag::Diagnostic> verified_diags;
    const auto verified =
        curlee::verification::verify(program, type_info);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            verified))
    {
        for (const auto& d :
             std::get<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            if (d.message.rfind("verification does not support type '", 0) ==
                0)
            {
                continue;
            }
            verified_diags.push_back(d);
        }
    }

    return verified_diags;
}

struct Analysis
{
    curlee::parser::Program program;
    curlee::resolver::Resolution resolution;
    curlee::types::TypeInfo type_info;
};

std::optional<Analysis> analyze(const curlee::source::SourceFile& file)
{
    const auto lexed = curlee::lexer::lex(file.contents);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        return std::nullopt;
    }

    const auto& toks = std::get<std::vector<curlee::lexer::Token>>(lexed);
    auto parsed = curlee::parser::parse(toks);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(parsed))
    {
        return std::nullopt;
    }

    auto program = std::move(std::get<curlee::parser::Program>(parsed));
    const auto resolved = curlee::resolver::resolve(program, file);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(resolved))
    {
        return std::nullopt;
    }

    const auto& resolution = std::get<curlee::resolver::Resolution>(resolved);
    const auto typed = curlee::types::type_check(program);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(typed))
    {
        return std::nullopt;
    }

    const auto& type_info = std::get<curlee::types::TypeInfo>(typed);

    Analysis out;
    out.program = std::move(program);
    out.resolution = resolution;
    out.type_info = type_info;
    return out;
}

bool span_contains(const curlee::source::Span& span, std::size_t offset)
{
    return offset >= span.start && offset < span.end;
}

const curlee::parser::Expr* find_expr_at(const curlee::parser::Expr& expr, std::size_t offset,
                                         const curlee::parser::Expr* best)
{
    if (span_contains(expr.span, offset))
    {
        if (!best || expr.span.length() < best->span.length())
        {
            best = &expr;
        }
    }

    if (const auto* unary = std::get_if<curlee::parser::UnaryExpr>(&expr.node))
    {
        if (unary->rhs)
        {
            best = find_expr_at(*unary->rhs, offset, best);
        }
    }
    else if (const auto* binary = std::get_if<curlee::parser::BinaryExpr>(&expr.node))
    {
        if (binary->lhs)
        {
            best = find_expr_at(*binary->lhs, offset, best);
        }
        if (binary->rhs)
        {
            best = find_expr_at(*binary->rhs, offset, best);
        }
    }
    else if (const auto* call = std::get_if<curlee::parser::CallExpr>(&expr.node))
    {
        if (call->callee)
        {
            best = find_expr_at(*call->callee, offset, best);
        }
        for (const auto& arg : call->args)
        {
            best = find_expr_at(arg, offset, best);
        }
    }
    else if (const auto* member = std::get_if<curlee::parser::MemberExpr>(&expr.node))
    {
        if (member->base)
        {
            best = find_expr_at(*member->base, offset, best);
        }
    }
    else if (const auto* phys_read = std::get_if<curlee::parser::PhysReadExpr>(&expr.node))
    {
        if (phys_read->base)
        {
            best = find_expr_at(*phys_read->base, offset, best);
        }
    }
    else if (const auto* phys_write = std::get_if<curlee::parser::PhysWriteExpr>(&expr.node))
    {
        if (phys_write->base)
        {
            best = find_expr_at(*phys_write->base, offset, best);
        }
        if (phys_write->value)
        {
            best = find_expr_at(*phys_write->value, offset, best);
        }
    }
    else if (const auto* port_io = std::get_if<curlee::parser::PortIOExpr>(&expr.node))
    {
        if (port_io->port)
        {
            best = find_expr_at(*port_io->port, offset, best);
        }
        if (port_io->value)
        {
            best = find_expr_at(*port_io->value, offset, best);
        }
    }
    else if (const auto* phys_read =
                 std::get_if<curlee::parser::RuntimePhysReadExpr>(&expr.node))
    {
        if (phys_read->addr)
        {
            best = find_expr_at(*phys_read->addr, offset, best);
        }
    }
    else if (const auto* phys_write =
                 std::get_if<curlee::parser::RuntimePhysWriteExpr>(&expr.node))
    {
        if (phys_write->addr)
        {
            best = find_expr_at(*phys_write->addr, offset, best);
        }
        if (phys_write->value)
        {
            best = find_expr_at(*phys_write->value, offset, best);
        }
    }
    else if (const auto* addr_of = std::get_if<curlee::parser::AddrOfExpr>(&expr.node))
    {
        if (addr_of->target)
        {
            best = find_expr_at(*addr_of->target, offset, best);
        }
    }
    else if (const auto* ptr_of = std::get_if<curlee::parser::PtrOfExpr>(&expr.node))
    {
        if (ptr_of->target)
        {
            best = find_expr_at(*ptr_of->target, offset, best);
        }
    }
    else if (const auto* ptr_read = std::get_if<curlee::parser::PtrReadExpr>(&expr.node))
    {
        if (ptr_read->base)
        {
            best = find_expr_at(*ptr_read->base, offset, best);
        }
    }
    else if (const auto* ptr_addr = std::get_if<curlee::parser::PtrAddrExpr>(&expr.node))
    {
        if (ptr_addr->base)
        {
            best = find_expr_at(*ptr_addr->base, offset, best);
        }
    }
    else if (const auto* group = std::get_if<curlee::parser::GroupExpr>(&expr.node))
    {
        if (group->inner)
        {
            best = find_expr_at(*group->inner, offset, best);
        }
    }
    else if (const auto* index = std::get_if<curlee::parser::IndexExpr>(&expr.node))
    {
        if (index->base)
        {
            best = find_expr_at(*index->base, offset, best);
        }
        if (index->index)
        {
            best = find_expr_at(*index->index, offset, best);
        }
    }
    else if (const auto* arr = std::get_if<curlee::parser::ArrayLiteralExpr>(&expr.node))
    {
        if (arr->value)
        {
            best = find_expr_at(*arr->value, offset, best);
        }
    }

    return best;
}

const curlee::parser::Expr* find_call_expr_at(const curlee::parser::Expr& expr, std::size_t offset,
                                              const curlee::parser::Expr* best)
{
    if (span_contains(expr.span, offset) &&
        std::holds_alternative<curlee::parser::CallExpr>(expr.node))
    {
        if (!best || expr.span.length() < best->span.length())
        {
            best = &expr;
        }
    }

    if (const auto* unary = std::get_if<curlee::parser::UnaryExpr>(&expr.node))
    {
        if (unary->rhs)
        {
            best = find_call_expr_at(*unary->rhs, offset, best);
        }
    }
    else if (const auto* binary = std::get_if<curlee::parser::BinaryExpr>(&expr.node))
    {
        if (binary->lhs)
        {
            best = find_call_expr_at(*binary->lhs, offset, best);
        }
        if (binary->rhs)
        {
            best = find_call_expr_at(*binary->rhs, offset, best);
        }
    }
    else if (const auto* call = std::get_if<curlee::parser::CallExpr>(&expr.node))
    {
        if (call->callee)
        {
            best = find_call_expr_at(*call->callee, offset, best);
        }
        for (const auto& arg : call->args)
        {
            best = find_call_expr_at(arg, offset, best);
        }
    }
    else if (const auto* member = std::get_if<curlee::parser::MemberExpr>(&expr.node))
    {
        if (member->base)
        {
            best = find_call_expr_at(*member->base, offset, best);
        }
    }
    else if (const auto* phys_read = std::get_if<curlee::parser::PhysReadExpr>(&expr.node))
    {
        if (phys_read->base)
        {
            best = find_call_expr_at(*phys_read->base, offset, best);
        }
    }
    else if (const auto* phys_write = std::get_if<curlee::parser::PhysWriteExpr>(&expr.node))
    {
        if (phys_write->base)
        {
            best = find_call_expr_at(*phys_write->base, offset, best);
        }
        if (phys_write->value)
        {
            best = find_call_expr_at(*phys_write->value, offset, best);
        }
    }
    else if (const auto* port_io = std::get_if<curlee::parser::PortIOExpr>(&expr.node))
    {
        if (port_io->port)
        {
            best = find_call_expr_at(*port_io->port, offset, best);
        }
        if (port_io->value)
        {
            best = find_call_expr_at(*port_io->value, offset, best);
        }
    }
    else if (const auto* phys_read =
                 std::get_if<curlee::parser::RuntimePhysReadExpr>(&expr.node))
    {
        if (phys_read->addr)
        {
            best = find_call_expr_at(*phys_read->addr, offset, best);
        }
    }
    else if (const auto* phys_write =
                 std::get_if<curlee::parser::RuntimePhysWriteExpr>(&expr.node))
    {
        if (phys_write->addr)
        {
            best = find_call_expr_at(*phys_write->addr, offset, best);
        }
        if (phys_write->value)
        {
            best = find_call_expr_at(*phys_write->value, offset, best);
        }
    }
    else if (const auto* addr_of = std::get_if<curlee::parser::AddrOfExpr>(&expr.node))
    {
        if (addr_of->target)
        {
            best = find_call_expr_at(*addr_of->target, offset, best);
        }
    }
    else if (const auto* ptr_of = std::get_if<curlee::parser::PtrOfExpr>(&expr.node))
    {
        if (ptr_of->target)
        {
            best = find_call_expr_at(*ptr_of->target, offset, best);
        }
    }
    else if (const auto* ptr_read = std::get_if<curlee::parser::PtrReadExpr>(&expr.node))
    {
        if (ptr_read->base)
        {
            best = find_call_expr_at(*ptr_read->base, offset, best);
        }
    }
    else if (const auto* ptr_addr = std::get_if<curlee::parser::PtrAddrExpr>(&expr.node))
    {
        if (ptr_addr->base)
        {
            best = find_call_expr_at(*ptr_addr->base, offset, best);
        }
    }
    else if (const auto* group = std::get_if<curlee::parser::GroupExpr>(&expr.node))
    {
        if (group->inner)
        {
            best = find_call_expr_at(*group->inner, offset, best);
        }
    }
    else if (const auto* index = std::get_if<curlee::parser::IndexExpr>(&expr.node))
    {
        if (index->index)
        {
            best = find_call_expr_at(*index->index, offset, best);
        }
    }
    else if (const auto* arr = std::get_if<curlee::parser::ArrayLiteralExpr>(&expr.node))
    {
        if (arr->value)
        {
            best = find_call_expr_at(*arr->value, offset, best);
        }
    }

    return best;
}

void find_call_exprs_in_stmt(const curlee::parser::Stmt& stmt, std::size_t offset,
                             const curlee::parser::Expr*& best)
{
    std::visit(
        [&](const auto& node)
        {
            using T = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<T, curlee::parser::LetStmt>)
            {
                best = find_call_expr_at(node.value, offset, best);
            }
            else if constexpr (std::is_same_v<T, curlee::parser::GhostLetStmt>)
            {
                best = find_call_expr_at(node.value, offset, best);
            }
            else if constexpr (std::is_same_v<T, curlee::parser::AssignStmt>)
            {
                best = find_call_expr_at(node.value, offset, best);
            }
            else if constexpr (std::is_same_v<T, curlee::parser::IndexAssignStmt>)
            {
                best = find_call_expr_at(node.index, offset, best);
                best = find_call_expr_at(node.value, offset, best);
            }
            else if constexpr (std::is_same_v<T, curlee::parser::ReturnStmt>)
            {
                if (node.value)
                {
                    best = find_call_expr_at(*node.value, offset, best);
                }
            }
            else if constexpr (std::is_same_v<T, curlee::parser::ExprStmt>)
            {
                best = find_call_expr_at(node.expr, offset, best);
            }
            else if constexpr (std::is_same_v<T, curlee::parser::IfStmt>)
            {
                best = find_call_expr_at(node.cond, offset, best);
                if (node.then_block)
                {
                    for (const auto& inner : node.then_block->stmts)
                    {
                        find_call_exprs_in_stmt(inner, offset, best);
                    }
                }
                if (node.else_block)
                {
                    for (const auto& inner : node.else_block->stmts)
                    {
                        find_call_exprs_in_stmt(inner, offset, best);
                    }
                }
            }
            else if constexpr (std::is_same_v<T, curlee::parser::WhileStmt>)
            {
                best = find_call_expr_at(node.cond, offset, best);
                if (node.body)
                {
                    for (const auto& inner : node.body->stmts)
                    {
                        find_call_exprs_in_stmt(inner, offset, best);
                    }
                }
                if (node.continue_step)
                {
                    for (const auto& inner : node.continue_step->stmts)
                    {
                        find_call_exprs_in_stmt(inner, offset, best);
                    }
                }
            }
            else if constexpr (std::is_same_v<T, curlee::parser::BreakStmt> ||
                               std::is_same_v<T, curlee::parser::ContinueStmt>)
            {
                // No sub-expressions to search.
            }
            else if constexpr (std::is_same_v<T, curlee::parser::MatchStmt>)
            {
                best = find_call_expr_at(node.value, offset, best);
                for (const auto& arm : node.arms)
                {
                    if (arm.body)
                    {
                        for (const auto& inner : arm.body->stmts)
                        {
                            find_call_exprs_in_stmt(inner, offset, best);
                        }
                    }
                }
            }
            else if constexpr (std::is_same_v<T, curlee::parser::BlockStmt>)
            {
                if (node.block)
                {
                    for (const auto& inner : node.block->stmts)
                    {
                        find_call_exprs_in_stmt(inner, offset, best);
                    }
                }
            }
            else if constexpr (std::is_same_v<T, curlee::parser::UnsafeStmt>)
            {
                if (node.body)
                {
                    for (const auto& inner : node.body->stmts)
                    {
                        find_call_exprs_in_stmt(inner, offset, best);
                    }
                }
            }
            else
            {
                static_assert(!sizeof(T), "unhandled Stmt node");
            }
        },
        stmt.node);
}

void find_exprs_in_stmt(const curlee::parser::Stmt& stmt, std::size_t offset,
                        const curlee::parser::Expr*& best)
{
    std::visit(
        [&](const auto& node)
        {
            using T = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<T, curlee::parser::LetStmt>)
            {
                best = find_expr_at(node.value, offset, best);
            }
            else if constexpr (std::is_same_v<T, curlee::parser::GhostLetStmt>)
            {
                best = find_expr_at(node.value, offset, best);
            }
            else if constexpr (std::is_same_v<T, curlee::parser::AssignStmt>)
            {
                best = find_expr_at(node.value, offset, best);
            }
            else if constexpr (std::is_same_v<T, curlee::parser::IndexAssignStmt>)
            {
                best = find_expr_at(node.index, offset, best);
                best = find_expr_at(node.value, offset, best);
            }
            else if constexpr (std::is_same_v<T, curlee::parser::ReturnStmt>)
            {
                if (node.value)
                {
                    best = find_expr_at(*node.value, offset, best);
                }
            }
            else if constexpr (std::is_same_v<T, curlee::parser::ExprStmt>)
            {
                best = find_expr_at(node.expr, offset, best);
            }
            else if constexpr (std::is_same_v<T, curlee::parser::IfStmt>)
            {
                best = find_expr_at(node.cond, offset, best);
                if (node.then_block)
                {
                    for (const auto& inner : node.then_block->stmts)
                    {
                        find_exprs_in_stmt(inner, offset, best);
                    }
                }
                if (node.else_block)
                {
                    for (const auto& inner : node.else_block->stmts)
                    {
                        find_exprs_in_stmt(inner, offset, best);
                    }
                }
            }
            else if constexpr (std::is_same_v<T, curlee::parser::WhileStmt>)
            {
                best = find_expr_at(node.cond, offset, best);
                if (node.body)
                {
                    for (const auto& inner : node.body->stmts)
                    {
                        find_exprs_in_stmt(inner, offset, best);
                    }
                }
                if (node.continue_step)
                {
                    for (const auto& inner : node.continue_step->stmts)
                    {
                        find_exprs_in_stmt(inner, offset, best);
                    }
                }
            }
            else if constexpr (std::is_same_v<T, curlee::parser::BreakStmt> ||
                               std::is_same_v<T, curlee::parser::ContinueStmt>)
            {
                // No sub-expressions to search.
            }
            else if constexpr (std::is_same_v<T, curlee::parser::MatchStmt>)
            {
                best = find_expr_at(node.value, offset, best);
                for (const auto& arm : node.arms)
                {
                    if (arm.body)
                    {
                        for (const auto& inner : arm.body->stmts)
                        {
                            find_exprs_in_stmt(inner, offset, best);
                        }
                    }
                }
            }
            else if constexpr (std::is_same_v<T, curlee::parser::BlockStmt>)
            {
                if (node.block)
                {
                    for (const auto& inner : node.block->stmts)
                    {
                        find_exprs_in_stmt(inner, offset, best);
                    }
                }
            }
            else if constexpr (std::is_same_v<T, curlee::parser::UnsafeStmt>)
            {
                if (node.body)
                {
                    for (const auto& inner : node.body->stmts)
                    {
                        find_exprs_in_stmt(inner, offset, best);
                    }
                }
            }
            else
            {
                static_assert(!sizeof(T), "unhandled Stmt node");
            }
        },
        stmt.node);
}

std::string diagnostics_to_json(const std::vector<curlee::diag::Diagnostic>& diags,
                                const curlee::source::LineMap& map,
                                std::string_view file)
{
    std::string out = "[";
    for (std::size_t i = 0; i < diags.size(); ++i)
    {
        if (i > 0)
        {
            out += ',';
        }
        const auto& d = diags[i];
        LspRange range{{0, 0}, {0, 0}};
        if (d.span)
        {
            range = to_lsp_range(*d.span, map);
        }
        out += "{";
        out += "\"range\":" + lsp_range_to_json(range);
        out += ",\"severity\":" + std::to_string(lsp_severity(d.severity));
        out += ",\"message\":\"" + json_escape(d.message) + "\"";
        // Stable machine-readable metadata promised by docs/LSP.md.
        out += ",\"source\":\"curlee\"";
        out += ",\"code\":\"curlee.diagnostic\"";
        out += ",\"data\":{\"schema\":\"curlee.diag.v1\",\"file\":\"" +
               json_escape(std::string(file)) + "\",\"span\":";
        if (d.span)
        {
            out += "{\"start\":" + std::to_string(d.span->start) +
                   ",\"end\":" + std::to_string(d.span->end) + "}";
        }
        else
        {
            out += "null";
        }
        out += "}";
        out += "}";
    }
    out += "]";
    return out;
}

#include "lsp_handlers.ipp"
#include "lsp_features.ipp"

} // namespace

int main()
{
    std::unordered_map<std::string, Document> documents;

    std::string payload;
    while (read_lsp_message(std::cin, payload))
    {
        auto parsed = parse_json(payload);
        if (!parsed.has_value() || !parsed->is_object())
        {
            continue;
        }

        const auto& root = *parsed->as_object();
        const auto method = json_get_string(root, "method");
        if (!method.has_value())
        {
            continue;
        }

        const auto id_it = root.find("id");
        if (*method == "initialize")
        {
            handle_initialize(root, id_it);
        }
        else if (*method == "shutdown")
        {
            handle_shutdown(root, id_it);
        }
        else if (*method == "exit")
        {
            return 0;
        }
        else if (dispatch_text_document_request(*method, root, id_it,
                                              documents))
        {
            continue;
        }
        else if (id_it != root.end())
        {
            write_method_not_found_error(root, id_it, *method);
        }
    }

    return 0;
}
