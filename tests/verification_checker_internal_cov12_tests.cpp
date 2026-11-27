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

using curlee::lexer::TokenKind;

using V = curlee::verification::Verifier;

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

static void check_checker_internal_cov_49()
{
    const curlee::source::Span s{.start = 0, .end = 1};
    auto force_unknown = [](V& target)
    {
        z3::params p(target.solver_.context());
        p.set("rlimit", static_cast<unsigned>(1));
        target.solver_.solver_.set(p);
    };
    auto heavy_goal = [](V& target)
    {
        auto& ctx = target.solver_.context();
        z3::expr goal = ctx.bool_val(true);
        for (int i = 0; i < 200; ++i)
        {
            const std::string name =
                "gap_n" + std::to_string(i);
            z3::expr xi = ctx.int_const(name.c_str());
            goal = goal && ((xi * xi) == (i + 1));
        }
        return goal;
    };
    auto expect_diag = [&](V& target,
                           const std::string& what,
                           const std::string& needle)
    {
        if (target.diags_.empty())
        {
            fail("expected diagnostic for " + what);
        }
        if (target.diags_.back().message.find(needle) ==
            std::string::npos)
        {
            fail("wrong diagnostic for " + what + ": " +
                 target.diags_.back().message);
        }
    };
    // check_obligation under exhaustion appends the
    // Unknown suffix to the caller's message.
    {
        curlee::types::TypeInfo ti_gap;
        V vx(ti_gap);
        force_unknown(vx);
        curlee::verification::LoweringContext ctx(
            vx.solver_.context());
        ctx.int_vars.emplace(
            "x_gap",
            vx.solver_.context().int_const("x_gap"));
        auto pred = make_pred(
            s, curlee::parser::PredName{.name = "x_gap"});
        vx.check_obligation(pred, ctx,
                            ctx.int_vars.at("x_gap") > 0,
                            s, {heavy_goal(vx)},
                            "gap obligation failed");
        expect_diag(vx, "unknown obligation",
                    "gap obligation failed "
                    "(solver returned unknown)");
    }
}

static void check_checker_internal_cov_50()
{
    const curlee::source::Span s{.start = 0, .end = 1};
    auto heavy_goal = [](V& target)
    {
        auto& ctx = target.solver_.context();
        z3::expr goal = ctx.bool_val(true);
        for (int i = 0; i < 200; ++i)
        {
            const std::string name =
                "gap_n" + std::to_string(i);
            z3::expr xi = ctx.int_const(name.c_str());
            goal = goal && ((xi * xi) == (i + 1));
        }
        return goal;
    };
    auto expect_diag = [&](V& target,
                           const std::string& what,
                           const std::string& needle)
    {
        if (target.diags_.empty())
        {
            fail("expected diagnostic for " + what);
        }
        if (target.diags_.back().message.find(needle) ==
            std::string::npos)
        {
            fail("wrong diagnostic for " + what + ": " +
                 target.diags_.back().message);
        }
    };
    // check_fuel_obligation under exhaustion reports the
    // fuel-specific Unknown diagnostic. The bound names a
    // parameter (not a constant) so the final query is not
    // constant-folded to unsat before the resource budget
    // matters.
    {
        curlee::types::TypeInfo ti_gap;
        V vx(ti_gap);
        z3::params fuel_params(vx.solver_.context());
        fuel_params.set("rlimit", static_cast<unsigned>(1));
        vx.solver_.solver_.set(fuel_params);
        vx.facts_.push_back(heavy_goal(vx));
        curlee::parser::Function f;
        f.span = s;
        f.name = "fuel_unknown_gap";
        curlee::parser::Function::Param p;
        p.span = s;
        p.name = "n_gap";
        p.type.span = s;
        p.type.name = "Int";
        f.params.push_back(std::move(p));
        f.fuel_bound = make_pred(
            s, curlee::parser::PredName{.name = "n_gap"});
        f.body.span = s;
        curlee::verification::FunctionSig sig;
        sig.params = {curlee::types::TypeKind::Int};
        vx.check_fuel_obligation(f, sig);
        expect_diag(
            vx, "unknown fuel obligation",
            "fuel bound could not be checked "
            "(solver returned unknown)");
    }
}

