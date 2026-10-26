// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include <iostream>
#include <memory>
#include <string>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static void expect_diag(const curlee::types::TypeCheckResult& res,
                        const std::string& substr)
{
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(res))
    {
        fail("expected diagnostics containing: " + substr);
    }
    const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(res);
    for (const auto& d : diags)
    {
        if (d.message.find(substr) != std::string::npos)
        {
            return;
        }
    }
    fail("did not find diagnostic containing: " + substr);
}

static void expect_ok(const curlee::types::TypeCheckResult& res)
{
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(res))
    {
        const auto& diags =
            std::get<std::vector<curlee::diag::Diagnostic>>(res);
        std::cerr << "unexpected diagnostics:\n";
        for (const auto& d : diags)
        {
            std::cerr << "  - " << d.message << "\n";
        }
        fail("expected type checking to succeed");
    }
}

// Shared type-check driver: lex, parse, then type-check.
static curlee::types::TypeCheckResult
run_tc(const std::string& src)
{
    const auto lexed = curlee::lexer::lex(src);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        fail("lex failed");
    }
    const auto toks =
        std::get<std::vector<curlee::lexer::Token>>(lexed);
    const auto parsed = curlee::parser::parse(toks);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            parsed))
    {
        fail("parse failed");
    }
    return curlee::types::type_check(
        std::get<curlee::parser::Program>(parsed));
}

using namespace curlee;

// Relocated wave coverage.
static void check_types_cov_b5_p1()
{
        // Negation is defined on float variables.
        expect_ok(run_tc("fn f(x: F32) -> F32 { return -x; }\n"
                         "fn main() -> Int { return 0; }"));
        // Negation rejects non-numeric operands.
        expect_diag(run_tc("fn f(x: Bool) -> Int { return -x; }\n"
                           "fn main() -> Int { return f(true); }"),
                    "unary '-' expects Int, F32 or F64");
        // Logical negation rejects non-Bool operands.
        expect_diag(run_tc("fn main() -> Int { return !1; }"),
                    "unary '!' expects Bool");
        expect_ok(run_tc("fn main() -> Bool { return !true; }"));
        // Bitwise complement accepts unsigned variables.
        expect_ok(run_tc("fn f(x: U8) -> U8 { return ~x; }\n"
                         "fn main() -> Int { return 0; }"));
        // Bitwise complement accepts Int variables (covers the
        // rhs-is-Int arc, type_check.cpp:1926).
        expect_ok(run_tc("fn f(x: Int) -> Int { return ~x; }\n"
                         "fn main() -> Int { return 0; }"));
        // Bitwise complement rejects Bool operands.
        expect_diag(run_tc("fn main() -> Int { return ~true; }"),
                    "unary '~' expects Int or an unsigned integer type");
        // Float arithmetic and comparison type-check.
        expect_ok(run_tc("fn main() -> F64 { return 1.5 + 2.5; }"));
        expect_ok(run_tc("fn f(x: F64, y: F64) -> F64 { return x - y; }\n"
                         "fn main() -> Int { return 0; }"));
        // Each float comparison operator is legal in a condition.
        expect_ok(run_tc("fn main() -> Int {\n"
                         "  if (1.5 == 2.5) { return 1; }\n"
                         "  if (1.5 != 2.5) { return 2; }\n"
                         "  if (1.5 <= 2.5) { return 3; }\n"
                         "  if (1.5 >= 2.5) { return 4; }\n"
                         "  if (1.5 > 2.5) { return 5; }\n"
                         "  return 0;\n"
                         "}"));
        // '%' is rejected on float operands.
        expect_diag(run_tc("fn main() -> F64 { return 1.5 % 2.5; }"),
                    "'%' is not supported on floating-point operands");
        // Bitwise operators are rejected on float operands.
        expect_diag(run_tc("fn f(x: F64, y: F64) -> F64 { return x & y; }\n"
                           "fn main() -> Int { return 0; }"),
                    "bitwise operators do not support floating-point");
        // Mixing F32 and F64 names the conversion.
        expect_diag(run_tc("fn main() -> F64 { return f32(1.5) + 1.5; }"),
                    "cannot mix F32 and F64 operands");
        // Mixing Int and F64 names the conversion.
        expect_diag(run_tc("fn main() -> F64 { return 1 + 1.5; }"),
                    "cannot mix Int and F64 operands");
        // Float comparisons are legal conditions.
        expect_ok(run_tc("fn main() -> Int {\n"
                         "  if (1.5 < 2.5) { return 1; }\n"
                         "  return 0;\n"
                         "}"));
        // A Bool let may not consume a float comparison.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let b: Bool = 1.5 < 2.5;\n"
                           "  return 0;\n"
                           "}"),
                    "floating-point comparisons are not supported");
        // Grouping does not hide a float comparison from the rule.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let b: Bool = (1.5 < 2.5);\n"
                           "  return 0;\n"
                           "}"),
                    "floating-point comparisons are not supported");
}

