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

static Pred make_unary(TokenKind op, Pred rhs)
{
    PredUnary unary{.op = op, .rhs = std::make_unique<Pred>(std::move(rhs))};
    return Pred{.span = Span{}, .node = std::move(unary)};
}

static Pred make_binary(TokenKind op, Pred lhs, Pred rhs)
{
    PredBinary binary{.op = op,
                      .lhs = std::make_unique<Pred>(std::move(lhs)),
                      .rhs = std::make_unique<Pred>(std::move(rhs))};
    return Pred{.span = Span{}, .node = std::move(binary)};
}

static Pred make_group(Pred inner)
{
    PredGroup group{.inner = std::make_unique<Pred>(std::move(inner))};
    return Pred{.span = Span{}, .node = std::move(group)};
}

static Pred make_float(std::string_view lexeme)
{
    return Pred{.span = Span{},
                .node = curlee::parser::PredFloat{.lexeme = lexeme}};
}

static Pred make_call(std::string_view callee, std::vector<Pred> args)
{
    return Pred{.span = Span{},
                .node = curlee::parser::PredCall{.callee = callee,
                                                 .args = std::move(args)}};
}

static Pred make_member(Pred base, std::string_view field)
{
    curlee::parser::PredMember member{
        .base = std::make_unique<Pred>(std::move(base)), .field = field};
    return Pred{.span = Span{}, .node = std::move(member)};
}

static Pred make_index(std::string_view array, Pred index)
{
    curlee::parser::PredIndex node{
        .array = array,
        .index = std::make_unique<Pred>(std::move(index))};
    return Pred{.span = Span{}, .node = std::move(node)};
}

static Pred make_old(Pred inner)
{
    curlee::parser::PredOld node{
        .inner = std::make_unique<Pred>(std::move(inner))};
    return Pred{.span = Span{}, .node = std::move(node)};
}

static Pred make_forall(std::string_view var, Pred lo, Pred hi, Pred body)
{
    curlee::parser::PredForall node{
        .var = var,
        .lo = std::make_unique<Pred>(std::move(lo)),
        .hi = std::make_unique<Pred>(std::move(hi)),
        .body = std::make_unique<Pred>(std::move(body))};
    return Pred{.span = Span{}, .node = std::move(node)};
}

static void check_predicate_lowering_cov_00()
{
    using namespace curlee::verification;
    Solver solver;
    LoweringContext lower_ctx(solver.context());
    lower_ctx.float_vars.insert("f");
    if (!predicate_mentions_float(make_float("1.5"), lower_ctx))
    {
        fail("expected a float literal to mention float");
    }
    if (predicate_mentions_float(make_bool(true), lower_ctx))
    {
        fail("expected a bool literal to mention no float");
    }
    std::vector<Pred> call_args;
    call_args.push_back(make_float("0.5"));
    if (!predicate_mentions_float(make_call("g", std::move(call_args)),
                                  lower_ctx))
    {
        fail("expected a float call argument to mention float");
    }
    std::vector<Pred> plain_args;
    plain_args.push_back(make_int("1"));
    if (predicate_mentions_float(make_call("g", std::move(plain_args)),
                                 lower_ctx))
    {
        fail("expected an int call argument to mention no float");
    }
    if (!predicate_mentions_float(
            make_unary(TokenKind::Minus, make_float("2.5")), lower_ctx))
    {
        fail("expected a float unary operand to mention float");
    }
    if (!predicate_mentions_float(
            make_binary(TokenKind::Plus, make_float("1.5"),
                        make_int("1")),
            lower_ctx))
    {
        fail("expected a float binary operand to mention float");
    }
    if (!predicate_mentions_float(make_group(make_float("1.5")),
                                  lower_ctx))
    {
        fail("expected a grouped float to mention float");
    }
    if (predicate_mentions_float(
            make_member(make_name("p"), "x"), lower_ctx))
    {
        fail("expected a struct member to mention no float");
    }
}

static void check_predicate_lowering_cov_01()
{
    using namespace curlee::verification;
    Solver solver;
    LoweringContext lower_ctx(solver.context());
    lower_ctx.float_vars.insert("f");
    if (!predicate_mentions_float(
            make_forall("i", make_int("0"), make_int("2"),
                        make_binary(TokenKind::Greater,
                                    make_float("1.5"), make_int("0"))),
            lower_ctx))
    {
        fail("expected a float forall body to mention float");
    }
    if (!predicate_mentions_float(make_old(make_float("1.5")),
                                  lower_ctx))
    {
        fail("expected a float old() operand to mention float");
    }
    if (!predicate_mentions_float(make_index("a", make_float("1.5")),
                                  lower_ctx))
    {
        fail("expected a float index to mention float");
    }
    if (predicate_mentions_float(
            make_binary(TokenKind::Plus, make_int("1"),
                        make_int("2")),
            lower_ctx))
    {
        fail("expected an int binary to mention no float");
    }
}

