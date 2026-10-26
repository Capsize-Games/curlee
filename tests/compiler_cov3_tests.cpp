// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include <cstdlib>
#include <curlee/compiler/emitter.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include <curlee/vm/vm.h>
#include "../src/compiler/emitter_helpers.h"
#include <iostream>
#include <limits>
#include <memory>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

// Direct-emitter coverage for the VM emitter's defense-in-depth arms:
// parse, optionally mutate, and emit with no type information,
// mirroring the run_with_expr precedent below. The parsed program borrows
// its identifier spellings from the token buffer, so both travel together.
struct ParsedProgram
{
    // Owns every lexeme the tokens and program borrow.
    std::string source;
    std::vector<curlee::lexer::Token> tokens;
    curlee::parser::Program program;
};

static ParsedProgram parse_program(const std::string& source,
                                   const char* what)
{
    ParsedProgram out;
    out.source = source;
    auto lexed = curlee::lexer::lex(out.source);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        fail(std::string("expected lexing to succeed for ") + what);
    }
    out.tokens =
        std::move(std::get<std::vector<curlee::lexer::Token>>(lexed));
    auto parsed = curlee::parser::parse(out.tokens);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(parsed))
    {
        fail(std::string("expected parsing to succeed for ") + what);
    }
    out.program = std::move(std::get<curlee::parser::Program>(parsed));
    return out;
}

static curlee::vm::Chunk emit_ok(const std::string& source, const char* what)
{
    auto parsed = parse_program(source, what);
    const auto emitted = curlee::compiler::emit_bytecode(parsed.program);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(emitted))
    {
        fail(std::string("expected emission to succeed for ") + what);
    }
    return std::get<curlee::vm::Chunk>(std::move(emitted));
}

static void expect_emit_fail(const std::string& source,
                             const std::string& needle, const char* what)
{
    auto parsed = parse_program(source, what);
    using Diags = std::vector<curlee::diag::Diagnostic>;
    const auto emitted = curlee::compiler::emit_bytecode(parsed.program);
    if (!std::holds_alternative<Diags>(emitted))
    {
        fail(std::string("expected emission to fail for ") + what);
    }
    const auto& diags =
        std::get<std::vector<curlee::diag::Diagnostic>>(emitted);
    for (const auto& d : diags)
    {
        if (d.message.find(needle) != std::string::npos)
        {
            return;
        }
    }
    fail(std::string("missing '") + needle + "' diagnostic for " + what);
}

static curlee::vm::VmResult run_chunk(const curlee::vm::Chunk& chunk)
{
    curlee::vm::VM vm;
    return vm.run(chunk);
}

// Array repeat-initializer guards: ingest is static-only, shapes must be
// repeat literals, and lengths must be positive 64-bit counts.
static void check_emitter_array_repeat_guards_p1()
{
    {
        // The parser screens `ingest` out of `let` position, so flip a
        // repeat literal into the ingested form by hand.
        auto parsed = parse_program("fn main() -> Int {\n"
                                    "  let a: [Int; 2] = [0; 2];\n"
                                    "  return 0;\n"
                                    "}\n",
                                    "let repeat");
        auto& stmt = parsed.program.functions[0].body.stmts[0];
        auto* let_stmt = std::get_if<curlee::parser::LetStmt>(&stmt.node);
        if (let_stmt == nullptr)
        {
            fail("expected a let statement to mutate");
        }
        auto* arr = std::get_if<curlee::parser::ArrayLiteralExpr>(
            &let_stmt->value.node);
        if (arr == nullptr)
        {
            fail("expected an array literal to mutate");
        }
        arr->is_ingest = true;
        const auto emitted = curlee::compiler::emit_bytecode(parsed.program);
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                emitted))
        {
            fail("expected emission to fail for let-position ingest");
        }
    }
    expect_emit_fail("fn main() -> Int {\n"
                     "  let a: [Int; 2] = x;\n"
                     "  return 0;\n"
                     "}\n",
                     "must be an array repeat literal",
                     "non-array let initializer");
}

static void check_emitter_array_repeat_guards_p2()
{
        using Diags = std::vector<curlee::diag::Diagnostic>;
    {
        // A valueless repeat literal cannot come from the parser, so
        // clear the value by hand.
        auto parsed = parse_program("fn main() -> Int {\n"
                                    "  let a: [Int; 2] = [0; 2];\n"
                                    "  return 0;\n"
                                    "}\n",
                                    "valueless repeat");
        auto& stmt = parsed.program.functions[0].body.stmts[0];
        auto* let_stmt = std::get_if<curlee::parser::LetStmt>(&stmt.node);
        if (let_stmt == nullptr)
        {
            fail("expected a let statement to mutate");
        }
        auto* arr = std::get_if<curlee::parser::ArrayLiteralExpr>(
            &let_stmt->value.node);
        if (arr == nullptr)
        {
            fail("expected an array literal to mutate");
        }
        arr->value = nullptr;
        const auto emitted =
            curlee::compiler::emit_bytecode(parsed.program);
        if (!std::holds_alternative<Diags>(emitted))
        {
            fail("expected emission to fail for valueless repeat");
        }
        const auto& diags = std::get<Diags>(emitted);
        bool found = false;
        for (const auto& d : diags)
        {
            if (d.message.find("must be an array repeat literal") !=
                std::string::npos)
            {
                found = true;
            }
        }
        if (!found)
        {
            fail("expected repeat-literal diagnostic for valueless repeat");
        }
    }
    expect_emit_fail("fn main() -> Int {\n"
                     "  let a: [Int; 2] = [nosuch; 2];\n"
                     "  return 0;\n"
                     "}\n",
                     "unknown name 'nosuch'", "bad repeat value");
}

