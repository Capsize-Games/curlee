// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "parser_test_support.h"
using namespace parser_test_support;

void check_array_length_errors()
{
    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let a: [U8; 99999999999999999999999] = [0; 3];\n"
                          "  return 0;\n"
                          "}\n",
                          "array length constant is too large"))
    {
        fail("expected oversized array length to fail");
    }
    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let a: [U8; 18446744073709551615 * 2] = [0; 3];\n"
                          "  return 0;\n"
                          "}\n",
                          "array length constant overflow"))
    {
        fail("expected overflowing array length to fail");
    }
    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let a: [U8; (nope)] = [0; 3];\n"
                          "  return 0;\n"
                          "}\n",
                          "array length must be an integer literal"))
    {
        fail("expected parenthesized bad length factor to fail");
    }
    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let a: [U8; (3] = [0; 3];\n"
                          "  return 0;\n"
                          "}\n",
                          "expected ')' after array length"))
    {
        fail("expected unclosed length group to fail");
    }
    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let a: [U8; 2 * nope] = [0; 3];\n"
                          "  return 0;\n"
                          "}\n",
                          "array length must be an integer literal"))
    {
        fail("expected bad length product factor to fail");
    }
    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let a: [U8; nope] = [0; 3];\n"
                          "  return 0;\n"
                          "}\n",
                          "array length must be an integer literal"))
    {
        fail("expected bad array length name to fail");
    }
}

void check_array_literal_errors()
{
    (void)parse_ok("fn main() -> Int {\n"
                   "  let a: [Int; 3] = [1, 2,];\n"
                   "  return 0;\n"
                   "}\n",
                   "trailing comma in array literal");
    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let a: [Int; 2] = [1, ,];\n"
                          "  return 0;\n"
                          "}\n",
                          "expected expression"))
    {
        fail("expected empty array element to fail");
    }
    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let a: [Int; 2] = [1, 2;\n"
                          "  return 0;\n"
                          "}\n",
                          "expected ']'"))
    {
        fail("expected unclosed array literal to fail");
    }
    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let a: [Int; 2] = [; 2];\n"
                          "  return 0;\n"
                          "}\n",
                          "expected expression"))
    {
        fail("expected empty repeat value to fail");
    }
    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let a: [Int; 2] = [0 2];\n"
                          "  return 0;\n"
                          "}\n",
                          "expected ';' after array literal value"))
    {
        fail("expected repeat without ';' to fail");
    }
    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let a: [Int; 2] = [0; nope];\n"
                          "  return 0;\n"
                          "}\n",
                          "array length must be an integer literal"))
    {
        fail("expected bad repeat count to fail");
    }
    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let a: [Int; 2] = [0; 2;\n"
                          "  return 0;\n"
                          "}\n",
                          "expected ']' after array literal count"))
    {
        fail("expected unclosed repeat literal to fail");
    }
}

void check_type_form_errors()
{
    if (!parse_fails_with(
            "fn main() -> Int {\n"
            "  let a: [3; 3] = [0; 3];\n"
            "  return 0;\n"
            "}\n",
            "expected element type name after '[' in array type"))
    {
        fail("expected non-identifier array element type to fail");
    }
    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let a: [U8 3] = [0; 3];\n"
                          "  return 0;\n"
                          "}\n",
                          "expected ';' after array element type"))
    {
        fail("expected array type without ';' to fail");
    }
    if (!parse_fails_with("fn f(x: [U8; 3) -> Int {\n"
                          "  return 0;\n"
                          "}\n",
                          "expected ']' after array length"))
    {
        fail("expected unclosed array type to fail");
    }
    if (!parse_fails_with("fn f(x: Phys<3>) -> Int {\n"
                          "  return 0;\n"
                          "}\n",
                          "expected type name after '<'"))
    {
        fail("expected non-identifier type argument to fail");
    }
    if (!parse_fails_with("fn f(x: Phys<U32) -> Int {\n"
                          "  return 0;\n"
                          "}\n",
                          "expected '>' after type argument"))
    {
        fail("expected unclosed type argument to fail");
    }
    if (!parse_fails_with("fn f(r: &Int) -> Int {\n"
                          "  return 0;\n"
                          "}\n",
                          "expected '[' after '&'/'&mut' array ref"))
    {
        fail("expected non-array ref type to fail");
    }
    if (!parse_fails_with(
            "fn f(r: &[3; 3]) -> Int {\n"
            "  return 0;\n"
            "}\n",
            "expected element type name after '[' in array type"))
    {
        fail("expected bad ref element type to fail");
    }
}

static void check_static_decl_errors_case_01()
{

    if (!parse_fails_with("extern static 5: Int = 5;\n"
                          "fn main() -> Int {\n"
                          "  return 0;\n"
                          "}\n",
                          "expected variable name after 'static'"))
    {
        fail("expected bad extern static name to fail");
    }
}

static void check_static_decl_errors_case_02()
{

    if (!parse_fails_with("static x Int = 5;\n"
                          "fn main() -> Int {\n"
                          "  return 0;\n"
                          "}\n",
                          "expected ':' after static variable name"))
    {
        fail("expected static without ':' to fail");
    }
}

static void check_static_decl_errors_case_03()
{

    if (!parse_fails_with(
            "static x: [3; 3] = [0; 3];\n"
            "fn main() -> Int {\n"
            "  return 0;\n"
            "}\n",
            "expected element type name after '[' in array type"))
    {
        fail("expected bad static array element type to fail");
    }
}

static void check_static_decl_errors_case_04()
{

    if (!parse_fails_with("static x: Int 5;\n"
                          "fn main() -> Int {\n"
                          "  return 0;\n"
                          "}\n",
                          "expected '=' in static declaration"))
    {
        fail("expected static without '=' to fail");
    }
}

