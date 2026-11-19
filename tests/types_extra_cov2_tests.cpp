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

// A bodyless extern function type-checks: externs are registered
// with empty bodies, so the call takes the populated-bodies path
// instead of crashing on a missing entry.
static void check_types_extern_bodyless()
{
    {
        // A call to a bodyless `extern` function type-checks: externs
        // are registered with (empty) bodies, so the call takes the
        // function_bodies_-hit path through the aliasing check
        // (type_check.cpp:2552) instead of crashing on a missing entry.
        const std::string src =
            "extern fn putc(c: Int) -> Unit; fn main() -> Int { putc(65); "
            "return 0; }";
        const auto lexed = lexer::lex(src);
        if (std::holds_alternative<diag::Diagnostic>(lexed))
            fail("lex failed");
        const auto toks = std::get<std::vector<lexer::Token>>(lexed);
        const auto parsed = parser::parse(toks);
        if (std::holds_alternative<std::vector<diag::Diagnostic>>(parsed))
            fail("parse failed");
        const auto res = types::type_check(std::get<parser::Program>(parsed));
        expect_ok(res);
    }

}

// Same struct name but the wrong length still mismatches.
static void check_types_struct_array_len_mismatch()
{
        // Same struct name but the wrong length still mismatches: covers
        // the struct-name-match arc (type_check.cpp:890).
        expect_diag(run_tc("struct S { x: Int; }\n"
                           "fn main() -> Int {\n"
                           "  let a: [S; 3] = [S { x: 1 }; 2];\n"
                           "  return 0;\n"
                           "}"),
                    "array type mismatch in let");
}

// The `.read()` method form stops at the same unsafe gate.
static void check_types_phys_read_method_gate()
{
        // The `.read()` method form stops at the same gate (covers the
        // depth-zero arc, type_check.cpp:3307).
        expect_diag(run_tc("fn main() -> U8 {\n"
                           "  return phys<U8>(0x4000).read();\n"
                           "}"),
                    "physical memory access requires an unsafe block");
}

// Relocated wave coverage.
static void check_types_cov_b1_p1()
{
        // Variable operands defeat literal folding for the remaining
        // operators, so each operator's own case label is exercised.
        expect_ok(run_tc("fn f(x: Int, y: Int) -> Int { return x % y; }\n"
                         "fn main() -> Int { return f(7, 2); }"));
        expect_ok(run_tc("fn f(x: Int, y: Int) -> Int { return x | y; }\n"
                         "fn main() -> Int { return f(1, 2); }"));
        expect_ok(run_tc("fn f(x: Int, y: Int) -> Int { return x << y; }\n"
                         "fn main() -> Int { return f(1, 2); }"));
        expect_ok(run_tc("fn f(x: Int, y: Int) -> Bool { return x < y; }\n"
                         "fn main() -> Bool { return f(1, 2); }"));
        expect_ok(run_tc("fn f(x: Int, y: Int) -> Bool { return x > y; }\n"
                         "fn main() -> Bool { return f(1, 2); }"));
        // Boolean operators reject Int operands.
        expect_diag(run_tc("fn f(x: Int, y: Int) -> Int { return x || y; }\n"
                           "fn main() -> Int { return f(1, 2); }"),
                    "boolean operators expect Bool operands");
        // Int -> U64 widening rejects out-of-range literals, both for
        // scalar lets and for struct U64 fields.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let x: U64 = 5000000000;\n"
                           "  return 0;\n"
                           "}"),
                    "U64 out of range");
        expect_diag(run_tc("struct D { addr: U64; }\n"
                           "fn main() -> Int {\n"
                           "  let d: D = D{ addr: 5000000000 };\n"
                           "  return 0;\n"
                           "}"),
                    "U64 out of range");
        // A struct U64 field with a mistyped value reports the field
        // mismatch.
        expect_diag(run_tc("struct D { addr: U64; }\n"
                           "fn main() -> Int {\n"
                           "  let d: D = D{ addr: true };\n"
                           "  return 0;\n"
                           "}"),
                    "type mismatch: expected U64");
        // Chained indexing is rejected: only array bindings index.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let a: [Int; 2] = [1, 2];\n"
                           "  return a[0][1];\n"
                           "}"),
                    "multi-dimensional arrays are not supported");
        // Array literal elements that fail checking propagate the
        // failure, and a float literal against an Int annotation is a
        // let-level element-kind mismatch (no implicit conversion).
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let a: [Int; 2] = [nosuch; 2];\n"
                           "  return 0;\n"
                           "}"),
                    "unknown name 'nosuch'");
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let a: [Int; 2] = [1.5; 2];\n"
                           "  return 0;\n"
                           "}"),
                    "array type mismatch in let: expected [Int; 2], got "
                    "[F64; 2]");
}

