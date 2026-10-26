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

static void check_types_cov_b7_p11()
{
        // A callee exercising every statement shape collects cleanly.
        expect_ok(run_tc("enum E { A; B; }\n"
                         "struct S { x: Int; }\n"
                         "fn ucallee(a: &[Int; 2]) -> Unit {\n"
                         "  let v: Int = a[0];\n"
                         "  return;\n"
                         "}\n"
                         "fn wcallee(a: &[Int; 2]) -> Int {\n"
                         "  unsafe {\n"
                         "    return a[0];\n"
                         "  }\n"
                         "}\n"
                         "fn callee(a: &[Int; 2]) -> Int {\n"
                         "  let q: [Int; 2] = [1, 2];\n"
                         "  let s: S = S { x: 1 };\n"
                         "  let t: Int = 0;\n"
                         "  t = 1;\n"
                         "  q[0] = t;\n"
                         "  q[0];\n"
                         "  ucallee(&a);\n"
                         "  if (a[0] > 0) {\n"
                         "    q[0] = 1;\n"
                         "  } else {\n"
                         "    q[1] = 2;\n"
                         "  }\n"
                         "  while (q[0] < 10) {\n"
                         "    q[0] = q[0] + 1;\n"
                         "  }\n"
                         "  for (i in 0..2) {\n"
                         "    q[1] = i;\n"
                         "  }\n"
                         "  let e: E = E::A;\n"
                         "  match (e) {\n"
                         "    E::A => { return q[0]; }\n"
                         "    E::B => { return 1; }\n"
                         "  }\n"
                         "}\n"
                         "fn main() -> Int {\n"
                         "  let m: [Int; 2] = [1, 2];\n"
                         "  ucallee(&m);\n"
                         "  let w: Int = wcallee(&m);\n"
                         "  return callee(&m) + w;\n"
                         "}"));
}

static void check_types_cov_b7_p12()
{
        // A callee using gated builtins collects every expression shape.
        expect_ok(
            run_tc("fn pcallee(pm: cap phys.mem, a: &mut [Int; 2]) -> Int {\n"
                         "  unsafe {\n"
                         "    port_outb(960, 72);\n"
                         "    let v: U8 = phys_read_u8(4096);\n"
                         "    phys_write_u8(4096, v);\n"
                         "    let ad: Int = addr_of(a);\n"
                         "    a[(0)] = 1;\n"
                         "    return ad;\n"
                         "  }\n"
                         "}\n"
                         "fn main(pm: cap phys.mem) -> Int {\n"
                         "  let m: [Int; 2] = [1, 2];\n"
                         "  return pcallee(pm, &mut m);\n"
                         "}"));
}

// Relocated wave coverage.
static void check_types_cov_b8()
{
    // Forged-AST gap tests for type_check arms the parser never
    // produces: parse a valid program, mutate one AST field into
    // the defensive shape, and assert the exact diagnostic. The
    // line numbers name src/types/type_check.cpp.
}

// Relocated wave coverage.
static void check_types_cov_b9_p1()
{
        // Null index sides (type_check.cpp:1665-1669). The source
        // string must outlive type_check: the AST borrows its views.
        {
            const std::string src =
                "fn main() -> Int {\n"
                "  let q: [Int; 2] = [1, 2];\n"
                "  return q[0];\n"
                "}";
            Program program = parse_ok(src);
            auto* ret = std::get_if<ReturnStmt>(
                &program.functions[0].body.stmts[1].node);
            if (ret == nullptr || !ret->value.has_value())
            {
                fail("expected return of q[0]");
            }
            auto* index = std::get_if<IndexExpr>(&ret->value->node);
            if (index == nullptr)
            {
                fail("expected index expression");
            }
            index->base = nullptr;
            index->index = nullptr;
            expect_diag(types::type_check(program),
                        "invalid array index expression");
        }

        // Empty list literal (type_check.cpp:1761-1765).
        {
            const std::string src =
                "fn main() -> Int { return [1, 2]; }";
            Program program = parse_ok(src);
            auto* ret = std::get_if<ReturnStmt>(
                &program.functions[0].body.stmts[0].node);
            if (ret == nullptr || !ret->value.has_value())
            {
                fail("expected return of [1, 2]");
            }
            auto* list =
                std::get_if<ArrayLiteralExpr>(&ret->value->node);
            if (list == nullptr || !list->is_list)
            {
                fail("expected list literal");
            }
            list->list_elements.clear();
            expect_diag(types::type_check(program),
                        "array literal must have at least one element");
        }
}

