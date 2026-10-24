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
#include <vector>

namespace fs = std::filesystem;

[[noreturn]] static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static std::string slurp(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
    {
        fail("failed to open file: " + path.string());
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

static int run_cli(const std::vector<std::string>& argv_storage, std::string& out,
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

    const int rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_cout);
    std::cerr.rdbuf(old_cerr);

    out = captured_out.str();
    err = captured_err.str();
    return rc;
}

// Positive fixtures: `curlee build` must succeed and emit C that exactly
// matches the golden `.expected` file.
static void run_positive_case(const fs::path& fixture, const fs::path& expected)
{
    std::string out;
    std::string err;
    const int rc = run_cli({"curlee", "build", "-o", "-", fixture.string()}, out, err);

    if (rc != 0)
    {
        fail("build failed for " + fixture.string() + ":\n" + err);
    }

    const std::string expected_out = slurp(expected);
    if (out != expected_out)
    {
        std::cerr << "GOLDEN MISMATCH: " << fixture.filename().string() << "\n";
        std::cerr << "--- expected ---\n" << expected_out;
        std::cerr << "--- got ---\n" << out;
        std::exit(1);
    }
}

// Positive define fixture (issue #296): `curlee build --define NAME=VALUE ...`
// must succeed and emit C that exactly matches the golden `.expected` file.
static void run_positive_define_case(const fs::path& fixture, const fs::path& expected,
                                     const std::vector<std::string>& defines)
{
    std::vector<std::string> argv = {"curlee", "build", "-o", "-"};
    for (const auto& d : defines)
    {
        argv.push_back("--define");
        argv.push_back(d);
    }
    argv.push_back(fixture.string());

    std::string out;
    std::string err;
    const int rc = run_cli(argv, out, err);

    if (rc != 0)
    {
        fail("build --define failed for " + fixture.string() + ":\n" + err);
    }

    const std::string expected_out = slurp(expected);
    if (out != expected_out)
    {
        std::cerr << "GOLDEN MISMATCH: " << fixture.filename().string() << "\n";
        std::cerr << "--- expected ---\n" << expected_out;
        std::cerr << "--- got ---\n" << out;
        std::exit(1);
    }
}

// Error fixtures: `curlee build` must fail (verification gate or hosted
// builtin rejection) with the expected diagnostic in stderr.
static void run_negative_case(const fs::path& fixture, const std::string& expected_diag)
{
    std::string out;
    std::string err;
    const int rc = run_cli({"curlee", "build", "-o", "-", fixture.string()}, out, err);

    if (rc == 0)
    {
        fail("expected build to fail for " + fixture.string());
    }
    if (out.find("curlee_") != std::string::npos)
    {
        fail("expected no C output for failing fixture " + fixture.string());
    }
    if (err.find(expected_diag) == std::string::npos)
    {
        fail("expected stderr to contain '" + expected_diag + "' for " +
             fixture.string() + ":\n" + err);
    }
}

static void check_large_integer_array_literal()
{
    const fs::path fixture = fs::temp_directory_path() /
        ("curlee_issue65_" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()) + ".curlee");
    {
        std::ofstream source(fixture, std::ios::binary);
        if (!source)
        {
            fail("failed to create large integer array regression source");
        }
        source << "fn main() -> Int {\n  let values: [Int; 8192] = [";
        for (std::size_t i = 0; i < 8192; ++i)
        {
            if (i != 0)
            {
                source << ',';
            }
            source << i;
        }
        source << "];\n  return values[8191];\n}\n";
    }

    std::string out;
    std::string err;
    const int rc = run_cli({"curlee", "run", "--fuel", "100000000",
                            fixture.string()}, out, err);
    std::error_code ignored;
    fs::remove(fixture, ignored);
    if (rc != 0 || out.find("result 8191") == std::string::npos)
    {
        fail("8,192-element integer literal must run without bytecode branch "
             "wraparound; output:\n" + out + err);
    }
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

static void expect_codegen_diag(std::string src, const std::string& needle,
                                const char* what)
{
    auto program = parse_for_codegen(src, what);
    const auto result = curlee::codegen::codegen_freestanding_c(program);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(result))
    {
        fail(std::string("expected codegen to fail for ") + what);
    }
    const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(result);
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
    fail(std::string("missing codegen diagnostic '") + needle + "' for " + what +
         ":\n" + messages);
}

