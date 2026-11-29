// SPDX-License-Identifier: Apache-2.0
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

using curlee::parser::AddrOfExpr;
using curlee::parser::ArrayLiteralExpr;
using curlee::parser::BinaryExpr;
using curlee::parser::Block;
using curlee::parser::GhostLetStmt;
using curlee::parser::IndexExpr;
using curlee::parser::IntExpr;
using curlee::parser::LetStmt;
using curlee::parser::MatchStmt;
using curlee::parser::Program;
using curlee::parser::PtrAddrExpr;
using curlee::parser::PtrOfExpr;
using curlee::parser::PtrReadExpr;
using curlee::parser::ReturnStmt;
using curlee::parser::StructLiteralExpr;
using curlee::parser::UnaryExpr;

// Forged-AST drivers parse with a local helper, mirroring
// the block-local lambda in the relocated coverage.
static curlee::parser::Program parse_ok(const std::string& src)
{
    const auto lexed = curlee::lexer::lex(src);
    if (std::holds_alternative<curlee::diag::Diagnostic>(
        lexed))
    {
        fail("lex failed");
    }
    auto parsed = curlee::parser::parse(
        std::get<std::vector<curlee::lexer::Token>>(lexed));
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
        parsed))
    {
        fail("parse failed");
    }
    return std::get<curlee::parser::Program>(std::move(parsed));
}

using namespace curlee;

static void check_types_cov_b11_p4()
{
        // A grouped float comparison is consumed as a Bool.
        expect_diag(run_tc(R"SRC(fn main() -> Bool {
  let x: F32 = f32(1.5);
  let y: F32 = f32(2.5);
  let b: Bool = ((x < y));
  return b;
})SRC"),
                    "floating-point comparisons are not supported");

        // A negated float comparison is consumed as a Bool.
        expect_diag(run_tc(R"SRC(fn main() -> Bool {
  let x: F32 = f32(1.5);
  let y: F32 = f32(2.5);
  let b: Bool = !(x < y);
  return b;
})SRC"),
                    "floating-point comparisons are not supported");

        // `print` accepts a String argument with the capability.
        expect_ok(run_tc(
            "fn main(c: cap io.stdout) -> Unit { print(\"hi\"); }"));

        // An enum payload checked against an unknown name reports
        // the unknown name and skips the payload comparison.
        expect_diag(run_tc(R"SRC(enum E { A(Int); }
fn main(e: E) -> E { return E::A(zzz); })SRC"),
                    "unknown name 'zzz'");

        // `variant_is` against an unknown variant is rejected.
        expect_diag(run_tc(R"SRC(enum E { A; }
fn main(e: E) -> Bool {
  return variant_is(e, E::Bogus);
})SRC"),
                    "unknown variant 'Bogus' for enum 'E'");

        // The same array twice with shared borrows is fine; Rule A
        // only fires for `&mut`.
        expect_ok(run_tc(R"SRC(fn f(a: &[U8; 4], b: &[U8; 4]) -> Int {
  return 0;
}
fn main() -> Int {
  let x: [U8; 4] = [0; 4];
  return f(&x, &x);
})SRC"));

        // A U64 runtime address writes with an Int literal value.
        expect_ok(run_tc(R"SRC(fn main(pm: cap phys.mem) -> Int {
  unsafe {
    let a: U64 = phys_read_u64(1024);
    phys_write_u64(a, 0);
    return 0;
  }
})SRC"));

        // The same array twice with the first borrow `&mut` is Rule
        // A (either side `&mut` fires).
        expect_diag(run_tc(R"SRC(fn f(a: &mut [U8; 4], b: &[U8; 4]) -> Int {
  return 0;
}
fn main() -> Int {
  let x: [U8; 4] = [0; 4];
  return f(&mut x, &x);
})SRC"),
                    "passed twice in one call");
}

