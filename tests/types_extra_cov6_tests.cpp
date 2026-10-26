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

static void check_types_cov_b7_p6()
{
        // Runtime phys writes accept each width and U64 addresses.
        expect_ok(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                         "  unsafe {\n"
                         "    phys_write_u16(4096, 72);\n"
                         "    return 0;\n"
                         "  }\n"
                         "}"));
        expect_ok(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                         "  unsafe {\n"
                         "    phys_write_u32(4096, 72);\n"
                         "    return 0;\n"
                         "  }\n"
                         "}"));
        expect_ok(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                         "  unsafe {\n"
                         "    phys_write_u64(4096, 72);\n"
                         "    return 0;\n"
                         "  }\n"
                         "}"));
        expect_ok(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                         "  unsafe {\n"
                         "    let fb: U64 = 4096;\n"
                         "    phys_write_u8(fb, 1);\n"
                         "    return 0;\n"
                         "  }\n"
                         "}"));
        expect_diag(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                           "  unsafe {\n"
                           "    phys_write_u8(true, 1);\n"
                           "    return 0;\n"
                           "  }\n"
                           "}"),
                    "runtime phys write address must be an Int or U64");
        expect_diag(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                           "  unsafe {\n"
                           "    phys_write_u8(4096, true);\n"
                           "    return 0;\n"
                           "  }\n"
                           "}"),
                    "runtime phys write value type mismatch");
        // address-of requires unsafe and names non-array targets.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let q: [Int; 2] = [1, 2];\n"
                           "  return addr_of(q);\n"
                           "}"),
                    "address-of requires an unsafe block");
}

static void check_types_cov_b7_p7()
{
        expect_diag(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                           "  unsafe {\n"
                           "    let x: Int = 0;\n"
                           "    return addr_of(x);\n"
                           "  }\n"
                           "}"),
                    "addr_of expects a fixed-size array binding");
        expect_diag(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                           "  unsafe {\n"
                           "    let q: [Int; 2] = [1, 2];\n"
                           "    return addr_of(q[0]);\n"
                           "  }\n"
                           "}"),
                    "not an element or expression");
        // '&' on a non-array binding is rejected.
        expect_diag(run_tc("fn f(a: &[Int; 2]) -> Int { return 0; }\n"
                           "fn main() -> Int {\n"
                           "  let x: Int = 0;\n"
                           "  return f(&x);\n"
                           "}"),
                    "'&'/'&mut' expects a fixed-size array binding");
        // A failing struct field initializer stops that field.
        expect_diag(run_tc("struct S { x: Int; }\n"
                           "fn main() -> Int {\n"
                           "  let s: S = S { x: nosuch };\n"
                           "  return 0;\n"
                           "}"),
                    "unknown name 'nosuch'");
        // A struct U64 field widens from a non-literal value.
        expect_ok(run_tc("struct D { addr: U64; }\n"
                         "fn f(x: Int) -> D {\n"
                         "  return D{ addr: x };\n"
                         "}\n"
                         "fn main() -> Int { return 0; }"));
        // Multiple missing fields use the plural message.
        expect_diag(run_tc("struct S { x: Int; y: Int; }\n"
                           "fn main() -> Int {\n"
                           "  let s: S = S { z: 1 };\n"
                           "  return 0;\n"
                           "}"),
                    "missing required fields");
        // A callee naming a global cannot also take it as '&mut'.
        expect_diag(run_tc("static g: [Int; 2] = [1, 2];\n"
                           "fn f(a: &mut [Int; 2]) -> Int {\n"
                           "  g[0] = 1;\n"
                           "  return 0;\n"
                           "}\n"
                           "fn main() -> Int { return f(&mut g); }"),
                    "directly; it cannot also be passed to it as '&mut'");
}