static std::string codegen_ok_text(std::string src, const char* what)
{
    auto program = parse_for_codegen(src, what);
    const auto result = curlee::codegen::codegen_freestanding_c(program);
    if (!std::holds_alternative<std::string>(result))
    {
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(result);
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

static void expect_codegen_contains(const std::string& src, const std::string& needle,
                                    const char* what)
{
    const std::string out = codegen_ok_text(src, what);
    if (out.find(needle) == std::string::npos)
    {
        fail(std::string("codegen output for ") + what + " lacks '" + needle +
             "':\n" + out);
    }
}

static void check_codegen_run_guards()
{
    expect_codegen_diag("fn print(x: Int) -> Unit {\n"
                        "  return;\n"
                        "}\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "cannot declare builtin function 'print'", "builtin fn decl");
    expect_codegen_diag("ghost fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "ghost function cannot be 'main'", "ghost main");
    expect_codegen_diag("fn foo() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "no entry function 'main' found", "missing main");
    expect_codegen_diag("struct A { x: A; }\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "cannot emit recursive nominal type 'A'", "recursive struct");
    expect_codegen_diag("fn main() -> Foo {\n"
                        "  return 0;\n"
                        "}\n",
                        "return type of function 'main'", "bad return type");
    expect_codegen_diag("fn main(x: Foo) -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "parameter 'x' of function 'main'", "bad param type");
    expect_codegen_diag("fn f(x: [U8; 2]) -> Int {\n"
                        "  return 0;\n"
                        "}\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "type 'U8' is not supported in freestanding target",
                        "array param");
    expect_codegen_diag("struct S { a: [U8; 2]; }\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "array types are only supported as freestanding local 'let' bindings",
                        "array struct field");
    expect_codegen_diag("struct S { c: cap phys.mem; }\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "capabilities have no runtime value", "capability field");
}

static void check_codegen_static_guards()
{
    expect_codegen_diag("static x: Foo = 0;\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "type 'Foo' is not supported in freestanding target",
                        "unsupported static type");
    expect_codegen_diag("static a: [Int; 2] = [nosuch(), 1];\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad static list element");
    expect_codegen_diag("static a: [U8; 2] = b;\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "initializer must be an array repeat literal",
                        "non-repeat static array");
    expect_codegen_diag("static a: [U8; 2] = [nosuch(); 2];\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad static repeat value");
    expect_codegen_diag("static a: [U8; 0] = [1; 0];\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "invalid length '0'", "zero-length static array");
    expect_codegen_diag("static x: Int = nosuch();\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad static value");
    expect_codegen_diag("static a: [U8; 2] = ingest(\"f\");\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "ingest initializer was not resolved", "unresolved ingest static");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  let a: [Int; 2] = [1, 2];\n"
                        "  a[nosuch()] = 1;\n"
                        "  return 0;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad index assignment");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  let x: Int = 0;\n"
                        "  x.write(1);\n"
                        "  return 0;\n"
                        "}\n",
                        "Phys", "non-phys write base");
    expect_codegen_diag("enum E { V(Int); }\n"
                        "fn main() -> E {\n"
                        "  return E::V(nosuch());\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad ctor payload");
    expect_codegen_diag("enum E { A; B; }\n"
                        "fn main() -> E {\n"
                        "  return E::A(1);\n"
                        "}\n",
                        "no storable C representation", "payload-less ctor with arg");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  return f32(nosuch());\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad f32 argument");
    expect_codegen_diag("enum E { A; B; }\n"
                        "fn main() -> Int {\n"
                        "  let e: E = E::A;\n"
                        "  return variant_unwrap(e, Nope::A);\n"
                        "}\n",
                        "requires a payload-bearing variant", "unwrap unknown enum");
    // An enum that carries its own type as a payload cannot be ordered.
    expect_codegen_diag("enum E { V(E); }\n"
                        "fn main() -> E {\n"
                        "  return E::V(E::A);\n"
                        "}\n",
                        "cannot emit recursive nominal type 'E'", "recursive enum");
}

static void check_codegen_terminators()
{
    // Every shape that falls off the end still gets the trailing return.
    expect_codegen_contains("fn main() -> Int {\n"
                            "}\n",
                            "return 0;", "empty body");
    expect_codegen_contains("fn main() -> Int {\n"
                            "  let x: Int = 0;\n"
                            "  match (x) {\n"
                            "  }\n"
                            "}\n",
                            "return 0;", "empty match");
    expect_codegen_contains("enum E { A; B; }\n"
                            "fn main() -> Int {\n"
                            "  let e: E = E::A;\n"
                            "  match (e) {\n"
                            "    E::A => {\n"
                            "    }\n"
                            "    E::B => {\n"
                            "      return 1;\n"
                            "    }\n"
                            "  }\n"
                            "}\n",
                            "return 0;", "non-terminating arm");
    expect_codegen_contains("fn main() -> Int {\n"
                            "  let i: Int = 0;\n"
                            "  while (i < 10) {\n"
                            "    i = i + 1;\n"
                            "  }\n"
                            "}\n",
                            "return 0;", "while tail");
    {
        // Linking on x86-64 rejects floats: the kernel runs with -mno-sse.
        const std::string link_src = "fn main() -> F64 {\n"
                                     "  return 1.5;\n"
                                     "}\n";
        auto program = parse_for_codegen(link_src, "float link");
        const auto result = curlee::codegen::codegen_freestanding_c(
            program, nullptr, false, true);
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(result))
        {
            fail("expected codegen to fail for float link");
        }
        bool found = false;
        for (const auto& d : std::get<std::vector<curlee::diag::Diagnostic>>(result))
        {
            if (d.message.find("not supported by curlee build --link") !=
                std::string::npos)
            {
                found = true;
            }
        }
        if (!found)
        {
            fail("expected link-target float diagnostic from codegen");
        }
    }
    expect_codegen_contains("fn main() -> Int {\n"
                            "  {\n"
                            "    return 1;\n"
                            "  }\n"
                            "}\n",
                            "return 1;", "bare block tail");
    expect_codegen_contains("fn main() -> Int {\n"
                            "  unsafe {\n"
                            "    return 1;\n"
                            "  }\n"
                            "}\n",
                            "return 1;", "unsafe tail");
    expect_codegen_contains("fn main() {\n"
                            "  return;\n"
                            "}\n",
                            "void", "typeless function");
    // A port write in an index assignment also triggers the prologue.
    expect_codegen_contains("fn main(pm: cap phys.mem) -> Int {\n"
                            "  unsafe {\n"
                            "    let a: [U8; 2] = [0; 2];\n"
                            "    a[0] = port_inb(0x3FD);\n"
                            "  }\n"
                            "  return 0;\n"
                            "}\n",
                            "curlee_port_inb", "port index assignment");
    // A literal Phys base reads through the literal address.
    expect_codegen_contains("fn main() -> Int {\n"
                            "  return phys<U32>(0x1000).read();\n"
                            "}\n",
                            "0x1000", "literal phys base");
    // A failing port value still reports the call underneath.
    expect_codegen_diag("fn main(pm: cap phys.mem) -> Int {\n"
                        "  unsafe {\n"
                        "    port_outb(0x3FD, nosuch());\n"
                        "  }\n"
                        "  return 0;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad port value");
    // A capability static has no C type: the void check fires.
    expect_codegen_diag("static x: cap phys.mem = 0;\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "type 'phys.mem' is not supported in freestanding target",
                        "capability static");
    {
        // f32()/f64() conversions also reject on a link target.
        const std::string conv_src = "fn main() -> Int {\n"
                                     "  return f32(1);\n"
                                     "}\n";
        auto program = parse_for_codegen(conv_src, "f32 link");
        const auto result = curlee::codegen::codegen_freestanding_c(
            program, nullptr, false, true);
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(result))
        {
            fail("expected codegen to fail for f32 link");
        }
        bool found = false;
        for (const auto& d : std::get<std::vector<curlee::diag::Diagnostic>>(result))
        {
            if (d.message.find("not supported by curlee build --link") !=
                std::string::npos)
            {
                found = true;
            }
        }
        if (!found)
        {
            fail("expected link-target f32 diagnostic from codegen");
        }
    }
}

static void check_codegen_param_walker_guards()
{
    // A program with an extern declaration and a ghost function emits the
    // extern call and erases the ghost function.
    expect_codegen_contains("extern fn putc(c: Int) -> Unit;\n"
                            "ghost fn idn(x: Int) -> Int {\n"
                            "  return x;\n"
                            "}\n"
                            "fn main() -> Int {\n"
                            "  putc(65);\n"
                            "  return 0;\n"
                            "}\n",
                            "putc(65)", "extern call");
    // If-without-else needs the conservative trailing return.
    expect_codegen_contains("fn main() -> Int {\n"
                            "  if (true) {\n"
                            "    return 1;\n"
                            "  }\n"
                            "}\n",
                            "return 0;", "trailing return");
    // A ghost let in the body is erased from the C output.
    expect_codegen_contains("fn main() -> Int {\n"
                            "  ghost let g = 1;\n"
                            "  return 0;\n"
                            "}\n",
                            "curlee_main", "ghost let body");
}

static void check_codegen_let_array_guards()
{
    expect_codegen_diag("fn main() -> Int {\n"
                        "  let a: [Int; 2] = b;\n"
                        "  return 0;\n"
                        "}\n",
                        "initializer must be an array repeat literal", "non-repeat array let");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  let a: [U8; 0] = [1; 0];\n"
                        "  return 0;\n"
                        "}\n",
                        "invalid length '0'", "zero-length array let");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  let a: [U8; 5000] = [1; 5000];\n"
                        "  return 0;\n"
                        "}\n",
                        "invalid length '5000'", "oversized array let");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  let a: [Int; 2] = [nosuch(), 1];\n"
                        "  return 0;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad list element");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  let x: Foo = 0;\n"
                        "  return 0;\n"
                        "}\n",
                        "type 'Foo' is not supported in freestanding target",
                        "unsupported local type");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  let a: [Int; 2] = [nosuch(); 2];\n"
                        "  return 0;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad repeat value");
    expect_codegen_diag("fn main() -> Unit {\n"
                        "  return 0;\n"
                        "}\n",
                        "cannot return a value from a function whose return type lowers to void",
                        "return in void fn");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  let x: Int = 0;\n"
                        "  x = nosuch();\n"
                        "  return x;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad assign value");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  let x: Int = nosuch();\n"
                        "  return x;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad let value");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  if (nosuch()) {\n"
                        "    return 1;\n"
                        "  }\n"
                        "  return 0;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad if condition");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  while (nosuch()) {\n"
                        "    return 1;\n"
                        "  }\n"
                        "  return 0;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad while condition");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  return nosuch();\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad return value");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  nosuch();\n"
                        "  return 0;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad expr statement");
    expect_codegen_diag("enum E { A; B; }\n"
                        "fn main() -> Int {\n"
                        "  let e: E = E::A;\n"
                        "  match (nosuch()) {\n"
                        "    E::A => {\n"
                        "      return 1;\n"
                        "    }\n"
                        "    E::B => {\n"
                        "      return 0;\n"
                        "    }\n"
                        "  }\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad match scrutinee");
}

static void check_codegen_expr_errors()
{
    expect_codegen_diag("fn main() -> F64 {\n"
                        "  return 1e400;\n"
                        "}\n",
                        "not a finite F64 value", "non-finite F64");
    {
        // F32 finiteness needs the contextual type: type-check first.
        const std::string f32_src = "fn main() -> F32 {\n"
                                    "  return 1e40;\n"
                                    "}\n";
        auto program = parse_for_codegen(f32_src, "non-finite F32");
        const auto typed = curlee::types::type_check(program);
        if (!std::holds_alternative<curlee::types::TypeInfo>(typed))
        {
            std::string messages;
            for (const auto& d :
                 std::get<std::vector<curlee::diag::Diagnostic>>(typed))
            {
                messages += d.message + "\n";
            }
            fail(std::string("expected type checking to succeed for non-finite F32 "
                             "literal:\n") +
                 messages);
        }
        const auto result = curlee::codegen::codegen_freestanding_c(
            program, &std::get<curlee::types::TypeInfo>(typed));
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(result))
        {
            fail("expected codegen to fail for non-finite F32 literal");
        }
        bool found = false;
        for (const auto& d : std::get<std::vector<curlee::diag::Diagnostic>>(result))
        {
            if (d.message.find("not a finite F32 value") != std::string::npos)
            {
                found = true;
            }
        }
        if (!found)
        {
            fail("expected F32 finiteness diagnostic from codegen");
        }
    }
    expect_codegen_contains("fn main() -> Int {\n"
                            "  let a: Int = 3;\n"
                            "  let b: Int = 4;\n"
                            "  if (a <= b) {\n"
                            "    return 1;\n"
                            "  }\n"
                            "  return 0;\n"
                            "}\n",
                            "<=", "less-equal emission");
    expect_codegen_contains("fn main() -> Int {\n"
                            "  let a: Int = 3;\n"
                            "  let b: Int = 4;\n"
                            "  if (a >= b) {\n"
                            "    return 1;\n"
                            "  }\n"
                            "  return 0;\n"
                            "}\n",
                            ">=", "greater-equal emission");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  return nosuch() + 1;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad binary lhs");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  return 1 + nosuch();\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad binary rhs");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  return nosuch().x;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad member base");
    expect_codegen_contains("enum E { V(Int); }\n"
                            "fn main() -> E {\n"
                            "  return E::V;\n"
                            "}\n",
                            ".payload.V", "bare payload variant");
    expect_codegen_diag("enum E { A; }\n"
                        "fn main() -> E {\n"
                        "  return Nope::A();\n"
                        "}\n",
                        "unknown enum 'Nope'", "unknown enum ctor");
    expect_codegen_diag("struct P { a: Int; }\n"
                        "fn main() -> P {\n"
                        "  return Q { a: 1 };\n"
                        "}\n",
                        "unknown struct 'Q'", "unknown struct literal");
    expect_codegen_diag("struct P { a: Int; b: Int; }\n"
                        "fn main() -> P {\n"
                        "  return P { a: 1 };\n"
                        "}\n",
                        "missing field 'b'", "missing struct field");
    expect_codegen_diag("struct P { a: Int; b: Int; }\n"
                        "fn main() -> P {\n"
                        "  return P { a: 1, b: nosuch() };\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad struct field");
}