static void check_predicate_lowering_cov_02()
{
    using namespace curlee::verification;
    Solver solver;
    auto& ctx = solver.context();
    // A name mentions float through terms or vars, and a bare
    // name mentions nothing.
    LoweringContext lower_ctx(ctx);
    lower_ctx.float_terms.emplace(
        "t", FloatTerm{ctx.real_val("1.5"), ctx.real_val("0"),
                       curlee::types::TypeKind::F64, true, {}});
    lower_ctx.float_vars.insert("v");
    if (!predicate_mentions_float(make_name("t"), lower_ctx))
    {
        fail("expected a float term name to mention float");
    }
    if (!predicate_mentions_float(make_name("v"), lower_ctx))
    {
        fail("expected a float var name to mention float");
    }
    if (predicate_mentions_float(make_name("z"), lower_ctx))
    {
        fail("expected a plain name to mention no float");
    }
}

static void check_predicate_lowering_cov_03()
{
    using namespace curlee::verification;
    Solver solver;
    auto& ctx = solver.context();
    // predicate_mentions_float sees `result` through result_float.
    LoweringContext lower_ctx(ctx);
    if (predicate_mentions_float(make_name("result"), lower_ctx))
    {
        fail("expected result with no float binding to be float-free");
    }
    std::string error;
    auto term =
        lower_float_literal(ctx, "1.5",
                            curlee::types::TypeKind::F64, error);
    if (!term.has_value())
    {
        fail("expected 1.5 to lower as F64");
    }
    lower_ctx.result_float = *term;
    if (!predicate_mentions_float(make_name("result"), lower_ctx))
    {
        fail("expected result with a float binding to mention float");
    }
}

static void check_predicate_lowering_cov_04()
{
    using namespace curlee::verification;
    Solver solver;
    auto& ctx = solver.context();
    // lower_float_literal fails closed on range errors, not just on
    // malformed lexemes: underflow to zero and subnormals.
    std::string error;
    if (lower_float_literal(ctx, "1e-400",
                            curlee::types::TypeKind::F64, error))
    {
        fail("expected 1e-400 to underflow to zero");
    }
    if (error.find("underflows to zero") == std::string::npos)
    {
        fail("wrong underflow diagnostic for 1e-400");
    }
    if (lower_float_literal(ctx, "2e-308",
                            curlee::types::TypeKind::F64, error))
    {
        fail("expected 2e-308 to be rejected as subnormal");
    }
    if (error.find("subnormal") == std::string::npos)
    {
        fail("wrong subnormal diagnostic for 2e-308");
    }
    if (lower_float_literal(ctx, "1e-400",
                            curlee::types::TypeKind::F32, error))
    {
        fail("expected 1e-400 to fail in F32 too");
    }
}

static void check_predicate_lowering_cov_05()
{
    using namespace curlee::verification;
    // The exact float helpers stay exact numerals for both formats.
    Solver solver;
    auto& ctx = solver.context();
    const auto p2 = float_pow2(ctx, 3);
    if (!p2.is_numeral())
    {
        fail("expected float_pow2(3) to be a numeral");
    }
    const auto half = float_pow2(ctx, -1);
    if (!half.is_numeral())
    {
        fail("expected float_pow2(-1) to be a numeral");
    }
    const auto min32 =
        float_min_normal(ctx, curlee::types::TypeKind::F32);
    const auto min64 =
        float_min_normal(ctx, curlee::types::TypeKind::F64);
    if (!(min32 > min64).simplify().is_true())
    {
        fail("expected the F32 minimum normal to exceed F64's");
    }
}

static void check_predicate_lowering_cov_06()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    const auto f32_param = [&]
    {
        return FloatTerm{ctx.real_val(1), ctx.real_val(0),
                         curlee::types::TypeKind::F32, true, {}};
    };
    std::string error;
    const auto lit = lower_float_literal(
        ctx, "1.5", curlee::types::TypeKind::F64, error);
    if (!lit.has_value())
    {
        fail("expected 1.5 to lower as F64");
    }
    const auto coerce =
        float_binary_op(lower_ctx, TokenKind::Plus, Span{},
                        *lit, f32_param());
}

static void check_predicate_lowering_cov_07()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    const auto f32_param = [&]
    {
        return FloatTerm{ctx.real_val(1), ctx.real_val(0),
                         curlee::types::TypeKind::F32, true, {}};
    };
    std::string error;
    const auto lit = lower_float_literal(
        ctx, "1.5", curlee::types::TypeKind::F64, error);
    const auto coerce =
        float_binary_op(lower_ctx, TokenKind::Plus, Span{},
                        *lit, f32_param());
    if (std::holds_alternative<curlee::diag::Diagnostic>(coerce))
    {
        fail("expected F64 literal + F32 param to coerce");
    }
    const auto coerce_right =
        float_binary_op(lower_ctx, TokenKind::Plus, Span{},
                        f32_param(), *lit);
}

int main()
{
    check_predicate_lowering_cov_00();
    check_predicate_lowering_cov_01();
    check_predicate_lowering_cov_02();
    check_predicate_lowering_cov_03();
    check_predicate_lowering_cov_04();
    check_predicate_lowering_cov_05();
    check_predicate_lowering_cov_06();
    check_predicate_lowering_cov_07();
    std::cout << "verification_predicate_lowering_cov2_tests: all passed\n";
    return 0;
}
