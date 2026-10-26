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

static void check_types_cov_b3_p2()
{
        // Element writes to an unknown name are rejected.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  zzz[0] = 1;\n"
                           "  return 0;\n"
                           "}"),
                    "cannot assign to unknown name 'zzz'");
        // Element writes to a const array name the immutability rule.
        expect_diag(run_tc("const arr: [Int; 2] = [1, 2];\n"
                           "fn main() -> Int {\n"
                           "  arr[0] = 3;\n"
                           "  return 0;\n"
                           "}"),
                    "this array is immutable");
        // Element writes through '&' name the read-only rule.
        expect_diag(run_tc("fn f(a: &[Int; 2]) -> Int {\n"
                           "  a[0] = 1;\n"
                           "  return 0;\n"
                           "}\n"
                           "fn main() -> Int {\n"
                           "  let m: [Int; 2] = [1, 2];\n"
                           "  return f(&m);\n"
                           "}"),
                    "'&' is read-only (use '&mut' to write)");
        // Element writes through '&mut' type-check.
        expect_ok(run_tc("fn f(a: &mut [Int; 2]) -> Int {\n"
                         "  a[0] = 1;\n"
                         "  return 0;\n"
                         "}\n"
                         "fn main() -> Int {\n"
                         "  let m: [Int; 2] = [1, 2];\n"
                         "  return f(&mut m);\n"
                         "}"));
        // Element writes to a non-array binding are rejected.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let x: Int = 0;\n"
                           "  x[0] = 1;\n"
                           "  return 0;\n"
                           "}"),
                    "cannot index non-array binding 'x'");
        // A non-Int index on a write is rejected.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let q: [Int; 2] = [1, 2];\n"
                           "  q[true] = 1;\n"
                           "  return 0;\n"
                           "}"),
                    "array index must be an Int expression");
        // A non-Int index on a read is rejected.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let q: [Int; 2] = [1, 2];\n"
                           "  let v: Int = q[true];\n"
                           "  return v;\n"
                           "}"),
                    "array index must be an Int expression");
}

static void check_types_cov_b3_p3()
{
        // A parenthesized array base still indexes.
        expect_ok(run_tc("fn main() -> Int {\n"
                         "  let q: [Int; 2] = [1, 2];\n"
                         "  let v: Int = (q)[0];\n"
                         "  return v;\n"
                         "}"));
        // Unknown index bases name the missing binding.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let v: Int = zzz[0];\n"
                           "  return v;\n"
                           "}"),
                    "unknown name 'zzz'");
        // Field access on a scalar-element array is rejected.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let q: [Int; 2] = [1, 2];\n"
                           "  q[0].x = 1;\n"
                           "  return 0;\n"
                           "}"),
                    "cannot access field 'x' on a scalar-element array");
        // Whole-element struct array writes are rejected.
        expect_diag(run_tc("struct S { x: Int; }\n"
                           "fn main() -> Int {\n"
                           "  let a: [S; 2] = [S { x: 1 }; 2];\n"
                           "  a[0] = S { x: 2 };\n"
                           "  return 0;\n"
                           "}"),
                    "whole-element assignment to struct array");
        // Unknown struct fields on writes name the struct.
        expect_diag(run_tc("struct S { x: Int; }\n"
                           "fn main() -> Int {\n"
                           "  let a: [S; 2] = [S { x: 1 }; 2];\n"
                           "  a[0].zzz = 1;\n"
                           "  return 0;\n"
                           "}"),
                    "unknown field 'zzz' for struct 'S'");
        // Struct field writes must match the declared field type.
        expect_diag(run_tc("struct S { x: Int; }\n"
                           "fn main() -> Int {\n"
                           "  let a: [S; 2] = [S { x: 1 }; 2];\n"
                           "  a[0].x = true;\n"
                           "  return 0;\n"
                           "}"),
                    "struct field type mismatch in assignment");
        // Matching struct field writes type-check.
        expect_ok(run_tc("struct S { x: Int; }\n"
                         "fn main() -> Int {\n"
                         "  let a: [S; 2] = [S { x: 1 }; 2];\n"
                         "  a[0].x = 2;\n"
                         "  return a[0].x;\n"
                         "}"));
}