static void check_codegen_call_errors()
{
    expect_codegen_diag("fn main() -> Int {\n"
                        "  return f32(1, 2);\n"
                        "}\n",
                        "expects exactly one argument", "f32 arity");
    expect_codegen_diag("enum E { A; B; }\n"
                        "fn main() -> Int {\n"
                        "  let e: E = E::A;\n"
                        "  if (variant_is(e)) {\n"
                        "    return 1;\n"
                        "  }\n"
                        "  return 0;\n"
                        "}\n",
                        "expects exactly 2 arguments", "variant_is arity");
    expect_codegen_diag("enum E { A; B; }\n"
                        "fn main() -> Int {\n"
                        "  let e: E = E::A;\n"
                        "  if (variant_is(e, 1)) {\n"
                        "    return 1;\n"
                        "  }\n"
                        "  return 0;\n"
                        "}\n",
                        "expects second argument Enum::Variant", "variant_is shape");
    expect_codegen_diag("enum E { A; B; }\n"
                        "fn main() -> Int {\n"
                        "  return variant_is(nosuch(), E::A);\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad variant_is scrutinee");
    expect_codegen_diag("enum E { A; B; }\n"
                        "fn main() -> Int {\n"
                        "  let e: E = E::A;\n"
                        "  return variant_unwrap(e);\n"
                        "}\n",
                        "expects exactly 2 arguments", "variant_unwrap arity");
    expect_codegen_diag("enum E { A; B; }\n"
                        "fn main() -> Int {\n"
                        "  let e: E = E::A;\n"
                        "  return variant_unwrap(e, 1);\n"
                        "}\n",
                        "expects second argument Enum::Variant", "variant_unwrap shape");
    expect_codegen_diag("enum E { A; B; }\n"
                        "fn main() -> Int {\n"
                        "  let e: E = E::A;\n"
                        "  return variant_unwrap(e, E::A);\n"
                        "}\n",
                        "requires a payload-bearing variant", "payload-less unwrap");
    expect_codegen_diag("enum E { V(Int); }\n"
                        "fn main() -> Int {\n"
                        "  let e: E = E::V(3);\n"
                        "  return variant_unwrap(nosuch(), E::V);\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad unwrap scrutinee");
    expect_codegen_diag("enum E { V(Int); }\n"
                        "fn main() -> Int {\n"
                        "  let e: E = E::V(1, 2);\n"
                        "  return 0;\n"
                        "}\n",
                        "accept at most one payload argument", "enum ctor arity");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  return python_ffi.call(1);\n"
                        "}\n",
                        "python_ffi", "python_ffi call");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  return foo().bar();\n"
                        "}\n",
                        "only name calls and module-qualified calls are supported", "chained call callee");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  return a.b.c();\n"
                        "}\n",
                        "unknown module qualifier", "module qualifier call");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  return nosuch();\n"
                        "}\n",
                        "unknown function 'nosuch'", "unknown call");
    expect_codegen_diag("ghost fn idn(x: Int) -> Int {\n"
                        "  return x;\n"
                        "}\n"
                        "fn main() -> Int {\n"
                        "  return idn(1);\n"
                        "}\n",
                        "cannot call ghost function", "ghost call");
    expect_codegen_diag("fn foo(x: Int) -> Int {\n"
                        "  return x;\n"
                        "}\n"
                        "fn main() -> Int {\n"
                        "  return foo(1, 2);\n"
                        "}\n",
                        "expects 1 argument(s)", "call arity");
    expect_codegen_diag("fn foo(p: Phys<U32>) -> Int {\n"
                        "  return 0;\n"
                        "}\n"
                        "fn main() -> Int {\n"
                        "  return foo(1);\n"
                        "}\n",
                        "Phys argument", "bad phys call arg");
    expect_codegen_diag("fn foo(p: Phys<U32>) -> Int {\n"
                        "  return 0;\n"
                        "}\n"
                        "fn main() -> Int {\n"
                        "  return foo(bar);\n"
                        "}\n",
                        "unknown Phys value", "unknown phys call arg");
    expect_codegen_diag("fn foo(x: Int) -> Int {\n"
                        "  return x;\n"
                        "}\n"
                        "fn main() -> Int {\n"
                        "  return foo(nosuch());\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad call argument");
    expect_codegen_contains("fn foo(p: Phys<U32>) -> Int {\n"
                            "  return 0;\n"
                            "}\n"
                            "fn main() -> Int {\n"
                            "  return foo(phys<U32>(0x1000));\n"
                            "}\n",
                            "uintptr_t", "phys literal call arg");
}

static void check_codegen_phys_errors()
{
    expect_codegen_contains("fn main(pm: cap phys.mem) -> U32 {\n"
                            "  unsafe {\n"
                            "    let fb: Phys<U32> = phys<U32>(0xFD00_0000);\n"
                            "    fb.write(3735928559);\n"
                            "    return fb.read();\n"
                            "  }\n"
                            "}\n",
                            "volatile", "phys read write");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  let x: Int = 0;\n"
                        "  return x.read();\n"
                        "}\n",
                        "unknown Phys value", "non-phys read base");
    expect_codegen_diag("fn mk() -> Int {\n"
                        "  return 1;\n"
                        "}\n"
                        "fn main() -> Int {\n"
                        "  return mk().read();\n"
                        "}\n",
                        "non-literal Phys value is not supported", "call phys read base");
    expect_codegen_diag("fn main(pm: cap phys.mem) -> Unit {\n"
                        "  unsafe {\n"
                        "    let fb: Phys<U32> = phys<U32>(0xFD00_0000);\n"
                        "    fb.write(nosuch());\n"
                        "  }\n"
                        "  return;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad write value");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  let a: [Int; 2] = [1, 2];\n"
                        "  return a[nosuch()];\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad index");
    expect_codegen_diag("fn foo(x: Int) -> Int {\n"
                        "  return x;\n"
                        "}\n"
                        "fn main() -> Int {\n"
                        "  return foo([1, 2]);\n"
                        "}\n",
                        "array literals are only supported", "array literal arg");
    expect_codegen_diag("fn main(pm: cap phys.mem) -> U16 {\n"
                        "  unsafe {\n"
                        "    return port_inw(nosuch());\n"
                        "  }\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad port address");
    expect_codegen_diag("fn main(pm: cap phys.mem) -> Int {\n"
                        "  unsafe {\n"
                        "    let v: U8 = phys_read_u8(nosuch());\n"
                        "  }\n"
                        "  return 0;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad runtime read addr");
    expect_codegen_diag("fn main(pm: cap phys.mem) -> Int {\n"
                        "  unsafe {\n"
                        "    phys_write_u8(nosuch(), 0);\n"
                        "  }\n"
                        "  return 0;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad runtime write addr");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  let q: [U8; 2] = [0; 2];\n"
                        "  return addr_of(nosuch());\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad addr_of target");
}

static void check_codegen_port_walkers()
{
    // A port read in the call-argument position still triggers the
    // freestanding port prologue.
    expect_codegen_contains("fn foo(x: U8) -> Int {\n"
                            "  return 0;\n"
                            "}\n"
                            "fn main() -> Int {\n"
                            "  return foo(port_inb(0x3FD));\n"
                            "}\n",
                            "curlee_port_inb", "port call argument");
    // A port write in a then-block is found by the statement walker.
    expect_codegen_contains("fn main(pm: cap phys.mem) -> Int {\n"
                            "  unsafe {\n"
                            "    let x: Int = 0;\n"
                            "    if (x == 0) {\n"
                            "      port_outb(0x3FD, 0);\n"
                            "    }\n"
                            "  }\n"
                            "  return x;\n"
                            "}\n",
                            "curlee_port_outb", "port then block");
    // A port read as a match scrutinee is found by the expression walker.
    expect_codegen_contains("enum E { A; B; }\n"
                            "fn main() -> Int {\n"
                            "  match (port_inw(0x3FD)) {\n"
                            "    E::A => {\n"
                            "      return 1;\n"
                            "    }\n"
                            "    E::B => {\n"
                            "      return 0;\n"
                            "    }\n"
                            "  }\n"
                            "}\n",
                            "curlee_port_inw", "port match scrutinee");
    // A ghost let holding a port read is found by the statement walker.
    expect_codegen_contains("fn main() -> Int {\n"
                            "  ghost let g = port_inw(0x3FD);\n"
                            "  return 0;\n"
                            "}\n",
                            "curlee_port_inw", "port ghost let");
    // A contract ghost let holding a port read is found by the program walker.
    expect_codegen_contains("fn main() -> Int [ ghost let g = port_inw(0x3FD); ] {\n"
                            "  return 0;\n"
                            "}\n",
                            "curlee_port_inw", "port contract ghost");
}

