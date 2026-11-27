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

static void check_checker_internal_cov_00()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    const curlee::source::Span s{.start = 0, .end = 1};
    auto fl = make_expr(s, curlee::parser::FloatExpr{.lexeme = "1.5"});
    auto r = v.lower_expr(fl);
    if (!std::holds_alternative<curlee::verification::ExprValue>(r))
    {
        fail("expected lower_expr(1.5) to succeed");
    }
    const auto& val = std::get<curlee::verification::ExprValue>(r);
    if (val.kind != curlee::types::TypeKind::F64 ||
        !val.fterm.has_value())
    {
        fail("lower_expr(1.5) did not produce an F64 term");
    }
}

static void check_checker_internal_cov_01()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // lower_expr on a member access with no base fails closed. The
    // parser always builds MemberExpr with a base, so this pins the
    // foreign-AST guard directly.
    const curlee::source::Span s{.start = 0, .end = 1};
    auto e = make_expr(
        s, curlee::parser::MemberExpr{.base = nullptr, .member = "x"});
    auto r = v.lower_expr(e);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(r))
    {
        fail("expected lower_expr(null-base member) to error");
    }
    if (std::get<curlee::diag::Diagnostic>(r).message.find(
            "invalid member access") == std::string::npos)
    {
        fail("null-base member wrong diagnostic");
    }
}

static void check_checker_internal_cov_02()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // lower_expr on an array literal fails closed: literals only
    // lower through the let handlers, never as a bare value.
    const curlee::source::Span s{.start = 0, .end = 1};
    curlee::parser::ArrayLiteralExpr lit;
    lit.is_list = true;
    lit.list_elements.push_back(
        make_expr(s, curlee::parser::IntExpr{.lexeme = "1"}));
    auto e = make_expr(s, std::move(lit));
    auto r = v.lower_expr(e);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(r))
    {
        fail("expected lower_expr(array literal) to error");
    }
    if (std::get<curlee::diag::Diagnostic>(r).message.find(
            "array literals are only supported") == std::string::npos)
    {
        fail("array literal wrong diagnostic");
    }
}

static void check_checker_internal_cov_03()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // check_float_return_ensures fails closed when the returned
    // float value has no (r, e) carrier. Every float-kind
    // lower_expr success attaches one, so only a directly built
    // value reaches this arm.
    const curlee::source::Span s{.start = 0, .end = 1};
    curlee::parser::ReturnStmt rs;
    rs.value = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"});
    curlee::verification::ExprValue fv{
        v.solver_.context().int_val(1), curlee::types::TypeKind::F32,
        false, std::nullopt, std::nullopt};
    curlee::parser::Function fn;
    const auto before = v.diags_.size();
    v.check_float_return_ensures(rs, fv, fn, s);
    if (v.diags_.size() != before + 1)
    {
        fail("expected one diagnostic for carrier-less float");
    }
    if (v.diags_.back().message.find(
            "cannot model this floating-point return value") ==
        std::string::npos)
    {
        fail("carrier-less float return wrong diagnostic");
    }
}

static void check_checker_internal_cov_04()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // try_int_val lowers well-formed decimals and fails cleanly on
    // malformed ones instead of letting Z3 throw (issue #276).
    auto ok = v.try_int_val("42");
    if (!ok.has_value())
    {
        fail("expected try_int_val(42) to succeed");
    }
    auto bad = v.try_int_val("4a2");
    if (bad.has_value())
    {
        fail("expected try_int_val(4a2) to fail");
    }
}

static void check_checker_internal_cov_05()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // lower_expr on a reference argument fails closed: `&`/`&mut`
    // only lower as call arguments, never as a bare value.
    const curlee::source::Span s{.start = 0, .end = 1};
    auto e = make_expr(
        s, curlee::parser::RefArgExpr{.name = "q", .is_mut = true});
    auto r = v.lower_expr(e);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(r))
    {
        fail("expected lower_expr(ref argument) to error");
    }
    if (std::get<curlee::diag::Diagnostic>(r).message.find(
            "unsupported expression in verification") ==
        std::string::npos)
    {
        fail("ref argument wrong diagnostic");
    }
}

