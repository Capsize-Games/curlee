// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "parser_test_support.h"
using namespace parser_test_support;

void check_ghost_let_errors()
{
    if (!parse_fails_with("fn main() -> Int {\n"
                          "  ghost 5 = 1;\n"
                          "  return 0;\n"
                          "}\n",
                          "expected 'let' after 'ghost'"))
    {
        fail("expected ghost without 'let' to fail");
    }
    if (!parse_fails_with("fn main() -> Int {\n"
                          "  ghost let 5 = 1;\n"
                          "  return 0;\n"
                          "}\n",
                          "expected identifier after 'ghost let'"))
    {
        fail("expected ghost let without a name to fail");
    }
    if (!parse_fails_with(
            "fn main() -> Int {\n"
            "  ghost let x: [3; 3] = [0; 3];\n"
            "  return 0;\n"
            "}\n",
            "expected element type name after '[' in array type"))
    {
        fail("expected ghost let with a bad type to fail");
    }
    if (!parse_fails_with("fn main() -> Int {\n"
                          "  ghost let x 1;\n"
                          "  return 0;\n"
                          "}\n",
                          "expected '=' in ghost let statement"))
    {
        fail("expected ghost let without '=' to fail");
    }
    if (!parse_fails_with("fn main() -> Int {\n"
                          "  ghost let x = ;\n"
                          "  return 0;\n"
                          "}\n",
                          "expected expression"))
    {
        fail("expected ghost let with empty value to fail");
    }
    if (!parse_fails_with("fn main() -> Int {\n"
                          "  ghost let x = 1\n"
                          "  return 0;\n"
                          "}\n",
                          "expected ';' after ghost let statement"))
    {
        fail("expected ghost let without ';' to fail");
    }
    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let a: [U8; 2] = ingest(123);\n"
                          "  return 0;\n"
                          "}\n",
                          "ingest path must be a string literal"))
    {
        fail("expected non-string ingest path to fail");
    }
}

void check_statement_expr_errors()
{
    const std::string array_pre = "struct P { x: Int; }\n"
                                  "fn main() -> Int {\n"
                                  "  let a: [Int; 2] = [1, 2];\n"
                                  "  let q: [P; 2] = [P { x: 0 }; 2];\n";
    const std::string post = "  return 0;\n"
                             "}\n";
    if (!parse_fails_with(array_pre + "  a[0] = ;\n" + post,
                          "expected expression"))
    {
        fail("expected index assignment with empty value to fail");
    }
    if (!parse_fails_with(array_pre + "  a[0] = 1\n" + post,
                          "expected ';' after assignment"))
    {
        fail("expected index assignment without ';' to fail");
    }
    if (!parse_fails_with(array_pre + "  q[0].x = ;\n" + post,
                          "expected expression"))
    {
        fail("expected field assignment with empty value to fail");
    }
    if (!parse_fails_with(array_pre + "  q[0].x = 1\n" + post,
                          "expected ';' after assignment"))
    {
        fail("expected field assignment without ';' to fail");
    }
    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let x: Int = 0;\n"
                          "  x = 1 << ;\n"
                          "  return 0;\n"
                          "}\n",
                          "expected expression"))
    {
        fail("expected shift with empty rhs to fail");
    }
    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let a: [Int; 2] = [1, 2];\n"
                          "  let i: Int = a[];\n"
                          "  return 0;\n"
                          "}\n",
                          "expected expression"))
    {
        fail("expected empty index to fail");
    }
    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let a: [Int; 2] = [1, 2];\n"
                          "  let i: Int = a[0;\n"
                          "  return 0;\n"
                          "}\n",
                          "expected ']' after array index"))
    {
        fail("expected unclosed index to fail");
    }
    if (!parse_fails_with("extern", "expected"))
    {
        fail("expected a lone 'extern' to fail");
    }
}

static void check_phys_port_errors_case_01(const std::string& pre,
                                           const std::string& post)
{

    if (!parse_fails_with(pre +
                              "    let fb: Phys<U32> = phys<U32>(0x1000);\n" +
                              "    fb.write()\n" + post,
                          "expected expression"))
    {
        fail("expected write without a value to fail");
    }
}