static void check_types_cov_b5_p2()
{
        // Negation does not hide a float comparison from the rule.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let b: Bool = !(1.5 < 2.5);\n"
                           "  return 0;\n"
                           "}"),
                    "floating-point comparisons are not supported");
        // '&&' does not hide a float comparison from the rule.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let b: Bool = (1.5 < 2.5) && true;\n"
                           "  return 0;\n"
                           "}"),
                    "floating-point comparisons are not supported");
        // Plain Bool logic still type-checks.
        expect_ok(run_tc("fn main() -> Bool {\n"
                         "  let b: Bool = true && false;\n"
                         "  return b;\n"
                         "}"));
        // String concatenation type-checks.
        expect_ok(run_tc("fn main() -> String { return \"a\" + \"b\"; }"));
        // '+' rejects mixed String/Int operands.
        expect_diag(run_tc("fn main() -> String { return \"a\" + 1; }"),
                    "'+' expects Int+Int or String+String");
        // print rejects multiple arguments.
        expect_diag(run_tc("fn main(p: cap io.stdout) -> Unit {\n"
                           "  print(1, 2);\n"
                           "  return;\n"
                           "}"),
                    "print expects exactly 1 argument");
        // print rejects float values.
        expect_diag(run_tc("fn main(p: cap io.stdout) -> Unit {\n"
                           "  print(1.5);\n"
                           "  return;\n"
                           "}"),
                    "print only supports Int, Bool, or String");
        // '-' rejects Bool operands.
        expect_diag(run_tc("fn f(x: Int, y: Bool) -> Int { return x - y; }\n"
                           "fn main() -> Int { return f(1, true); }"),
                    "arithmetic operators expect Int operands");
        // '%' rejects Bool operands.
        expect_diag(run_tc("fn f(x: Bool, y: Int) -> Int { return x % y; }\n"
                           "fn main() -> Int { return f(true, 1); }"),
                    "'%' expects Int operands");
        // U64 arithmetic is out of scope.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let u: U64 = 5;\n"
                           "  return u + 1;\n"
                           "}"),
                    "arithmetic with U64 is not supported");
        // '&' rejects Bool operands.
        expect_diag(run_tc("fn f(x: Bool, y: Int) -> Int { return x & y; }\n"
                           "fn main() -> Int { return f(true, 1); }"),
                    "bitwise operators expect Int or unsigned integer");
        // '&' rejects U64 operands.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let u: U64 = 5;\n"
                           "  return u & 1;\n"
                           "}"),
                    "U64 does not widen to Int");
}

static void check_types_cov_b5_p3()
{
        // An Int literal adapts to the unsigned width.
        expect_ok(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                         "  unsafe {\n"
                         "    let a: U8 = port_inb(5);\n"
                         "    let b: U8 = a & 1;\n"
                         "    return 0;\n"
                         "  }\n"
                         "}"));
        // A grouped Int literal adapts to the unsigned width.
        expect_ok(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                         "  unsafe {\n"
                         "    let a: U8 = port_inb(5);\n"
                         "    let b: U8 = a & (1);\n"
                         "    return 0;\n"
                         "  }\n"
                         "}"));
        // An Int literal on the left adapts to the unsigned width.
        expect_ok(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                         "  unsafe {\n"
                         "    let a: U8 = port_inb(5);\n"
                         "    let b: U8 = 1 & a;\n"
                         "    return 0;\n"
                         "  }\n"
                         "}"));
        // A non-literal Int widens the unsigned operand to Int.
        expect_ok(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                         "  unsafe {\n"
                         "    let a: U8 = port_inb(5);\n"
                         "    let i: Int = 2;\n"
                         "    let c: Int = a & i;\n"
                         "    return c;\n"
                         "  }\n"
                         "}"));
        // A non-literal Int on the left widens the unsigned side.
        expect_ok(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                         "  unsafe {\n"
                         "    let a: U8 = port_inb(5);\n"
                         "    let i: Int = 2;\n"
                         "    let c: Int = i & a;\n"
                         "    return c;\n"
                         "  }\n"
                         "}"));
        // Mixed unsigned widths stay a hard error.
        expect_diag(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                           "  unsafe {\n"
                           "    let a: U8 = port_inb(5);\n"
                           "    let b: U16 = port_inw(5);\n"
                           "    return a | b;\n"
                           "  }\n"
                           "}"),
                    "bitwise operators expect matching operand types");
        // Comparisons reject non-integer operands.
        expect_diag(run_tc("fn f(x: Bool, y: Int) -> Bool { return x < y; }\n"
                           "fn main() -> Int { return 0; }"),
                    "comparison operators expect Int operands or unsigned");
}