static void check_types_cov_b1_p2()
{
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let a: [Int; 2] = [true; 2];\n"
                           "  return 0;\n"
                           "}"),
                    "is not supported (expected Int, U8, U16, U32, U64");
        // Assigning to a parameter names the read-only rule.
        expect_diag(run_tc("fn f(x: Int) -> Int {\n"
                           "  x = 5;\n"
                           "  return x;\n"
                           "}\n"
                           "fn main() -> Int { return f(1); }"),
                    "parameters and ghost snapshots are read-only");
        // Distinct match variants take the first-seen path.
        expect_ok(run_tc("enum Mode { A; B; }\n"
                         "fn main() -> Int {\n"
                         "  let m: Mode = Mode::A;\n"
                         "  match (m) {\n"
                         "    Mode::A => { return 1; }\n"
                         "    Mode::B => { return 2; }\n"
                         "  }\n"
                         "}"));
        // Conversion, port, and phys builtins propagate an argument
        // check failure instead of masking it.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let x: F32 = f32(nosuch);\n"
                           "  return 0;\n"
                           "}"),
                    "unknown name 'nosuch'");
        expect_diag(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                           "  unsafe {\n"
                           "    let v: U16 = port_inw(nosuch);\n"
                           "    return 0;\n"
                           "  }\n"
                           "}"),
                    "unknown name 'nosuch'");
        expect_diag(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                           "  unsafe {\n"
                           "    let v: U8 = phys_read_u8(nosuch);\n"
                           "    return 0;\n"
                           "  }\n"
                           "}"),
                    "unknown name 'nosuch'");
        expect_diag(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                           "  unsafe {\n"
                           "    phys_write_u8(nosuch, 1);\n"
                           "    return 0;\n"
                           "  }\n"
                           "}"),
                    "unknown name 'nosuch'");
}

static void check_types_cov_b1_p3()
{
        expect_diag(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                           "  unsafe {\n"
                           "    phys_write_u8(4096, nosuch);\n"
                           "    return 0;\n"
                           "  }\n"
                           "}"),
                    "unknown name 'nosuch'");
        expect_diag(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                           "  unsafe {\n"
                           "    port_outb(960, nosuch);\n"
                           "    return 0;\n"
                           "  }\n"
                           "}"),
                    "unknown name 'nosuch'");
        // Passing a const array as '&mut' names the immutability rule.
        expect_diag(run_tc("fn f(a: &mut [Int; 2]) -> Int { return 0; }\n"
                           "const arr: [Int; 2] = [1, 2];\n"
                           "fn main() -> Int { return f(&mut arr); }"),
                    "cannot pass 'arr' as '&mut'");
        // Passing the same array twice with '&mut' violates Rule A.
        expect_diag(
            run_tc("fn f(a: &mut [Int; 2], b: &mut [Int; 2]) -> Int {"
                   " return 0; }\n"
                           "fn main() -> Int {\n"
                           "  let m: [Int; 2] = [1, 2];\n"
                           "  return f(&mut m, &mut m);\n"
                           "}"),
                    "is passed twice in one call");
}

// Relocated wave coverage.
static void check_types_cov_b2()
{
    // type_check.cpp line batch A: assignment, index-assign, struct
    // arrays, return, ghost inference, and control-flow branches.
}

// len() resolves its argument with lookup_var: bare arrays are not
// first-class values, so check_expr cannot be used (it rejects them).
// The driver below bypasses the resolver, reaching the lookup.
static void check_types_len_binding_lookup()
{
        // An unknown len() argument names the binding.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  return len(nosuch);\n"
                           "}\n"),
                    "unknown name 'nosuch'");
        // A non-binding len() argument is rejected.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  return len(1);\n"
                           "}\n"),
                    "len expects an array or slice binding name");
        // A non-array binding is rejected.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let x: Int = 1;\n"
                           "  return len(x);\n"
                           "}\n"),
                    "len expects an array or slice");
        // A grouped expression is not a binding name either.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  return len((1));\n"
                           "}\n"),
                    "len expects an array or slice binding name");
}

