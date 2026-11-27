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

static void check_checker_internal_cov_08()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Visitor fallthrough coverage: node kinds that can never carry
    // a float comparison, an opaque/global read, or a condition
    // fact still dispatch through their `std::visit` operator. Each
    // call below executes one zero-count operator instantiation
    // and asserts its documented fallthrough result.
    const curlee::source::Span s{.start = 0, .end = 1};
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
    expect_no_leaf_facts(
        curlee::parser::ScopedNameExpr{.lhs = "m", .rhs = "x"},
        "scoped name");
    {
        curlee::parser::MemberExpr mem;
        mem.base = make_expr_ptr(make_expr(
            s, curlee::parser::NameExpr{.name = "no_such_base_xyz"}));
        mem.member = "y";
        expect_no_leaf_facts(std::move(mem), "member access");
    }
    {
        curlee::parser::StructLiteralExpr lit;
        lit.type_name = "NoSuchStruct_xyz";
        expect_no_leaf_facts(std::move(lit), "struct literal");
    }
    {
        curlee::parser::CallExpr call;
        call.callee = make_expr_ptr(make_expr(
            s, curlee::parser::NameExpr{.name = "no_such_fn_xyz"}));
        expect_no_leaf_facts(std::move(call), "call");
    }
    {
        curlee::parser::IndexExpr idx;
        idx.base = make_expr_ptr(make_expr(
            s, curlee::parser::NameExpr{.name = "no_such_arr_xyz"}));
        idx.index = make_expr_ptr(
            make_expr(s, curlee::parser::IntExpr{.lexeme = "0"}));
        expect_no_leaf_facts(std::move(idx), "index");
    }
    {
        curlee::parser::AddrOfExpr addr_of;
        addr_of.target = make_expr_ptr(make_expr(
            s, curlee::parser::NameExpr{.name = "no_such_arr_xyz"}));
        expect_no_leaf_facts(std::move(addr_of), "addr_of");
    }
}

static void check_checker_internal_cov_09()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Visitor fallthrough coverage: node kinds that can never carry
    // a float comparison, an opaque/global read, or a condition
    // fact still dispatch through their `std::visit` operator. Each
    // call below executes one zero-count operator instantiation
    // and asserts its documented fallthrough result.
    const curlee::source::Span s{.start = 0, .end = 1};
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
    expect_no_leaf_facts(
        curlee::parser::PhysExpr{.element_kind = "U32",
                                 .lexeme = "0x1000"},
        "phys literal");
    {
        curlee::parser::PhysReadExpr read;
        read.base = make_expr_ptr(make_expr(
            s, curlee::parser::NameExpr{.name = "no_such_phys_xyz"}));
        expect_no_leaf_facts(std::move(read), "phys read");
    }
    {
        curlee::parser::PhysWriteExpr write;
        write.base = make_expr_ptr(make_expr(
            s, curlee::parser::NameExpr{.name = "no_such_phys_xyz"}));
        write.value = make_expr_ptr(
            make_expr(s, curlee::parser::IntExpr{.lexeme = "1"}));
        expect_no_leaf_facts(std::move(write), "phys write");
    }
    expect_no_leaf_facts(
        curlee::parser::PortIOExpr{
            .op = "port_inb",
            .port = make_expr_ptr(make_expr(
                s, curlee::parser::IntExpr{.lexeme = "0x60"}))},
        "port read");
    expect_no_leaf_facts(
        curlee::parser::RuntimePhysReadExpr{
            .op = "phys_read_u8",
            .addr = make_expr_ptr(make_expr(
                s, curlee::parser::IntExpr{.lexeme = "0"}))},
        "runtime phys read");
}

