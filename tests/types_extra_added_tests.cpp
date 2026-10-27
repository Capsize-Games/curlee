// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "../src/types/type_check_helpers.h"

#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include <iostream>
#include <memory>
#include <string>
#include <variant>
#include <vector>

using namespace curlee;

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
    const auto& diagnostics =
        std::get<std::vector<curlee::diag::Diagnostic>>(res);
    for (const auto& diagnostic : diagnostics)
    {
        if (diagnostic.message.find(substr) != std::string::npos)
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
        const auto& diagnostics =
            std::get<std::vector<curlee::diag::Diagnostic>>(res);
        std::cerr << "unexpected diagnostics:\n";
        for (const auto& diagnostic : diagnostics)
        {
            std::cerr << "  - " << diagnostic.message << "\n";
        }
        fail("expected type checking to succeed");
    }
}

static curlee::types::TypeCheckResult run_tc(const std::string& source)
{
    const auto lexed = curlee::lexer::lex(source);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        fail("lex failed");
    }
    const auto parsed = curlee::parser::parse(
        std::get<std::vector<curlee::lexer::Token>>(lexed));
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(parsed))
    {
        fail("parse failed");
    }
    return curlee::types::type_check(
        std::get<curlee::parser::Program>(parsed));
}

static void check_literal_scanner_groups()
{
    using curlee::types::type_check_detail::is_array_list_int_literals;
    using curlee::types::type_check_detail::is_constant_int_literal;
    using curlee::types::type_check_detail::parse_int_literal_value;
    using curlee::types::type_check_detail::plain_int_literal;
    const curlee::source::Span s{.start = 0, .end = 1};

    curlee::parser::Expr inner;
    inner.span = s;
    inner.node = curlee::parser::IntExpr{.lexeme = "7"};
    curlee::parser::Expr grouped;
    grouped.span = s;
    grouped.node = curlee::parser::GroupExpr{
        .inner = std::make_unique<curlee::parser::Expr>(std::move(inner))};
    if (plain_int_literal(grouped) == nullptr)
    {
        fail("expected grouped int literal to resolve");
    }
    curlee::parser::Expr bare_group;
    bare_group.span = s;
    bare_group.node = curlee::parser::GroupExpr{};
    if (plain_int_literal(bare_group) != nullptr)
    {
        fail("expected empty group to resolve to null");
    }
    if (parse_int_literal_value("0xG1").has_value())
    {
        fail("expected invalid hex to not parse");
    }
    if (parse_int_literal_value("0x10") != 16)
    {
        fail("expected 0x10 to parse as 16");
    }
}

static void check_literal_array_lists()
{
    using curlee::types::type_check_detail::is_array_list_int_literals;
    using curlee::types::type_check_detail::is_constant_int_literal;
    const curlee::source::Span s{.start = 0, .end = 1};
    curlee::parser::Expr not_array;
    not_array.span = s;
    not_array.node = curlee::parser::IntExpr{.lexeme = "1"};
    if (is_array_list_int_literals(not_array))
    {
        fail("expected non-array not to be an int list");
    }
    curlee::parser::ArrayLiteralExpr empty_list;
    empty_list.is_list = true;
    curlee::parser::Expr empty_list_expr;
    empty_list_expr.span = s;
    empty_list_expr.node = std::move(empty_list);
    if (is_array_list_int_literals(empty_list_expr))
    {
        fail("expected empty list not to be an int list");
    }
    curlee::parser::ArrayLiteralExpr mixed;
    mixed.is_list = true;
    curlee::parser::Expr one;
    one.span = s;
    one.node = curlee::parser::IntExpr{.lexeme = "1"};
    mixed.list_elements.push_back(std::move(one));
    curlee::parser::Expr name;
    name.span = s;
    name.node = curlee::parser::NameExpr{.name = "x"};
    mixed.list_elements.push_back(std::move(name));
    curlee::parser::Expr mixed_expr;
    mixed_expr.span = s;
    mixed_expr.node = std::move(mixed);
    if (is_array_list_int_literals(mixed_expr))
    {
        fail("expected mixed list not to be an int list");
    }
    if (is_constant_int_literal(""))
    {
        fail("expected empty lexeme rejected");
    }
    if (!is_constant_int_literal("0x10"))
    {
        fail("expected hex lexeme accepted");
    }
}

