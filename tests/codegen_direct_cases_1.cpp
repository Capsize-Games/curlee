// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "../src/codegen/codegen_helpers.h"
#include "codegen_direct_test_support.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <variant>
namespace fs = std::filesystem;

struct PortIoCase
{
    const char* name;
    const char* helper;
    const char* prelude;
    const char* ret;
    const char* body;
};

static void check_port_io_case(const PortIoCase& c)
{
    const fs::path fixture =
        fs::temp_directory_path() /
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
               << "  unsafe {\n    " << c.body << "  }\n}\n";
    }

    std::string out;
    std::string err;
    const int rc =
        run_cli({"curlee", "build", "-o", "-", fixture.string()}, out, err);
    std::error_code ignored;
    fs::remove(fixture, ignored);
    if (rc != 0)
    {
        fail(std::string("expected port-position '") + c.name +
             "' program to build as freestanding C:\n" + err);
    }
    if (out.find(c.helper) == std::string::npos)
    {
        fail(std::string("expected port helper in generated C for '") +
             c.name + "':\n" + out);
    }
}
static void check_port_io_freestanding_positions()
{
    // The port-I/O usage walkers short-circuit on the first port hit, so
    // each position below gets its own program whose FIRST port read sits
    // in that position; otherwise only the earliest site flips its branch.
    const PortIoCase cases[] = {
        {"let_init", "inw", "", "U16",
         "let v: U16 = port_inw(0x3FD);\n    return v;\n"},
        {"struct_field", "inw", "struct Pair { a: U16; b: U16; }\n", "U16",
         "let p: Pair = Pair { a: port_inw(0x3FD), b: port_inw(0x3FE) };\n    "
         "return p.a;\n"},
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
         "    while (port_inb(0x3FD) == 0) { i = i + 1; if (i > 3) { break; } "
         "}\n"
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
        check_port_io_case(c);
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
                        "cannot declare builtin function 'print'",
                        "builtin fn decl");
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
                        "cannot emit recursive nominal type 'A'",
                        "recursive struct");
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
    expect_codegen_diag(
        "struct S { a: [U8; 2]; }\n"
        "fn main() -> Int {\n"
        "  return 0;\n"
        "}\n",
        "array types are only supported as freestanding local 'let' bindings",
        "array struct field");
    expect_codegen_diag("struct S { c: cap phys.mem; }\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "capabilities have no runtime value",
                        "capability field");
}

static void check_codegen_static_guards_case_01()
{

    expect_codegen_diag("static x: Foo = 0;\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "type 'Foo' is not supported in freestanding target",
                        "unsupported static type");
}

static void check_codegen_static_guards_case_02()
{

    expect_codegen_diag("static a: [Int; 2] = [nosuch(), 1];\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "unknown function 'nosuch'",
                        "bad static list element");
}

static void check_codegen_static_guards_case_03()
{

    expect_codegen_diag("static a: [U8; 2] = b;\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "initializer must be an array repeat literal",
                        "non-repeat static array");
}

static void check_codegen_static_guards_case_04()
{

    expect_codegen_diag("static a: [U8; 2] = [nosuch(); 2];\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "unknown function 'nosuch'",
                        "bad static repeat value");
}

static void check_codegen_static_guards_case_05()
{

    expect_codegen_diag("static a: [U8; 0] = [1; 0];\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "invalid length '0'", "zero-length static array");
}

static void check_codegen_static_guards_case_06()
{

    expect_codegen_diag("static x: Int = nosuch();\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad static value");
}

static void check_codegen_static_guards_case_07()
{

    expect_codegen_diag("static a: [U8; 2] = ingest(\"f\");\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "ingest initializer was not resolved",
                        "unresolved ingest static");
}

static void check_codegen_static_guards_case_08()
{

    expect_codegen_diag("fn main() -> Int {\n"
                        "  let a: [Int; 2] = [1, 2];\n"
                        "  a[nosuch()] = 1;\n"
                        "  return 0;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad index assignment");
}

static void check_codegen_static_guards_case_09()
{

    expect_codegen_diag("fn main() -> Int {\n"
                        "  let x: Int = 0;\n"
                        "  x.write(1);\n"
                        "  return 0;\n"
                        "}\n",
                        "Phys", "non-phys write base");
}

static void check_codegen_static_guards_case_10()
{

    expect_codegen_diag("enum E { V(Int); }\n"
                        "fn main() -> E {\n"
                        "  return E::V(nosuch());\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad ctor payload");
}

static void check_codegen_static_guards_case_11()
{

    expect_codegen_diag("enum E { A; B; }\n"
                        "fn main() -> E {\n"
                        "  return E::A(1);\n"
                        "}\n",
                        "no storable C representation",
                        "payload-less ctor with arg");
}

static void check_codegen_static_guards_case_12()
{

    expect_codegen_diag("fn main() -> Int {\n"
                        "  return f32(nosuch());\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad f32 argument");
}

static void check_codegen_static_guards_case_13()
{

    expect_codegen_diag("enum E { A; B; }\n"
                        "fn main() -> Int {\n"
                        "  let e: E = E::A;\n"
                        "  return variant_unwrap(e, Nope::A);\n"
                        "}\n",
                        "requires a payload-bearing variant",
                        "unwrap unknown enum");
}

static void check_codegen_static_guards_case_14()
{

    // An enum that carries its own type as a payload cannot be ordered.
    expect_codegen_diag("enum E { V(E); }\n"
                        "fn main() -> E {\n"
                        "  return E::V(E::A);\n"
                        "}\n",
                        "cannot emit recursive nominal type 'E'",
                        "recursive enum");
}

static void check_codegen_static_guards()
{
    check_codegen_static_guards_case_01();
    check_codegen_static_guards_case_02();
    check_codegen_static_guards_case_03();
    check_codegen_static_guards_case_04();
    check_codegen_static_guards_case_05();
    check_codegen_static_guards_case_06();
    check_codegen_static_guards_case_07();
    check_codegen_static_guards_case_08();
    check_codegen_static_guards_case_09();
    check_codegen_static_guards_case_10();
    check_codegen_static_guards_case_11();
    check_codegen_static_guards_case_12();
    check_codegen_static_guards_case_13();
    check_codegen_static_guards_case_14();
}

static void check_codegen_terminators_case_01()
{

    // Every shape that falls off the end still gets the trailing return.
    expect_codegen_contains("fn main() -> Int {\n"
                            "}\n",
                            "return 0;", "empty body");
}

static void check_codegen_terminators_case_02()
{

    expect_codegen_contains("fn main() -> Int {\n"
                            "  let x: Int = 0;\n"
                            "  match (x) {\n"
                            "  }\n"
                            "}\n",
                            "return 0;", "empty match");
}

static void check_codegen_terminators_case_03()
{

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
}

static void check_codegen_terminators_case_04()
{

    expect_codegen_contains("fn main() -> Int {\n"
                            "  let i: Int = 0;\n"
                            "  while (i < 10) {\n"
                            "    i = i + 1;\n"
                            "  }\n"
                            "}\n",
                            "return 0;", "while tail");
}

static void check_codegen_terminators_case_05()
{

    {
        // Linking on x86-64 rejects floats: the kernel runs with -mno-sse.
        const std::string link_src = "fn main() -> F64 {\n"
                                     "  return 1.5;\n"
                                     "}\n";
        auto program = parse_for_codegen(link_src, "float link");
        const auto result = curlee::codegen::codegen_freestanding_c(
            program, nullptr, false, true);
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                result))
        {
            fail("expected codegen to fail for float link");
        }
        bool found = false;
        for (const auto& d :
             std::get<std::vector<curlee::diag::Diagnostic>>(result))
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
}

