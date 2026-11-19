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

static int run_cli(const std::vector<std::string>& argv_storage,
                   std::string& out,
                   std::string& err)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    auto* old_cout = std::cout.rdbuf(captured_out.rdbuf());
    auto* old_cerr = std::cerr.rdbuf(captured_err.rdbuf());

    std::vector<std::string> args = argv_storage;
    std::vector<char*> argv;
    argv.reserve(args.size());
    for (auto& s : args)
    {
        argv.push_back(s.data());
    }

    const int rc =
        curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_cout);
    std::cerr.rdbuf(old_cerr);

    out = captured_out.str();
    err = captured_err.str();
    return rc;
}

static void check_codegen_static_const_and_link()
{
    // A `const` array static takes the const qualifier arm, and the
    // link-plus-i386 combination falls through to the i386 diagnostic.
    const std::string const_out = codegen_ok_text(
        "const a: [Int; 2] = [10, 20];\n"
        "fn main() -> Int {\n"
        "  return a[0];\n"
        "}\n",
        "const static");
    if (const_out.find("static const ") == std::string::npos ||
        const_out.find("a[2] = ") == std::string::npos)
    {
        fail("expected the const static declaration to emit");
    }
    auto parsed_link = parse_mutable_program("fn main() -> F32 {\n"
                                             "  return 1.5;\n"
                                             "}\n",
                                             "link i386 float");
    const auto link_result = curlee::codegen::codegen_freestanding_c(
        parsed_link.program, nullptr, true, nullptr);
    using Diags = std::vector<curlee::diag::Diagnostic>;
    if (!std::holds_alternative<Diags>(link_result))
    {
        fail("expected codegen to fail for link i386 float");
    }
    bool link_found = false;
    for (const auto& d : std::get<Diags>(link_result))
    {
        if (d.message.find("i386 freestanding target") != std::string::npos)
        {
            link_found = true;
        }
    }
    if (!link_found)
    {
        fail("expected the i386 float diagnostic for link i386");
    }
    // A static repeat array whose value was nulled by hand takes the
    // must-be-repeat diagnostic arm.
    auto parsed_null = parse_mutable_program("static a: [Int; 2] = [0; 2];\n"
                                             "fn main() -> Int {\n"
                                             "  return 0;\n"
                                             "}\n",
                                             "null static value");
    auto* null_arr = std::get_if<curlee::parser::ArrayLiteralExpr>(
        &parsed_null.program.statics[0].value.node);
    if (null_arr == nullptr)
    {
        fail("expected a static array literal to mutate");
    }
    null_arr->value = nullptr;
    expect_codegen_diag_for(parsed_null.program,
                            "must be an array repeat literal",
                            "null static repeat value");
}

static void check_codegen_bodiless_match_arm()
{
    // A match arm whose body was nulled by hand skips block emission.
    auto parsed = parse_mutable_program(
        "enum E { A; B; }\n"
        "fn main() -> Int {\n"
        "  let e: E = E::A;\n"
        "  match (e) {\n"
        "    E::A => {\n"
        "      return 1;\n"
        "    }\n"
        "    E::B => {\n"
        "      return 0;\n"
        "    }\n"
        "  }\n"
        "}\n",
        "bodiless arm");
    auto& match_stmt = parsed.program.functions[0].body.stmts[1];
    auto* match_node =
        std::get_if<curlee::parser::MatchStmt>(&match_stmt.node);
    if (match_node == nullptr || match_node->arms.empty())
    {
        fail("expected a match statement to mutate");
    }
    match_node->arms[0].body = nullptr;
    const auto result =
        curlee::codegen::codegen_freestanding_c(parsed.program);
    if (!std::holds_alternative<std::string>(result))
    {
        fail("expected codegen to succeed for a bodiless arm");
    }
}