static void check_type_check_cases_1()
{

    expect_diag(run_tc("static x: Int = 1; static x: Int = 2; "
                       "fn main() -> Int { return 0; }"),
                "duplicate static variable 'x'");
    expect_diag(run_tc("fn x() -> Int { return 1; } static x: Int = 2; "
                       "fn main() -> Int { return 0; }"),
                "conflicts with a function of the same name");
    expect_diag(
        run_tc("static print: Int = 1; fn main() -> Int { return 0; }"),
        "cannot declare static variable with builtin name 'print'");
    expect_diag(
        run_tc("static s: String = \"x\"; fn main() -> Int { return 0; }"),
        "support only scalar");
    expect_diag(
        run_tc("static u: U64 = 5000000000; fn main() -> Int { return 0; }"),
        "U64 out of range");
    expect_diag(run_tc("static u: U64 = -1; fn main() -> Int { return 0; }"),
                "U64 out of range");
}

static void check_type_check_cases_2()
{
    expect_diag(
        run_tc(
            "static a: [U8; 2] = [1, 2, 3]; fn main() -> Int { return 0; }"),
        "array type mismatch in static");
    expect_diag(
        run_tc(
            "static a: [U8; 2] = [true; 2]; fn main() -> Int { return 0; }"),
        "array literal element type Bool is not supported");
    expect_diag(
        run_tc("static a: [U8; 2] = [1.5; 2]; fn main() -> Int { return 0; }"),
        "array literal element type F64 is not supported");
    expect_diag(
        run_tc(
            "fn main() -> Int { ghost let g: U64 = 99999999999; return 0; }"),
        "U64 out of range");
    expect_diag(
        run_tc("fn main() -> Int { ghost let h: Bool = 1; return 0; }"),
        "type mismatch");
    expect_ok(run_tc("static u: U64 = 42; fn main() -> U64 { return u; }"));
}

static void check_type_check_cases_3()
{

    expect_diag(run_tc("ghost fn g(x: Int) -> Int { return x; }\n"
                       "fn main() -> Int { return g(1, 2); }"),
                "wrong number of arguments for call to 'g'");

    // A `const` array list literal with a non-constant element is
    // rejected (the resolver never runs in this harness, so the static
    // reference stays an unresolvable, non-constant element here).
    expect_diag(run_tc("static s: Int = 5;\n"
                       "const A: [Int; 2] = [s, 2];\n"
                       "fn main() -> Int { return 0; }"),
                "every element must be a compile-time constant");
    // Assignment to an unknown name (the CLI resolver reports this
    // first; calling type_check directly reaches the checker's own arm).
    expect_diag(run_tc("fn main() -> Int { zzz = 1; return 0; }"),
                "cannot assign to unknown name 'zzz'");
    expect_diag(run_tc("fn main() -> Int {\n"
                       "  let a: [Int; 2] = [1, 2];\n"
                       "  bbb[0] = 1;\n"
                       "  return 0;\n"
                       "}"),
                "cannot assign to unknown name 'bbb'");
    // Element write to a non-array binding.
    expect_diag(run_tc("fn main() -> Int {\n"
                       "  let x: Int = 5;\n"
                       "  x[0] = 1;\n"
                       "  return 0;\n"
                       "}"),
                "cannot index non-array binding 'x'");
    // Store to a `const` array is rejected as immutable.
    expect_diag(run_tc("const A: [Int; 2] = [1, 2];\n"
                       "fn main() -> Int {\n"
                       "  A[0] = 5;\n"
                       "  return 0;\n"
                       "}"),
                "this array is immutable (ingested or 'const')");
}

