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

static void check_checker_internal_cov_21()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Lowering diagnostic arms: each rejects its
    // malformed operand with the documented message.
    const curlee::source::Span s{.start = 0, .end = 1};
    auto int_lit = [&](const char* lex)
    {
        return make_expr(s, curlee::parser::IntExpr{
                                .lexeme = lex});
    };
    {
        // `f64(0)` with no pending float block checks
        // the exactness obligation immediately.
        v.lower_ctx_.float_extra_obligations = nullptr;
        curlee::parser::NameExpr conv;
        conv.name = "f64";
        const auto lowered = v.lower_float_conversion(
            int_lit("0"), conv, int_lit("0"));
        if (!std::holds_alternative<
                curlee::verification::ExprValue>(lowered))
        {
            fail("expected f64(0) to lower");
        }
    }
    {
        // A member read on an unknown array fails.
        const auto lowered =
            v.lower_struct_array_field_read(
                s, "missing_arr_xyz", int_lit("0"), "x");
        if (!std::holds_alternative<
                curlee::diag::Diagnostic>(lowered))
        {
            fail("expected unknown array to fail");
        }
    }
    {
        // A malformed integer lexeme is not a value.
        const auto lowered = v.lower_expr(make_expr(
            s, curlee::parser::IntExpr{.lexeme = "12z"}));
        const auto* d = std::get_if<
            curlee::diag::Diagnostic>(&lowered);
        if (d == nullptr)
        {
            fail("expected bad integer to fail");
        }
        else if (d->message.find("invalid integer") ==
                 std::string::npos)
        {
            fail("expected invalid integer message");
        }
    }
}

static void check_checker_internal_cov_22()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Lowering diagnostic arms: each rejects its
    // malformed operand with the documented message.
    const curlee::source::Span s{.start = 0, .end = 1};
    auto bad_name = [&](const char* id)
    {
        return make_expr(s, curlee::parser::NameExpr{
                                .name = id});
    };
    {
        // `F32 == F64` over unmodelled carriers mixes.
        v.lower_ctx_.float_terms.emplace(
            "mix_a",
            v.fresh_float_term(
                "mix_a", curlee::types::TypeKind::F32));
        v.lower_ctx_.float_terms.emplace(
            "mix_b",
            v.fresh_float_term(
                "mix_b", curlee::types::TypeKind::F64));
        curlee::parser::BinaryExpr eq;
        eq.op = curlee::lexer::TokenKind::EqualEqual;
        eq.lhs = make_expr_ptr(bad_name("mix_a"));
        eq.rhs = make_expr_ptr(bad_name("mix_b"));
        const auto lowered = v.lower_expr(
            make_expr(s, std::move(eq)));
        const auto* d = std::get_if<
            curlee::diag::Diagnostic>(&lowered);
        if (d == nullptr)
        {
            fail("expected float mixing to fail");
        }
        else if (d->message.find("mixing") ==
                 std::string::npos)
        {
            fail("expected mixing message");
        }
    }
}

static void check_checker_internal_cov_23()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Lowering diagnostic arms: each rejects its
    // malformed operand with the documented message.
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
        // A port write with an unlowerable value fails.
        curlee::parser::PortIOExpr io;
        io.op = "port_outb";
        io.port = make_expr_ptr(int_lit("96"));
        io.value = make_expr_ptr(
            bad_name("missing_port_val_xyz"));
        const auto lowered = v.lower_expr(
            make_expr(s, std::move(io)));
        if (!std::holds_alternative<
                curlee::diag::Diagnostic>(lowered))
        {
            fail("expected bad port value to fail");
        }
    }
}

static void check_checker_internal_cov_24()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Lowering diagnostic arms: each rejects its
    // malformed operand with the documented message.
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
        // Runtime phys operations need lowerable
        // addresses and values.
        curlee::parser::RuntimePhysReadExpr rd;
        rd.op = "phys_read_u8";
        rd.addr = make_expr_ptr(
            bad_name("missing_phys_xyz"));
        if (!std::holds_alternative<
                curlee::diag::Diagnostic>(v.lower_expr(
                make_expr(s, std::move(rd)))))
        {
            fail("expected bad phys read to fail");
        }
        curlee::parser::RuntimePhysWriteExpr wa;
        wa.op = "phys_write_u8";
        wa.addr = make_expr_ptr(
            bad_name("missing_phys_xyz"));
        wa.value = make_expr_ptr(int_lit("0"));
        if (!std::holds_alternative<
                curlee::diag::Diagnostic>(v.lower_expr(
                make_expr(s, std::move(wa)))))
        {
            fail("expected bad phys addr to fail");
        }
        curlee::parser::RuntimePhysWriteExpr wv;
        wv.op = "phys_write_u8";
        wv.addr = make_expr_ptr(int_lit("0"));
        wv.value = make_expr_ptr(
            bad_name("missing_phys_xyz"));
        if (!std::holds_alternative<
                curlee::diag::Diagnostic>(v.lower_expr(
                make_expr(s, std::move(wv)))))
        {
            fail("expected bad phys value to fail");
        }
    }
}

static void check_checker_internal_cov_25()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    // Lowering diagnostic arms: each rejects its
    // malformed operand with the documented message.
    const curlee::source::Span s{.start = 0, .end = 1};
    auto int_lit = [&](const char* lex)
    {
        return make_expr(s, curlee::parser::IntExpr{
                                .lexeme = lex});
    };
    {
        // `&0` has no addressable name.
        curlee::parser::AddrOfExpr addr_of;
        addr_of.target = make_expr_ptr(int_lit("0"));
        const auto lowered = v.lower_expr(
            make_expr(s, std::move(addr_of)));
        const auto* d = std::get_if<
            curlee::diag::Diagnostic>(&lowered);
        if (d == nullptr)
        {
            fail("expected address-of literal to fail");
        }
        else if (d->message.find("addr_of") ==
                 std::string::npos)
        {
            fail("expected addr_of message");
        }
    }
}

int main()
{
    check_checker_internal_cov_21();
    check_checker_internal_cov_22();
    check_checker_internal_cov_23();
    check_checker_internal_cov_24();
    check_checker_internal_cov_25();
    std::cout << "verification_checker_internal_cov6_tests: all passed\n";
    return 0;
}
