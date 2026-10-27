// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "../src/codegen/codegen_helpers.h"
#include "codegen_direct_test_support.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <variant>
namespace fs = std::filesystem;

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

static void check_codegen_let_array_guards_case_01()
{

    expect_codegen_diag("fn main() -> Int {\n"
                        "  let a: [Int; 2] = b;\n"
                        "  return 0;\n"
                        "}\n",
                        "initializer must be an array repeat literal",
                        "non-repeat array let");
}

static void check_codegen_let_array_guards_case_02()
{

    expect_codegen_diag("fn main() -> Int {\n"
                        "  let a: [U8; 0] = [1; 0];\n"
                        "  return 0;\n"
                        "}\n",
                        "invalid length '0'", "zero-length array let");
}

static void check_codegen_let_array_guards_case_03()
{

    expect_codegen_diag("fn main() -> Int {\n"
                        "  let a: [U8; 5000] = [1; 5000];\n"
                        "  return 0;\n"
                        "}\n",
                        "invalid length '5000'", "oversized array let");
}

static void check_codegen_let_array_guards_case_04()
{

    expect_codegen_diag("fn main() -> Int {\n"
                        "  let a: [Int; 2] = [nosuch(), 1];\n"
                        "  return 0;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad list element");
}

static void check_codegen_let_array_guards_case_05()
{

    expect_codegen_diag("fn main() -> Int {\n"
                        "  let x: Foo = 0;\n"
                        "  return 0;\n"
                        "}\n",
                        "type 'Foo' is not supported in freestanding target",
                        "unsupported local type");
}

static void check_codegen_let_array_guards_case_06()
{

    expect_codegen_diag("fn main() -> Int {\n"
                        "  let a: [Int; 2] = [nosuch(); 2];\n"
                        "  return 0;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad repeat value");
}

static void check_codegen_let_array_guards_case_07()
{

    expect_codegen_diag("fn main() -> Unit {\n"
                        "  return 0;\n"
                        "}\n",
                        "cannot return a value from a function whose return "
                        "type lowers to void",
                        "return in void fn");
}

static void check_codegen_let_array_guards_case_08()
{

    expect_codegen_diag("fn main() -> Int {\n"
                        "  let x: Int = 0;\n"
                        "  x = nosuch();\n"
                        "  return x;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad assign value");
}

static void check_codegen_let_array_guards_case_09()
{

    expect_codegen_diag("fn main() -> Int {\n"
                        "  let x: Int = nosuch();\n"
                        "  return x;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad let value");
}

static void check_codegen_let_array_guards_case_10()
{

    expect_codegen_diag("fn main() -> Int {\n"
                        "  if (nosuch()) {\n"
                        "    return 1;\n"
                        "  }\n"
                        "  return 0;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad if condition");
}

static void check_codegen_let_array_guards_case_11()
{

    expect_codegen_diag("fn main() -> Int {\n"
                        "  while (nosuch()) {\n"
                        "    return 1;\n"
                        "  }\n"
                        "  return 0;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad while condition");
}

static void check_codegen_let_array_guards_case_12()
{

    expect_codegen_diag("fn main() -> Int {\n"
                        "  return nosuch();\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad return value");
}

static void check_codegen_let_array_guards_case_13()
{

    expect_codegen_diag("fn main() -> Int {\n"
                        "  nosuch();\n"
                        "  return 0;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad expr statement");
}

