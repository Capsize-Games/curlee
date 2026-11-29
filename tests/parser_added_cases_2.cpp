// SPDX-License-Identifier: Apache-2.0
#include "parser_test_support.h"
using namespace parser_test_support;

void check_contract_clause_errors()
{
    if (!parse_fails_with("fn f() -> Int [ requires ; ] {\n"
                          "  return 0;\n"
                          "}\n",
                          "expected predicate"))
    {
        fail("expected empty requires to fail");
    }
    if (!parse_fails_with("fn f() -> Int [ fuel 1; fuel 2; ] {\n"
                          "  return 0;\n"
                          "}\n",
                          "duplicate 'fuel' clause in contract block"))
    {
        fail("expected duplicate fuel to fail");
    }
    if (!parse_fails_with("fn f() -> Int [ ghost let x = ; ] {\n"
                          "  return 0;\n"
                          "}\n",
                          "expected expression"))
    {
        fail("expected empty contract ghost let to fail");
    }
    if (!parse_fails_with("fn f() -> Int [ requires f(,); ] {\n"
                          "  return 0;\n"
                          "}\n",
                          "expected predicate"))
    {
        fail("expected empty predicate call argument to fail");
    }
    if (!parse_fails_with("fn f() -> Int [ requires f(x;); ] {\n"
                          "  return 0;\n"
                          "}\n",
                          "expected ')' after predicate call"))
    {
        fail("expected unclosed predicate call to fail");
    }
}

static void check_loop_contract_errors_case_01(const std::string& header,
                                               const std::string& footer)
{

    if (!parse_fails_with(header + "    [ invariant ; ]\n" + footer,
                          "expected predicate"))
    {
        fail("expected empty invariant to fail");
    }
}

static void check_loop_contract_errors_case_02(const std::string& header,
                                               const std::string& footer)
{

    if (!parse_fails_with(header + "    [ decreases ; ]\n" + footer,
                          "expected predicate"))
    {
        fail("expected empty decreases to fail");
    }
}

static void check_loop_contract_errors_case_03(const std::string& header,
                                               const std::string& footer)
{

    if (!parse_fails_with(header + "    [ decreases i; decreases i; ]\n" +
                              footer,
                          "duplicate 'decreases' clause in loop contract"))
    {
        fail("expected duplicate decreases to fail");
    }
}

static void check_loop_contract_errors_case_04(const std::string& header,
                                               const std::string& footer)
{

    if (!parse_fails_with(header + "    [ foo; ]\n" + footer,
                          "expected 'invariant' or 'decreases' in contract"))
    {
        fail("expected bad loop contract clause to fail");
    }
}

static void check_loop_contract_errors_case_05()
{

    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let i: Int = 0;\n"
                          "  let n: Int = 10;\n"
                          "  while (i < n)\n"
                          "    [ invariant i > 0; ",
                          "expected ']' to end loop contract block"))
    {
        fail("expected unclosed loop contract to fail");
    }
}

static void check_loop_contract_errors_case_06()
{

    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let t: Int = 0;\n"
                          "  for (i in 0..3) [ foo; ] {\n"
                          "    t = i;\n"
                          "  }\n"
                          "  return t;\n"
                          "}\n",
                          "expected 'invariant' or 'decreases' in contract"))
    {
        fail("expected bad for-loop contract clause to fail");
    }
}

static void check_loop_contract_errors_case_07()
{

    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let t: Int = 0;\n"
                          "  for (i in 0..3) [ decreases i; ] {\n"
                          "    t = i;\n"
                          "  }\n"
                          "  return t;\n"
                          "}\n",
                          "'for' already generates a 'decreases' clause"))
    {
        fail("expected for-loop decreases to fail");
    }
}

static void check_loop_contract_errors_case_08()
{

    if (!parse_fails_with("fn main() -> Int {\n"
                          "  for (i in 0..3) {\n"
                          "    while (i < 10) {\n"
                          "      i = i + 1;\n"
                          "    }\n"
                          "  }\n"
                          "  return 0;\n"
                          "}\n",
                          "cannot assign to 'i'"))
    {
        fail("expected nested induction assignment to fail");
    }
}

static void check_loop_contract_errors_case_09()
{

    (void)parse_ok("fn main() -> Int {\n"
                   "  let t: Int = 0;\n"
                   "  for (i in 0..3) [ invariant i >= 0; ] {\n"
                   "    t = i;\n"
                   "  }\n"
                   "  return t;\n"
                   "}\n",
                   "for loop with an invariant");
}

static void check_loop_contract_errors_case_10()
{

    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let a: [U8; 18446744073709551615 + 1] = [0; 3];\n"
                          "  return 0;\n"
                          "}\n",
                          "array length constant overflow"))
    {
        fail("expected overflowing length sum to fail");
    }
}

