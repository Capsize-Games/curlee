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

static void check_predicate_lowering_cov_20()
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
    const auto coerced =
        float_relation(lower_ctx, TokenKind::Greater, Span{}, *lit,
                       f32_param());
}

static void check_predicate_lowering_cov_21()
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
    const auto coerced =
        float_relation(lower_ctx, TokenKind::Greater, Span{}, *lit,
                       f32_param());
    if (std::holds_alternative<curlee::diag::Diagnostic>(coerced))
    {
        fail("expected float_relation to coerce the literal");
    }
    const auto tiny = lower_float_literal(
        ctx, "1e-300", curlee::types::TypeKind::F64, error);
}

static void check_predicate_lowering_cov_22()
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

static void check_predicate_lowering_cov_23()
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
    const auto bad_coerce =
        float_relation(lower_ctx, TokenKind::Greater, Span{}, *tiny,
                       f32_param());
}

static void check_predicate_lowering_cov_24()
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
    const auto bad_coerce =
        float_relation(lower_ctx, TokenKind::Greater, Span{}, *tiny,
                       f32_param());
    if (!std::holds_alternative<curlee::diag::Diagnostic>(
            bad_coerce))
    {
        fail("expected float_relation coercion failure");
    }
    const auto mixed =
        float_relation(lower_ctx, TokenKind::Greater, Span{},
                       f32_param(), f64_param());
}

static void check_predicate_lowering_cov_25()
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
        float_relation(lower_ctx, TokenKind::Greater, Span{},
                       f32_param(), f64_param());
    if (!std::holds_alternative<curlee::diag::Diagnostic>(mixed))
    {
        fail("expected F32 > F64 mixing to be rejected");
    }
    const auto bad_op =
        float_relation(lower_ctx, TokenKind::EqualEqual, Span{},
                       f64_param(), f64_param());
}

static void check_predicate_lowering_cov_26()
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
        float_relation(lower_ctx, TokenKind::EqualEqual, Span{},
                       f64_param(), f64_param());
    if (!std::holds_alternative<curlee::diag::Diagnostic>(bad_op))
    {
        fail("expected == through float_relation to be rejected");
    }
}

static void check_predicate_lowering_cov_27()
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
        float_relation(lower_ctx, TokenKind::EqualEqual, Span{},
                       f64_param(), f64_param());
    const auto& op_diag =
        std::get<curlee::diag::Diagnostic>(bad_op);
}

static void check_predicate_lowering_cov_28()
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
        float_relation(lower_ctx, TokenKind::EqualEqual, Span{},
                       f64_param(), f64_param());
    const auto& op_diag =
        std::get<curlee::diag::Diagnostic>(bad_op);
    if (op_diag.message != "unsupported comparison operator on "
                           "floating-point predicates")
    {
        fail("wrong diagnostic for == through float_relation");
    }
}

static void check_predicate_lowering_cov_29()
{
    using namespace curlee::verification;
    z3::context ctx;
    LoweringContext lower_ctx(ctx);
    std::string error;
    const auto lit = lower_float_literal(
        ctx, "1.5", curlee::types::TypeKind::F64, error);
    if (!lit.has_value())
    {
        fail("expected 1.5 to lower as F64");
    }
    const auto same =
        float_equality_facts(lower_ctx, TokenKind::EqualEqual, Span{},
                             *lit, *lit);
}

static void check_predicate_lowering_cov_30()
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
    const auto same =
        float_equality_facts(lower_ctx, TokenKind::EqualEqual, Span{},
                             *lit, *lit);
    if (std::holds_alternative<curlee::diag::Diagnostic>(same))
    {
        fail("expected exact 1.5 == 1.5 to lower");
    }
    const auto coerce_left =
        float_equality_facts(lower_ctx, TokenKind::EqualEqual, Span{},
                             *lit, f32_param());
}

static void check_predicate_lowering_cov_31()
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
    const auto coerce_left =
        float_equality_facts(lower_ctx, TokenKind::EqualEqual, Span{},
                             *lit, f32_param());
    if (std::holds_alternative<curlee::diag::Diagnostic>(
            coerce_left))
    {
        fail("expected float_equality_facts to coerce the lhs");
    }
    const auto coerce_right =
        float_equality_facts(lower_ctx, TokenKind::BangEqual, Span{},
                             f32_param(), *lit);
}

int main()
{
    check_predicate_lowering_cov_20();
    check_predicate_lowering_cov_21();
    check_predicate_lowering_cov_22();
    check_predicate_lowering_cov_23();
    check_predicate_lowering_cov_24();
    check_predicate_lowering_cov_25();
    check_predicate_lowering_cov_26();
    check_predicate_lowering_cov_27();
    check_predicate_lowering_cov_28();
    check_predicate_lowering_cov_29();
    check_predicate_lowering_cov_30();
    check_predicate_lowering_cov_31();
    std::cout << "verification_predicate_lowering_cov4_tests: all passed\n";
    return 0;
}
