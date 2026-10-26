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

static void check_predicate_lowering_cov_08()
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
    const auto coerce_right =
        float_binary_op(lower_ctx, TokenKind::Plus, Span{},
                        f32_param(), *lit);
    if (std::holds_alternative<curlee::diag::Diagnostic>(
            coerce_right))
    {
        fail("expected F32 param + F64 literal to coerce");
    }
    const auto tiny = lower_float_literal(
        ctx, "1e-300", curlee::types::TypeKind::F64, error);
}

static void check_predicate_lowering_cov_09()
{
    using namespace curlee::verification;
    z3::context ctx;
    std::string error;
    const auto tiny = lower_float_literal(
        ctx, "1e-300", curlee::types::TypeKind::F64, error);
    if (!tiny.has_value())
    {
        fail("expected 1e-300 to lower as F64");
    }
}

static void check_predicate_lowering_cov_10()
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
    const auto tiny = lower_float_literal(
        ctx, "1e-300", curlee::types::TypeKind::F64, error);
    const auto bad_left =
        float_binary_op(lower_ctx, TokenKind::Plus, Span{},
                        *tiny, f32_param());
}

static void check_predicate_lowering_cov_11()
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
    const auto tiny = lower_float_literal(
        ctx, "1e-300", curlee::types::TypeKind::F64, error);
    const auto bad_left =
        float_binary_op(lower_ctx, TokenKind::Plus, Span{},
                        *tiny, f32_param());
    if (!std::holds_alternative<curlee::diag::Diagnostic>(bad_left))
    {
        fail("expected an F32-unrepresentable literal to fail");
    }
}

static void check_predicate_lowering_cov_12()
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
    const auto tiny = lower_float_literal(
        ctx, "1e-300", curlee::types::TypeKind::F64, error);
    const auto bad_right =
        float_binary_op(lower_ctx, TokenKind::Plus, Span{},
                        f32_param(), *tiny);
}

static void check_predicate_lowering_cov_13()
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
    const auto tiny = lower_float_literal(
        ctx, "1e-300", curlee::types::TypeKind::F64, error);
    const auto bad_right =
        float_binary_op(lower_ctx, TokenKind::Plus, Span{},
                        f32_param(), *tiny);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(bad_right))
    {
        fail("expected an F32-unrepresentable rhs literal to fail");
    }
    const auto mixed =
        float_binary_op(lower_ctx, TokenKind::Plus, Span{},
                        f32_param(), f64_param());
}

static void check_predicate_lowering_cov_14()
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
        float_binary_op(lower_ctx, TokenKind::Plus, Span{},
                        f32_param(), f64_param());
    if (!std::holds_alternative<curlee::diag::Diagnostic>(mixed))
    {
        fail("expected F32 + F64 mixing to be rejected");
    }
}

static void check_predicate_lowering_cov_15()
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
        float_binary_op(lower_ctx, TokenKind::Plus, Span{},
                        f32_param(), f64_param());
    const auto& mixed_diag =
        std::get<curlee::diag::Diagnostic>(mixed);
}

static void check_predicate_lowering_cov_16()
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
        float_binary_op(lower_ctx, TokenKind::Plus, Span{},
                        f32_param(), f64_param());
    const auto& mixed_diag =
        std::get<curlee::diag::Diagnostic>(mixed);
    if (mixed_diag.message.find("mixing F32 and F64") ==
        std::string::npos)
    {
        fail("wrong mixing diagnostic for float_binary_op");
    }
    const auto bad_op =
        float_binary_op(lower_ctx, TokenKind::Percent, Span{},
                        f64_param(), f64_param());
}

static void check_predicate_lowering_cov_17()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    const auto f64_param = [&]
    {
        return FloatTerm{ctx.real_val(1), ctx.real_val(0),
                         curlee::types::TypeKind::F64, true, {}};
    };
    const auto bad_op =
        float_binary_op(lower_ctx, TokenKind::Percent, Span{},
                        f64_param(), f64_param());
    if (!std::holds_alternative<curlee::diag::Diagnostic>(bad_op))
    {
        fail("expected a bad float operator to be rejected");
    }
}

static void check_predicate_lowering_cov_18()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    const auto f64_param = [&]
    {
        return FloatTerm{ctx.real_val(1), ctx.real_val(0),
                         curlee::types::TypeKind::F64, true, {}};
    };
    const auto bad_op =
        float_binary_op(lower_ctx, TokenKind::Percent, Span{},
                        f64_param(), f64_param());
    const auto& op_diag =
        std::get<curlee::diag::Diagnostic>(bad_op);
}

static void check_predicate_lowering_cov_19()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    const auto f64_param = [&]
    {
        return FloatTerm{ctx.real_val(1), ctx.real_val(0),
                         curlee::types::TypeKind::F64, true, {}};
    };
    const auto bad_op =
        float_binary_op(lower_ctx, TokenKind::Percent, Span{},
                        f64_param(), f64_param());
    const auto& op_diag =
        std::get<curlee::diag::Diagnostic>(bad_op);
    if (op_diag.message !=
        "unsupported operator on floating-point predicates")
    {
        fail("wrong diagnostic for a bad float operator");
    }
}

int main()
{
    check_predicate_lowering_cov_08();
    check_predicate_lowering_cov_09();
    check_predicate_lowering_cov_10();
    check_predicate_lowering_cov_11();
    check_predicate_lowering_cov_12();
    check_predicate_lowering_cov_13();
    check_predicate_lowering_cov_14();
    check_predicate_lowering_cov_15();
    check_predicate_lowering_cov_16();
    check_predicate_lowering_cov_17();
    check_predicate_lowering_cov_18();
    check_predicate_lowering_cov_19();
    std::cout << "verification_predicate_lowering_cov3_tests: all passed\n";
    return 0;
}