static void check_checker_internal_cov_10()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Visitor fallthrough coverage: node kinds that can never carry
    // a float comparison, an opaque/global read, or a condition
    // fact still dispatch through their `std::visit` operator. Each
    // call below executes one zero-count operator instantiation
    // and asserts its documented fallthrough result.
    const curlee::source::Span s{.start = 0, .end = 1};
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
    auto visit_none = [&](const curlee::parser::Expr&) {};
    auto expect_structural_unhandled =
        [&](auto node, const std::string& what)
    {
        const auto e = make_expr(s, std::move(node));
        if (v.for_each_structural_expr_child(e, visit_none))
        {
            fail("expected unhandled structural walk in " + what);
        }
    };
    expect_no_leaf_facts(
        curlee::parser::RuntimePhysWriteExpr{
            .op = "phys_write_u8",
            .addr = make_expr_ptr(make_expr(
                s, curlee::parser::IntExpr{.lexeme = "0"})),
            .value = make_expr_ptr(make_expr(
                s, curlee::parser::IntExpr{.lexeme = "0"}))},
        "runtime phys write");
    expect_no_leaf_facts(
        curlee::parser::RefArgExpr{.name = "q", .is_mut = true},
        "ref argument");
    expect_no_leaf_facts(curlee::parser::ArrayLiteralExpr{},
                         "array literal");
    // A `false` literal lowers to an exact Bool fact triple.
    {
        const auto e = make_expr(
            s, curlee::parser::BoolExpr{.value = false});
        std::optional<curlee::verification::BranchFacts> out;
        if (!v.lower_condition_facts(e, out) || !out.has_value())
        {
            fail("expected leaf condition facts for false");
        }
    }
    expect_structural_unhandled(curlee::parser::AddrOfExpr{},
                                "addr_of");
    expect_structural_unhandled(curlee::parser::IndexExpr{},
                                "index");
    // Handled structural kinds reach visit_expr_if_set for this
    // function's visit lambda (r11: its instantiation was uncovered
    // because every call above was an unhandled kind).
    {
        curlee::parser::ArrayLiteralExpr arr;
        arr.value = make_expr_ptr(
            make_expr(s, curlee::parser::IntExpr{.lexeme = "1"}));
        const auto e = make_expr(s, std::move(arr));
        if (!v.for_each_structural_expr_child(e, visit_none))
        {
            fail("expected handled structural array literal");
        }
    }
    {
        curlee::parser::StructLiteralExpr lit;
        curlee::parser::StructLiteralExprField field;
        field.name = "x";
        field.value = make_expr_ptr(
            make_expr(s, curlee::parser::IntExpr{.lexeme = "1"}));
        lit.fields.push_back(std::move(field));
        const auto e = make_expr(s, std::move(lit));
        if (!v.for_each_structural_expr_child(e, visit_none))
        {
            fail("expected handled structural struct literal");
        }
    }
}

static void check_checker_internal_cov_11()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Visitor fallthrough coverage: node kinds that can never carry
    // a float comparison, an opaque/global read, or a condition
    // fact still dispatch through their `std::visit` operator. Each
    // call below executes one zero-count operator instantiation
    // and asserts its documented fallthrough result.
    const curlee::source::Span s{.start = 0, .end = 1};
    auto visit_none = [&](const curlee::parser::Expr&) {};
    auto expect_structural_unhandled =
        [&](auto node, const std::string& what)
    {
        const auto e = make_expr(s, std::move(node));
        if (v.for_each_structural_expr_child(e, visit_none))
        {
            fail("expected unhandled structural walk in " + what);
        }
    };
    auto expect_builtin_unhandled =
        [&](auto node, const std::string& what)
    {
        const auto e = make_expr(s, std::move(node));
        if (v.for_each_builtin_expr_child(e, visit_none))
        {
            fail("expected unhandled builtin walk in " + what);
        }
    };
    expect_structural_unhandled(curlee::parser::MemberExpr{},
                                "member");
    expect_structural_unhandled(curlee::parser::PhysExpr{},
                                "phys literal");
    expect_structural_unhandled(curlee::parser::PhysWriteExpr{},
                                "phys write");
    expect_structural_unhandled(
        curlee::parser::RuntimePhysWriteExpr{},
        "runtime phys write");
    expect_builtin_unhandled(curlee::parser::AddrOfExpr{},
                             "addr_of");
    expect_builtin_unhandled(curlee::parser::ArrayLiteralExpr{},
                             "array literal");
    expect_builtin_unhandled(curlee::parser::BinaryExpr{},
                             "binary");
    expect_builtin_unhandled(curlee::parser::GroupExpr{}, "group");
    expect_builtin_unhandled(curlee::parser::IndexExpr{}, "index");
    expect_builtin_unhandled(curlee::parser::MemberExpr{},
                             "member");
    expect_builtin_unhandled(curlee::parser::PhysExpr{},
                             "phys literal");
    expect_builtin_unhandled(curlee::parser::StructLiteralExpr{},
                             "struct literal");
    expect_builtin_unhandled(curlee::parser::UnaryExpr{}, "unary");
    // Handled builtin kinds reach visit_expr_if_set for this
    // function's visit lambda (r11: its instantiation was uncovered
    // because every call above was an unhandled kind).
    {
        curlee::parser::PhysReadExpr read;
        read.base = make_expr_ptr(
            make_expr(s, curlee::parser::NameExpr{.name = "p"}));
        const auto e = make_expr(s, std::move(read));
        if (!v.for_each_builtin_expr_child(e, visit_none))
        {
            fail("expected handled builtin phys read");
        }
    }
    {
        curlee::parser::PhysWriteExpr write;
        write.base = make_expr_ptr(
            make_expr(s, curlee::parser::NameExpr{.name = "p"}));
        write.value = make_expr_ptr(
            make_expr(s, curlee::parser::IntExpr{.lexeme = "1"}));
        const auto e = make_expr(s, std::move(write));
        if (!v.for_each_builtin_expr_child(e, visit_none))
        {
            fail("expected handled builtin phys write");
        }
    }
}

int main()
{
    check_checker_internal_cov_08();
    check_checker_internal_cov_09();
    check_checker_internal_cov_10();
    check_checker_internal_cov_11();
    std::cout << "verification_checker_internal_cov3_tests: all passed\n";
    return 0;
}
