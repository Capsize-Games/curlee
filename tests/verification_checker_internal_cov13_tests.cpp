// SPDX-License-Identifier: Apache-2.0

#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/lexer/token.h>
#include <curlee/parser/ast.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type.h>
#include <curlee/verification/checker.h>
#include <curlee/verification/predicate_lowering.h>
#include "../src/verification/total_expr_totality.h"
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

#include <fstream>
#include <sstream>
#define private public
#include "../src/verification/checker.cpp"
#undef private

using ExprNode = decltype(curlee::parser::Expr::node);
using PredNode = decltype(curlee::parser::Pred::node);

static curlee::parser::Expr make_expr(curlee::source::Span span,
                                      ExprNode node)
{
    curlee::parser::Expr e;
    e.span = span;
    e.node = std::move(node);
    return e;
}

static std::unique_ptr<curlee::parser::Expr>
make_expr_ptr(curlee::parser::Expr&& e)
{
    return std::make_unique<curlee::parser::Expr>(std::move(e));
}

static void check_checker_internal_cov_53()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Null-child guards fail closed with a diagnostic (defense in
    // depth: the parser always fills these children or rejects the
    // program, so no surface test reaches them).
    const curlee::source::Span s{.start = 0, .end = 1};
    {
        auto e = make_expr(
            s, curlee::parser::PhysReadExpr{.base = nullptr});
        const auto r = v.lower_expr(e);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r) ||
            std::get<curlee::diag::Diagnostic>(r).message.find(
                "missing Phys base in read()") == std::string::npos)
        {
            fail("expected null Phys base to fail closed");
        }
    }
    {
        curlee::parser::PhysWriteExpr w;
        w.base = nullptr;
        auto e = make_expr(s, std::move(w));
        const auto r = v.lower_expr(e);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r) ||
            std::get<curlee::diag::Diagnostic>(r).message.find(
                "missing Phys base or value") == std::string::npos)
        {
            fail("expected null Phys base/value to fail closed");
        }
    }
    {
        auto e = make_expr(
            s,
            curlee::parser::PortIOExpr{.op = "port_inb", .port = nullptr});
        const auto r = v.lower_expr(e);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r) ||
            std::get<curlee::diag::Diagnostic>(r).message.find(
                "missing port I/O address") == std::string::npos)
        {
            fail("expected null port to fail closed");
        }
    }
}

static void check_checker_internal_cov_54()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Null-child guards fail closed with a diagnostic (defense in
    // depth: the parser always fills these children or rejects the
    // program, so no surface test reaches them).
    const curlee::source::Span s{.start = 0, .end = 1};
    {
        auto port = make_expr_ptr(
            make_expr(s, curlee::parser::IntExpr{.lexeme = "0x3F8"}));
        auto e = make_expr(
            s,
            curlee::parser::PortIOExpr{.op = "port_outb",
                                       .port = std::move(port)});
        const auto r = v.lower_expr(e);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r) ||
            std::get<curlee::diag::Diagnostic>(r).message.find(
                "missing port I/O write value") == std::string::npos)
        {
            fail("expected null port value to fail closed");
        }
    }
    {
        auto e = make_expr(s, curlee::parser::RuntimePhysReadExpr{
                                  .op = "phys_read_u8", .addr = nullptr});
        const auto r = v.lower_expr(e);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r) ||
            std::get<curlee::diag::Diagnostic>(r).message.find(
                "missing runtime phys read address") == std::string::npos)
        {
            fail("expected null runtime phys address to fail closed");
        }
    }
    {
        auto e = make_expr(s, curlee::parser::RuntimePhysWriteExpr{
                                  .op = "phys_write_u8", .addr = nullptr});
        const auto r = v.lower_expr(e);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r) ||
            std::get<curlee::diag::Diagnostic>(r).message.find(
                "missing runtime phys write address") == std::string::npos)
        {
            fail("expected null runtime phys address to fail closed");
        }
    }
}

static void check_checker_internal_cov_55()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Null-child guards fail closed with a diagnostic (defense in
    // depth: the parser always fills these children or rejects the
    // program, so no surface test reaches them).
    const curlee::source::Span s{.start = 0, .end = 1};
    {
        auto e = make_expr(
            s, curlee::parser::AddrOfExpr{.target = nullptr});
        const auto r = v.lower_expr(e);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r) ||
            std::get<curlee::diag::Diagnostic>(r).message.find(
                "missing addr_of target") == std::string::npos)
        {
            fail("expected null addr_of target to fail closed");
        }
    }
    {
        auto e = make_expr(s, curlee::parser::IntExpr{.lexeme = "abc"});
        const auto r = v.lower_expr(e);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r) ||
            std::get<curlee::diag::Diagnostic>(r).message.find(
                "invalid integer literal") == std::string::npos)
        {
            fail("expected bad integer lexeme to fail closed");
        }
    }
    {
        const auto fields =
            v.fresh_struct_array_field_symbols("a", "Missing", 0);
        if (!fields.empty())
        {
            fail("expected undeclared struct array to yield no fields");
        }
    }
    {
        // Bad/zero array lengths and unknown scalar types never
        // survive the type checker, so collect_globals skips them.
        curlee::parser::Program p;
        curlee::parser::StaticVarDecl zero_len;
        zero_len.name = "zero";
        zero_len.type.name = "Int";
        zero_len.type.array_len = "0";
        p.statics.push_back(std::move(zero_len));
        curlee::parser::StaticVarDecl unknown;
        unknown.name = "mystery";
        unknown.type.name = "Nope";
        p.statics.push_back(std::move(unknown));
        v.collect_globals(p);
        if (v.globals_.contains("zero") || v.globals_.contains("mystery"))
        {
            fail("expected bad globals to be skipped");
        }
    }
}

int main()
{
    check_checker_internal_cov_53();
    check_checker_internal_cov_54();
    check_checker_internal_cov_55();
    std::cout << "verification_checker_internal_cov13_tests: all passed\n";
    return 0;
}