static void check_types_cov_b11_p5()
{
        // Distinct arrays with a `&mut` borrow pass aliasing.
        expect_ok(run_tc(R"SRC(fn f(a: &mut [U8; 4], b: &[U8; 4]) -> Int {
  return 0;
}
fn main() -> Int {
  let x: [U8; 4] = [0; 4];
  let y: [U8; 4] = [0; 4];
  return f(&mut x, &y);
})SRC"));

        // The same array twice with the second borrow `&mut` is
        // Rule A as well.
        expect_diag(run_tc(R"SRC(fn f(a: &[U8; 4], b: &mut [U8; 4]) -> Int {
  return 0;
}
fn main() -> Int {
  let x: [U8; 4] = [0; 4];
  return f(&x, &mut x);
})SRC"),
                    "passed twice in one call");

        // A non-reference second argument skips the pair check.
        expect_ok(run_tc(R"SRC(fn g(a: &mut [U8; 4], b: Int) -> Int {
  return 0;
}
fn main() -> Int {
  let x: [U8; 4] = [0; 4];
  return g(&mut x, 1);
})SRC"));
}

// Relocated wave coverage.
static void check_types_cov_b12()
{
    // Forged-AST arms: null array/member/index sides, a null arm
    // body, an unsupported operator, and overflowing magnitudes the
    // parser never emits.
}

// Relocated wave coverage.
static void check_types_cov_b13_p1()
{
        // Null address-of target: collecting names skips it. The
        // aliasing collection runs over the callee body, so the
        // forged null lives in `f`, not the caller.
        {
            const std::string src =
                "fn f(a: &[U8; 4], pm: cap phys.mem) -> Int {\n"
                "  unsafe {\n"
                "    let q: [U8; 4] = [0; 4];\n"
                "    let p: Int = addr_of(q);\n"
                "    return 0;\n"
                "  }\n"
                "}\n"
                "fn main(pm: cap phys.mem) -> Int {\n"
                "  let x: [U8; 4] = [0; 4];\n"
                "  return f(&x, pm);\n"
                "}\n";
            Program program = parse_ok(src);
            auto* unsafe = std::get_if<curlee::parser::UnsafeStmt>(
                &program.functions[0].body.stmts[0].node);
            if (unsafe == nullptr || unsafe->body->stmts.size() < 3)
            {
                fail("expected unsafe block with statements");
            }
            auto* let = std::get_if<LetStmt>(
                &unsafe->body->stmts[1].node);
            if (let == nullptr)
            {
                fail("expected let of addr_of");
            }
            auto* addr = std::get_if<AddrOfExpr>(
                &let->value.node);
            if (addr == nullptr)
            {
                fail("expected address-of expression");
            }
            addr->target = nullptr;
            expect_ok(types::type_check(program));
        }
}

static void check_types_cov_b13_p2()
{
        // Null match arm body: the arm contributes no statements.
        // The aliasing collection runs over the callee body, so the
        // forged null lives in `f`, not the caller.
        {
            const std::string src =
                "enum E { A; B; }\n"
                "fn f(a: &[U8; 4], v: E) -> Int {\n"
                "  match (v) {\n"
                "    E::A => { return 0; }\n"
                "    E::B => { return 1; }\n"
                "  }\n"
                "  return 0;\n"
                "}\n"
                "fn main() -> Int {\n"
                "  let x: [U8; 4] = [0; 4];\n"
                "  return f(&x, E::A);\n"
                "}\n";
            Program program = parse_ok(src);
            MatchStmt* match = nullptr;
            for (auto& stmt : program.functions[0].body.stmts)
            {
                match = std::get_if<MatchStmt>(&stmt.node);
                if (match != nullptr)
                {
                    break;
                }
            }
            if (match == nullptr || match->arms.empty())
            {
                fail("expected match statement with arms");
            }
            match->arms[0].body = nullptr;
            expect_ok(types::type_check(program));
        }
}

static void check_types_cov_b13_p3()
{
        // Unsupported binary operator falls through to the default.
        {
            const std::string src =
                "fn main() -> Int { return 1 + 2; }\n";
            Program program = parse_ok(src);
            auto* ret = std::get_if<ReturnStmt>(
                &program.functions[0].body.stmts[0].node);
            if (ret == nullptr || !ret->value.has_value())
            {
                fail("expected return of addition");
            }
            auto* bin = std::get_if<BinaryExpr>(
                &ret->value->node);
            if (bin == nullptr)
            {
                fail("expected binary expression");
            }
            bin->op = curlee::lexer::TokenKind::Equal;
            expect_diag(types::type_check(program),
                        "unsupported binary operator");
        }
}