static void check_port_io_freestanding_positions()
{
    // The port-I/O usage walkers short-circuit on the first port hit, so
    // each position below gets its own program whose FIRST port read sits
    // in that position; otherwise only the earliest site flips its branch.
    const struct
    {
        const char* name;
        const char* helper;
        const char* prelude;
        const char* ret;
        const char* body;
    } cases[] = {
        {"let_init", "inw", "", "U16",
         "let v: U16 = port_inw(0x3FD);\n    return v;\n"},
        {"struct_field", "inw", "struct Pair { a: U16; b: U16; }\n", "U16",
         "let p: Pair = Pair { a: port_inw(0x3FD), b: port_inw(0x3FE) };\n    return p.a;\n"},
        {"array_element", "inb", "", "Int",
         "let r: [U8; 2] = [port_inb(0x3FD), port_inb(0x3FE)];\n"
         "    if (r[0] == 0) { return 1; }\n    return 0;\n"},
        {"array_repeat", "inb", "", "Int",
         "let r: [U8; 3] = [port_inb(0x3FD); 3];\n"
         "    if (r[0] == 0) { return 1; }\n    return 0;\n"},
        {"if_cond", "inb", "", "Int",
         "if (port_inb(0x3FD) == 0) { return 1; }\n    return 0;\n"},
        {"while_cond", "inb", "", "Int",
         "let i: Int = 0;\n"
         "    while (port_inb(0x3FD) == 0) { i = i + 1; if (i > 3) { break; } }\n"
         "    return i;\n"},
        {"while_body", "outb", "", "Int",
         "let i: Int = 0;\n"
         "    while (i < 2) { port_outb(0x3FD, 0); i = i + 1; }\n"
         "    return 0;\n"},
        {"return_value", "inw", "", "U16", "return port_inw(0x3FD);\n"},
        {"match_arm", "inb", "enum E { A; B; }\n", "Int",
         "let e: E = E::A;\n"
         "    match (e) {\n"
         "      E::A => { return port_inb(0x3FD); }\n"
         "      E::B => { return 0; }\n"
         "    }\n"},
        {"else_only", "inb", "", "Int",
         "let x: Int = 0;\n"
         "    if (x == 0) { return 0; }\n"
         "    else { return port_inb(0x3FD); }\n"},
        {"indexassign_value", "inb", "", "Int",
         "let a: [U8; 4] = [0; 4];\n"
         "    a[0] = port_inb(0x3FD);\n"
         "    return a[0];\n"},
        {"binary_operand", "inw", "", "Int",
         "let v: U16 = port_inw(0x3FD);\n"
         "    let w: Int = v + port_inw(0x3FE);\n"
         "    if (w == 0) { return 1; }\n"
         "    return 0;\n"},
        {"grouped_negation", "inb", "", "Int",
         "let b: Bool = !(port_inb(0x3FD) == 0);\n"
         "    if (b) { return 1; }\n"
         "    return 0;\n"},
        {"phys_addr", "inb", "", "U8",
         "return phys_read_u8(4096 + port_inb(0x3FD));\n"},
    };
    for (const auto& c : cases)
    {
        const fs::path fixture = fs::temp_directory_path() /
            ("curlee_port_io_" + std::string(c.name) + "_" +
             std::to_string(
                 std::chrono::steady_clock::now().time_since_epoch().count()) +
             ".curlee");
        {
            std::ofstream source(fixture, std::ios::binary);
            if (!source)
            {
                fail("failed to create port I/O position source");
            }
            source << c.prelude;
            source << "fn main(pm: cap phys.mem) -> " << c.ret << " {\n"
                   << "  unsafe {\n    " << c.body
                   << "  }\n}\n";
        }

        std::string out;
        std::string err;
        const int rc = run_cli({"curlee", "build", "-o", "-", fixture.string()}, out, err);
        std::error_code ignored;
        fs::remove(fixture, ignored);
        if (rc != 0)
        {
            fail(std::string("expected port-position '") + c.name +
                 "' program to build as freestanding C:\n" + err);
        }
        if (out.find(c.helper) == std::string::npos)
        {
            fail(std::string("expected port helper in generated C for '") + c.name +
                 "':\n" + out);
        }
    }
}

static void check_codegen_helper_units()
{
    using curlee::codegen::codegen_detail::c_type_for_phys_element;
    using curlee::codegen::codegen_detail::escape_c_string;
    using curlee::codegen::codegen_detail::find_main;
    using curlee::codegen::codegen_detail::index_base_name;
    using curlee::codegen::codegen_detail::is_float_divmod;
    using curlee::codegen::codegen_detail::narrowing_bound_literal;
    // escape_c_string doubles quotes and backslashes.
    if (escape_c_string("a\"b\\c") != "a\\\"b\\\\c")
    {
        fail("expected C-string escaping to double quotes and backslashes");
    }
    // index_base_name unwraps groups and falls back for non-names.
    curlee::parser::Expr inner;
    inner.id = 0;
    inner.node = curlee::parser::NameExpr{.name = "arr"};
    curlee::parser::Expr grouped;
    grouped.id = 1;
    grouped.node = curlee::parser::GroupExpr{
        .inner = std::make_unique<curlee::parser::Expr>(std::move(inner))};
    if (index_base_name(grouped) != "arr")
    {
        fail("expected grouped base to unwrap to 'arr'");
    }
    curlee::parser::Expr call_base;
    call_base.id = 1;
    call_base.node = curlee::parser::CallExpr{.callee = nullptr, .args = {}};
    if (index_base_name(call_base) != "?")
    {
        fail("expected non-name base to fall back to '?'");
    }
    // narrowing_bound_literal covers U16/U32 arms.
    if (narrowing_bound_literal(curlee::types::TypeKind::U16) != "65536")
    {
        fail("expected U16 bound literal 65536");
    }
    if (narrowing_bound_literal(curlee::types::TypeKind::U32) != "4294967296")
    {
        fail("expected U32 bound literal 4294967296");
    }
    // Unknown phys kinds fall back defensively.
    if (c_type_for_phys_element("Bogus") != "uint32_t")
    {
        fail("expected unknown phys kind to fall back to uint32_t");
    }
    if (c_type_for_phys_element("U64") != "uint64_t")
    {
        fail("expected U64 to map to uint64_t");
    }
    // Null type info means the integer reading.
    if (is_float_divmod(nullptr, 0))
    {
        fail("expected null type info to report non-float division");
    }
    // A program without main has no entry point.
    curlee::parser::Program no_main;
    if (find_main(no_main) != nullptr)
    {
        fail("expected no entry point in a main-less program");
    }
}

static void check_narrowing_loop_guards()
{
    // Loop-carried stores into U16/U32 arrays pass plain `check` but are
    // unproven for every iteration, so freestanding C wraps them in a
    // bounds guard parameterized by one past the element max.
    const struct
    {
        const char* name;
        const char* kind;
        const char* bound;
    } cases[] = {{"u16", "U16", "65536"}, {"u32", "U32", "4294967296"}};
    for (const auto& c : cases)
    {
        const fs::path fixture = fs::temp_directory_path() /
            ("curlee_narrowing_loop_" + std::string(c.name) + "_" +
             std::to_string(
                 std::chrono::steady_clock::now().time_since_epoch().count()) +
             ".curlee");
        {
            std::ofstream source(fixture, std::ios::binary);
            if (!source)
            {
                fail("failed to create narrowing loop source");
            }
            source << "fn main() -> Int {\n"
                   << "  let t: [" << c.kind << "; 8] = [0; 8];\n"
                   << "  let i: Int = 0;\n"
                   << "  let v: Int = 0;\n"
                   << "  while (i < 8) { t[0] = v; v = v + 1; i = i + 1; }\n"
                   << "  return 0;\n"
                   << "}\n";
        }
        std::string out;
        std::string err;
        const int rc = run_cli({"curlee", "build", "-o", "-", fixture.string()}, out, err);
        std::error_code ignored;
        fs::remove(fixture, ignored);
        if (rc != 0)
        {
            fail(std::string("expected narrowing loop to build: ") + err);
        }
        if (out.find(c.bound) == std::string::npos)
        {
            fail(std::string("expected bound ") + c.bound + " in generated C");
        }
    }
}

static void check_large_control_flow_targets()
{
    const fs::path fixture = fs::temp_directory_path() /
        ("curlee_long_targets_" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()) + ".curlee");
    {
        std::ofstream source(fixture, std::ios::binary);
        if (!source)
        {
            fail("failed to create long control-flow regression source");
        }
        source << "fn main() -> Int {\n  pad();\n  return target();\n}\n"
                  "fn pad() -> Unit {\n  if (false) {\n";
        for (std::size_t i = 0; i < 7000; ++i)
        {
            source << "    let value" << i << ": Int = " << i << ";\n";
        }
        source << "  }\n  return;\n}\n"
                  "fn target() -> Int {\n  return 77;\n}\n";
    }

    std::string out;
    std::string err;
    const int rc = run_cli({"curlee", "run", fixture.string()}, out, err);
    std::error_code ignored;
    fs::remove(fixture, ignored);
    if (rc != 0 || out.find("result 77") == std::string::npos)
    {
        fail("control-flow and call targets above 64 KiB must run; output:\n" +
             out + err);
    }
}

// An `else if` chain (else_if_chain.curlee) and its hand-nested twin
// (else_if_chain_nested.curlee) must emit identical C.
// Each already matches its own golden via the loop in main(); this checks
// the two goldens are identical to each other directly, so an edit that
// breaks parity between the pair (without breaking either golden on its
// own) still fails the build.
static void check_else_if_build_identical(const fs::path& dir)
{
    const std::string chain_c = slurp(dir / "else_if_chain.expected");
    const std::string nested_c = slurp(dir / "else_if_chain_nested.expected");
    if (chain_c != nested_c)
    {
        fail("else-if chain and hand-nested twin must emit identical C");
    }
}

static void check_else_if_check_identical(const fs::path& dir)
{
    const fs::path chain = dir / "else_if_chain.curlee";
    const fs::path nested = dir / "else_if_chain_nested.curlee";

    std::string out;
    std::string err;
    const int chain_rc = run_cli({"curlee", "check", chain.string()}, out, err);
    const int nested_rc =
        run_cli({"curlee", "check", nested.string()}, out, err);
    if (chain_rc != 0 || nested_rc != 0)
    {
        fail("else-if chain and hand-nested twin must both pass check");
    }
}

static void check_else_if_run_identical(const fs::path& dir)
{
    const fs::path chain = dir / "else_if_chain.curlee";
    const fs::path nested = dir / "else_if_chain_nested.curlee";

    std::string chain_out, chain_err, nested_out, nested_err;
    const int chain_rc =
        run_cli({"curlee", "run", chain.string()}, chain_out, chain_err);
    const int nested_rc =
        run_cli({"curlee", "run", nested.string()}, nested_out, nested_err);
    if (chain_rc != 0 || nested_rc != 0 || chain_out != nested_out)
    {
        fail("else-if chain and nested twin must produce identical run output");
    }
}

// Replaces every occurrence of `path` in `text` with a fixed placeholder,
// so two diagnostics that differ only by which fixture file they name can
// still be compared for equality.
static std::string strip_own_path(const std::string& text, const fs::path& path)
{
    std::string out = text;
    const std::string needle = path.string();
    std::size_t pos = out.find(needle);
    while (pos != std::string::npos)
    {
        out.replace(pos, needle.size(), "<file>");
        pos = out.find(needle, pos);
    }
    return out;
}

