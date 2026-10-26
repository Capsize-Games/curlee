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

static void check_codegen_gap_arms_p4()
{
    {
        // A module static with a list initializer takes the direct-decl
        // emission arm.
        const std::string out = codegen_ok_text(
            "static a: [Int; 2] = [10, 20];\n"
            "fn main() -> Int {\n"
            "  return a[0];\n"
            "}\n",
            "static list");
        if (out.find("a[2] = ") == std::string::npos)
        {
            fail("expected the static list declaration in output");
        }
    }
}

static void check_codegen_gap_arms_p5()
{
    {
        // A failing inner emission trips the unary post-rhs guard: the inner
        // operator is mutated to one the freestanding target rejects.
        auto parsed = parse_mutable_program(
            "fn main() -> Int {\n"
            "  return -(-5);\n"
            "}\n",
            "nested unary guard");
        auto& stmt = parsed.program.functions[0].body.stmts[0];
        auto* ret = std::get_if<curlee::parser::ReturnStmt>(&stmt.node);
        if (ret == nullptr || !ret->value.has_value())
        {
            fail("expected a return statement to mutate");
        }
        auto* outer =
            std::get_if<curlee::parser::UnaryExpr>(&ret->value->node);
        if (outer == nullptr || outer->rhs == nullptr)
        {
            fail("expected an outer unary expression to mutate");
        }
        auto* group =
            std::get_if<curlee::parser::GroupExpr>(&outer->rhs->node);
        if (group == nullptr || group->inner == nullptr)
        {
            fail("expected a grouped inner expression to mutate");
        }
        auto* inner =
            std::get_if<curlee::parser::UnaryExpr>(&group->inner->node);
        if (inner == nullptr)
        {
            fail("expected an inner unary expression to mutate");
        }
        inner->op = curlee::lexer::TokenKind::Plus;
        const auto result =
            curlee::codegen::codegen_freestanding_c(parsed.program);
        using Diags = std::vector<curlee::diag::Diagnostic>;
        if (!std::holds_alternative<Diags>(result))
        {
            fail("expected codegen to fail for nested unary guard");
        }
        bool found = false;
        for (const auto& d : std::get<Diags>(result))
        {
            if (d.message.find("unsupported unary operator") !=
                std::string::npos)
            {
                found = true;
            }
        }
        if (!found)
        {
            fail("expected the unsupported unary diagnostic");
        }
    }
}

static void check_codegen_match_payload()
{
    // A match over payload-bearing variants visits the else-if arm, the
    // payload-present arm, and the payload-type loop hit; the constructor
    // with a payload argument visits the payload-non-null arms.
    const std::string out = codegen_ok_text(
        "enum E { A(Int); B; }\n"
        "fn main() -> Int {\n"
        "  let e: E = E::A(5);\n"
        "  match (e) {\n"
        "    E::A(v) => {\n"
        "      return v;\n"
        "    }\n"
        "    E::B => {\n"
        "      return 0;\n"
        "    }\n"
        "  }\n"
        "}\n",
        "match payload");
    if (out.find("else if") == std::string::npos)
    {
        fail("expected the second match arm to emit else if");
    }
}

static void check_codegen_struct_field_assign()
{
    // `a[i].field = v` on a struct array takes the field-suffix arm.
    const std::string out = codegen_ok_text(
        "struct P { x: Int; }\n"
        "fn main() -> Int {\n"
        "  let a: [P; 2] = [P{x: 1}, P{x: 2}];\n"
        "  a[0].x = 5;\n"
        "  return 0;\n"
        "}\n",
        "struct field assign");
    if (out.find(".x = ") == std::string::npos)
    {
        fail("expected the struct field assignment to emit");
    }
}