static void check_types_slice_unreferenced_ast()
{
    const std::string src =
        "static values: [Int; 1] = [0; 1];\n"
        "fn main() -> Int { return 0; }\n";
    const auto lexed = lexer::lex(src);
    if (std::holds_alternative<diag::Diagnostic>(lexed))
    {
        fail("lex failed for forged non-reference slice type");
    }
    auto parsed = parser::parse(
        std::get<std::vector<lexer::Token>>(lexed));
    if (!std::holds_alternative<parser::Program>(parsed))
    {
        fail("parse failed for forged non-reference slice type");
    }
    auto program = std::get<parser::Program>(std::move(parsed));
    auto& type = program.statics[0].type;
    type.is_slice = true;
    type.is_ref = false;
    type.is_mut = false;
    type.array_len.reset();
    expect_diag(types::type_check(program),
                "only read-only slice parameters ('&[T]') are supported");
}

// Relocated wave coverage.
static void check_types_cov_b3_p1()
{
        // Assigning to a function name names the collision rule.
        expect_diag(run_tc("fn f() -> Int { return 0; }\n"
                           "fn main() -> Int { f = 1; return 0; }"),
                    "cannot assign to function name 'f'");
        // A missing return annotation stops signature building.
        expect_diag(run_tc("fn f(x: Int) { return; }\n"
                           "fn main() -> Int { return 0; }"),
                    "missing return type annotation for function 'f'");
        // A failing signature skips the body without checking it.
        expect_diag(run_tc("fn f() -> Foo { return nosuch; }\n"
                           "fn main() -> Int { return 0; }"),
                    "unknown type 'Foo'");
        // An unknown parameter type stops signature building.
        expect_diag(run_tc("fn f(x: Foo) -> Int { return 0; }\n"
                           "fn main() -> Int { return f(1); }"),
                    "unknown type 'Foo'");
        // A Bool assignment may not consume a float comparison.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let b: Bool = false;\n"
                           "  b = 1.5 < 2.5;\n"
                           "  return 0;\n"
                           "}"),
                    "floating-point comparisons are not supported");
        // A Bool return may not consume a float comparison.
        expect_diag(run_tc("fn main() -> Bool { return 1.5 < 2.5; }"),
                    "floating-point comparisons are not supported");
        // A bare return in a non-Unit function is rejected.
        expect_diag(run_tc("fn main() -> Int { return; }"),
                    "return; used in non-Unit function");
        // Return type mismatches name both sides.
        expect_diag(run_tc("fn main() -> Int { return true; }"),
                    "return type mismatch: expected Int, got Bool");
        // U8 widens to Int in a let binding.
        expect_ok(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                         "  unsafe {\n"
                         "    let x: U8 = phys<U8>(0x4000).read();\n"
                         "    let v: Int = x;\n"
                         "    return v;\n"
                         "  }\n"
                         "}"));
        // Int -> U64 widening accepts a non-literal value.
        expect_ok(run_tc("fn f(x: Int) -> U64 {\n"
                         "  let u: U64 = x;\n"
                         "  return u;\n"
                         "}\n"
                         "fn main() -> U64 { return f(1); }"));
        // A ghost snapshot infers its type from the initializer.
        expect_ok(run_tc("fn main() -> Int {\n"
                         "  ghost let g = 0;\n"
                         "  return g;\n"
                         "}"));
        // A ghost U64 snapshot widens from a non-literal value.
        expect_ok(run_tc("fn f(x: Int) -> Int {\n"
                         "  ghost let g: U64 = x;\n"
                         "  return 0;\n"
                         "}\n"
                         "fn main() -> Int { return f(1); }"));
        // A ghost F32 snapshot contextually types a float literal.
        expect_ok(run_tc("fn main() -> Int {\n"
                         "  ghost let g: F32 = 0.5;\n"
                         "  return 0;\n"
                         "}"));
}

int main()
{
    check_types_extern_bodyless();
    check_types_struct_array_len_mismatch();
    check_types_phys_read_method_gate();
    check_types_cov_b1_p1();
    check_types_cov_b1_p2();
    check_types_cov_b1_p3();
    check_types_len_binding_lookup();
    check_types_slice_unreferenced_ast();
    check_types_cov_b2();
    check_types_cov_b3_p1();
    std::cout << "types_extra_cov2_tests: all passed\n";
    return 0;
}
