// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include <cstdlib>
#include <curlee/compiler/emitter.h>
#include <curlee/diag/diagnostic.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <iostream>
#include <string>
#include <variant>
#include <vector>

[[noreturn]] static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static auto emit_source(const std::string& source)
{
    const auto lexed = curlee::lexer::lex(source);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        fail("expected lexing to succeed");
    }
    const auto parsed = curlee::parser::parse(
        std::get<std::vector<curlee::lexer::Token>>(lexed));
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(parsed))
    {
        fail("expected parsing to succeed");
    }
    const auto& program = std::get<curlee::parser::Program>(parsed);
    return curlee::compiler::emit_bytecode(program);
}

static void expect_emit_diag(const std::string& source,
                             const std::string& needle, const char* what)
{
    const auto emitted = emit_source(source);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            emitted))
    {
        fail(std::string("expected emission to fail for ") + what);
    }
    bool found = false;
    for (const auto& diagnostic :
         std::get<std::vector<curlee::diag::Diagnostic>>(emitted))
    {
        if (diagnostic.message.find(needle) != std::string::npos)
        {
            found = true;
        }
    }
    if (!found)
    {
        fail(std::string("missing '") + needle + "' diagnostic for " + what);
    }
}

int run_compiler_emitter_literal_tests()
{
    // F32-specific guards are checked after type checking in verifier tests.
    expect_emit_diag("fn main() -> Int { return 99999999999999999999999; }",
                     "does not fit a 64-bit signed integer",
                     "int overflow literal");
    expect_emit_diag("fn main() -> F64 { return 1e999999; }",
                     "is not a finite F64 value", "non-finite F64 literal");
    expect_emit_diag("fn main() -> Int { return nosuchvar; }",
                     "unknown name 'nosuchvar'", "unknown name");
    expect_emit_diag("fn main() -> Int { [1, 2, 3]; return 0; }",
                     "array literals are only supported as 'let' initializers",
                     "bare array statement");
    std::cout << "OK\n";
    return 0;
}
