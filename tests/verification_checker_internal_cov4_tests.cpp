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
using V = curlee::verification::Verifier;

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

static void check_checker_internal_cov_12()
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
    auto expect_call_unhandled = [&](auto node,
                                     const std::string& what)
    {
        const auto e = make_expr(s, std::move(node));
        if (v.for_each_structural_call_child(e, visit_none))
        {
            fail("expected unhandled call walk in " + what);
        }
    };
    auto expect_builtin_call_unhandled =
        [&](auto node, const std::string& what)
    {
        const auto e = make_expr(s, std::move(node));
        if (v.for_each_builtin_call_child(e, visit_none))
        {
            fail("expected unhandled builtin call in " + what);
        }
    };
    expect_call_unhandled(curlee::parser::CallExpr{}, "call");
    expect_call_unhandled(curlee::parser::GroupExpr{}, "group");
    expect_builtin_call_unhandled(curlee::parser::ArrayLiteralExpr{},
                                  "array literal");
    expect_builtin_call_unhandled(curlee::parser::BinaryExpr{},
                                   "binary");
    expect_builtin_call_unhandled(curlee::parser::CallExpr{},
                                  "call");
    expect_builtin_call_unhandled(curlee::parser::GroupExpr{},
                                  "group");
    expect_builtin_call_unhandled(curlee::parser::IndexExpr{},
                                  "index");
    expect_builtin_call_unhandled(curlee::parser::MemberExpr{},
                                  "member");
    expect_builtin_call_unhandled(curlee::parser::UnaryExpr{},
                                  "unary");
    // An empty array literal is structural with no children.
    {
        const auto e = make_expr(
            s, curlee::parser::ArrayLiteralExpr{});
        if (!v.for_each_structural_expr_child(e, visit_none))
        {
            fail("expected empty array literal to be structural");
        }
    }
}

static void check_checker_internal_cov_13()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Visitor fallthrough coverage: node kinds that can never carry
    // a float comparison, an opaque/global read, or a condition
    // fact still dispatch through their `std::visit` operator. Each
    // call below executes one zero-count operator instantiation
    // and asserts its documented fallthrough result.
    const curlee::source::Span s{.start = 0, .end = 1};
    // `unsafe` collection with no body collects nothing.
    {
        curlee::parser::Stmt unsafe_stmt;
        unsafe_stmt.span = s;
        unsafe_stmt.node = curlee::parser::UnsafeStmt{};
        curlee::parser::Block blk;
        blk.span = s;
        blk.stmts.push_back(std::move(unsafe_stmt));
        std::unordered_set<std::string_view> assigned;
        v.collect_assigned_names(blk, assigned);
        if (!assigned.empty())
        {
            fail("expected no assigned names in empty unsafe");
        }
        std::unordered_set<std::string_view> declared;
        curlee::verification::Verifier::collect_declared_names(
            blk, declared);
        if (!declared.empty())
        {
            fail("expected no declared names in empty unsafe");
        }
        std::unordered_set<std::string_view> mut_refs;
        v.collect_stmt_mut_refs(blk.stmts.front(), mut_refs);
        if (!mut_refs.empty())
        {
            fail("expected no mut refs in empty unsafe");
        }
    }
}

static void check_checker_internal_cov_14()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // A bool-typed branch join mints one fresh join symbol tied to
    // each path's value (covers the Bool fresh-symbol lambda).
    {
        auto& ctx = v.solver_.context();
        std::unordered_map<std::string_view, z3::expr> pre_bool;
        pre_bool.emplace("m", ctx.bool_val(false));
        std::vector<std::unordered_map<std::string_view, z3::expr>>
            post_bool(2);
        post_bool[0].emplace("m", ctx.bool_val(true));
        std::unordered_map<std::string_view, z3::expr> empty_int;
        std::vector<std::unordered_map<std::string_view, z3::expr>>
            empty_posts;
        std::unordered_map<std::string_view, V::FloatState> pre_f;
        std::vector<
            std::unordered_map<std::string_view, V::FloatState>>
            post_f;
        V::PathTerms terms(2);
        v.join_name("m", empty_int, pre_bool, empty_posts, post_bool,
                    empty_posts, pre_f, post_f, terms);
        if (terms[0].empty() || terms[1].empty())
        {
            fail("expected bool join to record per-path equalities");
        }
    }
}

