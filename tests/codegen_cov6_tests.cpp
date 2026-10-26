// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include <curlee/cli/cli.h>
#include <curlee/codegen/codegen.h>
#include <curlee/diag/diagnostic.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include "../src/codegen/codegen_helpers.h"
#include <cstdlib>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
namespace fs = std::filesystem;

[[noreturn]] static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

// Direct codegen tests: parse (no type-check, no verify) then call
// codegen_freestanding_c. This exercises the defense-in-depth arms the
// front-end would reject before CLI emission, which exist precisely so a
// directly-constructed Program cannot silently pass.
static curlee::parser::Program parse_for_codegen(const std::string& src,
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

static void expect_codegen_diag_for(curlee::parser::Program& program,
                                     const std::string& needle,
                                     const char* what)
{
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
    fail(std::string("missing codegen diagnostic '") + needle +
         "' for " + what +
         ":\n" + messages);
}

static void expect_codegen_diag(std::string src, const std::string& needle,
                                const char* what)
{
    auto program = parse_for_codegen(src, what);
    expect_codegen_diag_for(program, needle, what);
}

// Token-holding parse for mutation tests: the program borrows identifier
// spellings from the token buffer, so both travel together.
struct ParsedCodegenProgram
{
    // Owns every lexeme the tokens and program borrow.
    std::string source;
    std::vector<curlee::lexer::Token> tokens;
    curlee::parser::Program program;
};

static ParsedCodegenProgram parse_mutable_program(const std::string& src,
                                                  const char* what)
{
    ParsedCodegenProgram out;
    out.source = src;
    auto lexed = curlee::lexer::lex(out.source);
    if (!std::holds_alternative<std::vector<curlee::lexer::Token>>(lexed))
    {
        fail(std::string("lex failed for ") + what);
    }
    out.tokens = std::move(std::get<std::vector<curlee::lexer::Token>>(lexed));
    auto parsed = curlee::parser::parse(out.tokens);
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
    out.program = std::move(std::get<curlee::parser::Program>(parsed));
    return out;
}

static std::string codegen_ok_text(std::string src, const char* what)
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

// Null-child guards: the parser always fills these pointers, so each is
// nulled by hand to probe the defensive arm.
template <class Mutate>
static void expect_codegen_null_fail(const std::string& src,
                                     const std::string& needle,
                                     const char* what, Mutate mutate)
{
    auto parsed = parse_mutable_program(src, what);
    mutate(parsed.program);
    const auto result =
        curlee::codegen::codegen_freestanding_c(parsed.program);
    using Diags = std::vector<curlee::diag::Diagnostic>;
    if (!std::holds_alternative<Diags>(result))
    {
        fail(std::string("expected codegen to fail for ") + what);
    }
    const auto& diags = std::get<Diags>(result);
    for (const auto& d : diags)
    {
        if (d.message.find(needle) != std::string::npos)
        {
            return;
        }
    }
    fail(std::string("missing '") + needle + "' diagnostic for " + what);
}

static void check_codegen_gap_arms_round2_p2()
{
    // A ghost let without port usage scans clean: no helpers emitted.
    {
        const std::string clean =
            codegen_ok_text("fn main() -> Int {\n"
                            "  ghost let g = 0;\n"
                            "  return 0;\n"
                            "}\n",
                            "clean ghost let");
        if (clean.find("curlee_port_") != std::string::npos)
        {
            fail("expected no port helpers without port usage");
        }
    }
    // A member call on python_ffi that is not `.call` falls through to
    // the module-qualifier check.
    expect_codegen_diag("fn main() -> Int {\n"
                        "  return python_ffi.other(1);\n"
                        "}\n",
                        "unknown module qualifier",
                        "python_ffi non-call member");
    // An aliased import with a non-matching qualifier misses the alias arm.
    expect_codegen_diag("import m as n;\n"
                        "fn main() -> Int {\n"
                        "  return other.f();\n"
                        "}\n",
                        "unknown module qualifier", "alias mismatch");
    // A multi-part qualifier against a shorter import path misses the
    // size-match arm.
    expect_codegen_diag("import m as n;\n"
                        "fn main() -> Int {\n"
                        "  return a.b.f();\n"
                        "}\n",
                        "unknown module qualifier", "qualifier size mismatch");
    // A dependency cycle behind an emitted nominal skips the emitted one
    // before reporting the cycle member.
    expect_codegen_diag("struct Ok { x: Int; }\n"
                        "struct A { x: A; }\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "cannot emit recursive nominal type 'A'",
                        "cycle skips emitted");
    // A static array length above the ceiling but within range of stoull
    // takes the oversized arm rather than the unparsable one.
    {
        auto parsed = parse_mutable_program("static a: [U8; 2] = [1; 1];\n"
                                            "fn main() -> Int {\n"
                                            "  return 0;\n"
                                            "}\n",
                                            "oversized static length");
        parsed.program.statics[0].type.array_len = "5000";
        expect_codegen_diag_for(parsed.program, "invalid length '5000'",
                                "oversized static array length");
    }
}

static void check_codegen_gap_arms_round2_p3()
{
    // An if/else whose then-branch falls off needs the fallback return.
    {
        const std::string out =
            codegen_ok_text("fn f(c: Bool) -> Int {\n"
                            "  if (c) {\n"
                            "    let z: Int = 0;\n"
                            "  } else {\n"
                            "    return 1;\n"
                            "  }\n"
                            "}\n"
                            "fn main() -> Int {\n"
                            "  return f(true);\n"
                            "}\n",
                            "then falloff");
        if (out.find("return 0;") == std::string::npos)
        {
            fail("expected a fallback return for the non-terminating if/else");
        }
    }
    // An if/else whose else-branch falls off needs the fallback return.
    {
        const std::string out =
            codegen_ok_text("fn f(c: Bool) -> Int {\n"
                            "  if (c) {\n"
                            "    return 1;\n"
                            "  } else {\n"
                            "    let z: Int = 0;\n"
                            "  }\n"
                            "}\n"
                            "fn main() -> Int {\n"
                            "  return f(true);\n"
                            "}\n",
                            "else falloff");
        if (out.find("return 0;") == std::string::npos)
        {
            fail("expected a fallback return for the non-terminating if/else");
        }
    }
}

static void check_codegen_gap_arms_round2_p4()
{
    using curlee::parser::Program;
    // A null array-repeat value takes the initializer-shape guard.
    expect_codegen_null_fail("fn main() -> Int {\n"
                             "  let a: [U8; 2] = [1; 2];\n"
                             "  return 0;\n"
                             "}\n",
                             "initializer must be an array repeat literal",
                             "null repeat value", [](Program& program)
    {
        auto& stmt = program.functions[0].body.stmts[0];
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
    });
    // A null index-expression index takes the index guard.
    expect_codegen_null_fail("fn main() -> Int {\n"
                             "  let a: [Int; 2] = [1; 2];\n"
                             "  return a[0];\n"
                             "}\n",
                             "invalid array index expression",
                             "null index index",
                             [](Program& program)
    {
        auto& stmt = program.functions[0].body.stmts[1];
        auto* ret = std::get_if<curlee::parser::ReturnStmt>(&stmt.node);
        if (ret == nullptr || !ret->value.has_value())
        {
            fail("expected a return statement to mutate");
        }
        auto* index =
            std::get_if<curlee::parser::IndexExpr>(&ret->value->node);
        if (index == nullptr)
        {
            fail("expected an index expression to mutate");
        }
        index->index = nullptr;
    });
}

static void check_codegen_gap_arms_round2_p5()
{
    using curlee::parser::Program;
    // A null phys-write value takes the base-or-value guard.
    expect_codegen_null_fail("fn main(pm: cap phys.mem) -> U32 {\n"
                             "  unsafe {\n"
                             "    let fb: Phys<U32> = "
                             "phys<U32>(0xFD00_0000);\n"
                             "    fb.write(1);\n"
                             "    return fb.read();\n"
                             "  }\n"
                             "}\n",
                             "missing Phys base or value in write()",
                             "null phys write value", [](Program& program)
    {
        auto& outer = program.functions[0].body.stmts[0];
        auto* unsafe_stmt =
            std::get_if<curlee::parser::UnsafeStmt>(&outer.node);
        if (unsafe_stmt == nullptr || unsafe_stmt->body == nullptr)
        {
            fail("expected an unsafe block to mutate");
        }
        auto& stmt = unsafe_stmt->body->stmts[1];
        auto* expr_stmt =
            std::get_if<curlee::parser::ExprStmt>(&stmt.node);
        if (expr_stmt == nullptr)
        {
            fail("expected an expression statement to mutate");
        }
        auto* write = std::get_if<curlee::parser::PhysWriteExpr>(
            &expr_stmt->expr.node);
        if (write == nullptr)
        {
            fail("expected a phys write to mutate");
        }
        write->value = nullptr;
    });
}

int main()
{
    check_codegen_gap_arms_round2_p2();
    check_codegen_gap_arms_round2_p3();
    check_codegen_gap_arms_round2_p4();
    check_codegen_gap_arms_round2_p5();
    std::cout << "codegen_cov6_tests: all passed\n";
    return 0;
}