static void check_loop_contract_errors_case_11()
{

    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let a: [U8; 3 + nope] = [0; 3];\n"
                          "  return 0;\n"
                          "}\n",
                          "array length must be an integer literal"))
    {
        fail("expected bad length sum term to fail");
    }
}

static void check_loop_contract_errors_case_12()
{

    if (!parse_fails_with("fn f() -> Int [ fuel ; ] {\n"
                          "  return 0;\n"
                          "}\n",
                          "expected predicate"))
    {
        fail("expected empty fuel to fail");
    }
}

static void check_loop_contract_errors_case_13()
{

    (void)parse_ok("enum E { A; B; }\n"
                   "fn main() -> Int {\n"
                   "  let t: Int = 0;\n"
                   "  let e: E = E::A;\n"
                   "  for (i in 0..3) {\n"
                   "    match (e) {\n"
                   "      E::A => { t = 1; }\n"
                   "      E::B => { t = 2; }\n"
                   "    }\n"
                   "  }\n"
                   "  return t;\n"
                   "}\n",
                   "for with a clean match");
}

static void check_loop_contract_errors_case_14()
{

    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let i: Int = 0;\n"
                          "  while (i < 10) {\n"
                          "    break\n"
                          "  }\n"
                          "  return i;\n"
                          "}\n",
                          "expected ';' after 'break'"))
    {
        fail("expected break without ';' to fail");
    }
}

static void check_loop_contract_errors_case_15()
{

    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let q: [U8; 2] = [0; 2];\n"
                          "  return addr_of();\n"
                          "}\n",
                          "expected expression"))
    {
        fail("expected addr_of without an argument to fail");
    }
}

static void check_loop_contract_errors_case_16()
{

    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let q: [U8; 2] = [0; 2];\n"
                          "  return addr_of(q;\n"
                          "}\n",
                          "expected ')' after addr_of argument"))
    {
        fail("expected unclosed addr_of to fail");
    }
}

static void check_ptr_builtin_errors()
{
    // Checked-pointer builtins (issue #340): `ptr_of`, `ptr_read` and
    // `ptr_addr` take exactly one argument; anything else is a parse
    // error here so callers never see an arity mismatch.
    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let q: [U8; 2] = [0; 2];\n"
                          "  return ptr_of();\n"
                          "}\n",
                          "expected expression"))
    {
        fail("expected ptr_of without an argument to fail");
    }
    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let q: [U8; 2] = [0; 2];\n"
                          "  return ptr_read(q, q);\n"
                          "}\n",
                          "expected ')' after ptr_read argument"))
    {
        fail("expected ptr_read with two arguments to fail");
    }
    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let q: [U8; 2] = [0; 2];\n"
                          "  return ptr_addr(q;\n"
                          "}\n",
                          "expected ')' after ptr_addr argument"))
    {
        fail("expected unclosed ptr_addr to fail");
    }
    // Bare builtin names (no parens) parse as plain reads, covering the
    // `check(LParen)`-false arm of the builtin dispatch.
    (void)parse_ok("fn main() -> Int {\n"
                   "  ptr_of;\n"
                   "  ptr_read;\n"
                   "  ptr_addr;\n"
                   "  return 0;\n"
                   "}\n",
                   "bare checked-pointer names");
}

static void check_loop_contract_errors_case_17()
{

    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let a: [U8; 2] = ingest(\"f\";\n"
                          "  return 0;\n"
                          "}\n",
                          "expected ')' after ingest path"))
    {
        fail("expected unclosed ingest to fail");
    }
}

void check_loop_contract_errors()
{

    const std::string header = "fn main() -> Int {\n"
                               "  let i: Int = 0;\n"
                               "  let n: Int = 10;\n"
                               "  while (i < n)\n";

    const std::string footer = "  {\n"
                               "    i = i + 1;\n"
                               "  }\n"
                               "  return i;\n"
                               "}\n";
    check_loop_contract_errors_case_01(header, footer);
    check_loop_contract_errors_case_02(header, footer);
    check_loop_contract_errors_case_03(header, footer);
    check_loop_contract_errors_case_04(header, footer);
    check_loop_contract_errors_case_05();
    check_loop_contract_errors_case_06();
    check_loop_contract_errors_case_07();
    check_loop_contract_errors_case_08();
    check_loop_contract_errors_case_09();
    check_loop_contract_errors_case_10();
    check_loop_contract_errors_case_11();
    check_loop_contract_errors_case_12();
    check_loop_contract_errors_case_13();
    check_loop_contract_errors_case_14();
    check_loop_contract_errors_case_15();
    check_loop_contract_errors_case_16();
    check_loop_contract_errors_case_17();
}

