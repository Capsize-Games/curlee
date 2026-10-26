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

static void check_codegen_null_guards_p1()
{
    using curlee::parser::Program;
    const std::string phys_prelude =
        "fn main(pm: cap phys.mem) -> U32 {\n"
        "  unsafe {\n"
        "    let fb: Phys<U32> = phys<U32>(0xFD00_0000);\n";
    const std::string phys_close = "  }\n}\n";
    // Statements inside `unsafe { ... }` live in the UnsafeStmt body.
    auto unsafe_body = [](Program& program) -> curlee::parser::Block&
    {
        auto& stmt = program.functions[0].body.stmts[0];
        auto* unsafe_stmt =
            std::get_if<curlee::parser::UnsafeStmt>(&stmt.node);
        if (unsafe_stmt == nullptr || unsafe_stmt->body == nullptr)
        {
            fail("expected an unsafe block to mutate");
        }
        return *unsafe_stmt->body;
    };
        static const char kOp[] = "phys_read_bogus";
        static const char kWriteOp[] = "phys_write_bogus";
    expect_codegen_null_fail(
        phys_prelude + "    return fb.read();\n" + phys_close,
        "missing Phys base in read()", "null phys read base",
        [&](Program& program)
        {
            auto& stmt = unsafe_body(program).stmts[1];
            auto* ret = std::get_if<curlee::parser::ReturnStmt>(&stmt.node);
            if (ret == nullptr || !ret->value.has_value())
            {
                fail("expected a return statement to mutate");
            }
            auto* read =
                std::get_if<curlee::parser::PhysReadExpr>(&ret->value->node);
            if (read == nullptr)
            {
                fail("expected a phys read to mutate");
            }
            read->base = nullptr;
        });
}

static void check_codegen_null_guards_p2()
{
    using curlee::parser::Program;
    const std::string phys_prelude =
        "fn main(pm: cap phys.mem) -> U32 {\n"
        "  unsafe {\n"
        "    let fb: Phys<U32> = phys<U32>(0xFD00_0000);\n";
    const std::string phys_close = "  }\n}\n";
    // Statements inside `unsafe { ... }` live in the UnsafeStmt body.
    auto unsafe_body = [](Program& program) -> curlee::parser::Block&
    {
        auto& stmt = program.functions[0].body.stmts[0];
        auto* unsafe_stmt =
            std::get_if<curlee::parser::UnsafeStmt>(&stmt.node);
        if (unsafe_stmt == nullptr || unsafe_stmt->body == nullptr)
        {
            fail("expected an unsafe block to mutate");
        }
        return *unsafe_stmt->body;
    };
        static const char kOp[] = "phys_read_bogus";
        static const char kWriteOp[] = "phys_write_bogus";
    expect_codegen_null_fail(
        phys_prelude + "    fb.write(1);\n    return 0;\n" + phys_close,
        "missing Phys base or value in write()", "null phys write base",
        [&](Program& program)
        {
            auto& stmt = unsafe_body(program).stmts[1];
            auto* expr_stmt =
                std::get_if<curlee::parser::ExprStmt>(&stmt.node);
            if (expr_stmt == nullptr)
            {
                fail("expected an expression statement to mutate");
            }
            using curlee::parser::PhysWriteExpr;
            auto* write =
                std::get_if<PhysWriteExpr>(&expr_stmt->expr.node);
            if (write == nullptr)
            {
                fail("expected a phys write to mutate");
            }
            write->base = nullptr;
        });
}

static void check_codegen_null_guards_p3()
{
    using curlee::parser::Program;
        static const char kOp[] = "phys_read_bogus";
        static const char kWriteOp[] = "phys_write_bogus";
    expect_codegen_null_fail(
        "struct P { x: Int; }\n"
        "fn main() -> Int {\n"
        "  let p: P = P{ x: 1 };\n"
        "  return p.x;\n"
        "}\n",
        "invalid member access", "null member base",
        [](Program& program)
        {
            auto& stmt = program.functions[0].body.stmts[1];
            auto* ret = std::get_if<curlee::parser::ReturnStmt>(&stmt.node);
            if (ret == nullptr || !ret->value.has_value())
            {
                fail("expected a return statement to mutate");
            }
            auto* member =
                std::get_if<curlee::parser::MemberExpr>(&ret->value->node);
            if (member == nullptr)
            {
                fail("expected a member access to mutate");
            }
            member->base = nullptr;
        });
    expect_codegen_null_fail(
        "fn main() -> Int {\n"
        "  let a: [Int; 2] = [1; 2];\n"
        "  return a[0];\n"
        "}\n",
        "invalid array index expression", "null index base",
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
            index->base = nullptr;
        });
}

static void check_codegen_null_guards_p4()
{
    using curlee::parser::Program;
    // Statements inside `unsafe { ... }` live in the UnsafeStmt body.
    auto unsafe_body = [](Program& program) -> curlee::parser::Block&
    {
        auto& stmt = program.functions[0].body.stmts[0];
        auto* unsafe_stmt =
            std::get_if<curlee::parser::UnsafeStmt>(&stmt.node);
        if (unsafe_stmt == nullptr || unsafe_stmt->body == nullptr)
        {
            fail("expected an unsafe block to mutate");
        }
        return *unsafe_stmt->body;
    };
        static const char kOp[] = "phys_read_bogus";
        static const char kWriteOp[] = "phys_write_bogus";
    expect_codegen_null_fail(
        "fn main(pm: cap phys.mem) -> Int {\n"
        "  unsafe {\n"
        "    port_outb(0x3FD, 0);\n"
        "  }\n"
        "  return 0;\n"
        "}\n",
        "missing port I/O write value", "null port write value",
        [&](Program& program)
        {
            auto& stmt = unsafe_body(program).stmts[0];
            auto* expr_stmt =
                std::get_if<curlee::parser::ExprStmt>(&stmt.node);
            if (expr_stmt == nullptr)
            {
                fail("expected an expression statement to mutate");
            }
            auto* port =
                std::get_if<curlee::parser::PortIOExpr>(&expr_stmt->expr.node);
            if (port == nullptr)
            {
                fail("expected port I/O to mutate");
            }
            port->value = nullptr;
        });
}

int main()
{
    check_codegen_null_guards_p1();
    check_codegen_null_guards_p2();
    check_codegen_null_guards_p3();
    check_codegen_null_guards_p4();
    std::cout << "codegen_cov3_tests: all passed\n";
    return 0;
}
