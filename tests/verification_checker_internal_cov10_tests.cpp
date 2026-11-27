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

static std::unique_ptr<curlee::parser::Expr>
make_expr_ptr(curlee::parser::Expr&& e)
{
    return std::make_unique<curlee::parser::Expr>(std::move(e));
}

static void check_checker_internal_cov_41()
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
    curlee::types::TypeInfo ti_gap;
    V v2(ti_gap);
    curlee::verification::FunctionSig sig;
    sig.params = {curlee::types::TypeKind::Int, curlee::types::TypeKind::Bool};
    {
        v2.lower_ctx_.int_vars.emplace(
            "n_gap",
            v2.solver_.context().int_const("n_gap"));
        v2.lower_ctx_.bool_vars.emplace(
            "c_gap",
            v2.solver_.context().bool_const("c_gap"));
        curlee::verification::GhostFnSig pick_sig;
        pick_sig.result = curlee::types::TypeKind::Int;
        pick_sig.params = {curlee::types::TypeKind::Int,
                           curlee::types::TypeKind::Bool};
        v2.ghost_fns_["pick_gap"] = pick_sig;
        curlee::parser::PredCall pick;
        pick.callee = "pick_gap";
        pick.args.push_back(make_pred(
            s, curlee::parser::PredName{.name = "n_gap"}));
        pick.args.push_back(make_pred(
            s, curlee::parser::PredName{.name = "c_gap"}));
        curlee::parser::Function f;
        f.span = s;
        f.name = "fuel_model_gap";
        f.params.push_back(int_param("n_gap"));
        curlee::parser::Function::Param c_param;
        c_param.span = s;
        c_param.name = "c_gap";
        c_param.type.span = s;
        c_param.type.name = "Bool";
        f.params.push_back(std::move(c_param));
        f.fuel_bound = make_pred(s, std::move(pick));
        f.body.span = s;
        const auto before = v2.diags_.size();
        v2.check_fuel_obligation(f, sig);
        if (v2.diags_.size() != before + 1)
        {
            fail("expected one fuel exceeded report");
        }
        const auto& msg = v2.diags_.back().message;
        if (msg.find("fuel bound may be exceeded") ==
            std::string::npos)
        {
            fail("expected fuel exceeded message");
        }
    }
}

static void check_checker_internal_cov_42()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    const curlee::source::Span s{.start = 0, .end = 1};
    {
        // Float refinement facts: a refinement over an
        // opaque read is rejected, while a discharged
        // boolean refinement is assumed as a fact.
        const auto facts_before = v.facts_.size();
        const auto diags_before = v.diags_.size();
        v.opaque_read_vars_.insert("ov_gap2");
        const auto opaque = make_pred(
            s, curlee::parser::PredName{.name = "ov_gap2"});
        v.add_float_refinement_fact(opaque);
        if (v.diags_.size() != diags_before + 1)
        {
            fail("expected reject for opaque refine");
        }
        const auto plain = make_pred(
            s, curlee::parser::PredBool{.value = true});
        v.add_float_refinement_fact(plain);
        if (v.facts_.size() != facts_before + 1)
        {
            fail("expected assumed refinement fact");
        }
    }
}

static void check_checker_internal_cov_43()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    const curlee::source::Span s{.start = 0, .end = 1};
    {
        // Narrowing stores: the U64 non-negative arm
        // reports, and an unknown solver answer is
        // reported rather than trusted.
        auto& ctx = v.solver_.context();
        const z3::expr val = ctx.int_const("nv_gap");
        const auto n0 = v.diags_.size();
        v.add_narrowing_diagnostic(
            s, "nv_gap", val,
            curlee::types::TypeKind::U64,
            curlee::verification::CheckResult::Sat);
        if (v.diags_.size() != n0 + 1)
        {
            fail("expected U64 narrowing report");
        }
        if (v.diags_.back().message.find(
                "narrowing store out of range") ==
            std::string::npos)
        {
            fail("expected narrowing range message");
        }
        const auto n1 = v.diags_.size();
        v.add_narrowing_diagnostic(
            s, "nv_gap", val,
            curlee::types::TypeKind::U8,
            curlee::verification::CheckResult::Unknown);
        if (v.diags_.size() != n1 + 1)
        {
            fail("expected unknown narrowing report");
        }
        if (v.diags_.back().message.find(
                "solver returned unknown") ==
            std::string::npos)
        {
            fail("expected unknown solver message");
        }
    }
}

static void check_checker_internal_cov_44()
{
    const curlee::source::Span s{.start = 0, .end = 1};
    // A non-decimal lexeme the converter rejects is an
    // invalid integer literal, not a solver crash.
    {
        curlee::types::TypeInfo ti_gap;
        V vx(ti_gap);
        const auto lowered = vx.lower_expr(make_expr(
            s, curlee::parser::IntExpr{.lexeme = "0x"}));
        const auto* d = std::get_if<
            curlee::diag::Diagnostic>(&lowered);
        if (d == nullptr)
        {
            fail("expected invalid literal to fail");
        }
        else if (d->message.find(
                     "invalid integer literal '0x'") ==
                 std::string::npos)
        {
            fail("expected invalid literal message");
        }
        if (!vx.try_int_val("42").has_value())
        {
            fail("expected plain numeral to lower");
        }
        if (vx.try_int_val("12x").has_value())
        {
            fail("expected malformed numeral to fail");
        }
    }
    // addr_of over a name with no array metadata names the
    // fixed-size-array requirement.
    {
        curlee::types::TypeInfo ti_gap;
        V vx(ti_gap);
        curlee::parser::AddrOfExpr addr_of;
        addr_of.target = make_expr_ptr(make_expr(
            s, curlee::parser::NameExpr{
                   .name = "gap_missing_arr"}));
        const auto lowered = vx.lower_expr(
            make_expr(s, std::move(addr_of)));
        const auto* d = std::get_if<
            curlee::diag::Diagnostic>(&lowered);
        if (d == nullptr)
        {
            fail("expected unknown addr_of array to fail");
        }
        else if (d->message.find(
                     "addr_of requires a fixed-size array "
                     "binding") == std::string::npos)
        {
            fail("expected addr_of binding message");
        }
    }
}

int main()
{
    check_checker_internal_cov_41();
    check_checker_internal_cov_42();
    check_checker_internal_cov_43();
    check_checker_internal_cov_44();
    std::cout << "verification_checker_internal_cov10_tests: all passed\n";
    return 0;
}
