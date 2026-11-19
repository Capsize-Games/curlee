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
static void check_types_cov_b11_p1()
{
        // Static list-literal array reads type-check.
        expect_ok(run_tc(R"SRC(static q: [Int; 2] = [1, 2];
fn main() -> Int { return q[0]; })SRC"));

        // Static array length mismatch names both types.
        expect_diag(run_tc(R"SRC(static q: [Int; 3] = [0; 2];
fn main() -> Int { return 0; })SRC"),
                    "array type mismatch in static");

        // Static array element-kind mismatch (Bool vs Int).
        expect_diag(run_tc(R"SRC(static q: [Bool; 2] = [0; 2];
fn main() -> Int { return 0; })SRC"),
                    "array element type 'Bool' is not supported");

        // Static U8 array from an Int-literal list adapts.
        expect_ok(run_tc(R"SRC(static q: [U8; 2] = [1, 2];
fn main() -> Int { return q[0] + 0; })SRC"));

        // Static array with a mismatched struct element name.
        expect_diag(run_tc(R"SRC(struct A { x: Int; } struct B { x: Int; }
static q: [A; 1] = [B{ x: 1 }; 1];
fn main() -> Int { return 0; })SRC"),
                    "array type mismatch in static");

        // Static array with a matching struct element reads.
        expect_ok(run_tc(R"SRC(struct S { x: Int; }
static q: [S; 1] = [S{ x: 1 }; 1];
fn main() -> Int { return q[0].x; })SRC"));

        // Static array declared but initialized with a scalar.
        expect_diag(run_tc(R"SRC(static q: [Int; 2] = 5;
fn main() -> Int { return 0; })SRC"),
                    "initializer must be an array repeat literal");

        // Static scalar declared but initialized with an array.
        expect_diag(run_tc(R"SRC(static x: Int = [0; 2];
fn main() -> Int { return 0; })SRC"),
                    "must be a compile-time literal");

        // An ingest initializer has resolver-supplied bounds; at the
        // type-check level alone the count is missing.
        expect_diag(run_tc(R"SRC(static t: [U8; 8] = ingest("t.npy");
fn main() -> Int { return 0; })SRC"),
                    "array literal count must be a positive integer "
                    "literal");

        // Static scalar type mismatch names both types.
        expect_diag(run_tc(R"SRC(static x: Int = true;
fn main() -> Int { return 0; })SRC"),
                    "type mismatch in static");

        // Static array over an unknown element type is rejected.
        expect_diag(run_tc(R"SRC(static q: [Foo; 2] = [0; 2];
fn main() -> Int { return 0; })SRC"),
                    "array element type 'Foo' is not supported");

        // Static array over a struct with a float field.
        expect_diag(run_tc(R"SRC(struct Bad { x: F32; }
static q: [Bad; 1] = [Bad{ x: 1.5 }];
fn main() -> Int { return 0; })SRC"),
                    "has a field type that is not supported as an "
                    "array element");

        // A struct with a Bool field is a valid array element.
        expect_ok(run_tc(R"SRC(struct Sb { x: Bool; }
static q: [Sb; 1] = [Sb{ x: true }; 1];
fn main() -> Int { return 0; })SRC"));

        // A struct with an unsigned field is a valid array element:
        // covers the is_phys_element_kind-true arc (type_check.cpp:644).
        // The U16 value itself is not a literal, so the initializer is
        // still rejected — but only after the element check runs.
        expect_diag(run_tc(R"SRC(struct Su { x: U16; }
static q: [Su; 1] = [Su{ x: 0 }; 1];
fn main() -> Int { return 0; })SRC"),
                    "field 'x' type mismatch");

        // An Int repeat against an F32 static is a mismatch (Int never
        // adapts to a float element: no implicit conversion).
        expect_diag(run_tc(R"SRC(static q: [F32; 2] = [0; 2];
fn main() -> Int { return 0; })SRC"),
                    "array type mismatch in static: expected [F32; 2], "
                    "got [Int; 2]");
}

static void check_types_cov_b11_p2()
{
        // A Bool static exercises the Bool arm of the scalar gate
        // (type_check.cpp:390).
        expect_ok(run_tc(R"SRC(static b: Bool = true;
fn main() -> Int { if (b) { return 1; } return 0; })SRC"));

        // A matching scalar assignment exercises the equal-types arc
        // (type_check.cpp:1048).
        expect_ok(run_tc(R"SRC(fn main() -> Int {
  let x: Int = 0;
  x = 1;
  return x;
})SRC"));

        // A U8-to-Int widening assignment exercises the widen-skip arc
        // (type_check.cpp:1048).
        expect_ok(run_tc(R"SRC(fn main(pm: cap phys.mem) -> Int {
  unsafe {
    let x: Int = 0;
    x = phys<U8>(0x4000).read();
    return x;
  }
})SRC"));

        // A contract-block ghost let exercises the ghost_lets walk
        // (type_check.cpp:826-828).
        expect_ok(
            run_tc("fn f(x: Int) -> Int [ ghost let g: Int = x; ]\n"
                   "{ return x; }\n"
                   "fn main() -> Int { return f(1); }"));

        // Port I/O outside unsafe is rejected (type_check.cpp:3397-3398).
        expect_diag(run_tc(
            R"SRC(fn main() -> Int { return port_inb(0x3FD); })SRC"),
                    "port I/O access requires an unsafe block");

        // A member read in a called function exercises the walker’s
        // MemberExpr arm (type_check.cpp:2352): every call walks the
        // callee body for direct global references.
        expect_ok(run_tc(R"SRC(struct P { x: Int; }
fn f(p: P) -> Int { return p.x; }
fn main() -> Int { return f(P { x: 1 }); })SRC"));

        // A phys write in a called function exercises the walker’s
        // PhysWriteExpr arm (type_check.cpp:2356-2357).
        expect_ok(run_tc(R"SRC(fn f(pm: cap phys.mem) -> Int {
  unsafe {
    let p: Phys<U16> = phys<U16>(0x4000);
    p.write(1);
    return 0;
  }
}
fn main(pm: cap phys.mem) -> Int { return f(pm); })SRC"));

        // Module-level const arrays read like statics.
        expect_ok(run_tc(R"SRC(const A: [U8; 4] = [0; 4];
fn main() -> Int { return A[0] + 0; })SRC"));

        // A `let` scalar initialized with an array is rejected.
        expect_diag(run_tc(R"SRC(fn main() -> Int {
  let x: Int = [0; 2];
  return 0;
})SRC"),
                    "array type mismatch in let");

        // A `let` array initialized with a scalar is rejected.
        expect_diag(run_tc(R"SRC(fn main() -> Int {
  let q: [Int; 2] = 5;
  return 0;
})SRC"),
                    "array type mismatch in let");

        // A `let` array with a mismatched struct element name.
        expect_diag(run_tc(R"SRC(struct A { x: Int; } struct B { x: Int; }
fn main() -> Int {
  let q: [A; 1] = [B{ x: 1 }; 1];
  return 0;
})SRC"),
                    "array type mismatch in let");
}

static void check_types_cov_b11_p3()
{
        // A `let` U8 array needs literal elements to adapt.
        expect_diag(run_tc(R"SRC(fn main() -> Int {
  let x: Int = 1;
  let q: [U8; 2] = [x, x];
  return q[0] + 0;
})SRC"),
                    "array type mismatch in let");

        // A U8 index is a valid array index (widening unsigned).
        expect_ok(run_tc(R"SRC(fn main() -> Int {
  let q: [Int; 2] = [1, 2];
  let r: [U8; 4] = [0; 4];
  let i: U8 = r[0];
  q[i] = 7;
  return q[i];
})SRC"));

        // An overflowing index literal has unknown magnitude, so
        // bounds checking is left to runtime.
        expect_ok(run_tc(R"SRC(fn main() -> Int {
  let q: [Int; 2] = [1, 2];
  return q[99999999999999999999];
})SRC"));

        // `%` on strings names the Int-operand rule.
        expect_diag(run_tc(R"SRC(fn main() -> Int {
  let a: String = "x";
  let b: String = "y";
  return a % b;
})SRC"),
                    "'%' expects Int operands");

        // `&&` needs Bool operands on both sides.
        expect_diag(run_tc(
                        "fn main() -> Bool { return 1 && true; }"),
                    "boolean operators expect Bool operands");
        // A float `&&` operand skips the float arm (covers the
        // op-is-`&&` arc, type_check.cpp:2077) and is rejected below.
        expect_diag(run_tc(
                        "fn main() -> Bool { return 1.5 && true; }"),
                    "boolean operators expect Bool operands");

        // An Int literal on the left adapts to the U8 right side.
        expect_ok(run_tc(R"SRC(fn main(pm: cap phys.mem) -> Int {
  unsafe {
    let x: U8 = port_inb(0x3FD);
    let y: U8 = 1 & x;
    return y + 0;
  }
})SRC"));

        // `||` with a float operand leaves the float arm for the
        // Bool rule to reject.
        expect_diag(run_tc(R"SRC(fn main() -> Int {
  let x: F32 = f32(1.5);
  let b: Bool = x || true;
  return 0;
})SRC"),
                    "boolean operators expect Bool operands");

        // A float comparison on the right of `&&` is consumed.
        expect_diag(run_tc(R"SRC(fn main() -> Bool {
  let x: F32 = f32(1.5);
  let y: F32 = f32(2.5);
  let b: Bool = true && (x < y);
  return b;
})SRC"),
                    "floating-point comparisons are not supported");
}

int main()
{
    check_types_cov_b11_p1();
    check_types_cov_b11_p2();
    check_types_cov_b11_p3();
    std::cout << "types_extra_cov8_tests: all passed\n";
    return 0;
}