static void check_checker_internal_cov_51()
{
    const curlee::source::Span s{.start = 0, .end = 1};
    // havoc_written_statics with a non-plain callee (a grouped
    // name is neither a NameExpr nor a MemberExpr, like a
    // module-qualified call) havocs every tracked global: the
    // static array is rebound to a fresh symbol.
    {
        curlee::types::TypeInfo ti_gap;
        V vx(ti_gap);
        curlee::verification::ArrayMeta meta;
        meta.elem_kind = curlee::types::TypeKind::Int;
        meta.len = 4;
        meta.binding_id = 7;
        meta.global = true;
        vx.array_meta_.emplace("hg_gap", meta);
        curlee::verification::GlobalMeta gmeta;
        gmeta.kind = curlee::types::TypeKind::Array;
        gmeta.elem_kind = curlee::types::TypeKind::Int;
        gmeta.array_len = 4;
        vx.globals_.emplace("hg_gap", gmeta);
        curlee::parser::GroupExpr grp;
        grp.inner = make_expr_ptr(make_expr(
            s, curlee::parser::NameExpr{.name = "f_gap"}));
        curlee::parser::CallExpr call;
        call.callee = make_expr_ptr(
            make_expr(s, std::move(grp)));
        vx.havoc_written_statics(call);
        if (!vx.lower_ctx_.array_vars.contains("hg_gap"))
        {
            fail("expected fallback havoc to rebind the global");
        }
    }
    // lower_expr: symbolic Int `!=` lowers through the
    // BangEqual arm.
    {
        curlee::types::TypeInfo ti_gap;
        V vx(ti_gap);
        vx.declare_var("ne_a", curlee::types::TypeKind::Int);
        vx.declare_var("ne_b", curlee::types::TypeKind::Int);
        auto e_ne = make_expr(
            s,
            curlee::parser::BinaryExpr{
                .op = TokenKind::BangEqual,
                .lhs = make_expr_ptr(make_expr(
                    s, curlee::parser::NameExpr{.name = "ne_a"})),
                .rhs = make_expr_ptr(make_expr(
                    s, curlee::parser::NameExpr{.name = "ne_b"}))});
        if (!std::holds_alternative<curlee::verification::ExprValue>(
                vx.lower_expr(e_ne)))
        {
            fail("expected lower_expr(ne_a != ne_b) to succeed");
        }
    }
}

static void check_checker_internal_cov_52()
{
    // fresh_cond_exit_state skips a float name shadowed by an
    // inner `let`, but keeps an unshadowed float name.
    {
        curlee::types::TypeInfo ti_gap;
        V vx(ti_gap);
        vx.lower_ctx_.float_terms.insert_or_assign(
            "fy_gap",
            vx.fresh_float_term(
                "fy_gap", curlee::types::TypeKind::F64));
        vx.lower_ctx_.float_terms.insert_or_assign(
            "fz_gap",
            vx.fresh_float_term(
                "fz_gap", curlee::types::TypeKind::F64));
        const std::unordered_set<std::string_view> assigned = {
            "fy_gap", "fz_gap"};
        const std::unordered_set<std::string_view> shadowed = {
            "fy_gap"};
        const auto exit =
            vx.fresh_cond_exit_state(assigned, shadowed);
        if (exit.float_vars.contains("fy_gap"))
        {
            fail("expected shadowed float to be skipped");
        }
        if (!exit.float_vars.contains("fz_gap"))
        {
            fail("expected unshadowed float to be kept");
        }
    }
}

int main()
{
    check_checker_internal_cov_49();
    check_checker_internal_cov_50();
    check_checker_internal_cov_51();
    check_checker_internal_cov_52();
    std::cout << "verification_checker_internal_cov12_tests: all passed\n";
    return 0;
}