// A deliberately wrong `ensures` must fail identically for both forms —
// same diagnostics, arm-for-arm, once each file's own path is
// stripped out. See else_if_chain_wrong_ensures.curlee and its nested twin.
static void check_else_if_wrong_ensures_identical(const fs::path& dir)
{
    const fs::path chain = dir / "else_if_chain_wrong_ensures.curlee";
    const fs::path nested = dir / "else_if_chain_nested_wrong_ensures.curlee";

    std::string chain_out, chain_err, nested_out, nested_err;
    const int chain_rc =
        run_cli({"curlee", "check", chain.string()}, chain_out, chain_err);
    const int nested_rc =
        run_cli({"curlee", "check", nested.string()}, nested_out, nested_err);
    if (chain_rc == 0 || nested_rc == 0)
    {
        fail("wrong-ensures else-if pair must both fail check");
    }

    const std::string chain_norm = strip_own_path(chain_err, chain);
    const std::string nested_norm = strip_own_path(nested_err, nested);
    if (chain_norm != nested_norm)
    {
        fail("wrong-ensures counterexamples must match arm-for-arm:\n" +
             chain_norm + "\n---\n" + nested_norm);
    }
}

// Runs `curlee check` (optionally `--strict-loops`) on one fixture and
// asserts the exit code.
static void check_for_fixture(const fs::path& fixture, bool strict,
                              int expected_rc, const char* what)
{
    std::vector<std::string> args = {"curlee", "check"};
    if (strict)
    {
        args.push_back("--strict-loops");
    }
    args.push_back(fixture.string());

    std::string out;
    std::string err;
    const int rc = run_cli(args, out, err);
    if (rc != expected_rc)
    {
        fail(std::string(what) + ": expected exit " +
             std::to_string(expected_rc) + ", got " + std::to_string(rc) +
             ":\n" + err);
    }
}

// `for (i in 0..8) { q[i] = i; }` over an 8-element array needs no
// hand-written contract to pass `check --strict-loops`, and `curlee
// build` emits the index unguarded (checked against the golden
// `.expected` by the loop in main(); this also checks it directly).
static void check_for_loop_no_guard(const fs::path& dir)
{
    check_for_fixture(dir / "for_loop.curlee", /*strict=*/true, 0,
                      "for_loop.curlee under --strict-loops");
    std::string out;
    std::string err;
    run_cli({"curlee", "build", "-o", "-", (dir / "for_loop.curlee").string()},
            out, err);
    if (out.find("curlee_bounds_guard") != std::string::npos)
    {
        fail("expected for_loop.curlee to emit no runtime bounds guard");
    }
}

// The same array walked as `for (i in 0..9)` (one past the end) fails
// --strict-loops.
static void check_for_loop_oob_fails(const fs::path& dir)
{
    check_for_fixture(dir / "for_loop_oob.curlee", /*strict=*/true, 1,
                      "for_loop_oob.curlee under --strict-loops");
}

// Nested `for` loops over a 256x240 buffer, indexed `y * 256 + x`, need
// no runtime bounds guard either.
static void check_for_loop_nested_no_guard(const fs::path& dir)
{
    check_for_fixture(dir / "for_loop_nested.curlee", /*strict=*/true, 0,
                      "for_loop_nested.curlee under --strict-loops");
    std::string out;
    std::string err;
    run_cli({"curlee", "build", "-o", "-",
            (dir / "for_loop_nested.curlee").string()},
            out, err);
    if (out.find("curlee_bounds_guard") != std::string::npos)
    {
        fail("expected for_loop_nested.curlee to emit no bounds guard");
    }
}

// `for (i in 5..2)` (a > b) runs zero times — check
// passes with no hand-written contract, and a wrong postcondition that
// depends on the loop having run is still rejected.
static void check_for_loop_zero_iteration(const fs::path& dir)
{
    check_for_fixture(dir / "for_loop_zero_iter.curlee", /*strict=*/false, 0,
                      "for_loop_zero_iter.curlee");
    check_for_fixture(dir / "for_loop_zero_iter_wrong_ensures.curlee",
                      /*strict=*/false, 1,
                      "for_loop_zero_iter_wrong_ensures.curlee");
}

// Assigning the induction variable is a compile error.
static void check_for_loop_assign_i(const fs::path& dir)
{
    const fs::path fixture = dir / "for_loop_assign_i.curlee";
    std::string out;
    std::string err;
    const int rc = run_cli({"curlee", "check", fixture.string()}, out, err);
    if (rc == 0)
    {
        fail("expected assigning the for-loop variable to fail check");
    }
    if (err.find("induction variable") == std::string::npos)
    {
        fail("expected an induction-variable diagnostic, got:\n" + err);
    }
}

// `a`/`b` are evaluated once. A body that mutates the
// variable `b` was computed from must not change the already-snapshotted
// bound — checked under the VM (`run`) and under compiled C (`build`
// must still succeed with the same source, since the bound is fixed at
// entry either way).
static void check_for_loop_bound_snapshot(const fs::path& dir)
{
    const fs::path fixture = dir / "for_loop_bound_snapshot.curlee";
    std::string run_out;
    std::string run_err;
    if (run_cli({"curlee", "run", fixture.string()}, run_out, run_err) != 0)
    {
        fail("expected for_loop_bound_snapshot.curlee to run: " + run_err);
    }
    if (run_out.find("result 5") == std::string::npos)
    {
        fail("expected 5 iterations despite the body mutating n's source, "
            "got:\n" + run_out);
    }

    std::string build_out;
    std::string build_err;
    const int build_rc =
        run_cli({"curlee", "build", "-o", "-", fixture.string()}, build_out,
                build_err);
    if (build_rc != 0)
    {
        fail("expected for_loop_bound_snapshot.curlee to build: " + build_err);
    }
}

// Acceptance: a linear search with `break` proves a postcondition about
// the index it found — checked (result -1, not found) and run; a second
// fixture (target present) exercises the break path's runtime value.
static void check_break_search(const fs::path& dir)
{
    const fs::path not_found = dir / "break_search.curlee";
    const fs::path found = dir / "break_search_found.curlee";
    check_for_fixture(not_found, /*strict=*/false, 0, "break_search.curlee");

    std::string out;
    std::string err;
    run_cli({"curlee", "run", not_found.string()}, out, err);
    if (out.find("result -1") == std::string::npos)
    {
        fail("expected break_search.curlee (not found) to return -1:\n" + out);
    }
    out.clear();
    err.clear();
    run_cli({"curlee", "run", found.string()}, out, err);
    if (out.find("result 0") == std::string::npos)
    {
        fail("expected break_search_found.curlee to break on the first "
            "element, got:\n" + out);
    }
}

// Acceptance: `continue` inside `for (i in 0..10)` visits every `i`
// exactly once — checked under both the VM (`run`) and compiled C.
static void check_for_continue_visits_all(const fs::path& dir)
{
    const fs::path fixture = dir / "for_continue.curlee";
    check_for_fixture(fixture, /*strict=*/false, 0, "for_continue.curlee");

    std::string run_out;
    std::string run_err;
    run_cli({"curlee", "run", fixture.string()}, run_out, run_err);
    if (run_out.find("result 1005") == std::string::npos)
    {
        fail("expected 10 visits (count) and 5 evens under the VM, got:\n" +
            run_out);
    }

    std::string build_out;
    std::string build_err;
    run_cli({"curlee", "build", "-o", "-", fixture.string()}, build_out,
            build_err);
    if (build_out.find("continue;") == std::string::npos)
    {
        fail("expected a native C 'continue;' in the emitted for-loop");
    }
}

// Acceptance: a `continue` that skips the required `decreases` progress
// in a hand-written `while` is rejected, with a counterexample pointing
// at the specific `i` that skips it.
static void check_continue_skip_decreases_rejected(const fs::path& dir)
{
    std::string out;
    std::string err;
    const int rc = run_cli(
        {"curlee", "check", (dir / "continue_skip_decreases.curlee").string()},
        out, err);
    if (rc == 0)
    {
        fail("expected a continue that skips decreases progress to fail check");
    }
    if (err.find("does not strictly decrease") == std::string::npos ||
        err.find("i@") == std::string::npos)
    {
        fail("expected a decreases counterexample naming the skipping "
            "i, got:\n" + err);
    }
}

// Acceptance: `break`/`continue` outside any loop is a compile error.
static void check_break_continue_outside_loop(const fs::path& dir)
{
    check_for_fixture(dir / "break_outside_loop.curlee", /*strict=*/false, 1,
                      "break_outside_loop.curlee");
    check_for_fixture(dir / "continue_outside_loop.curlee", /*strict=*/false, 1,
                      "continue_outside_loop.curlee");
}

// `break` inside a `for` body, then code after the
// loop. The range variable is out of scope there (for_break_scope.curlee,
// a parse-time check); the post-state must not claim the loop always ran
// to completion either (for_break_wrong.curlee's false ensures is
// rejected; for_break_correct.curlee's true one, weaker, is proved and
// matches the VM's actual early-exit result).
static void check_for_break_post_state(const fs::path& dir)
{
    check_for_fixture(dir / "for_break_scope.curlee", /*strict=*/false, 1,
                      "for_break_scope.curlee");
    check_for_fixture(dir / "for_break_wrong.curlee", /*strict=*/false, 1,
                      "for_break_wrong.curlee");
    const fs::path correct = dir / "for_break_correct.curlee";
    check_for_fixture(correct, /*strict=*/false, 0, "for_break_correct.curlee");

    std::string out;
    std::string err;
    run_cli({"curlee", "run", correct.string()}, out, err);
    if (out.find("result 3") == std::string::npos)
    {
        fail("expected for_break_correct.curlee to break at i==3:\n" + out);
    }
}

