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

static void check_codegen_gap_arms_round2_p6()
{
    using curlee::parser::Program;
    // A null runtime-write value takes the address-or-value guard.
    expect_codegen_null_fail("fn main(pm: cap phys.mem) -> Int {\n"
                             "  unsafe {\n"
                             "    phys_write_u8(4096, 0);\n"
                             "  }\n"
                             "  return 0;\n"
                             "}\n",
                             "missing runtime phys write address or value",
                             "null runtime write value", [](Program& program)
    {
        auto& outer = program.functions[0].body.stmts[0];
        auto* unsafe_stmt =
            std::get_if<curlee::parser::UnsafeStmt>(&outer.node);
        if (unsafe_stmt == nullptr || unsafe_stmt->body == nullptr)
        {
            fail("expected an unsafe block to mutate");
        }
        auto& stmt = unsafe_stmt->body->stmts[0];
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
        write->value = nullptr;
    });
}

static void check_codegen_gap_arms_round2_p7()
{
    using curlee::parser::Program;
    // A member callee with a null base takes the chain-failure guard.
    expect_codegen_null_fail("fn main() -> Int {\n"
                             "  return m.f(1);\n"
                             "}\n",
                             "only name calls and module-qualified calls are "
                             "supported",
                             "null member callee base", [](Program& program)
    {
        auto& stmt = program.functions[0].body.stmts[0];
        auto* ret = std::get_if<curlee::parser::ReturnStmt>(&stmt.node);
        if (ret == nullptr || !ret->value.has_value())
        {
            fail("expected a return statement to mutate");
        }
        auto* call =
            std::get_if<curlee::parser::CallExpr>(&ret->value->node);
        if (call == nullptr || call->callee == nullptr)
        {
            fail("expected a member call to mutate");
        }
        auto* member =
            std::get_if<curlee::parser::MemberExpr>(&call->callee->node);
        if (member == nullptr)
        {
            fail("expected a member callee to mutate");
        }
        member->base = nullptr;
    });
}

// Zero-count arm closure: the RefArgExpr emission/walker arms, the BreakStmt
// port walker, the U64 nonneg guard, i386 float rejection, static list
// emission, and the unary post-rhs guard each need one direct program shape.
static void check_codegen_gap_arms_p1()
{
    {
        // `&q` over a fixed array lowers to the bare identifier (a ref-array
        // parameter emits as `T*`), covering the RefArgExpr emission arm and
        // its port-io walker visit.
        const std::string out = codegen_ok_text(
            "fn foo(a: &[Int; 2]) -> Int {\n"
            "  return a[0];\n"
            "}\n"
            "fn main() -> Int {\n"
            "  let q: [Int; 2] = [5, 6];\n"
            "  return foo(&q);\n"
            "}\n",
            "refarg emit");
        if (out.find("foo(q)") == std::string::npos)
        {
            fail("expected refarg call to lower to the bare identifier");
        }
    }
    {
        // A `break` inside `while` visits the BreakStmt port-io walker arm
        // on the prologue scan.
        const std::string out = codegen_ok_text(
            "fn main() -> Int {\n"
            "  let i: Int = 0;\n"
            "  while (i < 10) {\n"
            "    if (i == 3) {\n"
            "      break;\n"
            "    }\n"
            "    i = i + 1;\n"
            "  }\n"
            "  return i;\n"
            "}\n",
            "break walker");
        if (out.find("break;") == std::string::npos)
        {
            fail("expected break to emit in freestanding C");
        }
    }
}

