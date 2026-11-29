// SPDX-License-Identifier: Apache-2.0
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

static void check_codegen_null_guards_p5()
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
        "fn main(pm: cap phys.mem) -> U8 {\n"
        "  unsafe {\n"
        "    return phys_read_u8(4096);\n"
        "  }\n"
        "}\n",
        "missing runtime phys read address", "null runtime read address",
        [&](Program& program)
        {
            auto& stmt = unsafe_body(program).stmts[0];
            auto* ret = std::get_if<curlee::parser::ReturnStmt>(&stmt.node);
            if (ret == nullptr || !ret->value.has_value())
            {
                fail("expected a return statement to mutate");
            }
            auto* read = std::get_if<curlee::parser::RuntimePhysReadExpr>(
                &ret->value->node);
            if (read == nullptr)
            {
                fail("expected a runtime phys read to mutate");
            }
            read->addr = nullptr;
        });
}

static void check_codegen_null_guards_p6()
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
        "    phys_write_u8(4096, 0);\n"
        "  }\n"
        "  return 0;\n"
        "}\n",
        "missing runtime phys write address or value",
        "null runtime write address",
        [&](Program& program)
        {
            auto& stmt = unsafe_body(program).stmts[0];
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
            write->addr = nullptr;
        });
}

static void check_codegen_null_guards_p7()
{
    using curlee::parser::Program;
        static const char kOp[] = "phys_read_bogus";
        static const char kWriteOp[] = "phys_write_bogus";
    expect_codegen_null_fail(
        "fn main() -> Int {\n"
        "  let q: [U8; 2] = [0; 2];\n"
        "  return addr_of(q);\n"
        "}\n",
        "missing addr_of target", "null addr_of target",
        [](Program& program)
        {
            auto& stmt = program.functions[0].body.stmts[1];
            auto* ret = std::get_if<curlee::parser::ReturnStmt>(&stmt.node);
            if (ret == nullptr || !ret->value.has_value())
            {
                fail("expected a return statement to mutate");
            }
            auto* addr =
                std::get_if<curlee::parser::AddrOfExpr>(&ret->value->node);
            if (addr == nullptr)
            {
                fail("expected addr_of to mutate");
            }
            addr->target = nullptr;
        });
    expect_codegen_null_fail(
        "fn main() -> Int {\n"
        "  let a: [Int; 2] = [1; 2];\n"
        "  return a[0];\n"
        "}\n",
        "ingest is only allowed", "let-position ingest",
        [](Program& program)
        {
            auto& stmt = program.functions[0].body.stmts[0];
            auto* let_stmt =
                std::get_if<curlee::parser::LetStmt>(&stmt.node);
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
        });
}

static void check_codegen_null_guards_p8()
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
        // An unlisted runtime phys builtin cannot come from the parser,
        // which only produces the four known names.
        auto parsed =
            parse_mutable_program("fn main(pm: cap phys.mem) -> U8 {\n"
                                         "  unsafe {\n"
                                         "    return phys_read_u8(4096);\n"
                                         "  }\n"
                                         "}\n",
                                         "unknown runtime phys op");
        auto& stmt = unsafe_body(parsed.program).stmts[0];
        auto* ret = std::get_if<curlee::parser::ReturnStmt>(&stmt.node);
        if (ret == nullptr || !ret->value.has_value())
        {
            fail("expected a return statement to mutate");
        }
        auto* read = std::get_if<curlee::parser::RuntimePhysReadExpr>(
            &ret->value->node);
        if (read == nullptr)
        {
            fail("expected a runtime phys read to mutate");
        }
        read->op = kOp;
        const auto result =
            curlee::codegen::codegen_freestanding_c(parsed.program);
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                result))
        {
            fail("expected codegen to fail for unknown runtime phys op");
        }
    }
}

