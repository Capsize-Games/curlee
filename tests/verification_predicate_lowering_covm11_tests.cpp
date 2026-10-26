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

static Pred make_forall(std::string_view var, Pred lo, Pred hi, Pred body)
{
    curlee::parser::PredForall node{
        .var = var,
        .lo = std::make_unique<Pred>(std::move(lo)),
        .hi = std::make_unique<Pred>(std::move(hi)),
        .body = std::make_unique<Pred>(std::move(body))};
    return Pred{.span = Span{}, .node = std::move(node)};
}

static Pred make_int(std::string_view lexeme)
{
    return Pred{.span = Span{},
                    .node = PredInt{.lexeme = std::string(lexeme)}};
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

static Pred make_name(std::string_view name)
{
    return Pred{.span = Span{}, .node = PredName{.name = name}};
}

static Pred make_index(std::string_view array, Pred index)
{
    curlee::parser::PredIndex node{
        .array = array,
        .index = std::make_unique<Pred>(std::move(index))};
    return Pred{.span = Span{}, .node = std::move(node)};
}

static bool lowers_forall(
    curlee::verification::LoweringContext& lower_ctx, Pred inner)
{
    using namespace curlee::verification;
    return !std::holds_alternative<curlee::diag::Diagnostic>(
        lower_predicate(std::move(inner), lower_ctx));
}

static std::string forall_message_of(
    curlee::verification::LoweringContext& lower_ctx, Pred inner)
{
    using namespace curlee::verification;
    const auto lowered =
        lower_predicate(std::move(inner), lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(lowered))
    {
        return std::string();
    }
    return std::get<curlee::diag::Diagnostic>(lowered).message;
}

static void check_forall_rejects(
    curlee::verification::LoweringContext& lower_ctx)
{
    using namespace curlee::verification;
    if (forall_message_of(lower_ctx,
                          make_forall("i", make_bool(true),
                                      make_int("4"),
                                      make_binary(TokenKind::Greater,
                                                  make_name("i"),
                                                  make_int("0"))))
               .find("must be Int") == std::string::npos)
    {
        fail("expected a bad forall lo to be rejected");
    }
    if (forall_message_of(lower_ctx,
                          make_forall("i", make_int("0"),
                                      make_bool(true),
                                      make_binary(TokenKind::Greater,
                                                  make_name("i"),
                                                  make_int("0"))))
               .find("must be Int") == std::string::npos)
    {
        fail("expected a bad forall hi to be rejected");
    }
    if (forall_message_of(lower_ctx,
                          make_forall("i", make_int("0"), make_int("4"),
                                      make_name("x")))
               .find("must be a Bool") == std::string::npos)
    {
        fail("expected a bad forall body to be rejected");
    }
    if (!lowers_forall(lower_ctx,
                       make_forall("i", make_int("0"), make_int("4"),
                                   make_binary(TokenKind::Greater,
                                               make_name("i"),
                                               make_int("0")))))
    {
        fail("expected a plain forall to lower");
    }
}

static void check_forall_handover(
    curlee::verification::LoweringContext& lower_ctx,
    std::vector<curlee::verification::ArrayRead>& reads)
{
    using namespace curlee::verification;
    reads.clear();
    if (!lowers_forall(lower_ctx,
                       make_forall("i", make_int("0"), make_int("4"),
                                   make_binary(TokenKind::Greater,
                                               make_index("a",
                                                          make_name("i")),
                                               make_int("0")))))
    {
        fail("expected a forall over array reads to lower");
    }
    if (reads.empty() || reads.back().bound_vars.empty())
    {
        fail("expected handed-over reads to carry bound vars");
    }
    lower_ctx.array_reads = nullptr;
    if (!lowers_forall(lower_ctx,
                       make_forall("i", make_int("0"), make_int("4"),
                                   make_binary(TokenKind::Greater,
                                               make_name("i"),
                                               make_int("0")))))
    {
        fail("expected a forall without reads to lower");
    }
    lower_ctx.array_reads = &reads;
}

static void check_forall_reads()
{
    using namespace curlee::verification;
    Solver solver;
    auto& ctx = solver.context();
    LoweringContext lower_ctx(ctx);
    auto x = ctx.int_const("x");
    lower_ctx.int_vars.emplace("x", x);
    auto arr = z3::const_array(ctx.int_sort(), ctx.int_val(0));
    lower_ctx.array_vars.emplace("a", arr);
    std::unordered_map<std::string_view, ArrayMeta> meta;
    ArrayMeta entry;
    entry.elem_kind = curlee::types::TypeKind::Int;
    entry.len = 4;
    entry.binding_id = 1;
    meta.emplace("a", entry);
    lower_ctx.array_meta = &meta;
    std::vector<ArrayRead> reads;
    lower_ctx.array_reads = &reads;
    check_forall_rejects(lower_ctx);
    check_forall_handover(lower_ctx, reads);
}


int main()
{
    check_forall_reads();

    std::cout << "verification_predicate_lowering_covm11_tests: all passed\n";
    return 0;
}
