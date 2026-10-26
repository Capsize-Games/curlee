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

static void check_emitter_float_fallback_p3()
{
        static const char kName[] = "q";
    {
        // With type information that knows nothing, every lookup misses
        // and the shape fallback decides again.
        curlee::types::TypeInfo empty_info;
        auto parsed = parse_program("fn main() -> Int {\n"
                                    "  return 1 + 2;\n"
                                    "}\n",
                                    "empty type info");
        const auto emitted = curlee::compiler::emit_bytecode(parsed.program,
                                                             &empty_info);
        if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                emitted))
        {
            fail("expected empty type info to emit without error");
        }
        auto float_parsed = parse_program("fn main() -> Int {\n"
                                          "  return 1.5;\n"
                                          "}\n",
                                          "empty type info float");
        const auto float_emitted = curlee::compiler::emit_bytecode(
            float_parsed.program, &empty_info);
        if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                float_emitted))
        {
            fail("expected empty type info float to emit without error");
        }
    }
}

static void check_emitter_float_fallback_p4()
{
        static const char kName[] = "q";
    {
        // A by-reference array argument as an operator operand: the
        // parser only produces RefArgExpr in call-argument position, so
        // build the program by hand around a parsed `let`.
        auto parsed = parse_program("fn main() -> Int {\n"
                                      "  let q: [Int; 2] = [0; 2];\n"
                                      "  return 1 + 1;\n"
                                      "}\n",
                                      "refarg operand");
        auto& ret_stmt =
            parsed.program.functions[0].body.stmts[1];
        auto* ret = std::get_if<curlee::parser::ReturnStmt>(&ret_stmt.node);
        if (ret == nullptr || !ret->value.has_value())
        {
            fail("expected a return statement to mutate");
        }
        curlee::parser::Expr lhs;
        lhs.node = curlee::parser::RefArgExpr{.name = kName};
        curlee::parser::Expr rhs;
        rhs.node = curlee::parser::IntExpr{.lexeme = "1"};
        ret->value->node = curlee::parser::BinaryExpr{
            .op = curlee::lexer::TokenKind::Plus,
            .lhs = std::make_unique<curlee::parser::Expr>(std::move(lhs)),
            .rhs = std::make_unique<curlee::parser::Expr>(std::move(rhs))};
        const auto emitted =
            curlee::compiler::emit_bytecode(parsed.program);
        if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                emitted))
        {
            fail("expected refarg operand to emit without error");
        }
    }
}

// Float-only operators and conversions: `%` has no float opcode and
// `f32`/`f64` demand exactly one convertible argument.
static void check_emitter_float_op_guards()
{
    expect_emit_fail("fn main() -> F64 {\n"
                     "  return 1.5 % 2.5;\n"
                     "}\n",
                     "unsupported float operator", "float modulo");
    expect_emit_fail("fn main() -> Int {\n"
                     "  return f32(1, 2);\n"
                     "}\n",
                     "expects exactly one argument", "f32 arity");
    expect_emit_fail("fn main() -> Int {\n"
                     "  return f32(nosuch);\n"
                     "}\n",
                     "unknown name 'nosuch'", "bad f32 argument");
}

// By-reference array arguments load the shared array storage.
static void check_emitter_refarg()
{
    const auto chunk = emit_ok("fn foo(a: &[Int; 2]) -> Int {\n"
                               "  return a[0];\n"
                               "}\n"
                               "fn main() -> Int {\n"
                               "  let q: [Int; 2] = [5, 6];\n"
                               "  return foo(&q);\n"
                               "}\n",
                               "refarg call");
    const auto res = run_chunk(chunk);
    if (!res.ok || !(res.value == curlee::vm::Value::int_v(5)))
    {
        fail("expected refarg call to load the array element");
    }
    expect_emit_fail("fn foo(a: &[Int; 2]) -> Int {\n"
                     "  return a[0];\n"
                     "}\n"
                     "fn main() -> Int {\n"
                     "  return foo(&nosuch);\n"
                     "}\n",
                     "unknown name 'nosuch'", "refarg unknown array");
}

// Error propagation: a failing operand aborts its operator, a failing
// call argument aborts the call, and emission continues past the first
// function-level diagnostic so every error is reported.
static void check_emitter_error_propagation_p1()
{
    expect_emit_fail("fn main() -> Int {\n"
                     "  return -nosuch;\n"
                     "}\n",
                     "unknown name 'nosuch'", "bad unary operand");
    expect_emit_fail("fn main() -> Int {\n"
                     "  return nosuch + 1;\n"
                     "}\n",
                     "unknown name 'nosuch'", "bad binary operand");
    expect_emit_fail("fn main() -> Bool {\n"
                     "  return true && nosuch;\n"
                     "}\n",
                     "unknown name 'nosuch'", "bad && operand");
    expect_emit_fail("fn main() -> Bool {\n"
                     "  return false || nosuch;\n"
                     "}\n",
                     "unknown name 'nosuch'", "bad || operand");
    expect_emit_fail("fn main() -> Int {\n"
                     "  print(nosuch);\n"
                     "  return 0;\n"
                     "}\n",
                     "unknown name 'nosuch'", "bad print argument");
}

static void check_emitter_error_propagation_p2()
{
        using Diags = std::vector<curlee::diag::Diagnostic>;
    {
        // Two broken helpers: emission continues past the first
        // diagnostic so both errors are reported, not just one.
        auto parsed = parse_program("fn bad1() -> Int {\n"
                                    "  return nosuch1;\n"
                                    "}\n"
                                    "fn bad2() -> Int {\n"
                                    "  return nosuch2;\n"
                                    "}\n"
                                    "fn main() -> Int {\n"
                                    "  return 0;\n"
                                    "}\n",
                                    "multi-error program");
        const auto emitted =
            curlee::compiler::emit_bytecode(parsed.program);
        if (!std::holds_alternative<Diags>(emitted))
        {
            fail("expected emission to fail for multi-error program");
        }
        const auto& diags = std::get<Diags>(emitted);
        bool first = false;
        bool second = false;
        for (const auto& d : diags)
        {
            if (d.message.find("unknown name 'nosuch1'") !=
                std::string::npos)
            {
                first = true;
            }
            if (d.message.find("unknown name 'nosuch2'") !=
                std::string::npos)
            {
                second = true;
            }
        }
        if (!first || !second)
        {
            fail("expected both function errors to be reported");
        }
    }
}

int main()
{
    check_emitter_float_fallback_p3();
    check_emitter_float_fallback_p4();
    check_emitter_float_op_guards();
    check_emitter_refarg();
    check_emitter_error_propagation_p1();
    check_emitter_error_propagation_p2();
    std::cout << "compiler_cov5_tests: all passed\n";
    return 0;
}