static void check_static_decl_errors_case_05()
{

    if (!parse_fails_with("static x: Int = 5",
                          "expected ';' after static declaration"))
    {
        fail("expected static without ';' to fail");
    }
}

static void check_static_decl_errors_case_06()
{

    if (!parse_fails_with(
            "static x: Int = ingest(\"f\");\n"
            "fn main() -> Int {\n"
            "  return 0;\n"
            "}\n",
            "ingest is only allowed as a module-level static array"))
    {
        fail("expected scalar ingest static to fail");
    }
}

static void check_static_decl_errors_case_07()
{

    if (!parse_fails_with("static a: [U8; 2] = ingest(123);\n"
                          "fn main() -> Int {\n"
                          "  return 0;\n"
                          "}\n",
                          "ingest path must be a string literal"))
    {
        fail("expected non-string ingest path to fail");
    }
}

static void check_static_decl_errors_case_08()
{

    if (!parse_fails_with("static x: Int = ;\n"
                          "fn main() -> Int {\n"
                          "  return 0;\n"
                          "}\n",
                          "expected expression"))
    {
        fail("expected static with empty value to fail");
    }
}

void check_static_decl_errors()
{
    check_static_decl_errors_case_01();
    check_static_decl_errors_case_02();
    check_static_decl_errors_case_03();
    check_static_decl_errors_case_04();
    check_static_decl_errors_case_05();
    check_static_decl_errors_case_06();
    check_static_decl_errors_case_07();
    check_static_decl_errors_case_08();
}

static void check_const_decl_errors_case_01()
{

    (void)parse_ok("const B: Bool = false;\n"
                   "fn main() -> Bool [ ensures B; ] {\n"
                   "  return B;\n"
                   "}\n",
                   "false Bool const in contract and body");
}

static void check_const_decl_errors_case_02()
{

    if (!parse_fails_with("const B: Bool = 5;\n"
                          "fn main() -> Bool {\n"
                          "  return true;\n"
                          "}\n",
                          "const Bool value must be 'true', 'false'"))
    {
        fail("expected non-Bool const Bool value to fail");
    }
}

static void check_const_decl_errors_case_03()
{

    if (!parse_fails_with("const 5: Int = 5;\n"
                          "fn main() -> Int {\n"
                          "  return 0;\n"
                          "}\n",
                          "expected variable name after 'const'"))
    {
        fail("expected const without a name to fail");
    }
}

static void check_const_decl_errors_case_04()
{

    if (!parse_fails_with("const x Int = 5;\n"
                          "fn main() -> Int {\n"
                          "  return 0;\n"
                          "}\n",
                          "expected ':'"))
    {
        fail("expected const without ':' to fail");
    }
}

static void check_const_decl_errors_case_05()
{

    if (!parse_fails_with(
            "const x: [3; 3] = [0; 3];\n"
            "fn main() -> Int {\n"
            "  return 0;\n"
            "}\n",
            "expected element type name after '[' in array type"))
    {
        fail("expected bad const array element type to fail");
    }
}

static void check_const_decl_errors_case_06()
{

    if (!parse_fails_with("const x: Int 5;\n"
                          "fn main() -> Int {\n"
                          "  return 0;\n"
                          "}\n",
                          "expected '='"))
    {
        fail("expected const without '=' to fail");
    }
}

static void check_const_decl_errors_case_07()
{

    if (!parse_fails_with("const x: Int = ;\n"
                          "fn main() -> Int {\n"
                          "  return 0;\n"
                          "}\n",
                          "array length must be an integer literal"))
    {
        fail("expected const with empty value to fail");
    }
}

static void check_const_decl_errors_case_08()
{

    if (!parse_fails_with("const A: [U8; 2] = ;\n"
                          "fn main() -> Int {\n"
                          "  return 0;\n"
                          "}\n",
                          "expected expression"))
    {
        fail("expected const array with empty value to fail");
    }
}

static void check_const_decl_errors_case_09()
{

    if (!parse_fails_with("const A: [U8; 2] = [1, 2]\n"
                          "fn main() -> Int {\n"
                          "  return 0;\n"
                          "}\n",
                          "expected ';'"))
    {
        fail("expected const array without ';' to fail");
    }
}

static void check_const_decl_errors_case_10()
{

    if (!parse_fails_with("const x: Int = 5\n"
                          "fn main() -> Int {\n"
                          "  return 0;\n"
                          "}\n",
                          "expected ';'"))
    {
        fail("expected const scalar without ';' to fail");
    }
}

static void check_const_decl_errors_case_11()
{

    if (!parse_fails_with("const x: Int = nope;\n"
                          "fn main() -> Int {\n"
                          "  return 0;\n"
                          "}\n",
                          "array length must be an integer literal"))
    {
        fail("expected const with unknown name to fail");
    }
}

void check_const_decl_errors()
{
    check_const_decl_errors_case_01();
    check_const_decl_errors_case_02();
    check_const_decl_errors_case_03();
    check_const_decl_errors_case_04();
    check_const_decl_errors_case_05();
    check_const_decl_errors_case_06();
    check_const_decl_errors_case_07();
    check_const_decl_errors_case_08();
    check_const_decl_errors_case_09();
    check_const_decl_errors_case_10();
    check_const_decl_errors_case_11();
}

void check_pred_member_needs_field_name();
void run_parser_added_cases_2();
void run_parser_added_cases_3();
void run_parser_added_cases()
{
    check_pred_member_needs_field_name();
    check_array_length_errors();
    check_array_literal_errors();
    check_type_form_errors();
    check_static_decl_errors();
    check_const_decl_errors();
    run_parser_added_cases_2();
    run_parser_added_cases_3();
}