static void check_type_check_cases_4()
{
    // Store through a read-only `&` reference names the `&mut` fix.
    expect_diag(run_tc("fn g(a: &[U8; 4]) -> Int {\n"
                       "  a[0] = 1;\n"
                       "  return 0;\n"
                       "}\n"
                       "fn main() -> Int {\n"
                       "  let q: [U8; 4] = [0; 4];\n"
                       "  return g(&q);\n"
                       "}"),
                "'&' is read-only (use '&mut' to write)");
    // A non-Int index in an element store is rejected.
    expect_diag(run_tc("fn main() -> Int {\n"
                       "  let a: [Int; 2] = [1, 2];\n"
                       "  a[true] = 1;\n"
                       "  return 0;\n"
                       "}"),
                "array index must be an Int expression");
    // Whole-element assignment to a struct array is rejected; only
    // individual fields may be written.
    expect_diag(run_tc("struct S { x: Int; }\n"
                       "fn main() -> Int {\n"
                       "  let a: [S; 2] = [S { x: 1 }; 2];\n"
                       "  a[0] = S { x: 3 };\n"
                       "  return 0;\n"
                       "}"),
                "whole-element assignment to struct array 'a'");
    // Struct array field write with a mismatched value type.
    expect_diag(run_tc("struct S { x: Int; }\n"
                       "fn main() -> Int {\n"
                       "  let a: [S; 2] = [S { x: 1 }; 2];\n"
                       "  a[0].x = true;\n"
                       "  return 0;\n"
                       "}"),
                "struct field type mismatch in assignment to 'a[i].x'");
    // Rule B ref-array aliasing: the callee names a module static
    // directly and the call also passes it as `&mut`.
    expect_diag(run_tc("static q: [U8; 4] = [0; 4];\n"
                       "fn g(a: &[U8; 4]) -> Int { return q[0]; }\n"
                       "fn main() -> Int { return g(&mut q); }"),
                "cannot also be passed to it as '&mut'");
    // `&x` on a non-array binding.
    expect_diag(run_tc("fn g(a: &[U8; 4]) -> Int { return 0; }\n"
                       "fn main() -> Int {\n"
                       "  let x: Int = 5;\n"
                       "  return g(&x);\n"
                       "}"),
                "'&'/'&mut' expects a fixed-size array binding");
}

static void check_type_check_cases_5()
{
    // A repeat literal with a zero count is rejected.
    expect_diag(run_tc("fn main() -> Int {\n"
                       "  let a: [Int; 2] = [1; 0];\n"
                       "  return 0;\n"
                       "}"),
                "array literal count must be a positive integer literal");
    // Bitwise operators with a non-integer operand.
    expect_diag(run_tc("fn main() -> Int { return 1 & true; }"),
                "expect Int or unsigned integer operands");
    // Ghost-let type mismatch names the ghost-let rule.
    expect_diag(run_tc("fn main() -> Int {\n"
                       "  ghost let g: Bool = 1;\n"
                       "  return 0;\n"
                       "}"),
                "type mismatch in ghost let");
    // A constant out-of-bounds index is a type-check error (moved from
    // verification_checker_tests.cpp, whose helper requires typecheck
    // to succeed).
    expect_diag(run_tc("fn main() -> Int {\n"
                       "  let a: [Int; 2] = [1, 2];\n"
                       "  return a[5];\n"
                       "}"),
                "array index out of bounds");
    // A zero-length array type is a type-check error (moved likewise).
    expect_diag(run_tc("fn main() -> Int {\n"
                       "  let a: [U8; 0] = [0; 0];\n"
                       "  return 0;\n"
                       "}"),
                "array length must be a positive integer literal");

    // Assignment to a function name names the function rule.
    expect_diag(run_tc("fn f() -> Int { return 0; }\n"
                       "fn main() -> Int {\n"
                       "  f = 1;\n"
                       "  return 0;\n"
                       "}"),
                "cannot assign to function name 'f'");
}

static void check_type_check_cases_6()
{
    // Element store through a read-only parameter names the `let`
    // rule (the `&` variant is covered above).
    expect_diag(run_tc("fn f(x: Int) -> Int {\n"
                       "  x[0] = 1;\n"
                       "  return x;\n"
                       "}\n"
                       "fn main() -> Int { return f(0); }"),
                "assignment targets must be local 'let' bindings");
    // Field store on a scalar-element array names the array.
    expect_diag(run_tc("fn main() -> Int {\n"
                       "  let a: [Int; 2] = [1, 2];\n"
                       "  a[0].x = 1;\n"
                       "  return 0;\n"
                       "}"),
                "cannot access field 'x' on a scalar-element array 'a'");
    // Field store with an unknown struct field.
    expect_diag(run_tc("struct S { x: Int; }\n"
                       "fn main() -> Int {\n"
                       "  let a: [S; 2] = [S { x: 1 }; 2];\n"
                       "  a[0].z = 3;\n"
                       "  return 0;\n"
                       "}"),
                "unknown field 'z' for struct 'S'");
    // A parenthesized array binding still indexes (GroupExpr unwrap).
    expect_ok(run_tc("fn main() -> Int {\n"
                     "  let a: [Int; 2] = [1, 2];\n"
                     "  return (a)[0];\n"
                     "}"));
    // Indexing a non-binding (an array literal) is rejected.
    expect_diag(run_tc("fn main() -> Int {\n"
                       "  return [1, 2][0];\n"
                       "}"),
                "only array bindings can be indexed in the MVP");
    // Indexing an unknown name through parentheses.
    expect_diag(run_tc("fn main() -> Int {\n"
                       "  return (zzz)[0];\n"
                       "}"),
                "unknown name 'zzz'");
}