static void check_checker_internal_cov_15()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Obligation-walker child visits: feed aggregate and
    // builtin node kinds through walk_expr_for_obligations
    // so each reachable for_each operator instantiation
    // executes. IndexExpr/MemberExpr are intercepted
    // before the child walkers and stay uncovered by design.
    const curlee::source::Span s{.start = 0, .end = 1};
    auto int_lit = [&](const char* lex)
    {
        return make_expr(s, curlee::parser::IntExpr{
                                .lexeme = lex});
    };
    auto name_ref = [&](const char* id)
    {
        return make_expr(s, curlee::parser::NameExpr{
                                .name = id});
    };
    {
        curlee::parser::ArrayLiteralExpr arr;
        arr.list_elements.push_back(int_lit("1"));
        arr.list_elements.push_back(name_ref("w1"));
        const auto e = make_expr(s, std::move(arr));
        v.walk_expr_for_obligations(e);
    }
    {
        curlee::parser::PhysWriteExpr write;
        write.base = make_expr_ptr(name_ref("wb"));
        write.value = make_expr_ptr(int_lit("1"));
        const auto e = make_expr(s, std::move(write));
        v.walk_expr_for_obligations(e);
    }
    {
        curlee::parser::RuntimePhysWriteExpr write;
        write.op = "phys_write_u8";
        write.addr = make_expr_ptr(int_lit("0"));
        write.value = make_expr_ptr(int_lit("0"));
        const auto e = make_expr(s, std::move(write));
        v.walk_expr_for_obligations(e);
    }
    {
        const auto e = make_expr(
            s, curlee::parser::PhysExpr{.element_kind = "U32",
                                        .lexeme = "0x1000"});
        v.walk_expr_for_obligations(e);
    }
    {
        curlee::parser::AddrOfExpr addr_of;
        addr_of.target = make_expr_ptr(name_ref("ab"));
        const auto e = make_expr(s, std::move(addr_of));
        v.walk_expr_for_obligations(e);
    }
}

static void check_checker_internal_cov_16()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Obligation-walker child visits: feed aggregate and
    // builtin node kinds through walk_expr_for_obligations
    // so each reachable for_each operator instantiation
    // executes. IndexExpr/MemberExpr are intercepted
    // before the child walkers and stay uncovered by design.
    const curlee::source::Span s{.start = 0, .end = 1};
    auto int_lit = [&](const char* lex)
    {
        return make_expr(s, curlee::parser::IntExpr{
                                .lexeme = lex});
    };
    auto name_ref = [&](const char* id)
    {
        return make_expr(s, curlee::parser::NameExpr{
                                .name = id});
    };
    {
        // A member with no base returns without walking.
        const auto e = make_expr(
            s, curlee::parser::MemberExpr{});
        const std::size_t before = v.diags_.size();
        v.walk_expr_for_obligations(e);
        if (v.diags_.size() != before)
        {
            fail("expected no diagnostic for null member");
        }
    }
    {
        // A member over an untracked array is not a
        // struct-array member: the walker falls through
        // to the base.
        curlee::parser::IndexExpr idx;
        idx.base = make_expr_ptr(name_ref("arr1"));
        idx.index = make_expr_ptr(int_lit("0"));
        curlee::parser::MemberExpr mem;
        mem.base = make_expr_ptr(make_expr(
            s, std::move(idx)));
        mem.member = "x";
        const auto e = make_expr(s, std::move(mem));
        v.walk_expr_for_obligations(e);
    }
    {
        // An index over an unknown array reports its
        // lowering diagnostic through the walker.
        curlee::parser::IndexExpr idx;
        idx.base = make_expr_ptr(
            name_ref("missing_arr_xyz"));
        idx.index = make_expr_ptr(int_lit("0"));
        const auto e = make_expr(s, std::move(idx));
        const std::size_t before = v.diags_.size();
        v.walk_expr_for_obligations(e);
        if (v.diags_.size() != before + 1)
        {
            fail("expected one diagnostic for bad walk");
        }
    }
}

int main()
{
    check_checker_internal_cov_12();
    check_checker_internal_cov_13();
    check_checker_internal_cov_14();
    check_checker_internal_cov_15();
    check_checker_internal_cov_16();
    std::cout << "verification_checker_internal_cov4_tests: all passed\n";
    return 0;
}