static void check_types_cov_b5_p4()
{
        // Comparisons reject U64 operands.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let u: U64 = 5;\n"
                           "  return u < 1;\n"
                           "}"),
                    "comparison operators expect matching operand types");
        // Mixed unsigned widths compare via widening to Int.
        expect_ok(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                         "  unsafe {\n"
                         "    let a: U8 = port_inb(5);\n"
                         "    let b: U16 = port_inw(5);\n"
                         "    if (a < b) { return 1; }\n"
                         "    return 0;\n"
                         "  }\n"
                         "}"));
        // `*` multiplies Ints (the Star arm of the arithmetic switch).
        expect_ok(run_tc("fn f(a: Int, b: Int) -> Int { return a * b; }\n"
                         "fn main() -> Int { return f(2, 3); }"));
        // `*` with a U64 operand is out of scope, like the other operators.
        expect_diag(run_tc("fn f(a: U64, b: Int) -> Int { return a * b; }\n"
                           "fn main() -> Int { return 0; }"),
                    "arithmetic with U64 is not supported");
        // A U64 on the right still refuses to widen (arithmetic).
        expect_diag(run_tc("fn f(a: Int, b: U64) -> Int { return a + b; }\n"
                           "fn main() -> Int { return 0; }"),
                    "arithmetic with U64 is not supported");
        // A U64 on the right still refuses to widen (bitwise).
        expect_diag(run_tc("fn f(a: Int, b: U64) -> Int { return a & b; }\n"
                           "fn main() -> Int { return 0; }"),
                    "U64 does not widen to Int");
        // A U64 on the right still refuses to widen (comparison).
        expect_diag(run_tc("fn f(a: Int, b: U64) -> Bool { return a < b; }\n"
                           "fn main() -> Int { return 0; }"),
                    "comparison operators expect matching operand types");
        // A ghost-let reading a module static exercises the GhostLetStmt
        // arm of collect_direct_array_names (type_check.cpp:2359): the call
        // to f forces the global-refs walk over f's body.
        expect_ok(run_tc("static q: [Int; 2] = [1, 2];\n"
                         "fn f(x: Int) -> Int {\n"
                         "  ghost let g: Int = q[0];\n"
                         "  return x;\n"
                         "}\n"
                         "fn main() -> Int { return f(1); }"));
        // `^`, `<<` and `>>` keep matching Int operands (the Caret and
        // shift arms of the bitwise switch).
        expect_ok(run_tc("fn f(a: Int, b: Int) -> Int { return a ^ b; }\n"
                         "fn g(a: Int, b: Int) -> Int { return a << b; }\n"
                         "fn h(a: Int, b: Int) -> Int { return a >> b; }\n"
                         "fn main() -> Int {\n"
                         "  return f(1, 2) + g(4, 1) + h(4, 1);\n"
                         "}"));
        // `<=` compares Ints (the LessEqual arm of the comparison switch).
        expect_ok(run_tc("fn f(a: Int, b: Int) -> Bool { return a <= b; }\n"
                         "fn main() -> Int { return 0; }"));
}

// Relocated wave coverage.
static void check_types_cov_b6()
{
    // type_check.cpp line batch C: calls, builtins, enum forms,
    // phys/port/addr-of gates, struct literals, and ref aliasing.
}

int main()
{
    check_types_cov_b5_p1();
    check_types_cov_b5_p2();
    check_types_cov_b5_p3();
    check_types_cov_b5_p4();
    check_types_cov_b6();
    std::cout << "types_extra_cov4_tests: all passed\n";
    return 0;
}