static void check_types_cov_b3_p4()
{
        // An Int literal widens into an unsigned field: the value and
        // field types differ but no mismatch is reported (covers the
        // int-literal-for-unsigned skip, type_check.cpp:1278, and every
        // is_phys_element_kind width arm, type_check.cpp:1276).
        expect_ok(run_tc("struct S { a: U8; b: U16; c: U32; d: U64; }\n"
                         "fn main(pm: cap phys.mem) -> Int {\n"
                         "  unsafe {\n"
                         "    let a: [S; 1] = [S { a: port_inb(0x3FD), b: "
                         "port_inw(0x3FD), c: phys_read_u32(4096), d: "
                         "phys_read_u64(4096) }; 1];\n"
                         "    a[0].a = 200;\n"
                         "    a[0].b = 200;\n"
                         "    a[0].c = 200;\n"
                         "    a[0].d = 200;\n"
                         "    return 0;\n"
                         "  }\n"
                         "}"));
        // A struct with a float field is not a valid array element.
        expect_diag(run_tc("struct S { x: F32; }\n"
                           "fn main() -> Int {\n"
                           "  let a: [S; 2] = [S { x: 1.5 }; 2];\n"
                           "  return 0;\n"
                           "}"),
                    "not supported as an array element");
        // A zero repeat count is rejected.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let a: [Int; 2] = [0; 0];\n"
                           "  return 0;\n"
                           "}"),
                    "array literal count must be a positive integer");
        // List literals reject unsupported element types.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let a: [Int; 2] = [true, false];\n"
                           "  return 0;\n"
                           "}"),
                    "is not supported (expected Int, U8,");
        // List literals reject mixed element widths.
        expect_diag(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                           "  unsafe {\n"
                           "    let u: U8 = phys<U8>(0x4000).read();\n"
                           "    let a: [Int; 2] = [1, u];\n"
                           "    return 0;\n"
                           "  }\n"
                           "}"),
                    "array literal element type mismatch");
        // List length mismatches name both lengths.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let a: [Int; 3] = [1, 2];\n"
                           "  return 0;\n"
                           "}"),
                    "array type mismatch in let");
        // if/else checks both blocks.
        expect_ok(run_tc("fn main(x: Int) -> Int {\n"
                         "  if (x > 0) { return 1; } else { return 2; }\n"
                         "}"));
        // An if without else checks the then block.
        expect_ok(run_tc("fn main(x: Int) -> Int {\n"
                         "  if (x > 0) { return 1; }\n"
                         "  return 0;\n"
                         "}"));
}

static void check_types_cov_b3_p5()
{
        // A failing if condition stops before the mismatch check.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  if (nosuch) { return 1; }\n"
                           "  return 0;\n"
                           "}"),
                    "unknown name 'nosuch'");
        // Non-Bool while conditions are rejected.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  while (1) { return 1; }\n"
                           "  return 0;\n"
                           "}"),
                    "while condition type mismatch");
        // A failing while condition stops before the mismatch check.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  while (nosuch) { return 1; }\n"
                           "  return 0;\n"
                           "}"),
                    "unknown name 'nosuch'");
        // unsafe blocks check their bodies.
        expect_ok(run_tc("fn main() -> Int {\n"
                         "  unsafe { return 0; }\n"
                         "}"));
        // for loops run the generated continue step.
        expect_ok(run_tc("fn main() -> Int {\n"
                         "  for (i in 0..8) { let k: Int = i; }\n"
                         "  return 0;\n"
                         "}"));
        // break and continue are accepted in loops.
        expect_ok(run_tc("fn main() -> Int {\n"
                         "  for (i in 0..8) { break; }\n"
                         "  return 0;\n"
                         "}"));
        expect_ok(run_tc("fn main() -> Int {\n"
                         "  for (i in 0..8) { continue; }\n"
                         "  return 0;\n"
                         "}"));
        // A payload arm binds its payload for the body.
        expect_ok(run_tc("enum E { A(Int); B; }\n"
                         "fn main(v: E) -> Int {\n"
                         "  match (v) {\n"
                         "    E::A(x) => { return x; }\n"
                         "    E::B => { return 0; }\n"
                         "  }\n"
                         "}"));
        // A single missing arm uses the singular message.
        expect_diag(run_tc("enum E { A; B; }\n"
                           "fn main(v: E) -> Int {\n"
                           "  match (v) {\n"
                           "    E::A => { return 1; }\n"
                           "  }\n"
                           "  return 0;\n"
                           "}"),
                    "non-exhaustive match on enum 'E'");
}

static void check_types_cov_b3_p6()
{
        // Function names are not values.
        expect_diag(run_tc("fn f() -> Int { return 0; }\n"
                           "fn main() -> Int {\n"
                           "  let x: Int = f;\n"
                           "  return x;\n"
                           "}"),
                    "function name 'f' is not a value");
        // Field access on a non-struct names the actual type.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let x: Int = 0;\n"
                           "  return x.y;\n"
                           "}"),
                    "cannot access field 'y' on non-struct type Int");
        // Unknown struct fields on reads name the struct.
        expect_diag(run_tc("struct S { x: Int; }\n"
                           "fn main() -> Int {\n"
                           "  let s: S = S { x: 1 };\n"
                           "  return s.zzz;\n"
                           "}"),
                    "unknown field 'zzz' on struct 'S'");
}

// Relocated wave coverage.
static void check_types_cov_b4()
{
    // type_check.cpp line batch B: unary, float, arithmetic, bitwise,
    // and comparison operator branches.
}

int main()
{
    check_types_cov_b3_p2();
    check_types_cov_b3_p3();
    check_types_cov_b3_p4();
    check_types_cov_b3_p5();
    check_types_cov_b3_p6();
    check_types_cov_b4();
    std::cout << "types_extra_cov3_tests: all passed\n";
    return 0;
}
