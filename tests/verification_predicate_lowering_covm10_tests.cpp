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

static Pred make_binary(TokenKind op, Pred lhs, Pred rhs)
{
    PredBinary binary{.op = op,
                      .lhs = std::make_unique<Pred>(std::move(lhs)),
                      .rhs = std::make_unique<Pred>(std::move(rhs))};
    return Pred{.span = Span{}, .node = std::move(binary)};
}

static Pred make_int(std::string_view lexeme)
{
    return Pred{.span = Span{},
                    .node = PredInt{.lexeme = std::string(lexeme)}};
}

static Pred make_index(std::string_view array, Pred index)
{
    curlee::parser::PredIndex node{
        .array = array,
        .index = std::make_unique<Pred>(std::move(index))};
    return Pred{.span = Span{}, .node = std::move(node)};
}

static Pred make_name(std::string_view name)
{
    return Pred{.span = Span{}, .node = PredName{.name = name}};
}

static Pred make_bool(bool value)
{
    return Pred{.span = Span{}, .node = PredBool{.value = value}};
}

static Pred make_old(Pred inner)
{
    curlee::parser::PredOld node{
        .inner = std::make_unique<Pred>(std::move(inner))};
    return Pred{.span = Span{}, .node = std::move(node)};
}

static bool lowers_read(
    curlee::verification::LoweringContext& lower_ctx,
    Pred inner)
{
    using namespace curlee::verification;
    return !std::holds_alternative<curlee::diag::Diagnostic>(
        lower_predicate(std::move(inner), lower_ctx));
}

static std::string message_of(
    curlee::verification::LoweringContext& lower_ctx, Pred pred)
{
    using namespace curlee::verification;
    const auto lowered =
        lower_predicate(std::move(pred), lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(lowered))
    {
        return std::string();
    }
    return std::get<curlee::diag::Diagnostic>(lowered).message;
}

static std::string read_message_of(
    curlee::verification::LoweringContext& lower_ctx, Pred inner)
{
    using namespace curlee::verification;
    return message_of(lower_ctx,
                      make_binary(TokenKind::Greater,
                                  std::move(inner),
                                  make_int("0")));
}

static void check_recorded_reads(
    curlee::verification::LoweringContext& lower_ctx,
    const std::vector<curlee::verification::ArrayRead>& reads)
{
    using namespace curlee::verification;
    if (!lowers_read(
            lower_ctx,
            make_binary(TokenKind::Greater, make_index("a", make_int("1")),
                        make_int("0"))))
    {
        fail("expected an array read to lower");
    }
    if (reads.empty() || reads[0].array != "a")
    {
        fail("expected the array read to be recorded");
    }
    if (!lowers_read(
            lower_ctx,
            make_binary(TokenKind::AndAnd,
                        make_binary(TokenKind::Greater,
                                    make_index("a", make_int("0")),
                                    make_int("0")),
                        make_binary(TokenKind::Greater,
                                    make_index("a", make_int("1")),
                                    make_int("0")))))
    {
        fail("expected guarded array reads to lower");
    }
    if (!lowers_read(
            lower_ctx,
            make_binary(TokenKind::OrOr,
                        make_binary(TokenKind::Greater,
                                    make_index("a", make_int("0")),
                                    make_int("0")),
                        make_binary(TokenKind::Greater,
                                    make_index("a", make_int("1")),
                                    make_int("0")))))
    {
        fail("expected disjoined array reads to lower");
    }
}

static void check_rejected_reads(
    curlee::verification::LoweringContext& lower_ctx)
{
    using namespace curlee::verification;
    if (read_message_of(lower_ctx,
                        make_index("nope", make_int("0")))
               .find("not an array") == std::string::npos)
    {
        fail("expected an unknown array to be rejected");
    }
    if (read_message_of(lower_ctx,
                        make_index("a", make_name("missing"))) == "")
    {
        fail("expected a bad array index to be rejected");
    }
    if (read_message_of(lower_ctx,
                        make_index("a", make_bool(true)))
               .find("must be an Int") == std::string::npos)
    {
        fail("expected a Bool array index to be rejected");
    }
}

static void check_old_reads(curlee::verification::LoweringContext& lower_ctx)
{
    using namespace curlee::verification;
    if (!lowers_read(
            lower_ctx,
            make_binary(TokenKind::Greater,
                        make_old(make_index("a", make_int("2"))),
                        make_int("0"))))
    {
        fail("expected old() over an array read to lower");
    }
    if (!lowers_read(
            lower_ctx,
            make_binary(TokenKind::Greater, make_old(make_name("x")),
                        make_int("0"))))
    {
        fail("expected old() over a scalar to lower");
    }
    if (read_message_of(lower_ctx,
                        make_old(make_name("unknown"))) == "")
    {
        fail("expected old() over an unknown name to be rejected");
    }
}

static void check_unrecorded_reads(
    curlee::verification::LoweringContext& lower_ctx,
    std::vector<curlee::verification::ArrayRead>& reads)
{
    using namespace curlee::verification;
    lower_ctx.array_reads = nullptr;
    if (read_message_of(lower_ctx,
                        make_index("a", make_int("0")))
               .find("not supported in this clause") ==
        std::string::npos)
    {
        fail("expected an unrecorded read to be rejected");
    }
    lower_ctx.array_reads = &reads;
    lower_ctx.array_meta = nullptr;
    if (read_message_of(lower_ctx,
                        make_index("a", make_int("0")))
               .find("not an array") == std::string::npos)
    {
        fail("expected a metaless array to be rejected");
    }
}

static void check_array_reads()
{
    using namespace curlee::verification;
    Solver solver;
    auto& ctx = solver.context();
    LoweringContext lower_ctx(ctx);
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
    auto old_arr = z3::const_array(ctx.int_sort(), ctx.int_val(0));
    lower_ctx.old_array_vars.emplace("a", old_arr);
    auto old_x = ctx.int_const("old_x");
    lower_ctx.old_int_vars.emplace("x", old_x);
    check_recorded_reads(lower_ctx, reads);
    check_rejected_reads(lower_ctx);
    check_old_reads(lower_ctx);
    check_unrecorded_reads(lower_ctx, reads);
}


int main()
{
    check_array_reads();

    std::cout << "verification_predicate_lowering_covm10_tests: all passed\n";
    return 0;
}