static void check_type_check_cases_7()
{
    // A list literal element of unsupported type is rejected.
    expect_diag(run_tc("fn main() -> Int {\n"
                       "  let a: [Int; 2] = [1, true];\n"
                       "  return 0;\n"
                       "}"),
                "array literal element type Bool is not supported");
    // A list literal mixing widths reports both sides.
    expect_diag(run_tc("fn f(pm: cap phys.mem) -> Int {\n"
                       "  unsafe {\n"
                       "    let a: [U8; 2] = [port_inb(5), 1];\n"
                       "    return 0;\n"
                       "  }\n"
                       "}\n"
                       "fn main() -> Int { return 0; }"),
                "array literal element type mismatch: expected U8, got Int");
    // A repeat literal of a struct with unsupported fields is
    // rejected at the value (no annotation gates this position).
    expect_diag(run_tc("struct S { x: String; }\n"
                       "fn main() -> Int {\n"
                       "  [S { x: \"hi\" }; 2];\n"
                       "  return 0;\n"
                       "}"),
                "has a field type that is not supported as an array element");
    // The same struct in an array annotation is rejected at the type.
    expect_diag(run_tc("struct S { x: String; }\n"
                       "fn main() -> Int {\n"
                       "  let a: [S; 2] = [S { x: \"hi\" }; 2];\n"
                       "  return 0;\n"
                       "}"),
                "has a field type that is not supported as an array element");
    // An enum variant cannot carry an array payload.
    expect_diag(run_tc("enum E { A([Int; 2]); }\n"
                       "fn main() -> Int { return 0; }"),
                "not as enum variant payloads");
    // A static with an unknown type name stops before initialization.
    expect_diag(run_tc("static s: Foo = 1;\n"
                       "fn main() -> Int { return 0; }"),
                "unknown type 'Foo'");
}

static void check_type_check_cases_8()
{
    // A struct array initializer of the wrong struct name is rejected.
    expect_diag(run_tc("struct S { x: Int; }\n"
                       "struct T { x: Int; }\n"
                       "fn main() -> Int {\n"
                       "  let a: [S; 2] = [T { x: 1 }; 2];\n"
                       "  return 0;\n"
                       "}"),
                "array type mismatch in let: expected [S; 2], got [T; 2]");
    expect_diag(run_tc("struct S { x: Int; }\n"
                       "struct T { x: Int; }\n"
                       "static a: [S; 2] = [T { x: 1 }; 2];\n"
                       "fn main() -> Int { return 0; }"),
                "array type mismatch in static: expected [S; 2], got [T; 2]");
    // A ghost snapshot of an array is rejected.
    expect_diag(run_tc("fn main() -> Int {\n"
                       "  ghost let g: [Int; 2] = [1, 2];\n"
                       "  return 0;\n"
                       "}"),
                "not as ghost snapshots");
    // A ghost snapshot with a failing initializer stops early.
    expect_diag(run_tc("fn main() -> Int {\n"
                       "  ghost let g: Int = zzz;\n"
                       "  return 0;\n"
                       "}"),
                "unknown name 'zzz'");
    // An Int-literal list adapts to an unsigned element width.
    expect_ok(run_tc("fn main() -> Int {\n"
                     "  let a: [U8; 2] = [1, 2];\n"
                     "  return 0;\n"
                     "}"));
    // A conversion call takes exactly one argument.
    expect_diag(run_tc("fn main() -> F32 {\n"
                       "  return f32(1, 2);\n"
                       "}"),
                "f32 expects exactly 1 argument(s)");
}

