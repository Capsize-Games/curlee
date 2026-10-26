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

// Gap arms split out of check_codegen_helper_units: extra
// detail-helper and null-TypeInfo branches.
static void check_codegen_helper_unit_gaps_p1()
{
    using curlee::codegen::codegen_detail::c_type_for_core;
    using curlee::codegen::codegen_detail::find_main;
    using curlee::codegen::codegen_detail::index_base_name;
    using curlee::codegen::codegen_detail::is_float_divmod;
    using curlee::types::TypeKind;
    // Recorded float types report float division; missing ids do not.
    curlee::types::TypeInfo float_info;
    float_info.expr_types[7] = curlee::types::Type{TypeKind::F64};
    float_info.expr_types[9] = curlee::types::Type{TypeKind::Int};
    if (!is_float_divmod(&float_info, 7))
    {
        fail("expected recorded F64 to report float division");
    }
    if (is_float_divmod(&float_info, 9))
    {
        fail("expected recorded Int to report non-float division");
    }
    if (is_float_divmod(&float_info, 11))
    {
        fail("expected missing id to report non-float division");
    }
    // A program with main reports it.
    auto with_main = parse_mutable_program("fn main() -> Int {\n"
                                           "  return 0;\n"
                                           "}\n",
                                           "find_main");
    if (find_main(with_main.program) == nullptr ||
        find_main(with_main.program)->name != "main")
    {
        fail("expected to find main in a program defining it");
    }
    // Plain (non-grouped) names resolve directly.
    curlee::parser::Expr plain;
    plain.id = 2;
    plain.node = curlee::parser::NameExpr{.name = "arr"};
    if (index_base_name(plain) != "arr")
    {
        fail("expected plain base to resolve to 'arr'");
    }
    // Core type mapping covers the phys element kinds.
    if (c_type_for_core("Int") != std::optional<std::string_view>{"int64_t"})
    {
        fail("expected Int to map to int64_t");
    }
    if (c_type_for_core("Bogus").has_value())
    {
        fail("expected unknown core types to map to nothing");
    }
}

static void check_codegen_helper_unit_gaps_p2()
{
    using curlee::codegen::codegen_detail::c_type_for_phys_element;
    using curlee::codegen::codegen_detail::escape_c_string;
    using curlee::codegen::codegen_detail::narrowing_bound_literal;
    using curlee::types::TypeKind;
    if (c_type_for_phys_element("U8") != "uint8_t" ||
        c_type_for_phys_element("U16") != "uint16_t" ||
        c_type_for_phys_element("U32") != "uint32_t")
    {
        fail("expected U8/U16/U32 phys element mapping");
    }
    if (narrowing_bound_literal(curlee::types::TypeKind::U8) != "256")
    {
        fail("expected U8 bound literal 256");
    }
    // Escaping leaves plain text untouched.
    if (escape_c_string("abc") != "abc")
    {
        fail("expected plain text to escape unchanged");
    }
}

// Array-length guards: the parser caps length lexemes, so rewrite the
// stored length by hand to probe the lowering's own validation.
static void check_codegen_array_len_guards()
{
    {
        auto parsed = parse_mutable_program("static a: [Int; 2] = [1; 1];\n"
                                         "fn main() -> Int {\n"
                                         "  return 0;\n"
                                         "}\n",
                                         "oversized static length");
        parsed.program.statics[0].type.array_len = "99999999999999999999";
        expect_codegen_diag_for(parsed.program, "invalid length",
                                "oversized static repeat length");
    }
    {
        auto parsed = parse_mutable_program("fn main() -> Int {\n"
                                         "  let a: [Int; 2] = [1; 1];\n"
                                         "  return 0;\n"
                                         "}\n",
                                         "oversized let length");
        auto& stmt = parsed.program.functions[0].body.stmts[0];
        auto* let_stmt = std::get_if<curlee::parser::LetStmt>(&stmt.node);
        if (let_stmt == nullptr)
        {
            fail("expected a let statement to mutate");
        }
        let_stmt->type.array_len = "99999999999999999999";
        expect_codegen_diag_for(parsed.program, "invalid length",
                                "oversized let repeat length");
    }
    {
        auto parsed = parse_mutable_program("fn f(a: &[Int; 2]) -> Int {\n"
                                         "  return 0;\n"
                                         "}\n"
                                         "fn main() -> Int {\n"
                                         "  return 0;\n"
                                         "}\n",
                                         "oversized ref-array length");
        parsed.program.functions[0].params[0].type.array_len =
            "99999999999999999999";
        expect_codegen_diag_for(parsed.program, "invalid length",
                                "oversized ref-array length");
    }
    expect_codegen_contains("fn f(p: Phys) -> Int {\n"
                            "  return 0;\n"
                            "}\n"
                            "fn main() -> Int {\n"
                            "  return 0;\n"
                            "}\n",
                            "curlee_f(", "bare Phys parameter");
}

// Operator guards: the parser only produces the handled operator set, so
// an unlisted operator is rewritten by hand to probe the default arms.
static void check_codegen_operator_guards_p1()
{
    {
        auto parsed = parse_mutable_program("fn main() -> Int {\n"
                                         "  return 1 + 2;\n"
                                         "}\n",
                                         "binary default");
        auto& stmt = parsed.program.functions[0].body.stmts[0];
        auto* ret = std::get_if<curlee::parser::ReturnStmt>(&stmt.node);
        if (ret == nullptr || !ret->value.has_value())
        {
            fail("expected a return statement to mutate");
        }
        auto* binary =
            std::get_if<curlee::parser::BinaryExpr>(&ret->value->node);
        if (binary == nullptr)
        {
            fail("expected a binary expression to mutate");
        }
        binary->op = curlee::lexer::TokenKind::Comma;
        const auto result =
            curlee::codegen::codegen_freestanding_c(parsed.program);
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                result))
        {
            fail("expected codegen to fail for unknown binary operator");
        }
    }
}

static void check_codegen_operator_guards_p2()
{
    {
        auto parsed = parse_mutable_program("fn main() -> Int {\n"
                                         "  return -1;\n"
                                         "}\n",
                                         "unary default");
        auto& stmt = parsed.program.functions[0].body.stmts[0];
        auto* ret = std::get_if<curlee::parser::ReturnStmt>(&stmt.node);
        if (ret == nullptr || !ret->value.has_value())
        {
            fail("expected a return statement to mutate");
        }
        auto* unary =
            std::get_if<curlee::parser::UnaryExpr>(&ret->value->node);
        if (unary == nullptr)
        {
            fail("expected a unary expression to mutate");
        }
        unary->op = curlee::lexer::TokenKind::Plus;
        const auto result =
            curlee::codegen::codegen_freestanding_c(parsed.program);
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                result))
        {
            fail("expected codegen to fail for unknown unary operator");
        }
    }
}

int main()
{
    check_codegen_helper_unit_gaps_p1();
    check_codegen_helper_unit_gaps_p2();
    check_codegen_array_len_guards();
    check_codegen_operator_guards_p1();
    check_codegen_operator_guards_p2();
    std::cout << "codegen_cov2_tests: all passed\n";
    return 0;
}
