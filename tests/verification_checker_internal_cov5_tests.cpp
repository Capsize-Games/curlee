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

static void check_checker_internal_cov_17()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Obligation-walker child visits: feed aggregate and
    // builtin node kinds through walk_expr_for_obligations
    // so each reachable for_each operator instantiation
    // executes. IndexExpr/MemberExpr are intercepted
    // before the child walkers and stay uncovered by design.
    const curlee::source::Span s{.start = 0, .end = 1};
    auto name_ref = [&](const char* id)
    {
        return make_expr(s, curlee::parser::NameExpr{
                                .name = id});
    };
    {
        // A struct-array member whose index cannot lower
        // reports through the struct-member discharge.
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
        v.declare_struct_array_var("sa_w", "S", 4);
        curlee::parser::IndexExpr idx;
        idx.base = make_expr_ptr(name_ref("sa_w"));
        idx.index = make_expr_ptr(
            make_expr(s, curlee::parser::BoolExpr{
                             .value = true}));
        curlee::parser::MemberExpr mem;
        mem.base = make_expr_ptr(make_expr(
            s, std::move(idx)));
        mem.member = "x";
        const auto e = make_expr(s, std::move(mem));
        const std::size_t before = v.diags_.size();
        v.walk_expr_for_obligations(e);
        if (v.diags_.size() != before + 1)
        {
            fail("expected one diagnostic for member");
        }
        v.struct_decls_.erase("S");
    }
}

static void check_checker_internal_cov_18()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Visitor fallthrough results: group/call-shape
    // queries and condition-fact failures assert
    // their documented false results directly.
    const curlee::source::Span s{.start = 0, .end = 1};
    {
        curlee::parser::GroupExpr grp;
        const auto e = make_expr(s, std::move(grp));
        if (v.is_handled_direct_call(e))
        {
            fail("expected null group to be unhandled");
        }
    }
    {
        curlee::parser::CallExpr call;
        call.callee = make_expr_ptr(make_expr(
            s, curlee::parser::IntExpr{.lexeme = "0"}));
        const auto e = make_expr(s, std::move(call));
        if (!v.is_handled_direct_call(e))
        {
            fail("expected indirect call to be handled");
        }
    }
    {
        // `!unknown` has no condition facts.
        curlee::parser::UnaryExpr neg;
        neg.op = curlee::lexer::TokenKind::Bang;
        neg.rhs = make_expr_ptr(make_expr(
            s, curlee::parser::NameExpr{
                   .name = "no_such_neg_xyz"}));
        const auto e = make_expr(s, std::move(neg));
        std::optional<curlee::verification::BranchFacts>
            out;
        if (v.lower_negated_condition_facts(e, out))
        {
            fail("expected no negated facts for unknown");
        }
    }
}

static void check_checker_internal_cov_19()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Visitor fallthrough results: group/call-shape
    // queries and condition-fact failures assert
    // their documented false results directly.
    const curlee::source::Span s{.start = 0, .end = 1};
    {
        // `unknown && true` has no junction facts.
        curlee::parser::BinaryExpr both;
        both.op = curlee::lexer::TokenKind::AndAnd;
        both.lhs = make_expr_ptr(make_expr(
            s, curlee::parser::NameExpr{
                   .name = "no_such_junc_xyz"}));
        both.rhs = make_expr_ptr(make_expr(
            s, curlee::parser::BoolExpr{.value = true}));
        std::optional<curlee::verification::BranchFacts>
            out;
        if (v.combine_junction_condition_facts(
                *both.lhs, *both.rhs, true, out))
        {
            fail("expected no junction facts");
        }
    }
    {
        // A non-`!` unary has no condition facts.
        curlee::parser::UnaryExpr bit;
        bit.op = curlee::lexer::TokenKind::Tilde;
        bit.rhs = make_expr_ptr(make_expr(
            s, curlee::parser::IntExpr{.lexeme = "0"}));
        const auto e = make_expr(s, std::move(bit));
        std::optional<curlee::verification::BranchFacts>
            out;
        if (v.lower_condition_facts(e, out))
        {
            fail("expected no facts for `~`");
        }
    }
    {
        // Bool list elements decode to 1/0.
        const auto t = make_expr(
            s, curlee::parser::BoolExpr{.value = true});
        const auto f = make_expr(
            s, curlee::parser::BoolExpr{.value = false});
        if (v.const_list_element_value(t) != 1)
        {
            fail("expected bool true to decode to 1");
        }
        if (v.const_list_element_value(f) != 0)
        {
            fail("expected bool false to decode to 0");
        }
    }
}

static void check_checker_internal_cov_20()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Visitor fallthrough results: group/call-shape
    // queries and condition-fact failures assert
    // their documented false results directly.
    const curlee::source::Span s{.start = 0, .end = 1};
    {
        // A float static is not a modelled global.
        curlee::parser::StaticVarDecl g;
        g.span = s;
        g.name = "fx_gap";
        g.type.span = s;
        g.type.name = "F64";
        g.value = make_expr(
            s, curlee::parser::FloatExpr{.lexeme = "0.0"});
        curlee::parser::Program p;
        p.statics.push_back(std::move(g));
        v.collect_globals(p);
        if (v.globals_.count("fx_gap") != 0)
        {
            fail("expected float static to be skipped");
        }
    }
    {
        // A float name with no carrier snapshots empty.
        v.lower_ctx_.float_vars.insert("w_gap");
        const std::unordered_set<std::string_view>
            names{"w_gap"};
        const auto snap = v.snapshot_float_states(names);
        const auto it = snap.find("w_gap");
        if (it == snap.end() || it->second.has_value())
        {
            fail("expected empty snapshot for float var");
        }
    }
    {
        // A port read note names port I/O, not MMIO.
        curlee::diag::Diagnostic d;
        v.add_opaque_read_note(d, true, false);
        if (d.notes.empty() ||
            d.notes[0].message.find("port I/O") ==
                std::string::npos)
        {
            fail("expected port note for port read");
        }
        curlee::diag::Diagnostic m;
        v.add_opaque_read_note(m, false, false);
        if (m.notes.empty() ||
            m.notes[0].message.find("MMIO") ==
                std::string::npos)
        {
            fail("expected MMIO note for plain read");
        }
    }
}

int main()
{
    check_checker_internal_cov_17();
    check_checker_internal_cov_18();
    check_checker_internal_cov_19();
    check_checker_internal_cov_20();
    std::cout << "verification_checker_internal_cov5_tests: all passed\n";
    return 0;
}