static void check_codegen_terminators_case_06()
{

    expect_codegen_contains("fn main() -> Int {\n"
                            "  {\n"
                            "    return 1;\n"
                            "  }\n"
                            "}\n",
                            "return 1;", "bare block tail");
}

static void check_codegen_terminators_case_07()
{

    expect_codegen_contains("fn main() -> Int {\n"
                            "  unsafe {\n"
                            "    return 1;\n"
                            "  }\n"
                            "}\n",
                            "return 1;", "unsafe tail");
}

static void check_codegen_terminators_case_08()
{

    expect_codegen_contains("fn main() {\n"
                            "  return;\n"
                            "}\n",
                            "void", "typeless function");
}

static void check_codegen_terminators_case_09()
{

    // A port write in an index assignment also triggers the prologue.
    expect_codegen_contains("fn main(pm: cap phys.mem) -> Int {\n"
                            "  unsafe {\n"
                            "    let a: [U8; 2] = [0; 2];\n"
                            "    a[0] = port_inb(0x3FD);\n"
                            "  }\n"
                            "  return 0;\n"
                            "}\n",
                            "curlee_port_inb", "port index assignment");
}

static void check_codegen_terminators_case_10()
{

    // A literal Phys base reads through the literal address.
    expect_codegen_contains("fn main() -> Int {\n"
                            "  return phys<U32>(0x1000).read();\n"
                            "}\n",
                            "0x1000", "literal phys base");
}

static void check_codegen_terminators_case_11()
{

    // A failing port value still reports the call underneath.
    expect_codegen_diag("fn main(pm: cap phys.mem) -> Int {\n"
                        "  unsafe {\n"
                        "    port_outb(0x3FD, nosuch());\n"
                        "  }\n"
                        "  return 0;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad port value");
}

static void check_codegen_terminators_case_12()
{

    // A capability static has no C type: the void check fires.
    expect_codegen_diag(
        "static x: cap phys.mem = 0;\n"
        "fn main() -> Int {\n"
        "  return 0;\n"
        "}\n",
        "type 'phys.mem' is not supported in freestanding target",
        "capability static");
}

static void check_codegen_terminators_case_13()
{

    {
        // f32()/f64() conversions also reject on a link target.
        const std::string conv_src = "fn main() -> Int {\n"
                                     "  return f32(1);\n"
                                     "}\n";
        auto program = parse_for_codegen(conv_src, "f32 link");
        const auto result = curlee::codegen::codegen_freestanding_c(
            program, nullptr, false, true);
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                result))
        {
            fail("expected codegen to fail for f32 link");
        }
        bool found = false;
        for (const auto& d :
             std::get<std::vector<curlee::diag::Diagnostic>>(result))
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

static void check_codegen_terminators()
{
    check_codegen_terminators_case_01();
    check_codegen_terminators_case_02();
    check_codegen_terminators_case_03();
    check_codegen_terminators_case_04();
    check_codegen_terminators_case_05();
    check_codegen_terminators_case_06();
    check_codegen_terminators_case_07();
    check_codegen_terminators_case_08();
    check_codegen_terminators_case_09();
    check_codegen_terminators_case_10();
    check_codegen_terminators_case_11();
    check_codegen_terminators_case_12();
    check_codegen_terminators_case_13();
}

void run_codegen_case_group_1()
{
    check_port_io_freestanding_positions();
    check_codegen_run_guards();
    check_codegen_static_guards();
    check_codegen_terminators();
}