static void check_types_cov_b13_ptr()
{
    // Null checked-pointer children: collecting names and the Box walk
    // skip them. The aliasing collection runs over the callee body, so
    // the forged nulls live in `f`, not the caller.
    {
        const std::string src =
            "static gq: [U8; 4] = [0; 4];\n"
            "fn f(a: &[U8; 4], pm: cap phys.mem) -> Int {\n"
            "  unsafe {\n"
            "    let p: Ptr<U8> = ptr_of(gq);\n"
            "    let b: U8 = ptr_read(p);\n"
            "    let c: Int = ptr_addr(p);\n"
            "    return 0;\n"
            "  }\n"
            "}\n"
            "fn main(pm: cap phys.mem) -> Int {\n"
            "  let x: [U8; 4] = [0; 4];\n"
            "  return f(&x, pm);\n"
            "}\n";
        Program program = parse_ok(src);
        auto* unsafe = std::get_if<curlee::parser::UnsafeStmt>(
            &program.functions[0].body.stmts[0].node);
        if (unsafe == nullptr || unsafe->body->stmts.size() < 3)
        {
            fail("expected unsafe block with statements");
        }
        auto* let_of = std::get_if<LetStmt>(
            &unsafe->body->stmts[0].node);
        auto* let_rd = std::get_if<LetStmt>(
            &unsafe->body->stmts[1].node);
        auto* let_ad = std::get_if<LetStmt>(
            &unsafe->body->stmts[2].node);
        if (let_of == nullptr || let_rd == nullptr || let_ad == nullptr)
        {
            fail("expected lets of ptr_of/ptr_read/ptr_addr");
        }
        auto* of = std::get_if<PtrOfExpr>(&let_of->value.node);
        auto* rd = std::get_if<PtrReadExpr>(&let_rd->value.node);
        auto* ad = std::get_if<PtrAddrExpr>(&let_ad->value.node);
        if (of == nullptr || rd == nullptr || ad == nullptr)
        {
            fail("expected checked-pointer expressions");
        }
        of->target = nullptr;
        rd->base = nullptr;
        ad->base = nullptr;
        expect_ok(types::type_check(program));
    }

    // An unresolvable `ptr_of` target fails closed in the type checker
    // (in the full pipeline the resolver reports it first and aborts, so
    // this defensive arm is only reachable without a resolver pass).
    {
        const std::string src =
            "fn f(pm: cap phys.mem) -> Int {\n"
            "  unsafe {\n"
            "    let p: Ptr<U8> = ptr_of(nope);\n"
            "    return 0;\n"
            "  }\n"
            "}\n"
            "fn main(pm: cap phys.mem) -> Int {\n"
            "  return 0;\n"
            "}\n";
        Program program = parse_ok(src);
        expect_diag(types::type_check(program), "unknown name 'nope'");
    }
}

static void check_types_cov_b13_p4()
{
        // Overflowing magnitudes are not constant bounds.
        {
            static const std::string big =
                "99999999999999999999";
            const std::string src =
                "fn main() -> Int {\n"
                "  let q: [Int; 2] = [1, 2];\n"
                "  return q[1];\n"
                "}\n";
            Program program = parse_ok(src);
            auto* ret = std::get_if<ReturnStmt>(
                &program.functions[0].body.stmts[1].node);
            if (ret == nullptr || !ret->value.has_value())
            {
                fail("expected return of index");
            }
            auto* index = std::get_if<IndexExpr>(
                &ret->value->node);
            if (index == nullptr)
            {
                fail("expected index expression");
            }
            auto* lit = std::get_if<IntExpr>(
                &index->index->node);
            if (lit == nullptr)
            {
                fail("expected integer index");
            }
            lit->lexeme = big;
            expect_ok(types::type_check(program));
        }
}

int main()
{
    check_types_cov_b11_p4();
    check_types_cov_b11_p5();
    check_types_cov_b12();
    check_types_cov_b13_p1();
    check_types_cov_b13_p2();
    check_types_cov_b13_p3();
    check_types_cov_b13_p4();
    check_types_cov_b13_ptr();
    std::cout << "types_extra_cov9_tests: all passed\n";
    return 0;
}
