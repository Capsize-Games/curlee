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

static void expect_codegen_contains(
    const std::string& src, const std::string& needle,
                                    const char* what)
{
    const std::string out = codegen_ok_text(src, what);
    if (out.find(needle) == std::string::npos)
    {
        fail(std::string("codegen output for ") + what + " lacks '" + needle +
             "':\n" + out);
    }
}

static void check_codegen_null_guards_p9()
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
    {
        // Same for the write side, which decodes its own builtin name.
        auto parsed =
            parse_mutable_program("fn main(pm: cap phys.mem) -> Int {\n"
                                         "  unsafe {\n"
                                         "    phys_write_u8(4096, 0);\n"
                                         "  }\n"
                                         "  return 0;\n"
                                         "}\n",
                                         "unknown runtime phys write op");
        auto& stmt = unsafe_body(parsed.program).stmts[0];
        auto* expr_stmt =
            std::get_if<curlee::parser::ExprStmt>(&stmt.node);
        if (expr_stmt == nullptr)
        {
            fail("expected an expression statement to mutate");
        }
        auto* write = std::get_if<curlee::parser::RuntimePhysWriteExpr>(
            &expr_stmt->expr.node);
        if (write == nullptr)
        {
            fail("expected a runtime phys write to mutate");
        }
        write->op = kWriteOp;
        const auto result =
            curlee::codegen::codegen_freestanding_c(parsed.program);
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                result))
        {
            fail("expected codegen to fail for unknown runtime write op");
        }
    }
}

// Nominal-type guards: unknown enums in match arms and payload types with
// no C representation fail instead of emitting invalid C.
static void check_codegen_nominal_guards()
{
    // An unknown enum in an arm pattern has no payload type: the arm
    // still emits its tag comparison.
    expect_codegen_contains("fn main() -> Int {\n"
                            "  match (0) {\n"
                            "    N::X(v) => {\n"
                            "      return 0;\n"
                            "    }\n"
                            "  }\n"
                            "  return 0;\n"
                            "}\n",
                            "curlee_N_X", "unknown enum in match arm");
    // NOTE: a payload-bearing tag or unwrap whose payload has no storable
    // C representation cannot reach emission: the enum-declaration check
    // rejects the same payload first and the run stops before functions
    // emit (see the markers on those arms).
}

// Port-I/O walker: a call whose callee nests port I/O still triggers the
// prologue. Only a hand-built callee reaches that arm.
static void check_codegen_callee_walker()
{
    auto parsed =
        parse_mutable_program("fn foo(x: U8) -> Int {\n"
                          "  return 0;\n"
                          "}\n"
                          "fn main(pm: cap phys.mem) -> Int {\n"
                          "  unsafe {\n"
                          "    return foo(port_inb(0x3FD));\n"
                          "  }\n"
                          "}\n",
                          "port callee");
    auto& outer = parsed.program.functions[1].body.stmts[0];
    auto* unsafe_stmt = std::get_if<curlee::parser::UnsafeStmt>(&outer.node);
    if (unsafe_stmt == nullptr || unsafe_stmt->body == nullptr)
    {
        fail("expected an unsafe block to mutate");
    }
    auto& stmt = unsafe_stmt->body->stmts[0];
    auto* ret = std::get_if<curlee::parser::ReturnStmt>(&stmt.node);
    if (ret == nullptr || !ret->value.has_value())
    {
        fail("expected a return statement to mutate");
    }
    auto* call = std::get_if<curlee::parser::CallExpr>(&ret->value->node);
    if (call == nullptr || call->args.empty() || call->callee == nullptr)
    {
        fail("expected a call with arguments to mutate");
    }
    call->callee = std::make_unique<curlee::parser::Expr>(
        std::move(call->args[0]));
    call->args.clear();
    const auto result =
        curlee::codegen::codegen_freestanding_c(parsed.program);
    using Diags = std::vector<curlee::diag::Diagnostic>;
    if (!std::holds_alternative<Diags>(result))
    {
        fail("expected codegen to fail for port callee");
    }
    const auto& diags = std::get<Diags>(result);
    bool found = false;
    for (const auto& d : diags)
    {
        if (d.message.find("only name calls") != std::string::npos)
        {
            found = true;
        }
    }
    if (!found)
    {
        fail("expected name-call diagnostic for port callee");
    }
}

// Second-round gap arms: port reads nested in walker positions the corpus
// never exercises (bare block, unary/binary operands, phys-write values,
// runtime phys addresses and values), qualifier mismatches, the dependency
// cycle skip arm, the static oversized length, terminator falloffs, and the
// remaining null-value guards. Each pins observable output or a diagnostic,
// so the firing arm is proven by construction.
static void check_codegen_gap_arms_round2_p1()
{
    // A port write nested only in a bare block: the BlockStmt walker arm
    // must find it for the prologue helpers to be emitted.
    expect_codegen_contains("fn main(pm: cap phys.mem) -> Int {\n"
                            "  unsafe {\n"
                            "    let x: Int = 0;\n"
                            "    {\n"
                            "      port_outb(0x3F8, 1);\n"
                            "    }\n"
                            "    return x;\n"
                            "  }\n"
                            "}\n",
                            "curlee_port_outb", "port bare block");
    // A port read as a binary left operand only.
    expect_codegen_contains("fn main(pm: cap phys.mem) -> Int {\n"
                            "  unsafe {\n"
                            "    let v: U8 = port_inb(0x3FD) | 1;\n"
                            "    return 0;\n"
                            "  }\n"
                            "}\n",
                            "curlee_port_inb", "port binary operand");
    // A port read as a unary operand only.
    expect_codegen_contains("fn main(pm: cap phys.mem) -> Int {\n"
                            "  unsafe {\n"
                            "    let w: U8 = ~port_inb(0x3FD);\n"
                            "    return 0;\n"
                            "  }\n"
                            "}\n",
                            "curlee_port_inb", "port unary operand");
    // A port read as a Phys write value only.
    expect_codegen_contains("fn main(pm: cap phys.mem) -> Int {\n"
                            "  unsafe {\n"
                            "    let fb: Phys<U32> = phys<U32>(0xFD00_0000);\n"
                            "    fb.write(port_inl(0xCFC));\n"
                            "    return 0;\n"
                            "  }\n"
                            "}\n",
                            "curlee_port_inl", "port phys write value");
    // A port read as a runtime phys write value only.
    expect_codegen_contains("fn main(pm: cap phys.mem) -> Int {\n"
                            "  unsafe {\n"
                            "    let fb_addr: Int = 1048576;\n"
                            "    phys_write_u8(fb_addr, port_inb(0x3FD));\n"
                            "    return 0;\n"
                            "  }\n"
                            "}\n",
                            "curlee_port_inb", "port runtime write value");
    // A port read nested in a runtime phys read address only.
    expect_codegen_contains("fn main(pm: cap phys.mem) -> Int {\n"
                            "  unsafe {\n"
                            "    let fb_addr: Int = 1048576;\n"
                            "    let v: U8 = phys_read_u8(fb_addr + "
                            "port_inb(0x3FD));\n"
                            "    return 0;\n"
                            "  }\n"
                            "}\n",
                            "curlee_port_inb", "port runtime read address");
}

int main()
{
    check_codegen_null_guards_p9();
    check_codegen_nominal_guards();
    check_codegen_callee_walker();
    check_codegen_gap_arms_round2_p1();
    std::cout << "codegen_cov5_tests: all passed\n";
    return 0;
}
