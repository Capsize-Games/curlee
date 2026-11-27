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

static void check_checker_internal_cov_36()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    auto& ctx = v.solver_.context();
    {
        V::LoopExitState post;
        post.int_vars.emplace("ci_gap",
                              ctx.int_const("ci_gap"));
        post.bool_vars.emplace("cb_gap",
                               ctx.bool_const("cb_gap"));
        post.array_vars.emplace(
            "ca_gap", v.fresh_array_symbol("ca_gap"));
        post.float_vars.emplace(
            "cf_gap",
            v.fresh_float_term(
                "cf_gap",
                curlee::types::TypeKind::F64));
        post.float_vars.emplace("cg_gap", std::nullopt);
        const std::unordered_set<std::string_view>
            assigned{"ci_gap", "cb_gap", "ca_gap",
                     "cf_gap", "cg_gap", "cs_gap"};
        const std::unordered_set<std::string_view>
            shadowed{"cs_gap"};
        v.carry_post_body_bindings(post, assigned,
                                   shadowed);
        if (v.lower_ctx_.bool_vars.count("cb_gap") ==
                0 ||
            v.lower_ctx_.float_vars.count("cg_gap") ==
                0)
        {
            fail("expected carried bool and float");
        }
    }
}

static void check_checker_internal_cov_37()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    auto& ctx = v.solver_.context();
    {
        v.lower_ctx_.int_vars.emplace(
            "ei_gap", ctx.int_const("ei_gap"));
        v.lower_ctx_.bool_vars.emplace(
            "eb_gap", ctx.bool_const("eb_gap"));
        v.lower_ctx_.array_vars.emplace(
            "ea_gap", v.fresh_array_symbol("ea_gap"));
        v.lower_ctx_.float_terms.emplace(
            "ef_gap",
            v.fresh_float_term(
                "ef_gap",
                curlee::types::TypeKind::F64));
        v.lower_ctx_.float_vars.insert("eg_gap");
        const std::unordered_set<std::string_view>
            assigned{"ei_gap", "eb_gap", "ea_gap",
                     "ef_gap", "eg_gap", "es_gap"};
        const std::unordered_set<std::string_view>
            shadowed{"es_gap"};
        const auto exit = v.fresh_cond_exit_state(
            assigned, shadowed);
        if (exit.bool_vars.count("eb_gap") == 0 ||
            exit.array_vars.count("ea_gap") == 0)
        {
            fail("expected bool and array exit state");
        }
        const auto fx = exit.float_vars.find("ef_gap");
        const auto gx = exit.float_vars.find("eg_gap");
        if (fx == exit.float_vars.end() ||
            !fx->second.has_value() ||
            gx == exit.float_vars.end() ||
            gx->second.has_value())
        {
            fail("expected Some/None float exits");
        }
    }
}

static void check_checker_internal_cov_38()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    auto& ctx = v.solver_.context();
    {
        // Diverged-arm filtering keeps the entries of
        // arms that reached the merge normally.
        std::vector<std::unordered_map<
            std::string_view, z3::expr>>
            post_int(2);
        post_int[0].emplace("k", ctx.int_const("k0"));
        post_int[1].emplace("k", ctx.int_const("k1"));
        const std::vector<bool> div{false, true};
        const auto kept =
            v.filter_diverged_arms(div, post_int);
        if (kept.size() != 1 ||
            kept[0].count("k") == 0)
        {
            fail("expected one surviving int map");
        }
        std::vector<std::unordered_map<
            std::string_view, V::FloatState>>
            post_float(2);
        post_float[0]["k"] = v.fresh_float_term(
            "k", curlee::types::TypeKind::F64);
        post_float[1]["k"] = std::nullopt;
        const auto kept_f =
            v.filter_diverged_arms(div, post_float);
        if (kept_f.size() != 1)
        {
            fail("expected one surviving float map");
        }
        std::vector<std::vector<z3::expr>> facts(2);
        facts[0].push_back(ctx.bool_val(true));
        facts[1].push_back(ctx.bool_val(false));
        const auto kept_b =
            v.filter_diverged_arms(div, facts);
        if (kept_b.size() != 1)
        {
            fail("expected one surviving fact list");
        }
    }
}

static void check_checker_internal_cov_39()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    const curlee::source::Span s{.start = 0, .end = 1};
    {
        // A contract-less loop over an unmodelled
        // float rebinding havocs the carrier.
        v.lower_ctx_.float_vars.insert("fv_gap2");
        curlee::parser::WhileStmt w;
        w.cond = make_expr(
            s, curlee::parser::BoolExpr{.value = true});
        curlee::parser::Block body;
        body.span = s;
        curlee::parser::Stmt st;
        st.span = s;
        curlee::parser::AssignStmt a;
        a.name = "fv_gap2";
        a.value = make_expr(
            s, curlee::parser::IntExpr{.lexeme = "3"});
        st.node = std::move(a);
        body.stmts.push_back(std::move(st));
        w.body = std::make_unique<curlee::parser::Block>(
            std::move(body));
        const auto before = v.diags_.size();
        v.check_stmt_node(w, s,
                          curlee::types::TypeKind::Int);
        v.loop_entry_ctxs_.erase(&w);
        if (v.diags_.size() != before)
        {
            fail("expected float loop to be silent");
        }
        if (v.lower_ctx_.float_vars.count("fv_gap2") ==
            0)
        {
            fail("expected float var to survive loop");
        }
    }
}

static void check_checker_internal_cov_40()
{
    const curlee::source::Span s{.start = 0, .end = 1};
    auto int_param = [&](const char* id)
    {
        curlee::parser::Function::Param p;
        p.span = s;
        p.name = id;
        p.type.span = s;
        p.type.name = "Int";
        return p;
    };
    auto bool_param = [&](const char* id)
    {
        curlee::parser::Function::Param p;
        p.span = s;
        p.name = id;
        p.type.span = s;
        p.type.name = "Bool";
        return p;
    };
    curlee::types::TypeInfo ti_gap;
    V v2(ti_gap);
    curlee::verification::FunctionSig sig;
    sig.params = {curlee::types::TypeKind::Int,
                  curlee::types::TypeKind::Bool};
    {
        curlee::parser::Function f;
        f.span = s;
        f.name = "fuel_miss_gap";
        f.params.push_back(int_param("n_gap"));
        f.params.push_back(bool_param("c_gap"));
        f.fuel_bound = make_pred(
            s, curlee::parser::PredInt{.lexeme = "5"});
        curlee::parser::GhostLetStmt g;
        g.name = "g_gap";
        g.value = make_expr(
            s, curlee::parser::IntExpr{.lexeme = "1"});
        f.ghost_lets.push_back(std::move(g));
        f.body.span = s;
        v2.check_fuel_obligation(f, sig);
        if (!v2.diags_.empty())
        {
            fail("expected silent fuel miss fallback");
        }
    }
}

int main()
{
    check_checker_internal_cov_36();
    check_checker_internal_cov_37();
    check_checker_internal_cov_38();
    check_checker_internal_cov_39();
    check_checker_internal_cov_40();
    std::cout << "verification_checker_internal_cov9_tests: all passed\n";
    return 0;
}