// Acceptance: a contract-less (single-pass) loop's `break` does not let a
// stale pre-loop fact survive — the assigned variable is havocked after
// the loop, just like the normal-exit path, so a false claim about its
// entry value is rejected (single_pass_break_wrong.curlee). A separate
// fixture confirms the single-pass array-bounds soundness rule (an access
// past a `break` guard is not treated as proven in-bounds for every
// iteration) is unaffected by the presence of a `break` in the loop.
static void check_single_pass_break(const fs::path& dir)
{
    const fs::path wrong = dir / "single_pass_break_wrong.curlee";
    const fs::path array = dir / "single_pass_break_array.curlee";
    check_for_fixture(wrong, /*strict=*/false, 1,
                      "single_pass_break_wrong.curlee");
    check_for_fixture(array, /*strict=*/false, 0,
                      "single_pass_break_array.curlee (plain check)");
    check_for_fixture(array, /*strict=*/true, 1,
                      "single_pass_break_array.curlee (--strict-loops)");
}

// Acceptance: `match` tracks divergence per arm, the same way `if`
// does. One arm `break`s and one falls through without advancing `i`:
// a real, non-terminating loop that must be rejected on its own
// merits, not hidden by treating the whole `match` as always
// diverging just because one arm does.
static void check_match_break_wrong_decreases_rejected(const fs::path& dir)
{
    std::string out;
    std::string err;
    const fs::path wrong = dir / "match_break_wrong_decreases.curlee";
    const int rc = run_cli({"curlee", "check", wrong.string()}, out, err);
    if (rc == 0)
    {
        fail("expected a match arm that skips decreases progress "
             "to fail check");
    }
    if (err.find("does not strictly decrease") == std::string::npos)
    {
        fail("expected a decreases counterexample, got:\n" + err);
    }
}

// Acceptance: the opposite direction from the check above — every arm
// `break`s, so the loop's own preservation/decreases checks (which
// would fail, since nothing ever advances `i`) must be correctly
// skipped as unreachable rather than checked and rejected.
static void check_match_all_arms_break_ok(const fs::path& dir)
{
    const fs::path all_break = dir / "match_all_arms_break.curlee";
    check_for_fixture(all_break, /*strict=*/false, 0,
                      "match_all_arms_break.curlee");

    std::string out;
    std::string err;
    run_cli({"curlee", "run", all_break.string()}, out, err);
    if (out.find("result 0") == std::string::npos)
    {
        fail("expected match_all_arms_break.curlee to break "
             "immediately with total 0:\n" + out);
    }
}

// A struct parameter/return by value, with a field-level `ensures` on the
// result (`result.x == p.x + dx`) traced back to a struct literal.
static void check_struct_signatures(const fs::path& dir)
{
    const fs::path fixture = dir / "struct_signatures.curlee";
    check_for_fixture(fixture, /*strict=*/false, 0,
                      "struct_signatures.curlee");

    std::string out;
    std::string err;
    run_cli({"curlee", "run", fixture.string()}, out, err);
    if (out.find("result 13") == std::string::npos)
    {
        fail("expected struct_signatures.curlee to return 13:\n" + out);
    }
}

// The same shape with a field-ensures the callee cannot satisfy: rejected
// with a Z3 counterexample, not silently accepted.
static void check_struct_signatures_wrong_rejected(const fs::path& dir)
{
    std::string out;
    std::string err;
    const fs::path wrong = dir / "struct_signatures_wrong.curlee";
    const int rc = run_cli({"curlee", "check", wrong.string()}, out, err);
    if (rc == 0)
    {
        fail("expected an unsatisfiable struct-field ensures to fail check");
    }
    if (err.find("ensures clause not satisfied") == std::string::npos)
    {
        fail("expected an ensures counterexample, got:\n" + err);
    }
}

// The engine-shaped metasprite table: `[Tile; 64]` filled by a `for` loop
// and read back, passing --strict-loops with no bounds guard, and the VM
// and compiled C agreeing on the result.
// The emitted C (golden-checked with the other positive cases) has no
// runtime bounds guard: the loop's bounds are provably safe.
static void check_struct_array_64_no_guard(const fs::path& dir)
{
    const fs::path fixture = dir / "struct_array_64.curlee";
    std::string build_out;
    std::string build_err;
    run_cli({"curlee", "build", "-o", "-", fixture.string()}, build_out,
            build_err);
    if (build_out.find("curlee_bounds_guard") != std::string::npos)
    {
        fail("expected struct_array_64.curlee to emit no bounds guard");
    }
}

static void check_struct_array_64(const fs::path& dir)
{
    const fs::path fixture = dir / "struct_array_64.curlee";
    check_for_fixture(fixture, /*strict=*/true, 0,
                      "struct_array_64.curlee under --strict-loops");

    std::string run_out;
    std::string run_err;
    run_cli({"curlee", "run", fixture.string()}, run_out, run_err);
    if (run_out.find("result 30") == std::string::npos)
    {
        fail("expected struct_array_64.curlee to return 30:\n" + run_out);
    }

    check_struct_array_64_no_guard(dir);
}

// A constant out-of-bounds index into a struct array is rejected the same
// way as a scalar array's, reusing the existing bounds machinery.
static void check_struct_array_oob_rejected(const fs::path& dir)
{
    std::string out;
    std::string err;
    const fs::path oob = dir / "struct_array_oob.curlee";
    const int rc = run_cli({"curlee", "check", oob.string()}, out, err);
    if (rc == 0)
    {
        fail("expected an out-of-bounds struct array index to fail check");
    }
    if (err.find("out of bounds") == std::string::npos)
    {
        fail("expected an out-of-bounds diagnostic, got:\n" + err);
    }
}

// A whole-element assignment to a struct array slot is rejected; only
// per-field assignment (`a[i].field = v;`) is supported.
static void check_struct_array_whole_element_rejected(const fs::path& dir)
{
    std::string out;
    std::string err;
    const fs::path whole = dir / "struct_array_whole_element.curlee";
    const int rc = run_cli({"curlee", "check", whole.string()}, out, err);
    if (rc == 0)
    {
        fail("expected a whole-element struct array assignment to be "
             "rejected");
    }
    if (err.find("whole-element assignment") == std::string::npos)
    {
        fail("expected a whole-element-assignment diagnostic, got:\n" + err);
    }
}

// An enum usable as a parameter and return type, by value, opaque to
// contracts but otherwise working end to end (check/run/build).
static void check_enum_signatures_builds(const fs::path& dir)
{
    const fs::path fixture = dir / "enum_signatures.curlee";
    std::string build_out;
    std::string build_err;
    const int build_rc = run_cli(
        {"curlee", "build", "-o", "-", fixture.string()}, build_out,
        build_err);
    if (build_rc != 0)
    {
        fail("expected enum_signatures.curlee to build: " + build_err);
    }
}

static void check_enum_signatures(const fs::path& dir)
{
    const fs::path fixture = dir / "enum_signatures.curlee";
    check_for_fixture(fixture, /*strict=*/false, 0,
                      "enum_signatures.curlee");

    std::string run_out;
    std::string run_err;
    run_cli({"curlee", "run", fixture.string()}, run_out, run_err);
    if (run_out.find("result 1") == std::string::npos)
    {
        fail("expected enum_signatures.curlee to return 1:\n" + run_out);
    }

    check_enum_signatures_builds(dir);
}

// The emitted C guards the unproven struct array write at run time, and
// the VM traps on it.
static void check_struct_array_unproven_build_and_run(const fs::path& fixture)
{
    std::string out;
    std::string err;
    run_cli({"curlee", "build", "-o", "-", fixture.string()}, out, err);
    if (out.find("curlee_bounds_guard(") == std::string::npos)
    {
        fail("expected a runtime bounds guard on the struct array write");
    }
    std::string run_out;
    std::string run_err;
    const int rc =
        run_cli({"curlee", "run", fixture.string()}, run_out, run_err);
    if (rc == 0 ||
        run_err.find("array index out of bounds") == std::string::npos)
    {
        fail("expected the VM to trap on the out-of-range struct array write");
    }
}

// A struct array write inside a contract-less loop whose index can pass
// the end is accepted by plain `check` but flagged by --strict-loops, then
// guarded at run time: the same outcomes as a scalar array's unproven
// access.
static void check_struct_array_unproven_guarded(const fs::path& dir)
{
    const fs::path fixture = dir / "struct_array_unproven.curlee";
    check_for_fixture(fixture, /*strict=*/false, 0,
                      "struct_array_unproven.curlee (plain check)");
    check_for_fixture(fixture, /*strict=*/true, 1,
                      "struct_array_unproven.curlee (--strict-loops)");
    check_struct_array_unproven_build_and_run(fixture);
}

struct StructRejectCase
{
    const char* fixture;
    const char* diag;
};

// Each program's contract is false at run time (or its struct state is
// one the verifier cannot follow), so `check` must reject it: struct
// state left stale by a branch, loop, match arm, reassignment or call, a
// struct parameter's `requires` the argument violates, and an inherited
// `ensures` that does not hold.
static const StructRejectCase kStructRejectCases[] = {
    {"struct_array_branch_wrong.curlee", "ensures clause not satisfied"},
    {"struct_array_while_wrong.curlee", "ensures clause not satisfied"},
    {"struct_array_single_pass_wrong.curlee", "ensures clause not satisfied"},
    {"struct_array_match_wrong.curlee", "ensures clause not satisfied"},
    {"struct_array_global_call_wrong.curlee", "ensures clause not satisfied"},
    {"struct_reassign_wrong.curlee", "ensures clause not satisfied"},
    {"struct_reassign_branch.curlee", "is not a struct value here"},
    {"struct_requires_wrong.curlee", "requires clause not satisfied"},
    {"struct_requires_name_wrong.curlee", "requires clause not satisfied"},
    {"struct_requires_inherit_wrong.curlee", "ensures clause not satisfied"},
};

