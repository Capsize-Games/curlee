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

static curlee::parser::Pred make_pred(
    curlee::source::Span span, PredNode node)
{
    curlee::parser::Pred p;
    p.span = span;
    p.node = std::move(node);
    return p;
}

static std::unique_ptr<curlee::parser::Expr>
make_expr_ptr(curlee::parser::Expr&& e)
{
    return std::make_unique<curlee::parser::Expr>(std::move(e));
}

static void check_checker_internal_cov_31()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Assignment inputs: matching values, struct-array
    // fields, element stores, and struct call arguments.
    const curlee::source::Span s{.start = 0, .end = 1};
    auto bad_name = [&](const char* id)
    {
        return make_expr(s, curlee::parser::NameExpr{
                                .name = id});
    };
    {
        // Assigning an untraceable struct value drops
        // the old tracked fields.
        v.lower_ctx_.struct_field_vars["s_gap"].insert_or_assign(
            "x", curlee::verification::StructFieldValue{
                     v.solver_.context().int_const(
                         "s_gap_x"),
                     curlee::types::TypeKind::Int});
        curlee::parser::AssignStmt a;
        a.name = "s_gap";
        curlee::parser::CallExpr call;
        call.callee = make_expr_ptr(
            bad_name("mk_struct_xyz"));
        a.value = make_expr(s, std::move(call));
        v.retrack_struct_assignment(a);
        if (!v.lower_ctx_.struct_field_vars["s_gap"].empty())
        {
            fail("expected untracked struct to clear");
        }
    }
}

static void check_checker_internal_cov_32()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    const curlee::source::Span s{.start = 0, .end = 1};
    auto int_lit = [&](const char* lex)
    {
        return make_expr(s, curlee::parser::IntExpr{
                                .lexeme = lex});
    };
    {
        curlee::verification::FunctionSig sig;
        sig.param_array_info = {
            curlee::verification::ArrayRefInfo{.is_mut = true},
            curlee::verification::ArrayRefInfo{.is_mut = true}};
        curlee::parser::CallExpr call;
        call.args.push_back(int_lit("1"));
        curlee::parser::RefArgExpr ref;
        ref.name = "noarr_xyz";
        ref.is_mut = true;
        call.args.push_back(make_expr(s, std::move(ref)));
        const auto before = v.diags_.size();
        v.forget_mut_ref_array_facts(call, sig);
        if (v.diags_.size() != before)
        {
            fail("expected no diagnostic for forget");
        }
    }
    {
        v.globals_["gw_xyz"] =
            curlee::verification::GlobalMeta{};
        curlee::parser::CallExpr call;
        call.callee = make_expr_ptr(int_lit("0"));
        std::unordered_set<std::string_view> out;
        v.collect_call_writes(call, out);
        if (out.count("gw_xyz") == 0)
        {
            fail("expected indirect call to keep all");
        }
    }
}

static void check_checker_internal_cov_33()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    const curlee::source::Span s{.start = 0, .end = 1};
    auto int_lit = [&](const char* lex)
    {
        return make_expr(s, curlee::parser::IntExpr{
                                .lexeme = lex});
    };
    // An unsafe block with a body contributes its
    // assignments and declarations.
    curlee::parser::Block inner;
    inner.span = s;
    curlee::parser::Stmt st;
    st.span = s;
    curlee::parser::AssignStmt a;
    a.name = "ux_gap";
    a.value = int_lit("1");
    st.node = std::move(a);
    inner.stmts.push_back(std::move(st));
    curlee::parser::UnsafeStmt u;
    u.body = std::make_unique<curlee::parser::Block>(
        std::move(inner));
    curlee::parser::Block outer;
        outer.span = s;
        curlee::parser::Stmt wrap;
        wrap.span = s;
        wrap.node = std::move(u);
        outer.stmts.push_back(std::move(wrap));
        std::unordered_set<std::string_view> assigned;
        v.collect_assigned_names(outer, assigned);
        if (assigned.count("ux_gap") == 0)
        {
            fail("expected unsafe body assignment");
        }
}

