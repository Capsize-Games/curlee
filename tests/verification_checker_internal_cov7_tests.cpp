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

static void check_checker_internal_cov_26()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Assignment inputs: matching values, struct-array
    // fields, element stores, and struct call arguments.
    const curlee::source::Span s{.start = 0, .end = 1};
    auto int_lit = [&](const char* lex)
    {
        return make_expr(s, curlee::parser::IntExpr{
                                .lexeme = lex});
    };
    auto bad_name = [&](const char* id)
    {
        return make_expr(s, curlee::parser::NameExpr{
                                .name = id});
    };
    {
        // An unlowerable match value reports and binds
        // nothing.
        const auto before = v.diags_.size();
        const auto bound = v.lower_matching_value(
            bad_name("missing_match_xyz"),
            curlee::types::TypeKind::Int);
        if (bound.has_value())
        {
            fail("expected no match value for unknown");
        }
        if (v.diags_.size() != before + 1)
        {
            fail("expected one diagnostic for match");
        }
        // A kind mismatch binds nothing either.
        const auto clash = v.lower_matching_value(
            int_lit("0"), curlee::types::TypeKind::Bool);
        if (clash.has_value())
        {
            fail("expected no match value on mismatch");
        }
    }
}

static void check_checker_internal_cov_27()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Assignment inputs: matching values, struct-array
    // fields, element stores, and struct call arguments.
    const curlee::source::Span s{.start = 0, .end = 1};
    auto int_lit = [&](const char* lex)
    {
        return make_expr(s, curlee::parser::IntExpr{
                                .lexeme = lex});
    };
    {
        // Struct-array field assignment inputs: an
        // unknown array reports, and a mismatched
        // value kind binds nothing.
        curlee::parser::IndexAssignStmt bad;
        bad.name = "missing_sa_xyz";
        bad.index = int_lit("0");
        bad.value = int_lit("1");
        const auto before = v.diags_.size();
        v.assign_struct_array_field(bad, s);
        if (v.diags_.size() != before + 1)
        {
            fail("expected one diagnostic for assign");
        }
        curlee::parser::IndexAssignStmt clash;
        clash.name = "sa_w";
        clash.field = "x";
        clash.index = int_lit("0");
        clash.value = make_expr(
            s, curlee::parser::BoolExpr{.value = true});
        const auto fields_before =
            v.lower_ctx_.array_field_vars["sa_w"].size();
        v.assign_struct_array_field(clash, s);
        if (v.lower_ctx_.array_field_vars["sa_w"].size() !=
            fields_before)
        {
            fail("expected no field write on mismatch");
        }
    }
}

static void check_checker_internal_cov_28()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Assignment inputs: matching values, struct-array
    // fields, element stores, and struct call arguments.
    const curlee::source::Span s{.start = 0, .end = 1};
    auto int_lit = [&](const char* lex)
    {
        return make_expr(s, curlee::parser::IntExpr{
                                .lexeme = lex});
    };
    auto bad_name = [&](const char* id)
    {
        return make_expr(s, curlee::parser::NameExpr{
                                .name = id});
    };
    {
        // Scalar element stores: an unlowerable index
        // reports, and a non-Int/Bool value is refused
        // without touching the array term.
        v.declare_array_var("st_gap",
                            curlee::types::TypeKind::Int,
                            4);
        const auto meta = v.array_meta_.at("st_gap");
        const auto arr =
            v.lower_ctx_.array_vars.at("st_gap");
        curlee::parser::IndexAssignStmt bad;
        bad.name = "st_gap";
        bad.index = bad_name("missing_idx_xyz");
        bad.value = int_lit("1");
        const auto before = v.diags_.size();
        v.store_array_element(bad, s, meta, arr);
        if (v.diags_.size() != before + 1)
        {
            fail("expected one diagnostic for store");
        }
        curlee::parser::IndexAssignStmt wide;
        wide.name = "st_gap";
        wide.index = int_lit("0");
        wide.value = make_expr(
            s, curlee::parser::FloatExpr{.lexeme = "1.5"});
        const auto stored =
            v.lower_ctx_.array_vars.at("st_gap");
        v.store_array_element(wide, s, meta, arr);
        if (!z3::eq(v.lower_ctx_.array_vars.at("st_gap"),
                    stored))
        {
            fail("expected float store to be refused");
        }
    }
}

static void check_checker_internal_cov_29()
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
        // A struct call argument with no traceable
        // fields binds fresh symbols when the struct
        // is declared and nothing when it is missing.
        curlee::parser::StructDeclField sfield;
        sfield.span = s;
        sfield.name = "x";
        sfield.type.span = s;
        sfield.type.name = "Int";
        curlee::parser::StructDecl sdecl;
        sdecl.span = s;
        sdecl.name = "S";
        sdecl.fields.push_back(sfield);
        v.struct_decls_["S"] = &sdecl;
        curlee::parser::CallExpr call;
        call.callee = make_expr_ptr(
            bad_name("mk_struct_xyz"));
        const auto arg = make_expr(s, std::move(call));
        const auto missing =
            v.struct_arg_fields(arg, "Missing_S_xyz");
        if (!missing.empty())
        {
            fail("expected no fields for missing decl");
        }
        const auto fresh =
            v.struct_arg_fields(arg, "S");
        if (fresh.size() != 1)
        {
            fail("expected one fresh struct field");
        }
        v.struct_decls_.erase("S");
    }
}

static void check_checker_internal_cov_30()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    auto& ctx = v.solver_.context();
    // Assignment inputs: matching values, struct-array
    // fields, element stores, and struct call arguments.
    const curlee::source::Span s{.start = 0, .end = 1};
    auto int_lit = [&](const char* lex)
    {
        return make_expr(s, curlee::parser::IntExpr{
                                .lexeme = lex});
    };
    {
        // A ghost let over a non-scalar value binds
        // nothing and reports nothing.
        curlee::verification::LoweringContext ctx(
            v.solver_.context());
        curlee::parser::GhostLetStmt g;
        g.name = "p_gap";
        g.value = make_expr(
            s, curlee::parser::PhysExpr{.element_kind =
                                            "U32",
                                        .lexeme = "0x1000"});
        const auto bound = v.lower_ghost_let(g, ctx);
        if (bound.has_value())
        {
            fail("expected no binding for phys ghost");
        }
    }
    {
        // Assigning an unmodelled value to a float
        // name leaves it a float variable.
        curlee::parser::AssignStmt a;
        a.name = "fv_gap";
        a.value = int_lit("2");
        v.check_float_assignment(a);
        if (v.lower_ctx_.float_vars.count("fv_gap") ==
            0)
        {
            fail("expected float var for bare value");
        }
    }
}

int main()
{
    check_checker_internal_cov_26();
    check_checker_internal_cov_27();
    check_checker_internal_cov_28();
    check_checker_internal_cov_29();
    check_checker_internal_cov_30();
    std::cout << "verification_checker_internal_cov7_tests: all passed\n";
    return 0;
}
