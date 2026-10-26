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

static void check_types_cov_b13_p5()
{
        // An overflowing negated magnitude skips the OOB error.
        {
            static const std::string big =
                "99999999999999999999";
            const std::string src =
                "fn main() -> Int {\n"
                "  let q: [Int; 2] = [1, 2];\n"
                "  return q[-1];\n"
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
            auto* neg = std::get_if<UnaryExpr>(
                &index->index->node);
            if (neg == nullptr || neg->rhs == nullptr)
            {
                fail("expected negated index");
            }
            auto* lit = std::get_if<IntExpr>(&neg->rhs->node);
            if (lit == nullptr)
            {
                fail("expected integer magnitude");
            }
            lit->lexeme = big;
            expect_ok(types::type_check(program));
        }
}

int main()
{
    check_types_cov_b13_p5();
    std::cout << "types_extra_cov10_tests: all passed\n";
    return 0;
}