static void check_phys_port_errors_case_02(const std::string& pre,
                                           const std::string& post)
{

    if (!parse_fails_with(pre +
                              "    let fb: Phys<U32> = phys<U32>(0x1000);\n" +
                              "    fb.write(1\n" + post,
                          "expected ')'"))
    {
        fail("expected unclosed write to fail");
    }
}

static void check_phys_port_errors_case_03(const std::string& pre,
                                           const std::string& post)
{

    if (!parse_fails_with(pre +
                              "    let fb: Phys<U32> = phys<U32>(0x1000);\n" +
                              "    fb.read(1);\n" + post,
                          "read() expects no arguments"))
    {
        fail("expected read with arguments to fail");
    }
}

static void check_phys_port_errors_case_04(const std::string& pre,
                                           const std::string& post)
{

    if (!parse_fails_with(pre + "    return port_inb();\n" + post,
                          "expected expression"))
    {
        fail("expected port read without an address to fail");
    }
}

static void check_phys_port_errors_case_05(const std::string& pre,
                                           const std::string& post)
{

    if (!parse_fails_with(pre + "    port_outb(0x3FD 0);\n" + post,
                          "expected ',' after port"))
    {
        fail("expected port write without ',' to fail");
    }
}

static void check_phys_port_errors_case_06(const std::string& pre,
                                           const std::string& post)
{

    if (!parse_fails_with(pre + "    port_outb(0x3FD, );\n" + post,
                          "expected expression"))
    {
        fail("expected port write with empty value to fail");
    }
}

static void check_phys_port_errors_case_07(const std::string& pre,
                                           const std::string& post)
{

    if (!parse_fails_with(pre + "    return port_inb(0x3FD;\n" + post,
                          "expected ')' after port I/O arguments"))
    {
        fail("expected unclosed port call to fail");
    }
}

static void check_phys_port_errors_case_08(const std::string& pre,
                                           const std::string& post)
{

    if (!parse_fails_with(pre + "    let v: U8 = phys_read_u8();\n" + post,
                          "expected expression"))
    {
        fail("expected runtime read without an address to fail");
    }
}

static void check_phys_port_errors_case_09(const std::string& pre,
                                           const std::string& post)
{

    if (!parse_fails_with(pre + "    let v: U8 = phys_read_u8(1;\n" + post,
                          "expected ')' after runtime phys read address"))
    {
        fail("expected unclosed runtime read to fail");
    }
}

static void check_phys_port_errors_case_10(const std::string& pre,
                                           const std::string& post)
{

    if (!parse_fails_with(pre + "    phys_write_u8();\n" + post,
                          "expected expression"))
    {
        fail("expected runtime write without an address to fail");
    }
}

static void check_phys_port_errors_case_11(const std::string& pre,
                                           const std::string& post)
{

    if (!parse_fails_with(pre + "    phys_write_u8(1 2);\n" + post,
                          "expected ',' after runtime phys write address"))
    {
        fail("expected runtime write without ',' to fail");
    }
}

static void check_phys_port_errors_case_12(const std::string& pre,
                                           const std::string& post)
{

    if (!parse_fails_with(pre + "    phys_write_u8(1, );\n" + post,
                          "expected expression"))
    {
        fail("expected runtime write with empty value to fail");
    }
}

static void check_phys_port_errors_case_13(const std::string& pre,
                                           const std::string& post)
{

    if (!parse_fails_with(pre + "    phys_write_u8(1, 2;\n" + post,
                          "expected ')' after runtime phys write value"))
    {
        fail("expected unclosed runtime write to fail");
    }
}

static void check_phys_port_errors_case_14(const std::string& pre,
                                           const std::string& post)
{

    if (!parse_fails_with(pre + "    let p: Phys<U32> = phys<U32>;\n" + post,
                          "expected '(' after 'phys<U>'"))
    {
        fail("expected phys without '(' to fail");
    }
}