static void check_codegen_null_guards_ptr()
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
    const char* const ptr_let_src =
        "fn main(pm: cap phys.mem) -> U8 {\n"
        "  unsafe {\n"
        "    let q: [U8; 2] = [0; 2];\n"
        "    let p: Ptr<U8> = ptr_of(q);\n"
        "    return ptr_read(p);\n"
        "  }\n"
        "}\n";
    expect_codegen_null_fail(
        ptr_let_src, "missing pointer target", "null ptr_of target",
        [&](Program& program)
        {
            auto& stmt = unsafe_body(program).stmts[1];
            auto* let = std::get_if<curlee::parser::LetStmt>(&stmt.node);
            if (let == nullptr)
            {
                fail("expected a let statement to mutate");
            }
            auto* of = std::get_if<curlee::parser::PtrOfExpr>(
                &let->value.node);
            if (of == nullptr)
            {
                fail("expected a ptr_of to mutate");
            }
            of->target = nullptr;
        });
    expect_codegen_null_fail(
        "fn main(pm: cap phys.mem) -> U8 {\n"
        "  unsafe {\n"
        "    let q: [U8; 2] = [0; 2];\n"
        "    let p: Ptr<U8> = ptr_of(q);\n"
        "    let v: U8 = ptr_read(p);\n"
        "    return v;\n"
        "  }\n"
        "}\n",
        "missing pointer read base", "null ptr_read base",
        [&](Program& program)
        {
            auto& stmt = unsafe_body(program).stmts[2];
            auto* let = std::get_if<curlee::parser::LetStmt>(&stmt.node);
            if (let == nullptr)
            {
                fail("expected a let statement to mutate");
            }
            auto* read = std::get_if<curlee::parser::PtrReadExpr>(
                &let->value.node);
            if (read == nullptr)
            {
                fail("expected a ptr_read to mutate");
            }
            read->base = nullptr;
        });
    expect_codegen_null_fail(
        "fn main(pm: cap phys.mem) -> Int {\n"
        "  unsafe {\n"
        "    let q: [U8; 2] = [0; 2];\n"
        "    let p: Ptr<U8> = ptr_of(q);\n"
        "    let a: Int = ptr_addr(p);\n"
        "    return a;\n"
        "  }\n"
        "}\n",
        "missing pointer address base", "null ptr_addr base",
        [&](Program& program)
        {
            auto& stmt = unsafe_body(program).stmts[2];
            auto* let = std::get_if<curlee::parser::LetStmt>(&stmt.node);
            if (let == nullptr)
            {
                fail("expected a let statement to mutate");
            }
            auto* addr = std::get_if<curlee::parser::PtrAddrExpr>(
                &let->value.node);
            if (addr == nullptr)
            {
                fail("expected a ptr_addr to mutate");
            }
            addr->base = nullptr;
        });
    // Without type information the emitter cannot size the checked load
    // and fails closed (the pipeline always sets type information; the
    // forged direct calls below drive the guards). The second function
    // emits after the first already errored, driving the
    // `!diags_.empty()` early-outs.
    {
        const char* const two_fns =
            "fn f(pm: cap phys.mem) -> U8 {\n"
            "  unsafe {\n"
            "    let q: [U8; 2] = [0; 2];\n"
            "    let p: Ptr<U8> = ptr_of(q);\n"
            "    return ptr_read(p);\n"
            "  }\n"
            "}\n"
            "fn main(pm: cap phys.mem) -> Int {\n"
            "  unsafe {\n"
            "    let q: [U8; 2] = [0; 2];\n"
            "    let p: Ptr<U8> = ptr_of(q);\n"
            "    return ptr_addr(p);\n"
            "  }\n"
            "}\n";
        auto parsed = parse_mutable_program(two_fns, "ptr read null info");
        const auto result =
            curlee::codegen::codegen_freestanding_c(parsed.program);
        using Diags = std::vector<curlee::diag::Diagnostic>;
        if (!std::holds_alternative<Diags>(result))
        {
            fail("expected codegen to fail without type information");
        }
        const auto& diags = std::get<Diags>(result);
        bool found = false;
        for (const auto& d : diags)
        {
            if (d.message.find("without type information") != std::string::npos)
            {
                found = true;
            }
        }
        if (!found)
        {
            fail("expected without-type-information diagnostic");
        }
    }
    // With type information that names nothing (empty map), the checked
    // read fails closed instead of emitting a wrong-sized load, while
    // ordinary binary emission degrades to plain text.
    {
        auto parsed = parse_mutable_program(ptr_let_src, "ptr read empty info");
        curlee::types::TypeInfo empty;
        const auto result = curlee::codegen::codegen_freestanding_c(
            parsed.program, &empty);
        using Diags = std::vector<curlee::diag::Diagnostic>;
        if (!std::holds_alternative<Diags>(result))
        {
            fail("expected codegen to fail without a checked pointer type");
        }
        const auto& diags = std::get<Diags>(result);
        bool found = false;
        for (const auto& d : diags)
        {
            if (d.message.find("without a checked pointer type") !=
                std::string::npos)
            {
                found = true;
            }
        }
        if (!found)
        {
            fail("expected without-checked-pointer-type diagnostic");
        }
    }
}

int main()
{
    check_codegen_null_guards_p5();
    check_codegen_null_guards_p6();
    check_codegen_null_guards_ptr();
    check_codegen_null_guards_p7();
    check_codegen_null_guards_p8();
    std::cout << "codegen_cov4_tests: all passed\n";
    return 0;
}