static void check_checker_internal_cov_06()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Visitor fallthrough coverage: node kinds that can never carry
    // a float comparison, an opaque/global read, or a condition
    // fact still dispatch through their `std::visit` operator. Each
    // call below executes one zero-count operator instantiation
    // and asserts its documented fallthrough result.
    const curlee::source::Span s{.start = 0, .end = 1};
    auto expect_no_float_cmp = [&](auto node,
                                   const std::string& what)
    {
        const auto e = make_expr(s, std::move(node));
        if (v.expr_has_float_comparison(e))
        {
            fail("expected no float comparison in " + what);
        }
    };
    auto expect_no_global = [&](auto node, const std::string& what)
    {
        const auto e = make_expr(s, std::move(node));
        if (v.expr_is_global_read(e))
        {
            fail("expected no global read in " + what);
        }
    };
    expect_no_float_cmp(curlee::parser::AddrOfExpr{}, "addr_of");
    expect_no_float_cmp(curlee::parser::ArrayLiteralExpr{},
                        "array literal");
    expect_no_float_cmp(curlee::parser::FloatExpr{.lexeme = "0.0"},
                        "float literal");
    expect_no_float_cmp(curlee::parser::PhysExpr{.element_kind = "U32",
                                                 .lexeme = "0x1000"},
                        "phys literal");
    expect_no_float_cmp(curlee::parser::PhysReadExpr{}, "phys read");
    expect_no_float_cmp(curlee::parser::PhysWriteExpr{},
                        "phys write");
    expect_no_float_cmp(curlee::parser::RefArgExpr{.name = "q"},
                        "ref argument");
    expect_no_float_cmp(curlee::parser::RuntimePhysReadExpr{},
                        "runtime phys read");
    expect_no_float_cmp(curlee::parser::RuntimePhysWriteExpr{},
                        "runtime phys write");
    expect_no_float_cmp(curlee::parser::ScopedNameExpr{.lhs = "m",
                                                       .rhs = "x"},
                        "scoped name");
    expect_no_float_cmp(curlee::parser::StructLiteralExpr{},
                        "struct literal");
    expect_no_global(curlee::parser::AddrOfExpr{}, "addr_of");
    expect_no_global(curlee::parser::PhysExpr{}, "phys literal");
    expect_no_global(curlee::parser::PhysWriteExpr{}, "phys write");
    expect_no_global(curlee::parser::RuntimePhysReadExpr{},
                     "runtime phys read");
    expect_no_global(curlee::parser::RuntimePhysWriteExpr{},
                     "runtime phys write");
}

static void check_checker_internal_cov_07()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Visitor fallthrough coverage: node kinds that can never carry
    // a float comparison, an opaque/global read, or a condition
    // fact still dispatch through their `std::visit` operator. Each
    // call below executes one zero-count operator instantiation
    // and asserts its documented fallthrough result.
    const curlee::source::Span s{.start = 0, .end = 1};
    auto expect_no_global = [&](auto node, const std::string& what)
    {
        const auto e = make_expr(s, std::move(node));
        if (v.expr_is_global_read(e))
        {
            fail("expected no global read in " + what);
        }
    };
    auto expect_not_opaque = [&](auto node, const std::string& what)
    {
        const auto e = make_expr(s, std::move(node));
        if (v.expr_is_opaque_read(e) ||
            v.expr_is_port_opaque_read(e))
        {
            fail("expected no opaque read in " + what);
        }
    };
    auto expect_no_leaf_facts = [&](auto node,
                                    const std::string& what)
    {
        const auto e = make_expr(s, std::move(node));
        std::optional<curlee::verification::BranchFacts> out;
        if (v.lower_condition_facts(e, out) || out.has_value())
        {
            fail("expected no leaf condition facts in " + what);
        }
    };
    expect_no_global(curlee::parser::StringExpr{.lexeme = "\"xy\""},
                     "string literal");
    expect_not_opaque(curlee::parser::PhysExpr{}, "phys literal");
    expect_not_opaque(curlee::parser::PhysWriteExpr{},
                     "phys write");
    expect_not_opaque(curlee::parser::RuntimePhysWriteExpr{},
                      "runtime phys write");
    expect_not_opaque(curlee::parser::StringExpr{.lexeme = "\"xy\""},
                      "string literal");
    expect_no_leaf_facts(
        curlee::parser::IntExpr{.lexeme = "0"}, "int literal");
    expect_no_leaf_facts(
        curlee::parser::FloatExpr{.lexeme = "0.0"}, "float literal");
    expect_no_leaf_facts(
        curlee::parser::NameExpr{.name = "no_such_leaf_xyz"},
        "unknown name");
    expect_no_leaf_facts(
        curlee::parser::StringExpr{.lexeme = "\"xy\""},
        "string literal");
}

int main()
{
    check_checker_internal_cov_00();
    check_checker_internal_cov_01();
    check_checker_internal_cov_02();
    check_checker_internal_cov_03();
    check_checker_internal_cov_04();
    check_checker_internal_cov_05();
    check_checker_internal_cov_06();
    check_checker_internal_cov_07();
    std::cout << "verification_checker_internal_cov2_tests: all passed\n";
    return 0;
}