static void check_types_cov_b9_p2()
{
        // Null repeat value (type_check.cpp:1793-1797).
        {
            const std::string src =
                "fn main() -> Int { return [1; 2]; }";
            Program program = parse_ok(src);
            auto* ret = std::get_if<ReturnStmt>(
                &program.functions[0].body.stmts[0].node);
            if (ret == nullptr || !ret->value.has_value())
            {
                fail("expected return of [1; 2]");
            }
            auto* lit =
                std::get_if<ArrayLiteralExpr>(&ret->value->node);
            if (lit == nullptr || lit->is_list)
            {
                fail("expected repeat literal");
            }
            lit->value = nullptr;
            expect_diag(types::type_check(program),
                        "invalid array literal");
        }

        // Poisoned repeat count (type_check.cpp:1831-1836): the
        // `!count.has_value()` arc needs a non-numeric lexeme the
        // parser never emits.
        {
            const std::string src =
                "fn main() -> Int {\n"
                "  let a: [Int; 2] = [1; 2];\n"
                "  return 0;\n"
                "}";
            Program program = parse_ok(src);
            auto* let = std::get_if<LetStmt>(
                &program.functions[0].body.stmts[0].node);
            if (let == nullptr)
            {
                fail("expected let statement");
            }
            auto* lit =
                std::get_if<ArrayLiteralExpr>(&let->value.node);
            if (lit == nullptr || lit->is_list)
            {
                fail("expected repeat literal");
            }
            lit->count_lexeme = "zz";
            expect_diag(types::type_check(program),
                        "array literal count must be a positive integer "
                        "literal");
        }
}

static void check_types_cov_b9_p3()
{
        // Poisoned array length (type_check.cpp:695-700): the
        // `!len.has_value()` arc needs an overflowing length the
        // parser never emits (it rejects those itself).
        {
            const std::string src =
                "fn main() -> Int {\n"
                "  let a: [Int; 2] = [1; 2];\n"
                "  return 0;\n"
                "}";
            Program program = parse_ok(src);
            auto* let = std::get_if<LetStmt>(
                &program.functions[0].body.stmts[0].node);
            if (let == nullptr)
            {
                fail("expected let statement");
            }
            let->type.array_len = "99999999999999999999";
            expect_diag(types::type_check(program),
                        "array length must be a positive integer literal");
        }

        // Zero array length (type_check.cpp:695-700): covers the
        // `*len == 0` arc of the length check.
        {
            const std::string src =
                "fn main() -> Int {\n"
                "  let a: [Int; 0] = [0; 0];\n"
                "  return 0;\n"
                "}";
            expect_diag(types::type_check(parse_ok(src)),
                        "array length must be a positive integer literal");
        }

        // Negated constant index (type_check.cpp:1091-1104).
        expect_diag(types::type_check(parse_ok(
                        "fn main() -> Int {\n"
                        "  let q: [Int; 2] = [1, 2];\n"
                        "  return q[-1];\n"
                        "}")),
                    "constant index -1 is not in 0..1");

        // Float list element (type_check.cpp:1728-1735): covers the
        // `is_float_kind` arc of the element-kind check (the tail
        // disambiguates from the repeat-form float/struct arms).
        expect_diag(types::type_check(parse_ok(
                        "fn main() -> Int {\n"
                        "  let a: [Int; 2] = [1.5, 2.5];\n"
                        "  return 0;\n"
                        "}")),
                    "array literal element type F64 is not supported "
                    "(expected Int, U8, U16, U32 or U64)");
}

// Relocated wave coverage.
static void check_types_cov_b10()
{
    // type_check.cpp line/branch gaps: static/let array forms, index
    // stores, U64 and float operator errors, call shapes. Each block
    // names the gap it closes.
}

int main()
{
    check_types_cov_b7_p11();
    check_types_cov_b7_p12();
    check_types_cov_b8();
    check_types_cov_b9_p1();
    check_types_cov_b9_p2();
    check_types_cov_b9_p3();
    check_types_cov_b10();
    std::cout << "types_extra_cov7_tests: all passed\n";
    return 0;
}
