// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary

#include <cstdlib>
#include <curlee/types/type.h>
#include <curlee/verification/ghost_unfold.h>
#include <curlee/verification/predicate_lowering.h>
#include <curlee/verification/solver.h>
#include <curlee/verification/static_effects.h>
#include <curlee/verification/total_expr_pred.h>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

using curlee::lexer::TokenKind;
using curlee::parser::Pred;
using curlee::parser::PredBinary;
using curlee::parser::PredBool;
using curlee::parser::PredGroup;
using curlee::parser::PredInt;
using curlee::parser::PredName;
using curlee::parser::PredUnary;
using curlee::source::Span;

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static Pred make_int(std::string_view lexeme)
{
    return Pred{.span = Span{},
                    .node = PredInt{.lexeme = std::string(lexeme)}};
}

static Pred make_name(std::string_view name)
{
    return Pred{.span = Span{}, .node = PredName{.name = name}};
}

static Pred make_bool(bool value)
{
    return Pred{.span = Span{}, .node = PredBool{.value = value}};
}

static Pred make_binary(TokenKind op, Pred lhs, Pred rhs)
{
    PredBinary binary{.op = op,
                      .lhs = std::make_unique<Pred>(std::move(lhs)),
                      .rhs = std::make_unique<Pred>(std::move(rhs))};
    return Pred{.span = Span{}, .node = std::move(binary)};
}

static Pred make_float(std::string_view lexeme)
{
    return Pred{.span = Span{},
                .node = curlee::parser::PredFloat{.lexeme = lexeme}};
}

static Pred make_member(Pred base, std::string_view field)
{
    curlee::parser::PredMember member{
        .base = std::make_unique<Pred>(std::move(base)), .field = field};
    return Pred{.span = Span{}, .node = std::move(member)};
}

static void check_predicate_lowering_cov_32()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    const auto f32_param = [&]
    {
        return FloatTerm{ctx.real_val(1), ctx.real_val(0),
                         curlee::types::TypeKind::F32, true, {}};
    };
    const auto f64_param = [&]
    {
        return FloatTerm{ctx.real_val(1), ctx.real_val(0),
                         curlee::types::TypeKind::F64, true, {}};
    };
    std::string error;
    const auto lit = lower_float_literal(
        ctx, "1.5", curlee::types::TypeKind::F64, error);
    const auto coerce_right =
        float_equality_facts(lower_ctx, TokenKind::BangEqual, Span{},
                             f32_param(), *lit);
    if (std::holds_alternative<curlee::diag::Diagnostic>(
            coerce_right))
    {
        fail("expected float_equality_facts to coerce the rhs");
    }
    const auto mixed =
        float_equality_facts(lower_ctx, TokenKind::EqualEqual, Span{},
                             f32_param(), f64_param());
}

static void check_predicate_lowering_cov_33()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    const auto f32_param = [&]
    {
        return FloatTerm{ctx.real_val(1), ctx.real_val(0),
                         curlee::types::TypeKind::F32, true, {}};
    };
    const auto f64_param = [&]
    {
        return FloatTerm{ctx.real_val(1), ctx.real_val(0),
                         curlee::types::TypeKind::F64, true, {}};
    };
    const auto mixed =
        float_equality_facts(lower_ctx, TokenKind::EqualEqual, Span{},
                             f32_param(), f64_param());
    if (!std::holds_alternative<curlee::diag::Diagnostic>(mixed))
    {
        fail("expected F32 == F64 mixing to be rejected");
    }
    const FloatTerm computed{ctx.real_val(1) + ctx.real_val(1),
                             ctx.real_val("1/16777216"),
                             curlee::types::TypeKind::F32, false, {}};
}

static void check_predicate_lowering_cov_34()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    const auto f32_param = [&]
    {
        return FloatTerm{ctx.real_val(1), ctx.real_val(0),
                         curlee::types::TypeKind::F32, true, {}};
    };
    const FloatTerm computed{ctx.real_val(1) + ctx.real_val(1),
                             ctx.real_val("1/16777216"),
                             curlee::types::TypeKind::F32, false, {}};
    const auto inexact =
        float_equality_facts(lower_ctx, TokenKind::EqualEqual, Span{},
                             computed, f32_param());
}

static void check_predicate_lowering_cov_35()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    const auto f32_param = [&]
    {
        return FloatTerm{ctx.real_val(1), ctx.real_val(0),
                         curlee::types::TypeKind::F32, true, {}};
    };
    const FloatTerm computed{ctx.real_val(1) + ctx.real_val(1),
                             ctx.real_val("1/16777216"),
                             curlee::types::TypeKind::F32, false, {}};
    const auto inexact =
        float_equality_facts(lower_ctx, TokenKind::EqualEqual, Span{},
                             computed, f32_param());
    if (!std::holds_alternative<curlee::diag::Diagnostic>(inexact))
    {
        fail("expected == on a computed float to be rejected");
    }
}