static void check_types_cov_b7_p8()
{
        // Ghost bindings in a callee still collect for aliasing checks.
        expect_ok(run_tc("fn callee(a: &[Int; 2]) -> Int {\n"
                         "  ghost let g: Int = 0;\n"
                         "  return a[0];\n"
                         "}\n"
                         "fn main() -> Int {\n"
                         "  let m: [Int; 2] = [1, 2];\n"
                         "  return callee(&m);\n"
                         "}"));
        // A non-reference argument skips the aliasing rule.
        expect_ok(run_tc("fn f(x: Int, a: &[Int; 2]) -> Int { return x; }\n"
                         "fn main() -> Int {\n"
                         "  let m: [Int; 2] = [1, 2];\n"
                         "  return f(0, &m);\n"
                         "}"));
        // Distinct arrays passed by reference type-check.
        expect_ok(run_tc("fn f(a: &[Int; 2], b: &[Int; 2]) -> Int {\n"
                         "  return 0;\n"
                         "}\n"
                         "fn main() -> Int {\n"
                         "  let x: [Int; 2] = [1, 2];\n"
                         "  let y: [Int; 2] = [3, 4];\n"
                         "  return f(&x, &y);\n"
                         "}"));
        // A struct array let rejects a scalar-element initializer.
        expect_diag(run_tc("struct S { x: Int; }\n"
                           "fn main() -> Int {\n"
                           "  let a: [S; 2] = [1, 2];\n"
                           "  return 0;\n"
                           "}"),
                    "array type mismatch in let");
        // A struct array let rejects another struct's repeat literal.
        expect_diag(run_tc("struct S { x: Int; }\n"
                           "struct T { x: Int; }\n"
                           "fn main() -> Int {\n"
                           "  let a: [S; 2] = [T { x: 1 }; 2];\n"
                           "  return 0;\n"
                           "}"),
                    "array type mismatch in let");
        // A struct array static rejects another struct's repeat literal.
        expect_diag(run_tc("struct S { x: Int; }\n"
                           "struct T { x: Int; }\n"
                           "static a: [S; 2] = [T { x: 1 }; 2];\n"
                           "fn main() -> Int { return 0; }"),
                    "array type mismatch in static");
        // Same struct name but the wrong length still mismatches: covers
        // the struct-name-match arc (type_check.cpp:464).
        expect_diag(run_tc("struct S { x: Int; }\n"
                           "static a: [S; 3] = [S { x: 1 }; 2];\n"
                           "fn main() -> Int { return 0; }"),
                    "array type mismatch in static");
        // A static initialized from another static is not a literal.
        expect_diag(run_tc("static t: Int = 1;\n"
                           "static s: Int = t;\n"
                           "fn main() -> Int { return s; }"),
                    "initializer must be a compile-time literal");
}

static void check_types_cov_b7_p9()
{
        // A scalar static rejects a list initializer as non-literal.
        expect_diag(run_tc("static x: Int = [1, 2];\n"
                           "fn main() -> Int { return x; }"),
                    "initializer must be a compile-time literal");
        // A scalar let rejects an array list initializer.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let x: Int = [1, 2];\n"
                           "  return x;\n"
                           "}"),
                    "array type mismatch in let");
        // A hex index is bounds-checked by magnitude.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let q: [Int; 8] = [0; 8];\n"
                           "  return q[0x10];\n"
                           "}"),
                    "array index out of bounds");
        // An in-bounds hex index type-checks.
        expect_ok(run_tc("fn main() -> Int {\n"
                         "  let q: [Int; 8] = [0; 8];\n"
                         "  return q[0x1];\n"
                         "}"));
        // An unparseable magnitude skips the bounds check.
        expect_ok(run_tc("fn main() -> Int {\n"
                         "  let q: [Int; 8] = [0; 8];\n"
                         "  return q[99999999999999999999999];\n"
                         "}"));
        // A failing index stops an element write before the bounds check.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let q: [Int; 2] = [1, 2];\n"
                           "  q[nosuch] = 1;\n"
                           "  return 0;\n"
                           "}"),
                    "unknown name 'nosuch'");
        // A failing index stops an element read before the bounds check.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let q: [Int; 2] = [1, 2];\n"
                           "  let v: Int = q[nosuch];\n"
                           "  return v;\n"
                           "}"),
                    "unknown name 'nosuch'");
        // A list element that fails checking stops the literal.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let a: [Int; 2] = [nosuch, 1];\n"
                           "  return 0;\n"
                           "}"),
                    "unknown name 'nosuch'");
        // A variable index runs the bounds check to its normal exit.
        expect_ok(run_tc("fn main() -> Int {\n"
                         "  let q: [Int; 2] = [1, 2];\n"
                         "  let i: Int = 0;\n"
                         "  q[i] = 3;\n"
                         "  return q[i];\n"
                         "}"));
}

static void check_types_cov_b7_p10()
{
        // An element write to a read-only scalar names the generic rule.
        expect_diag(run_tc("fn f(x: Int) -> Int {\n"
                           "  x[0] = 1;\n"
                           "  return x;\n"
                           "}\n"
                           "fn main() -> Int { return f(1); }"),
                    "parameters and ghost snapshots are read-only");
        // A call through a call result is not a direct call.
        expect_diag(run_tc("fn f() -> Int { return 0; }\n"
                           "fn main() -> Int { return f()(1); }"),
                    "only direct calls are supported (callee must be a name)");
}

int main()
{
    check_types_cov_b7_p6();
    check_types_cov_b7_p7();
    check_types_cov_b7_p8();
    check_types_cov_b7_p9();
    check_types_cov_b7_p10();
    std::cout << "types_extra_cov6_tests: all passed\n";
    return 0;
}