static void check_struct_state_rejected(const fs::path& dir)
{
    for (const auto& c : kStructRejectCases)
    {
        std::string out;
        std::string err;
        const fs::path fixture = dir / c.fixture;
        if (run_cli({"curlee", "check", fixture.string()}, out, err) == 0)
        {
            fail(std::string("expected ") + c.fixture + " to fail check");
        }
        if (err.find(c.diag) == std::string::npos)
        {
            fail(std::string("expected '") + c.diag + "' for " + c.fixture +
                 ", got:\n" + err);
        }
    }
}

// A struct parameter's `requires` is proved at the call (literal and
// named arguments) and its `ensures` inherited: 5 + 1 and 1 + 1 sum to 8.
static void check_struct_requires_ok(const fs::path& dir)
{
    const fs::path fixture = dir / "struct_requires_ok.curlee";
    check_for_fixture(fixture, /*strict=*/false, 0,
                      "struct_requires_ok.curlee");
    std::string out;
    std::string err;
    run_cli({"curlee", "run", fixture.string()}, out, err);
    if (out.find("result 8") == std::string::npos)
    {
        fail("expected struct_requires_ok.curlee to return 8:\n" + out);
    }
}

// Bool struct fields: a Bool-field array filled in a `for` loop under
// --strict-loops, and a Bool field proved through a call.
static void check_struct_bool_fields(const fs::path& dir)
{
    const fs::path fixture = dir / "struct_bool_fields.curlee";
    check_for_fixture(fixture, /*strict=*/true, 0,
                      "struct_bool_fields.curlee under --strict-loops");
    std::string out;
    std::string err;
    run_cli({"curlee", "run", fixture.string()}, out, err);
    if (out.find("result 3") == std::string::npos)
    {
        fail("expected struct_bool_fields.curlee to return 3:\n" + out);
    }
}

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        std::cerr << "usage: curlee_codegen_tests <fixtures_dir>\n";
        return 2;
    }

    const fs::path fixtures_dir = argv[1];

    check_large_integer_array_literal();
    check_large_control_flow_targets();
    check_port_io_freestanding_positions();
    check_codegen_run_guards();
    check_codegen_static_guards();
    check_codegen_terminators();
    check_codegen_param_walker_guards();
    check_codegen_let_array_guards();
    check_codegen_expr_errors();
    check_codegen_call_errors();
    check_codegen_phys_errors();
    check_codegen_port_walkers();
    check_codegen_helper_units();
    check_narrowing_loop_guards();

    // Imported functions may be called through either their alias or their
    // full module path in the generated freestanding translation unit.
    {
        std::string out;
        std::string err;
        const fs::path fixture = fixtures_dir.parent_path() / "fixtures" /
                                 "qualified_call" / "main.curlee";
        const int rc = run_cli(
            {"curlee", "build", "-o", "-", fixture.string()}, out, err);
        if (rc != 0)
        {
            fail("expected qualified imported calls to build as freestanding "
                 "C:\n" +
                 err);
        }
        std::size_t calls = 0;
        for (std::size_t pos = 0;
             (pos = out.find("curlee_add1(", pos)) != std::string::npos;
             pos += std::string_view("curlee_add1(").size())
        {
            ++calls;
        }
        if (calls != 4)
        {
            fail("expected the declaration, definition, and both qualified "
                 "calls for imported add1 in generated C");
        }
    }

    // A three-module import graph shares a struct, scalar const and mutable
    // static through check, VM execution and freestanding C generation.
    {
        const fs::path fixture = fixtures_dir.parent_path() / "fixtures" /
                                 "import_graph" / "main.curlee";
        std::string out;
        std::string err;
        if (run_cli({"curlee", "check", fixture.string()}, out, err) != 0)
        {
            fail("expected the three-module import graph to check:\n" + err);
        }
        if (run_cli({"curlee", "run", fixture.string()}, out, err) != 0 ||
            out.find("result 43") == std::string::npos)
        {
            fail("expected the three-module import graph to run with result 43:\n" +
                 out + err);
        }
        if (run_cli({"curlee", "build", "-o", "-", fixture.string()}, out, err) != 0)
        {
            fail("expected the three-module import graph to build:\n" + err);
        }
        if (out.find("curlee_Box") == std::string::npos ||
            out.find("static int64_t count") == std::string::npos ||
            out.find("curlee_sum(") == std::string::npos)
        {
            fail("expected imported struct, static and function in generated C");
        }
    }

    // Scalar constants are part of the merged module namespace even though
    // the parser folds their references before type checking.
    {
        const fs::path fixture = fixtures_dir.parent_path() / "fixtures" /
                                 "import_conflict" / "main.curlee";
        std::string out;
        std::string err;
        if (run_cli({"curlee", "check", fixture.string()}, out, err) == 0 ||
            err.find("duplicate const across modules: 'DUPLICATE'") ==
                std::string::npos)
        {
            fail("expected duplicate imported constants to be rejected:\n" + err);
        }
    }

    // Positive golden cases: emitted C text must match the .expected files.
    // The golden files (tests/codegen/<name>.expected, listed explicitly for
    // the orphan-golden audit) are: arith.expected, control_flow.expected,
    // while_loop.expected, struct_fixture.expected, enum_match.expected,
    // match_stmt.expected, phys_mem.expected, phys_param.expected,
    // empty_union_enum.expected, forward_ref.expected, unit_empty.expected,
    // match_unit_arms.expected, mixed_payload_enum.expected,
    // phys_param_forward.expected, while_loop_unit.expected,
    // multi_function.expected, extern_fn.expected, assign.expected,
    // bitwise.expected, io_port.expected, io_port_runtime.expected,
    // unsigned_widen.expected, u64_widen.expected, array.expected,
    // phys_read_runtime.expected, phys_write_runtime.expected,
    // static_state.expected, addr_of.expected, shadow_arrays.expected,
    // extern_static.expected, define_array.expected, float.expected,
    // ingest_u8_16.expected, else_if_chain.expected,
    // else_if_chain_nested.expected, for_loop.expected,
    // for_loop_nested.expected, for_continue.expected,
    // while_continue_ok.expected, struct_array_64.expected,
    // struct_bool_fields.expected.
    for (const char* name :
         {"arith", "control_flow", "while_loop", "struct_fixture", "enum_match",
          "match_stmt", "phys_mem", "phys_param", "empty_union_enum", "forward_ref",
          "unit_empty", "match_unit_arms", "mixed_payload_enum", "phys_param_forward",
          "while_loop_unit", "multi_function", "extern_fn", "assign", "bitwise",
          "io_port", "io_port_runtime", "unsigned_widen", "u64_widen", "array",
          "phys_read_runtime", "phys_write_runtime", "static_state", "addr_of",
          "shadow_arrays", "extern_static", "float", "ingest_u8_16",
          "else_if_chain", "else_if_chain_nested",
          "for_loop", "for_loop_nested",
          "for_continue", "while_continue_ok",
          "struct_array_64", "struct_bool_fields"})
    {
        run_positive_case(fixtures_dir / (std::string(name) + ".curlee"),
                          fixtures_dir / (std::string(name) + ".expected"));
    }

    // Per-build-target static array sizing (issue #296): the define golden is
    // generated with BUF_W=4, BUF_H=4, JOE_PVH_BOOT=0.
    run_positive_define_case(fixtures_dir / "define_array.curlee",
                             fixtures_dir / "define_array.expected",
                             {"BUF_W=4", "BUF_H=4", "JOE_PVH_BOOT=0"});

    // Behavioral check (issue #296 acceptance criterion 1): the SAME source
    // built with different defines must emit DIFFERENT array sizes — the
    // per-build-target BSS-size difference that joeos's PVH/GRUB split needs.
    {
        auto build_with = [&](const std::string& size_define) -> std::string
        {
            std::string out;
            std::string err;
            const int rc =
                run_cli({"curlee", "build", "-o", "-", "--define", "BUF_W=" + size_define,
                         "--define", "BUF_H=1", "--define", "JOE_PVH_BOOT=1",
                         (fixtures_dir / "define_array.curlee").string()},
                        out, err);
            if (rc != 0)
            {
                fail("define build BUF_W=" + size_define + " failed:\n" + err);
            }
            return out;
        };
        const std::string small = build_with("1");
        const std::string large = build_with("1024");
        if (small.find("static uint8_t buf[1] = {0};") == std::string::npos)
        {
            fail("expected the small define build to emit buf[1], got:\n" + small);
        }
        if (large.find("static uint8_t buf[1024] = {0};") == std::string::npos)
        {
            fail("expected the large define build to emit buf[1024], got:\n" + large);
        }
        if (small == large)
        {
            fail("define builds must emit different C for different BUF_W");
        }
    }

    // Constant-array ingestion (issue #311) on the freestanding path.
    {
        // Ingestion is NOT subject to the 4096-element repeat-list cap: 5000
        // ingested elements must emit a real braced initializer list.
        auto build_fixture = [&](const std::string& relative) -> std::string
        {
            std::string out;
            std::string err;
            const int rc = run_cli({"curlee", "build", "-o", "-", relative}, out, err);
            if (rc != 0)
            {
                fail("build failed for " + relative + ":\n" + err);
            }
            return out;
        };

        const std::string large = build_fixture("tests/fixtures/ingest/run_ingest_u8_5000.curlee");
        if (large.find("static uint8_t w[5000] = {") == std::string::npos)
        {
            fail("expected a 5000-element braced initializer list, got:\n" + large);
        }

        // A `[U64; N]` element just below 2^32 (the top of the accepted value
        // domain) must survive codegen at full width. Elements >= 2^32 are
        // rejected by the reader (spec §3.2), so this is the widest value the
        // pipeline can carry: the full 64-bit `<u8` range is Phase I-C work.
        const std::string u64 = build_fixture("tests/fixtures/ingest/check_ingest_u64.curlee");
        if (u64.find("static uint64_t u[8] = {1, 2, 3, 4, 5, 6, 7, 4294967295};") ==
            std::string::npos)
        {
            fail("expected the full-width uint64_t braced list, got:\n" + u64);
        }

        // The rank-2 fixture must flatten row-major into a single dimension.
        const std::string rank2 =
            build_fixture("tests/fixtures/ingest/run_ingest_kinds.curlee");
        if (rank2.find("static uint8_t m[16] = {") == std::string::npos)
        {
            fail("expected the rank-2 blob to emit [16], got:\n" + rank2);
        }
    }

    // Error cases: the verification gate is enforced and hosted builtins are
    // rejected with a clear diagnostic.
    {
        // hosted_builtin: the diagnostic comes from `main` in the entry file,
        // so the rendered path must be the entry file.
        std::string out;
        std::string err;
        const int rc = run_cli({"curlee", "build", "-o", "-",
                                (fixtures_dir / "hosted_builtin.curlee").string()},
                               out, err);
        if (rc == 0)
        {
            fail("expected hosted_builtin to fail freestanding build");
        }
        if (err.find("builtin print is not supported in freestanding target") ==
            std::string::npos)
        {
            fail("expected print hosted-builtin diagnostic, got:\n" + err);
        }
        if (err.find("hosted_builtin.curlee") == std::string::npos)
        {
            fail("expected entry-file path in diagnostic, got:\n" + err);
        }
    }
    run_negative_case(fixtures_dir / "failed_contract.curlee",
                      "ensures clause not satisfied");
    // Indirect builtin through an imported module: the hosted builtin is
    // called inside the imported file (mymod/tty.curlee, resolved relative to
    // the entry file's directory), so the diagnostic must be attributed to
    // that file, not the entry file.
    {
        std::string out;
        std::string err;
        const int rc = run_cli({"curlee", "build", "-o", "-",
                                (fixtures_dir / "imported_builtin.curlee").string()},
                               out, err);
        if (rc == 0)
        {
            fail("expected imported_builtin to fail freestanding build");
        }
        if (err.find("builtin __tty_clear is not supported in freestanding target") ==
            std::string::npos)
        {
            fail("expected __tty_clear hosted-builtin diagnostic, got:\n" + err);
        }
        if (err.find("mymod/tty.curlee") == std::string::npos)
        {
            fail("expected imported-file path in diagnostic, got:\n" + err);
        }
        if (out.find("curlee_") != std::string::npos)
        {
            fail("expected no C output for imported_builtin");
        }
    }
    // String-typed parameter: codegen must reject, not emit `void s`.
    run_negative_case(fixtures_dir / "string_param.curlee",
                      "type 'String' is not supported in freestanding target");
    // A body-time codegen error inside an imported module (String literal) must
    // be attributed to the imported file via the function->file map.
    {
        std::string out;
        std::string err;
        const int rc = run_cli({"curlee", "build", "-o", "-",
                                (fixtures_dir / "imported_body_error.curlee").string()},
                               out, err);
        if (rc == 0)
        {
            fail("expected imported_body_error to fail freestanding build");
        }
        if (err.find("builtin string literal is not supported") == std::string::npos)
        {
            fail("expected string-literal diagnostic, got:\n" + err);
        }
        if (err.find("mymod/bad.curlee") == std::string::npos)
        {
            fail("expected imported-file path in diagnostic, got:\n" + err);
        }
        if (out.find("curlee_") != std::string::npos)
        {
            fail("expected no C output for imported_body_error");
        }
    }
    // Missing return annotation is rejected by the front-end (not codegen).
    run_negative_case(fixtures_dir / "missing_return_annotation.curlee",
                      "missing return type annotation");

    // Non-storable struct fields (Phys/Unit) are rejected with a diagnostic
    // and no C output (invalid C would otherwise be emitted: void members or
    // an empty struct).
    run_negative_case(fixtures_dir / "struct_phys_field.curlee",
                      "struct field 'S.p': type 'Phys' is not supported in "
                      "freestanding target");
    run_negative_case(fixtures_dir / "struct_unit_field.curlee",
                      "struct field 'S.u': type 'Unit' is not supported in "
                      "freestanding target");
    // A struct with both storable and rejected fields: the storable members are
    // emitted (in the discarded text) but the build still fails with the
    // rejected-field diagnostic.
    run_negative_case(fixtures_dir / "struct_mixed_fields.curlee",
                      "struct field 'S.p': type 'Phys' is not supported in "
                      "freestanding target");

    // Non-storable enum payloads (String/Phys) are rejected with a diagnostic
    // and no C output (an empty union would otherwise be emitted).
    run_negative_case(fixtures_dir / "enum_string_payload.curlee",
                      "enum payload 'E.A': type 'String' is not supported in "
                      "freestanding target");
    run_negative_case(fixtures_dir / "enum_phys_payload.curlee",
                      "enum payload 'E.P': type 'Phys' is not supported in "
                      "freestanding target");

    // A function returning Phys<T> (or Unit) is rejected: the return type
    // lowers to void, so `return <ptr>;` would be invalid C.
    run_negative_case(fixtures_dir / "phys_return.curlee",
                      "has return type 'Phys' which cannot be returned in "
                      "freestanding C");
    // A struct referencing a rejected struct by value must not leak invalid C
    // into the discarded output (the S placeholder keeps T well-formed).
    run_negative_case(fixtures_dir / "struct_dep_rejected.curlee",
                      "struct field 'S.p': type 'Phys' is not supported in "
                      "freestanding target");
    // Unit-typed parameters are rejected (a `void u` param would be invalid C).
    run_negative_case(fixtures_dir / "unit_param.curlee",
                      "parameter 'u' of function 'f': type 'Unit' is not supported "
                      "in freestanding target");

    // `curlee build --help` exits 0 and prints the build usage line
    // (issue #257: the build subcommand must be documented, including the
    // freestanding subset and the verification gate).
    {
        std::string out;
        std::string err;
        const int rc = run_cli({"curlee", "build", "--help"}, out, err);
        if (rc != 0)
        {
            fail("expected build --help to exit 0");
        }
        if (out.find("curlee build") == std::string::npos)
        {
            fail("expected build --help to show build usage");
        }
        if (out.find("--link") == std::string::npos)
        {
            fail("expected build --help to document --link");
        }
        if (out.find("freestanding") == std::string::npos)
        {
            fail("expected build --help to document the freestanding target");
        }
        if (out.find("no proof, no build") == std::string::npos)
        {
            fail("expected build --help to document the verification gate");
        }
    }

    // Top-level `curlee --help` must document `build`, `phys.mem`, and the
    // freestanding-only restriction (issue #257 acceptance criteria).
    {
        std::string out;
        std::string err;
        const int rc = run_cli({"curlee", "--help"}, out, err);
        if (rc != 0)
        {
            fail("expected --help to exit 0");
        }
        if (out.find("curlee build") == std::string::npos)
        {
            fail("expected --help to document the build subcommand");
        }
        if (out.find("phys.mem") == std::string::npos)
        {
            fail("expected --help to document the phys.mem capability");
        }
    }

    // Zero and two positionals must fail with a usage error.
    {
        std::string out;
        std::string err;
        const int rc = run_cli({"curlee", "build"}, out, err);
        if (rc == 0)
        {
            fail("expected build with no args to fail");
        }
    }
    {
        std::string out;
        std::string err;
        const int rc = run_cli({"curlee", "build", "a.curlee", "b.curlee"}, out, err);
        if (rc == 0)
        {
            fail("expected build with two positionals to fail");
        }
    }

    // `else if` chains build/check/run identically to their hand-nested
    // twin, and a wrong `ensures` fails identically too.
    check_else_if_build_identical(fixtures_dir);
    check_else_if_check_identical(fixtures_dir);
    check_else_if_run_identical(fixtures_dir);
    check_else_if_wrong_ensures_identical(fixtures_dir);

    // `for` loop acceptance (bounded loops with a generated contract).
    check_for_loop_no_guard(fixtures_dir);
    check_for_loop_oob_fails(fixtures_dir);
    check_for_loop_nested_no_guard(fixtures_dir);
    check_for_loop_zero_iteration(fixtures_dir);
    check_for_loop_assign_i(fixtures_dir);
    check_for_loop_bound_snapshot(fixtures_dir);

    // `break`/`continue` acceptance.
    check_break_search(fixtures_dir);
    check_for_continue_visits_all(fixtures_dir);
    check_continue_skip_decreases_rejected(fixtures_dir);
    check_break_continue_outside_loop(fixtures_dir);
    check_for_break_post_state(fixtures_dir);
    check_single_pass_break(fixtures_dir);
    check_match_break_wrong_decreases_rejected(fixtures_dir);
    check_match_all_arms_break_ok(fixtures_dir);

    // Structs and enums as parameters/return values, and arrays of structs.
    check_struct_signatures(fixtures_dir);
    check_struct_signatures_wrong_rejected(fixtures_dir);
    check_struct_array_64(fixtures_dir);
    check_struct_array_oob_rejected(fixtures_dir);
    check_struct_array_whole_element_rejected(fixtures_dir);
    check_enum_signatures(fixtures_dir);
    check_struct_state_rejected(fixtures_dir);
    check_struct_requires_ok(fixtures_dir);
    check_struct_bool_fields(fixtures_dir);
    check_struct_array_unproven_guarded(fixtures_dir);

    std::cout << "OK\n";
    return 0;
}