static void check_checker_internal_cov_33b()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    const curlee::source::Span s{.start = 0, .end = 1};
    auto int_lit = [&](const char* lex)
    {
        return make_expr(s, curlee::parser::IntExpr{
                                .lexeme = lex});
    };
    curlee::parser::Block inner_d;
    inner_d.span = s;
    curlee::parser::Stmt st_d;
    st_d.span = s;
    curlee::parser::LetStmt l;
    l.name = "uy_gap";
    l.type.span = s;
    l.type.name = "Int";
    l.value = int_lit("2");
    st_d.node = std::move(l);
    inner_d.stmts.push_back(std::move(st_d));
    curlee::parser::UnsafeStmt u_d;
    u_d.body = std::make_unique<
        curlee::parser::Block>(std::move(inner_d));
    curlee::parser::Block outer_d;
    outer_d.span = s;
    curlee::parser::Stmt wrap_d;
    wrap_d.span = s;
    wrap_d.node = std::move(u_d);
    outer_d.stmts.push_back(std::move(wrap_d));
    std::unordered_set<std::string_view> declared;
    V::collect_declared_names(outer_d, declared);
    if (declared.count("uy_gap") == 0)
    {
        fail("expected unsafe body declaration");
    }
}

static void check_checker_internal_cov_34()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Float joins: an unmodelled post with no
    // modelled pre carries nothing, while a
    // modelled pre with an unmodelled post drops
    // the carrier back to a float variable.
    std::unordered_map<std::string_view, z3::expr>
        empty_int;
    std::vector<std::unordered_map<
        std::string_view, z3::expr>>
        empty_posts;
        V::PathTerms terms(1);
        {
            std::unordered_map<std::string_view,
                               V::FloatState>
                pre_f{{"jx_gap", std::nullopt}};
            std::vector<std::unordered_map<
                std::string_view, V::FloatState>>
                post_f(1);
            post_f[0]["jx_gap"] = std::nullopt;
            v.join_name("jx_gap", empty_int, empty_int,
                        empty_posts, empty_posts,
                        empty_posts, pre_f, post_f,
                        terms);
            if (v.lower_ctx_.float_terms.count(
                    "jx_gap") != 0)
            {
                fail("expected no term for empty join");
            }
        }
        {
            std::unordered_map<std::string_view,
                               V::FloatState>
                pre_f{{"jy_gap",
                       v.fresh_float_term(
                           "jy_gap",
                           curlee::types::TypeKind::F64)}};
            std::vector<std::unordered_map<
                std::string_view, V::FloatState>>
                post_f(1);
            post_f[0]["jy_gap"] = std::nullopt;
            v.join_name("jy_gap", empty_int, empty_int,
                        empty_posts, empty_posts,
                        empty_posts, pre_f, post_f,
                        terms);
            if (v.lower_ctx_.float_terms.count(
                    "jy_gap") != 0 ||
                v.lower_ctx_.float_vars.count(
                    "jy_gap") == 0)
            {
                fail("expected float var after join");
            }
        }
}

static void check_checker_internal_cov_35()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    const curlee::source::Span s{.start = 0, .end = 1};
    {
        // A static invariant that cannot lower is
        // skipped at a loop break.
        curlee::parser::Pred p = make_pred(
            s, curlee::parser::PredName{.name = "ov_gap"});
        v.opaque_read_vars_.insert("ov_gap");
        V::LoopInvariant inv;
        inv.pred = &p;
        inv.of_static = "st_gap";
        std::vector<V::LoopInvariant> invs{inv};
        V::LoopFrame frame;
        frame.invariants = &invs;
        const auto before = v.diags_.size();
        v.keep_static_invariants_at_break(frame, s);
        if (v.diags_.size() == before)
        {
            fail("expected reject note for invariant");
        }
    }
}

int main()
{
    check_checker_internal_cov_31();
    check_checker_internal_cov_32();
    check_checker_internal_cov_33();
    check_checker_internal_cov_33b();
    check_checker_internal_cov_34();
    check_checker_internal_cov_35();
    std::cout << "verification_checker_internal_cov8_tests: all passed\n";
    return 0;
}
