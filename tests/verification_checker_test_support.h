// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once
#include <cstdlib>
#include <curlee/compiler/emitter.h>
#include <curlee/diag/diagnostic.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/source/span.h>
#include <curlee/types/type_check.h>
#include <curlee/verification/checker.h>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
namespace checker_test_support
{
inline void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}
inline curlee::parser::Program parse_program_or_fail(std::string_view source,
                                                     const std::string& what)
{
    const auto lexed = curlee::lexer::lex(source);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
        fail("expected lexing to succeed for " + what);
    const auto& tokens = std::get<std::vector<curlee::lexer::Token>>(lexed);
    auto parsed = curlee::parser::parse(tokens);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(parsed))
        fail("expected parsing to succeed for " + what);
    return std::get<curlee::parser::Program>(std::move(parsed));
}
inline std::variant<curlee::verification::Verified,
                    std::vector<curlee::diag::Diagnostic>>
verify_program(std::string_view source, const std::string& what)
{
    auto program = parse_program_or_fail(source, what);
    const auto typed = curlee::types::type_check(program);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(typed))
        fail("expected type checking to succeed for " + what);
    const auto& type_info = std::get<curlee::types::TypeInfo>(typed);
    return curlee::verification::verify(program, type_info);
}
inline std::variant<curlee::verification::Verified,
                    std::vector<curlee::diag::Diagnostic>>
verify_program_unenforced(std::string_view source, const std::string& what)
{
    auto program = parse_program_or_fail(source, what);
    const auto typed = curlee::types::type_check(program);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(typed))
        fail("expected type checking to succeed for " + what);
    const auto& type_info = std::get<curlee::types::TypeInfo>(typed);
    return curlee::verification::verify(program, type_info, nullptr, nullptr,
                                        nullptr, /*enforce_interfaces=*/false);
}
inline std::variant<curlee::verification::Verified,
                    std::vector<curlee::diag::Diagnostic>>
verify_program_accesses(std::string_view source, const std::string& what,
                        std::vector<curlee::source::Span>& out_unproven)
{
    auto program = parse_program_or_fail(source, what);
    const auto typed = curlee::types::type_check(program);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(typed))
        fail("expected type checking to succeed for " + what);
    const auto& type_info = std::get<curlee::types::TypeInfo>(typed);
    return curlee::verification::verify(program, type_info, nullptr,
                                        &out_unproven);
}
inline bool
has_message_substr(const std::vector<curlee::diag::Diagnostic>& diags,
                   std::string_view needle)
{
    for (const auto& d : diags)
        if (d.message.find(needle) != std::string::npos)
            return true;
    return false;
}
inline bool
any_note_has_prefix(const std::vector<curlee::diag::Diagnostic>& diags,
                    std::string_view prefix)
{
    for (const auto& d : diags)
        for (const auto& n : d.notes)
            if (n.message.rfind(prefix, 0) == 0)
                return true;
    return false;
}
inline bool
any_note_has_substr(const std::vector<curlee::diag::Diagnostic>& diags,
                    std::string_view needle)
{
    for (const auto& d : diags)
        for (const auto& n : d.notes)
            if (n.message.find(needle) != std::string::npos)
                return true;
    return false;
}
} // namespace checker_test_support