static void check_emitter_array_repeat_guards_p3()
{
    // The parser caps length lexemes, so rewrite the stored count by
    // hand to probe the emitter's own length validation.
    const char* kLengths[] = {"99999999999999999999", "0",
                              "9223372036854775808"};
    for (const char* length : kLengths)
    {
        auto length_parsed = parse_program("fn main() -> Int {\n"
                                            "  let a: [Int; 2] = [0; 2];\n"
                                            "  return 0;\n"
                                            "}\n",
                                            "repeat length");
        auto& length_stmt =
            length_parsed.program.functions[0].body.stmts[0];
        auto* length_let =
            std::get_if<curlee::parser::LetStmt>(&length_stmt.node);
        if (length_let == nullptr)
        {
            fail("expected a let statement to mutate");
        }
        auto* length_arr = std::get_if<curlee::parser::ArrayLiteralExpr>(
            &length_let->value.node);
        if (length_arr == nullptr)
        {
            fail("expected an array literal to mutate");
        }
        length_arr->count_lexeme = length;
        const auto length_emitted =
            curlee::compiler::emit_bytecode(length_parsed.program);
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                length_emitted))
        {
            fail("expected emission to fail for an invalid repeat length");
        }
    }
}

// Ingest-initializer guards: an unresolved static ingest fails, and an
// oversized payload exceeds the VM constant-pool ceiling.
static void check_emitter_ingest_guards()
{
    expect_emit_fail("static a: [U8; 2] = ingest(\"x.npy\");\n"
                     "fn main() -> Int {\n"
                     "  return 0;\n"
                     "}\n",
                     "ingest initializer was not resolved",
                     "unresolved static ingest");
    {
        auto parsed = parse_program("static a: [U8; 2] = "
                                      "ingest(\"x.npy\");\n"
                                      "fn main() -> Int {\n"
                                      "  return 0;\n"
                                      "}\n",
                                      "static ingest");
        auto* arr = std::get_if<curlee::parser::ArrayLiteralExpr>(
            &parsed.program.statics[0].value.node);
        if (arr == nullptr)
        {
            fail("expected a static ingest literal to mutate");
        }
        arr->ingest_elements.resize(40000, 1);
        const auto emitted =
            curlee::compiler::emit_bytecode(parsed.program);
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                emitted))
        {
            fail("expected emission to fail for oversized ingest");
        }
        const auto& diags =
            std::get<std::vector<curlee::diag::Diagnostic>>(emitted);
        if (diags.empty() ||
            diags[0].message.find("exceeds the VM constant-pool ceiling") ==
                std::string::npos)
        {
            fail("expected constant-pool ceiling diagnostic for ingest");
        }
    }
}

// List-literal lowering: all-integer lists pack, mixed lists lower per
// element, oversized lists hit the ceiling, and bad elements fail.
static void check_emitter_list_literals()
{
    const auto packed = emit_ok("fn main() -> Int {\n"
                                "  let a: [Int; 2] = [5, 6];\n"
                                "  return a[0] + a[1];\n"
                                "}\n",
                                "packed list");
    const auto packed_res = run_chunk(packed);
    if (!packed_res.ok ||
        !(packed_res.value == curlee::vm::Value::int_v(11)))
    {
        fail("expected packed list elements to sum to 11");
    }
    const auto lowered = emit_ok("fn main() -> Int {\n"
                                 "  let b: [Bool; 2] = [true, false];\n"
                                 "  return 0;\n"
                                 "}\n",
                                 "lowered list");
    if (lowered.code.empty())
    {
        fail("expected lowered list to emit code");
    }
    {
        std::string source = "fn main() -> Int {\n"
                             "    let a: [Bool; 40000] = [";
        for (int i = 0; i < 40000; ++i)
        {
            if (i != 0)
            {
                source += ", ";
            }
            source += "true";
        }
        source += "];\n    return 0;\n}\n";
        expect_emit_fail(source, "exceeds the VM constant-pool ceiling",
                         "oversized list");
    }
    expect_emit_fail("fn main() -> Int {\n"
                     "  let b: [Bool; 2] = [true, nosuch];\n"
                     "  return 0;\n"
                     "}\n",
                     "unknown name 'nosuch'", "bad list element");
}

int main()
{
    check_emitter_array_repeat_guards_p1();
    check_emitter_array_repeat_guards_p2();
    check_emitter_array_repeat_guards_p3();
    check_emitter_ingest_guards();
    check_emitter_list_literals();
    std::cout << "compiler_cov3_tests: all passed\n";
    return 0;
}