static void check_for_header_errors_case_01()
{

    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let t: Int = 0;\n"
                          "  for i in 0..3) {\n"
                          "    t = i;\n"
                          "  }\n"
                          "  return t;\n"
                          "}\n",
                          "expected '(' after 'for'"))
    {
        fail("expected for without '(' to fail");
    }
}

static void check_for_header_errors_case_02()
{

    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let t: Int = 0;\n"
                          "  for (5 in 0..3) {\n"
                          "    t = 1;\n"
                          "  }\n"
                          "  return t;\n"
                          "}\n",
                          "expected loop variable name after 'for ('"))
    {
        fail("expected for without a variable to fail");
    }
}

static void check_for_header_errors_case_03()
{

    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let t: Int = 0;\n"
                          "  for (i 0..3) {\n"
                          "    t = i;\n"
                          "  }\n"
                          "  return t;\n"
                          "}\n",
                          "expected 'in' after for-loop variable"))
    {
        fail("expected for without 'in' to fail");
    }
}

static void check_for_header_errors_case_04()
{

    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let t: Int = 0;\n"
                          "  for (i in ..3) {\n"
                          "    t = i;\n"
                          "  }\n"
                          "  return t;\n"
                          "}\n",
                          "expected expression"))
    {
        fail("expected for without a range start to fail");
    }
}

static void check_for_header_errors_case_05()
{

    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let t: Int = 0;\n"
                          "  for (i in 0 3) {\n"
                          "    t = i;\n"
                          "  }\n"
                          "  return t;\n"
                          "}\n",
                          "expected '..' in for-range"))
    {
        fail("expected for-range without '..' to fail");
    }
}

static void check_for_header_errors_case_06()
{

    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let t: Int = 0;\n"
                          "  for (i in 0..) {\n"
                          "    t = i;\n"
                          "  }\n"
                          "  return t;\n"
                          "}\n",
                          "expected expression"))
    {
        fail("expected for without a range end to fail");
    }
}

static void check_for_header_errors_case_07()
{

    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let t: Int = 0;\n"
                          "  for (i in 0..3 {\n"
                          "    t = i;\n"
                          "  }\n"
                          "  return t;\n"
                          "}\n",
                          "expected ')' after for-loop range"))
    {
        fail("expected unclosed for-range to fail");
    }
}

static void check_for_header_errors_case_08()
{

    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let t: Int = 0;\n"
                          "  for (i in 0..3) {\n"
                          "    let x: Int = ;\n"
                          "  }\n"
                          "  return t;\n"
                          "}\n",
                          "expected expression"))
    {
        fail("expected for with a bad body to fail");
    }
}

static void check_for_header_errors_case_09()
{

    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let t: Int = 0;\n"
                          "  for (i in 0..3) {\n"
                          "    if (t == 0) { i = 1; }\n"
                          "  }\n"
                          "  return t;\n"
                          "}\n",
                          "induction variable"))
    {
        fail("expected induction assignment in an if to fail");
    }
}

static void check_for_header_errors_case_10()
{

    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let t: Int = 0;\n"
                          "  for (i in 0..3) {\n"
                          "    if (t == 0) { t = 1; } else { i = 1; }\n"
                          "  }\n"
                          "  return t;\n"
                          "}\n",
                          "induction variable"))
    {
        fail("expected induction assignment in an else to fail");
    }
}

static void check_for_header_errors_case_11()
{

    if (!parse_fails_with("fn main() -> Int {\n"
                          "  let t: Int = 0;\n"
                          "  for (i in 0..3) {\n"
                          "    while (t < 3) { i = 1; t = t + 1; }\n"
                          "  }\n"
                          "  return t;\n"
                          "}\n",
                          "induction variable"))
    {
        fail("expected induction assignment in a while to fail");
    }
}

static void check_for_header_errors_case_12()
{

    (void)parse_ok("fn main() -> Int {\n"
                   "  let t: Int = 0;\n"
                   "  for (i in 0..3) {\n"
                   "    if (t == 0) { t = 1; }\n"
                   "  }\n"
                   "  return t;\n"
                   "}\n",
                   "for with a clean if");
}

void check_for_header_errors()
{
    check_for_header_errors_case_01();
    check_for_header_errors_case_02();
    check_for_header_errors_case_03();
    check_for_header_errors_case_04();
    check_for_header_errors_case_05();
    check_for_header_errors_case_06();
    check_for_header_errors_case_07();
    check_for_header_errors_case_08();
    check_for_header_errors_case_09();
    check_for_header_errors_case_10();
    check_for_header_errors_case_11();
    check_for_header_errors_case_12();
}

void run_parser_added_cases_2()
{
    check_contract_clause_errors();
    check_loop_contract_errors();
    check_for_header_errors();
    check_ptr_builtin_errors();
}