static void check_phys_port_errors_case_15()
{

    if (!parse_fails_with("fn main() -> Int {\n"
                          "  return foo(&5);\n"
                          "}\n",
                          "expected array name after '&'/'&mut'"))
    {
        fail("expected a call with a bad ref argument to fail");
    }
}

void check_phys_port_errors()
{

    const std::string pre = "fn main(pm: cap phys.mem) -> Int {\n"
                            "  unsafe {\n";

    const std::string post = "  }\n"
                             "  return 0;\n"
                             "}\n";
    check_phys_port_errors_case_01(pre, post);
    check_phys_port_errors_case_02(pre, post);
    check_phys_port_errors_case_03(pre, post);
    check_phys_port_errors_case_04(pre, post);
    check_phys_port_errors_case_05(pre, post);
    check_phys_port_errors_case_06(pre, post);
    check_phys_port_errors_case_07(pre, post);
    check_phys_port_errors_case_08(pre, post);
    check_phys_port_errors_case_09(pre, post);
    check_phys_port_errors_case_10(pre, post);
    check_phys_port_errors_case_11(pre, post);
    check_phys_port_errors_case_12(pre, post);
    check_phys_port_errors_case_13(pre, post);
    check_phys_port_errors_case_14(pre, post);
    check_phys_port_errors_case_15();
}

void check_pred_member_needs_field_name()
{
    const std::string src = "fn f(p: Int) -> Int\n"
                            "  [ ensures result. == 1; ]\n"
                            "{ return p; }\n";
    if (!parse_fails_with(src, "expected field name after '.'"))
    {
        fail("expected a dangling '.' in a contract to fail to parse");
    }
}

void run_parser_added_cases_3()
{
    check_ghost_let_errors();
    check_statement_expr_errors();
    check_phys_port_errors();
}

static void expect_induction_error(const std::string& src, const char* what)
{
    const TokenVec toks = lex_ok(src, what);
    auto parsed = curlee::parser::parse(toks);
    if (std::holds_alternative<curlee::parser::Program>(parsed))
    {
        fail(std::string("expected induction-variable rejection for ") + what);
    }
    bool found = false;
    for (const auto& d :
         std::get<std::vector<curlee::diag::Diagnostic>>(parsed))
    {
        if (d.message.find("it is the 'for' loop's induction variable") !=
            std::string::npos)
        {
            found = true;
        }
    }
    if (!found)
    {
        fail(std::string("missing induction diagnostic for ") + what);
    }
}

static void check_nested_induction_assignments()
{
    // For-loop induction variable: assignment in a nested block or match
    // arm is rejected; a shadowing let permits later reassignment.
    expect_induction_error("fn main() -> Int {\n"
                           "  let t: Int = 0;\n"
                           "  for (i in 0..3) {\n"
                           "    {\n"
                           "      i = 1;\n"
                           "    }\n"
                           "  }\n"
                           "  return t;\n"
                           "}\n",
                           "nested-block induction assignment");
    expect_induction_error("enum E { A; B; }\n"
                           "fn main() -> Int {\n"
                           "  let t: Int = 0;\n"
                           "  for (i in 0..3) {\n"
                           "    let e: E = E::A;\n"
                           "    match (e) {\n"
                           "      E::A => { i = 1; }\n"
                           "      E::B => { t = 2; }\n"
                           "    }\n"
                           "  }\n"
                           "  return t;\n"
                           "}\n",
                           "match-arm induction assignment");
}

static void check_shadowed_induction_variable()
{
    const std::string shadowed = "fn main() -> Int {\n"
                                 "  let t: Int = 0;\n"
                                 "  for (i in 0..3) {\n"
                                 "    let i: Int = 5;\n"
                                 "    i = 6;\n"
                                 "    t = i;\n"
                                 "  }\n"
                                 "  return t;\n"
                                 "}\n";
    (void)parse_ok(shadowed, "shadowed induction variable");
}

void check_for_induction_assignment_cases()
{
    check_nested_induction_assignments();
    check_shadowed_induction_variable();
}
