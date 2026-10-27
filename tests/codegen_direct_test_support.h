// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once
#include <cstdlib>
#include <curlee/codegen/codegen.h>
#include <curlee/diag/diagnostic.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <iostream>
#include <string>
#include <utility>
#include <variant>
#include <vector>
[[noreturn]] void fail(const std::string& msg);
int run_cli(const std::vector<std::string>& argv_storage, std::string& out,
            std::string& err);

inline curlee::parser::Program parse_for_codegen(const std::string& src,
                                                 const char* what)
{
    const auto lexed = curlee::lexer::lex(src);
    if (!std::holds_alternative<std::vector<curlee::lexer::Token>>(lexed))
    {
        fail(std::string("lex failed for ") + what);
    }
    const auto& tokens = std::get<std::vector<curlee::lexer::Token>>(lexed);
    auto parsed = curlee::parser::parse(tokens);
    if (!std::holds_alternative<curlee::parser::Program>(parsed))
    {
        const auto& diags =
            std::get<std::vector<curlee::diag::Diagnostic>>(std::move(parsed));
        std::string messages;
        for (const auto& d : diags)
        {
            messages += d.message + "\n";
        }
        fail(std::string("parse failed for ") + what + ":\n" + messages);
    }
    return std::get<curlee::parser::Program>(std::move(parsed));
}

inline void expect_codegen_diag(std::string src, const std::string& needle,
                                const char* what)
{
    auto program = parse_for_codegen(src, what);
    const auto result = curlee::codegen::codegen_freestanding_c(program);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(result))
    {
        fail(std::string("expected codegen to fail for ") + what);
    }
    const auto& diags =
        std::get<std::vector<curlee::diag::Diagnostic>>(result);
    for (const auto& d : diags)
    {
        if (d.message.find(needle) != std::string::npos)
        {
            return;
        }
    }
    std::string messages;
    for (const auto& d : diags)
    {
        messages += d.message + "\n";
    }
    fail(std::string("missing codegen diagnostic '") + needle + "' for " +
         what + ":\n" + messages);
}

inline std::string codegen_ok_text(std::string src, const char* what)
{
    auto program = parse_for_codegen(src, what);
    const auto result = curlee::codegen::codegen_freestanding_c(program);
    if (!std::holds_alternative<std::string>(result))
    {
        const auto& diags =
            std::get<std::vector<curlee::diag::Diagnostic>>(result);
        std::string messages;
        for (const auto& d : diags)
        {
            messages += d.message + "\n";
        }
        fail(std::string("expected codegen to succeed for ") + what + ":\n" +
             messages);
    }
    return std::get<std::string>(result);
}

inline void expect_codegen_contains(const std::string& src,
                                    const std::string& needle,
                                    const char* what)
{
    const std::string out = codegen_ok_text(src, what);
    if (out.find(needle) == std::string::npos)
    {
        fail(std::string("codegen output for ") + what + " lacks '" + needle +
             "':\n" + out);
    }
}