static void check_predicate_lowering_cov_36()
{
    using namespace curlee::verification;
    Solver solver;
    auto& ctx = solver.context();
    // Struct field access needs a plain name of struct type with a
    // modeled field.
    LoweringContext lower_ctx(ctx);
    auto x = ctx.int_const("x");
    lower_ctx.int_vars.emplace("x", x);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(
            lower_predicate(make_member(make_int("1"), "x"),
                            lower_ctx)))
    {
        fail("expected a non-name struct base to be rejected");
    }
    if (!std::holds_alternative<curlee::diag::Diagnostic>(
            lower_predicate(make_member(make_name("x"), "y"),
                            lower_ctx)))
    {
        fail("expected a non-struct name base to be rejected");
    }
    auto field = ctx.int_const("p_x");
    lower_ctx.struct_field_vars["p"].emplace(
        "x", StructFieldValue{field,
                              curlee::types::TypeKind::Int});
    if (!std::holds_alternative<curlee::diag::Diagnostic>(
            lower_predicate(make_member(make_name("p"), "nope"),
                            lower_ctx)))
    {
        fail("expected an unknown struct field to be rejected");
    }
    const auto good = lower_predicate(
        make_binary(TokenKind::EqualEqual,
                    make_member(make_name("p"), "x"), make_int("0")),
        lower_ctx);
    if (std::holds_alternative<curlee::diag::Diagnostic>(good))
    {
        fail("expected a modeled struct field to lower");
    }
    auto flag = ctx.bool_const("q_f");
    lower_ctx.struct_field_vars["q"].emplace(
        "f", StructFieldValue{flag,
                              curlee::types::TypeKind::Bool});
    const auto good_bool = lower_predicate(
        make_binary(TokenKind::EqualEqual,
                    make_member(make_name("q"), "f"),
                    make_bool(true)),
        lower_ctx);
    if (std::holds_alternative<curlee::diag::Diagnostic>(good_bool))
    {
        fail("expected a modeled bool struct field to lower");
    }
}

static void check_predicate_lowering_cov_37()
{
    using namespace curlee::verification;
    Solver solver;
    LoweringContext lower_ctx(solver.context());
    const auto mixed_cmp = lower_predicate(
        make_binary(TokenKind::Less, make_float("1.5"),
                    make_int("0")),
        lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(mixed_cmp))
    {
        fail("expected float < int to be rejected as mixing");
    }
    const auto& cmp_diag =
        std::get<curlee::diag::Diagnostic>(mixed_cmp);
}

static void check_predicate_lowering_cov_38()
{
    using namespace curlee::verification;
    Solver solver;
    LoweringContext lower_ctx(solver.context());
    const auto mixed_cmp = lower_predicate(
        make_binary(TokenKind::Less, make_float("1.5"),
                    make_int("0")),
        lower_ctx);
    const auto& cmp_diag =
        std::get<curlee::diag::Diagnostic>(mixed_cmp);
    if (cmp_diag.message.find("cannot be compared") ==
        std::string::npos)
    {
        fail("wrong mixing diagnostic for float < int");
    }
    const auto mixed_rem = lower_predicate(
        make_binary(TokenKind::Percent, make_float("1.5"),
                    make_int("2")),
        lower_ctx);
}

static void check_predicate_lowering_cov_39()
{
    using namespace curlee::verification;
    Solver solver;
    LoweringContext lower_ctx(solver.context());
    const auto mixed_rem = lower_predicate(
        make_binary(TokenKind::Percent, make_float("1.5"),
                    make_int("2")),
        lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(mixed_rem))
    {
        fail("expected float % int to be rejected");
    }
}

static void check_predicate_lowering_cov_40()
{
    using namespace curlee::verification;
    Solver solver;
    auto& ctx = solver.context();
    LoweringContext lower_ctx(solver.context());
    const auto mixed_rem = lower_predicate(
        make_binary(TokenKind::Percent, make_float("1.5"),
                    make_int("2")),
        lower_ctx);
    const auto& rem_diag =
        std::get<curlee::diag::Diagnostic>(mixed_rem);
}

static void check_predicate_lowering_cov_41()
{
    using namespace curlee::verification;
    Solver solver;
    LoweringContext lower_ctx(solver.context());
    const auto mixed_rem = lower_predicate(
        make_binary(TokenKind::Percent, make_float("1.5"),
                    make_int("2")),
        lower_ctx);
    const auto& rem_diag =
        std::get<curlee::diag::Diagnostic>(mixed_rem);
    if (rem_diag.message !=
        "'%' is not supported on floating-point operands")
    {
        fail("wrong diagnostic for float % int");
    }
    const auto mixed_band = lower_predicate(
        make_binary(TokenKind::Amp, make_float("1.5"),
                    make_int("1")),
        lower_ctx);
}

static void check_predicate_lowering_cov_42()
{
    using namespace curlee::verification;
    Solver solver;
    auto& ctx = solver.context();
    LoweringContext lower_ctx(solver.context());
    const auto mixed_band = lower_predicate(
        make_binary(TokenKind::Amp, make_float("1.5"),
                    make_int("1")),
        lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(
            mixed_band))
    {
        fail("expected float & int to be rejected");
    }
}

int main()
{
    check_predicate_lowering_cov_32();
    check_predicate_lowering_cov_33();
    check_predicate_lowering_cov_34();
    check_predicate_lowering_cov_35();
    check_predicate_lowering_cov_36();
    check_predicate_lowering_cov_37();
    check_predicate_lowering_cov_38();
    check_predicate_lowering_cov_39();
    check_predicate_lowering_cov_40();
    check_predicate_lowering_cov_41();
    check_predicate_lowering_cov_42();
    std::cout << "verification_predicate_lowering_cov5_tests: all passed\n";
    return 0;
}