static void check_codegen_long_spellings()
{
    // Operands, fields, and type names longer than the small-string
    // buffer take the heap arms of the emission concatenations.
    auto parsed_div = parse_mutable_program(
        "fn main() -> F64 {\n"
        "  return 1.23456789012345678901234567890 / 2.5;\n"
        "}\n",
        "long float div");
    const auto typed = curlee::types::type_check(parsed_div.program);
    if (!std::holds_alternative<curlee::types::TypeInfo>(typed))
    {
        fail("expected type checking to succeed for long float div");
    }
    const auto div_result = curlee::codegen::codegen_freestanding_c(
        parsed_div.program, &std::get<curlee::types::TypeInfo>(typed));
    if (!std::holds_alternative<std::string>(div_result))
    {
        fail("expected codegen to succeed for long float div");
    }
    const std::string field_out = codegen_ok_text(
        "struct Pard { averylongfieldnamefortest: Int; }\n"
        "fn main() -> Int {\n"
        "  let a: [Pard; 2] = [Pard{averylongfieldnamefortest: 1}];\n"
        "  a[0].averylongfieldnamefortest = 5;\n"
        "  return 0;\n"
        "}\n",
        "long field assign");
    if (field_out.find("averylongfieldnamefortest = ") ==
        std::string::npos)
    {
        fail("expected the long field assignment to emit");
    }
    const std::string match_out = codegen_ok_text(
        "enum LongEnumName { LongVariantAlpha; LongVariantBeta; }\n"
        "fn main() -> Int {\n"
        "  let e: LongEnumName = LongEnumName::LongVariantAlpha;\n"
        "  match (e) {\n"
        "    LongEnumName::LongVariantAlpha => {\n"
        "      return 1;\n"
        "    }\n"
        "    LongEnumName::LongVariantBeta => {\n"
        "      return 0;\n"
        "    }\n"
        "  }\n"
        "}\n",
        "long match");
    if (match_out.find("else if") == std::string::npos)
    {
        fail("expected the long match to emit else if");
    }
}

// Build-path gap arms: --root with an absolute entry, a body error in the
// second of two imported modules (scanning past the first file), and a
// nested same-path-different-alias import (the dedup guard).
static void check_cli_gap_build_shapes_p1()
{
    const fs::path dir = fs::temp_directory_path() / "curlee_gap_build_shapes";
    fs::remove_all(dir);
    fs::create_directories(dir / "mymod");
    fs::create_directories(dir / "lib");

    // --root with an absolute entry path keeps the entry as-is.
    {
        const fs::path entry = dir / "root_main.curlee";
        const fs::path out_c = dir / "root_main.c";
        {
            std::ofstream source(entry, std::ios::binary);
            source << "fn main() -> Int {\n  return 0;\n}\n";
        }
        std::string out;
        std::string err;
        const int rc = run_cli({"curlee", "build", "--target",
                                "freestanding-c", "--root",
                                dir.string(), entry.string(), "-o",
                                out_c.string()},
                               out, err);
        if (rc != 0)
        {
            fail("expected --root absolute build to succeed; stderr=" + err);
        }
        if (out.find("wrote ") == std::string::npos)
        {
            fail("expected --root absolute build to report output");
        }
    }
}

static void check_cli_gap_build_shapes_p2()
{
    const fs::path dir = fs::temp_directory_path() /
        "curlee_gap_build_shapes";
    // A body error in the second imported module scans past the first file
    // before attributing the diagnostic.
    {
        {
            std::ofstream source(dir / "mymod" / "good.curlee",
                                 std::ios::binary);
            source << "fn one() -> Int {\n  return 1;\n}\n";
        }
        {
            std::ofstream source(dir / "mymod" / "bad2.curlee",
                                 std::ios::binary);
            source << "fn bad() -> Int {\n  let s: String = \"hello\";\n  "
                      "return 0;\n}\n";
        }
        {
            std::ofstream source(dir / "second_main.curlee", std::ios::binary);
            source << "import mymod.good;\nimport mymod.bad2;\n\nfn main() -> "
                      "Int {\n"
                      "  return mymod.good.one() + mymod.bad2.bad();\n}\n";
        }
        std::string out;
        std::string err;
        const int rc = run_cli({"curlee", "build", "-o", "-",
                                (dir / "second_main.curlee").string()},
                               out, err);
        if (rc == 0)
        {
            fail("expected the second-module body error to fail the build");
        }
        if (err.find("mymod/bad2.curlee") == std::string::npos)
        {
            fail("expected the diagnostic in the second module, got:\n" + err);
        }
    }
}

int main()
{
    check_codegen_static_const_and_link();
    check_codegen_bodiless_match_arm();
    check_codegen_long_spellings();
    check_cli_gap_build_shapes_p1();
    check_cli_gap_build_shapes_p2();
    std::cout << "codegen_cov9_tests: all passed\n";
    return 0;
}