static void check_type_check_cases_9()
{
    // A conversion of an unsupported type names the expected kinds.
    expect_diag(run_tc("fn main() -> F32 {\n"
                       "  return f32(\"hi\");\n"
                       "}"),
                "f32 expects an Int, F32 or F64 argument, got String");
    // Runtime phys reads and writes outside `unsafe` stop at the gate.
    expect_diag(run_tc("fn main() -> U8 {\n"
                       "  return phys_read_u8(5);\n"
                       "}"),
                "physical memory access requires an unsafe block");
    expect_diag(run_tc("fn main() -> Unit {\n"
                       "  phys_write_u8(5, 1);\n"
                       "  return;\n"
                       "}"),
                "physical memory access requires an unsafe block");
    // A parenthesized array binding is a valid address-of target.
    expect_ok(run_tc("fn f(pm: cap phys.mem) -> Int {\n"
                     "  unsafe {\n"
                     "    let a: [U8; 4] = [0; 4];\n"
                     "    return addr_of((a));\n"
                     "  }\n"
                     "}\n"
                     "fn main() -> Int { return 0; }"));
    // Address-of and by-reference arguments resolve their target.
    expect_diag(run_tc("fn f(pm: cap phys.mem) -> Int {\n"
                       "  unsafe {\n"
                       "    return addr_of(zzz);\n"
                       "  }\n"
                       "}\n"
                       "fn main() -> Int { return 0; }"),
                "unknown name 'zzz'");
    expect_diag(run_tc("fn g(a: &[U8; 4]) -> Int { return 0; }\n"
                       "fn main() -> Int {\n"
                       "  return g(&zzz);\n"
                       "}"),
                "unknown name 'zzz'");
}

static void check_type_check_cases_10()
{
    // A ghost snapshot with an unknown annotation type stops early.
    expect_diag(run_tc("fn main() -> Int {\n"
                       "  ghost let g: Foo = 1;\n"
                       "  return 0;\n"
                       "}"),
                "unknown type 'Foo'");
    // Stores with an uncheckable right-hand side stop after the
    // right-hand side fails.
    expect_diag(run_tc("fn main() -> Int {\n"
                       "  let x: Int = 0;\n"
                       "  x = zzz;\n"
                       "  return 0;\n"
                       "}"),
                "unknown name 'zzz'");
    expect_diag(run_tc("fn main() -> Int {\n"
                       "  let a: [Int; 2] = [1, 2];\n"
                       "  a[0] = zzz;\n"
                       "  return 0;\n"
                       "}"),
                "unknown name 'zzz'");
    expect_diag(run_tc("struct S { x: Int; }\n"
                       "fn main() -> Int {\n"
                       "  let a: [S; 2] = [S { x: 1 }; 2];\n"
                       "  a[0].x = zzz;\n"
                       "  return 0;\n"
                       "}"),
                "unknown name 'zzz'");
    // A struct literal missing a field names it.
    expect_diag(run_tc("struct S { x: Int; y: Int; }\n"
                       "fn main() -> Int {\n"
                       "  let s: S = S { x: 1 };\n"
                       "  return 0;\n"
                       "}"),
                "missing required field 'y'");

    // Variable operands defeat the parser's literal folding, so each
    // operator's own case label is jumped to (a literal-only program
    // never leaves its first label).
    expect_ok(run_tc("fn f(x: Int, y: Int) -> Int { return x - y; }\n"
                     "fn main() -> Int { return f(1, 2); }"));
}

static void check_type_check_cases_11()
{
    expect_ok(run_tc("fn f(x: Int, y: Int) -> Int { return x | y; }\n"
                     "fn main() -> Int { return f(1, 2); }"));
    expect_ok(run_tc("fn f(x: Int, y: Int) -> Int { return x << y; }\n"
                     "fn main() -> Int { return f(1, 2); }"));
    expect_ok(run_tc("fn f(x: Int, y: Int) -> Bool { return x < y; }\n"
                     "fn main() -> Bool { return f(1, 2); }"));
    expect_ok(run_tc("fn f(x: Int, y: Int) -> Bool { return x > y; }\n"
                     "fn main() -> Bool { return f(1, 2); }"));
}

int main()
{
    check_literal_scanner_groups();
    check_literal_array_lists();
    check_type_check_cases_1();
    check_type_check_cases_2();
    check_type_check_cases_3();
    check_type_check_cases_4();
    check_type_check_cases_5();
    check_type_check_cases_6();
    check_type_check_cases_7();
    check_type_check_cases_8();
    check_type_check_cases_9();
    check_type_check_cases_10();
    check_type_check_cases_11();
    return 0;
}