static void check_codegen_gap_arms_p2()
{
    {
        // A U64 narrowing store the verifier left unproven needs the
        // nonneg-only guard (2^64 - 1 does not fit int64_t): this covers the
        // U64 detector, the helper call, and the helper body.
        auto parsed = parse_mutable_program(
            "fn main() -> Int {\n"
            "  let t: [U64; 8] = [0; 8];\n"
            "  let v: Int = 7;\n"
            "  t[0] = v;\n"
            "  return 0;\n"
            "}\n",
            "u64 narrowing");
        auto& store_stmt = parsed.program.functions[0].body.stmts[2];
        if (!std::holds_alternative<curlee::parser::IndexAssignStmt>(
                store_stmt.node))
        {
            fail("expected an index-assign statement to guard");
        }
        const std::vector<curlee::codegen::UnprovenNarrowingStore> stores = {
            {store_stmt.span, curlee::types::TypeKind::U64}};
        const auto result = curlee::codegen::codegen_freestanding_c(
            parsed.program, nullptr, false, nullptr, &stores);
        if (!std::holds_alternative<std::string>(result))
        {
            fail("expected codegen to succeed for u64 narrowing");
        }
        const auto& out = std::get<std::string>(result);
        if (out.find("curlee_nonneg_guard(") == std::string::npos ||
            out.find("static inline int64_t curlee_nonneg_guard(") ==
                std::string::npos)
        {
            fail("expected the nonneg guard and its helper in output");
        }
    }
}

static void check_codegen_gap_arms_p3()
{
    {
        // The i386 target rejects F32 with the reasoned diagnostic, and the
        // float literal arm yields "0" once rejection is recorded.
        auto parsed = parse_mutable_program(
            "fn main() -> F32 {\n"
            "  return 1.5;\n"
            "}\n",
            "i386 float");
        const auto result = curlee::codegen::codegen_freestanding_c(
            parsed.program, nullptr, true);
        using Diags = std::vector<curlee::diag::Diagnostic>;
        if (!std::holds_alternative<Diags>(result))
        {
            fail("expected codegen to fail for i386 float");
        }
        bool found = false;
        for (const auto& d : std::get<Diags>(result))
        {
            if (d.message.find("i386 freestanding target") !=
                std::string::npos)
            {
                found = true;
            }
        }
        if (!found)
        {
            fail("expected the i386 float diagnostic");
        }
        // A float array is rejected at the element type's span: the array
        // path recurses into the element type (issue #310), so the same
        // reasoned i386 diagnostic fires for `[F64; N]` as for a scalar.
        auto parsed_arr = parse_mutable_program(
            "fn main() -> Int {\n"
            "  let q: [F64; 2] = [1.5; 2];\n"
            "  return 0;\n"
            "}\n",
            "i386 float array");
        const auto arr_result = curlee::codegen::codegen_freestanding_c(
            parsed_arr.program, nullptr, true);
        if (!std::holds_alternative<Diags>(arr_result))
        {
            fail("expected codegen to fail for i386 float array");
        }
        bool arr_found = false;
        for (const auto& d : std::get<Diags>(arr_result))
        {
            if (d.message.find("i386 freestanding target") !=
                std::string::npos)
            {
                arr_found = true;
            }
        }
        if (!arr_found)
        {
            fail("expected the i386 float array diagnostic");
        }
        // A float literal in an integer-typed binding is the first float the
        // emitter sees here, so the literal arm itself records the rejection
        // and yields "0".
        auto parsed_lit = parse_mutable_program(
            "fn main() -> Int {\n"
            "  let x: Int = 1.5;\n"
            "  return 0;\n"
            "}\n",
            "i386 float literal");
        const auto lit_result = curlee::codegen::codegen_freestanding_c(
            parsed_lit.program, nullptr, true);
        if (!std::holds_alternative<Diags>(lit_result))
        {
            fail("expected codegen to fail for i386 float literal");
        }
        bool lit_found = false;
        for (const auto& d : std::get<Diags>(lit_result))
        {
            if (d.message.find("i386 freestanding target") !=
                std::string::npos)
            {
                lit_found = true;
            }
        }
        if (!lit_found)
        {
            fail("expected the i386 float literal diagnostic");
        }
    }
}

int main()
{
    check_codegen_gap_arms_round2_p6();
    check_codegen_gap_arms_round2_p7();
    check_codegen_gap_arms_p1();
    check_codegen_gap_arms_p2();
    check_codegen_gap_arms_p3();
    std::cout << "codegen_cov7_tests: all passed\n";
    return 0;
}