static void check_codegen_let_array_guards_case_14()
{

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

static void check_codegen_let_array_guards()
{
    check_codegen_let_array_guards_case_01();
    check_codegen_let_array_guards_case_02();
    check_codegen_let_array_guards_case_03();
    check_codegen_let_array_guards_case_04();
    check_codegen_let_array_guards_case_05();
    check_codegen_let_array_guards_case_06();
    check_codegen_let_array_guards_case_07();
    check_codegen_let_array_guards_case_08();
    check_codegen_let_array_guards_case_09();
    check_codegen_let_array_guards_case_10();
    check_codegen_let_array_guards_case_11();
    check_codegen_let_array_guards_case_12();
    check_codegen_let_array_guards_case_13();
    check_codegen_let_array_guards_case_14();
}

static void check_codegen_expr_errors_case_01()
{

    expect_codegen_diag("fn main() -> F64 {\n"
                        "  return 1e400;\n"
                        "}\n",
                        "not a finite F64 value", "non-finite F64");
}

static void check_codegen_expr_errors_case_02()
{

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
            fail(std::string(
                     "expected type checking to succeed for non-finite F32 "
                     "literal:\n") +
                 messages);
        }
        const auto result = curlee::codegen::codegen_freestanding_c(
            program, &std::get<curlee::types::TypeInfo>(typed));
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                result))
        {
            fail("expected codegen to fail for non-finite F32 literal");
        }
        bool found = false;
        for (const auto& d :
             std::get<std::vector<curlee::diag::Diagnostic>>(result))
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
}

static void check_codegen_expr_errors_case_03()
{

    expect_codegen_contains("fn main() -> Int {\n"
                            "  let a: Int = 3;\n"
                            "  let b: Int = 4;\n"
                            "  if (a <= b) {\n"
                            "    return 1;\n"
                            "  }\n"
                            "  return 0;\n"
                            "}\n",
                            "<=", "less-equal emission");
}

static void check_codegen_expr_errors_case_04()
{

    expect_codegen_contains("fn main() -> Int {\n"
                            "  let a: Int = 3;\n"
                            "  let b: Int = 4;\n"
                            "  if (a >= b) {\n"
                            "    return 1;\n"
                            "  }\n"
                            "  return 0;\n"
                            "}\n",
                            ">=", "greater-equal emission");
}

static void check_codegen_expr_errors_case_05()
{

    expect_codegen_diag("fn main() -> Int {\n"
                        "  return nosuch() + 1;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad binary lhs");
}

static void check_codegen_expr_errors_case_06()
{

    expect_codegen_diag("fn main() -> Int {\n"
                        "  return 1 + nosuch();\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad binary rhs");
}

static void check_codegen_expr_errors_case_07()
{

    expect_codegen_diag("fn main() -> Int {\n"
                        "  return nosuch().x;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad member base");
}

static void check_codegen_expr_errors_case_08()
{

    expect_codegen_contains("enum E { V(Int); }\n"
                            "fn main() -> E {\n"
                            "  return E::V;\n"
                            "}\n",
                            ".payload.V", "bare payload variant");
}

static void check_codegen_expr_errors_case_09()
{

    expect_codegen_diag("enum E { A; }\n"
                        "fn main() -> E {\n"
                        "  return Nope::A();\n"
                        "}\n",
                        "unknown enum 'Nope'", "unknown enum ctor");
}

static void check_codegen_expr_errors_case_10()
{

    expect_codegen_diag("struct P { a: Int; }\n"
                        "fn main() -> P {\n"
                        "  return Q { a: 1 };\n"
                        "}\n",
                        "unknown struct 'Q'", "unknown struct literal");
}

static void check_codegen_expr_errors_case_11()
{

    expect_codegen_diag("struct P { a: Int; b: Int; }\n"
                        "fn main() -> P {\n"
                        "  return P { a: 1 };\n"
                        "}\n",
                        "missing field 'b'", "missing struct field");
}

static void check_codegen_expr_errors_case_12()
{

    expect_codegen_diag("struct P { a: Int; b: Int; }\n"
                        "fn main() -> P {\n"
                        "  return P { a: 1, b: nosuch() };\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad struct field");
}

static void check_codegen_expr_errors()
{
    check_codegen_expr_errors_case_01();
    check_codegen_expr_errors_case_02();
    check_codegen_expr_errors_case_03();
    check_codegen_expr_errors_case_04();
    check_codegen_expr_errors_case_05();
    check_codegen_expr_errors_case_06();
    check_codegen_expr_errors_case_07();
    check_codegen_expr_errors_case_08();
    check_codegen_expr_errors_case_09();
    check_codegen_expr_errors_case_10();
    check_codegen_expr_errors_case_11();
    check_codegen_expr_errors_case_12();
}

void run_codegen_case_group_2()
{
    check_codegen_param_walker_guards();
    check_codegen_let_array_guards();
    check_codegen_expr_errors();
}