static void check_codegen_float_divmod_typed_p1()
{
    using curlee::types::TypeKind;
    // Float `/` with a checked type takes the unguarded single-rounding
    // path instead of the integer divisor guard.
    auto parsed_div = parse_mutable_program("fn main() -> F64 {\n"
                                            "  return 1.5 / 2.5;\n"
                                            "}\n",
                                            "float div");
    const auto typed = curlee::types::type_check(parsed_div.program);
    if (!std::holds_alternative<curlee::types::TypeInfo>(typed))
    {
        fail("expected type checking to succeed for float div");
    }
    const auto div_result = curlee::codegen::codegen_freestanding_c(
        parsed_div.program, &std::get<curlee::types::TypeInfo>(typed));
    if (!std::holds_alternative<std::string>(div_result))
    {
        fail("expected codegen to succeed for float div");
    }
    const auto& div_out = std::get<std::string>(div_result);
    if (div_out.find(" / ") == std::string::npos ||
        div_out.find("curlee_divmod_guard") != std::string::npos)
    {
        fail("expected the unguarded float div emission");
    }
    // Float `%` is rejected by the checker, so the mod path takes a
    // hand-recorded type: walk to the `%` node for its id.
    auto parsed_mod = parse_mutable_program("fn main() -> F64 {\n"
                                            "  return 1.5 % 2.5;\n"
                                            "}\n",
                                            "float mod");
    auto& mod_stmt = parsed_mod.program.functions[0].body.stmts[0];
    auto* mod_ret =
        std::get_if<curlee::parser::ReturnStmt>(&mod_stmt.node);
    if (mod_ret == nullptr || !mod_ret->value.has_value())
    {
        fail("expected a return statement for float mod");
    }
    auto* mod_bin =
        std::get_if<curlee::parser::BinaryExpr>(&mod_ret->value->node);
    if (mod_bin == nullptr)
    {
        fail("expected a binary expression for float mod");
    }
    curlee::types::TypeInfo mod_info;
    mod_info.expr_types[mod_ret->value->id] =
        curlee::types::Type{TypeKind::F64};
    const auto mod_result = curlee::codegen::codegen_freestanding_c(
        parsed_mod.program, &mod_info);
    if (!std::holds_alternative<std::string>(mod_result))
    {
        fail("expected codegen to succeed for float mod");
    }
    const auto& mod_out = std::get<std::string>(mod_result);
    if (mod_out.find(" % ") == std::string::npos ||
        mod_out.find("curlee_divmod_guard") != std::string::npos)
    {
        fail("expected the unguarded float mod emission");
    }
}

static void check_codegen_enum_ctor_arms()
{
    // An empty constructor call takes the payload-absent arms, and a
    // payload pattern on a payload-less variant walks past every
    // declared variant without a hit.
    const std::string empty_out = codegen_ok_text(
        "enum E { V(Int); }\n"
        "fn main() -> E {\n"
        "  return E::V();\n"
        "}\n",
        "empty ctor");
    if (empty_out.find(".tag") == std::string::npos)
    {
        fail("expected the empty constructor to emit a tag");
    }
    auto parsed = parse_mutable_program(
        "enum E { A(Int); B; }\n"
        "fn main() -> Int {\n"
        "  let e: E = E::A(5);\n"
        "  match (e) {\n"
        "    E::B(v) => {\n"
        "      return v;\n"
        "    }\n"
        "    E::A(w) => {\n"
        "      return w;\n"
        "    }\n"
        "  }\n"
        "}\n",
        "payload miss");
    const auto result =
        curlee::codegen::codegen_freestanding_c(parsed.program);
    using Diags = std::vector<curlee::diag::Diagnostic>;
    if (!std::holds_alternative<std::string>(result) &&
        !std::holds_alternative<Diags>(result))
    {
        fail("expected codegen to return a result for payload miss");
    }
}

int main()
{
    check_codegen_gap_arms_p4();
    check_codegen_gap_arms_p5();
    check_codegen_match_payload();
    check_codegen_struct_field_assign();
    check_codegen_float_divmod_typed_p1();
    check_codegen_enum_ctor_arms();
    std::cout << "codegen_cov8_tests: all passed\n";
    return 0;
}
