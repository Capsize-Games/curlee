// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Worker B (ranks 6-10): predicate_lowering.cpp + cost_model.cpp.
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include <curlee/verification/cost_model.h>
#include <curlee/verification/predicate_lowering.h>
#include <curlee/verification/solver.h>
#include <iostream>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

using curlee::parser::Pred;
using curlee::source::Span;

static Pred pred_int(const char* text)
{
    return Pred{.span = Span{},
                .node = curlee::parser::PredInt{.lexeme = std::string(text)}};
}

static Pred pred_name(const char* name)
{
    return Pred{.span = Span{}, .node = curlee::parser::PredName{.name = name}};
}

static Pred pred_bool(bool value)
{
    return Pred{.span = Span{}, .node = curlee::parser::PredBool{.value = value}};
}

static Pred pred_binary(curlee::lexer::TokenKind op, Pred lhs, Pred rhs)
{
    curlee::parser::PredBinary node{.op = op,
                                    .lhs = std::make_unique<Pred>(std::move(lhs)),
                                    .rhs = std::make_unique<Pred>(std::move(rhs))};
    return Pred{.span = Span{}, .node = std::move(node)};
}

static bool is_diag(const curlee::verification::LoweringResult& result)
{
    return std::holds_alternative<curlee::diag::Diagnostic>(result);
}

static void check_pred_basics()
{
    using namespace curlee::verification;
    Solver solver;
    LoweringContext ctx(solver.context());
    ctx.int_vars.emplace("x", solver.context().int_const("x"));
    ctx.bool_vars.emplace("b", solver.context().bool_const("b"));
    if (is_diag(lower_predicate_int(pred_int("42"), ctx)))
    {
        fail("int literal must lower");
    }
    if (!is_diag(lower_predicate(pred_int("42"), ctx)))
    {
        fail("bare Int passed as Bool clause must fail closed");
    }
    if (is_diag(lower_predicate_int(pred_name("x"), ctx)))
    {
        fail("known int name must lower");
    }
    if (!is_diag(lower_predicate(pred_name("missing"), ctx)))
    {
        fail("unknown name must fail closed");
    }
    if (is_diag(lower_predicate(pred_bool(true), ctx)))
    {
        fail("bool literal must lower");
    }
    auto cmp = pred_binary(curlee::lexer::TokenKind::Greater, pred_name("x"),
                           pred_int("0"));
    if (is_diag(lower_predicate(cmp, ctx)))
    {
        fail("int comparison must lower");
    }
    Pred grouped{.span = Span{},
                 .node = curlee::parser::PredGroup{
                     .inner = std::make_unique<Pred>(pred_name("b"))}};
    if (is_diag(lower_predicate(grouped, ctx)))
    {
        fail("grouped bool must lower");
    }
    Pred neg{.span = Span{},
             .node = curlee::parser::PredUnary{
                 .op = curlee::lexer::TokenKind::Bang,
                 .rhs = std::make_unique<Pred>(pred_name("b"))}};
    if (is_diag(lower_predicate(neg, ctx)))
    {
        fail("bool negation must lower");
    }
    // Bad: an Int where a Bool clause is required via int entry point.
    if (!is_diag(lower_predicate_int(pred_bool(true), ctx)))
    {
        fail("bool passed to lower_predicate_int must fail");
    }
    if (is_diag(lower_predicate_int(pred_name("x"), ctx)))
    {
        fail("int name via lower_predicate_int must lower");
    }
}

static void check_pred_forall_index()
{
    using namespace curlee::verification;
    Solver solver;
    LoweringContext ctx(solver.context());
    std::vector<ArrayRead> reads;
    std::unordered_map<std::string_view, ArrayMeta> meta;
    meta.emplace("a", ArrayMeta{.elem_kind = curlee::types::TypeKind::Int,
                                .len = 4});
    ctx.array_reads = &reads;
    ctx.array_meta = &meta;
    ctx.array_vars.emplace(
        "a", solver.context().constant(
                 "a", solver.context().array_sort(
                          solver.context().int_sort(),
                          solver.context().int_sort())));
    auto body = pred_binary(curlee::lexer::TokenKind::GreaterEqual,
                            Pred{.span = Span{},
                                 .node = curlee::parser::PredIndex{
                                     .array = "a",
                                     .index = std::make_unique<Pred>(
                                         pred_name("i"))}},
                            pred_int("0"));
    Pred forall_pred{.span = Span{},
                     .node = curlee::parser::PredForall{
                         .var = "i",
                         .lo = std::make_unique<Pred>(pred_int("0")),
                         .hi = std::make_unique<Pred>(pred_int("4")),
                         .body = std::make_unique<Pred>(std::move(body))}};
    if (is_diag(lower_predicate(forall_pred, ctx)))
    {
        fail("forall over array read must lower");
    }
    if (reads.empty())
    {
        fail("forall lowering must hand over quantified array reads");
    }
    // Sad: forall with a Bool bound fails closed.
    Pred bad_bound{.span = Span{},
                   .node = curlee::parser::PredForall{
                       .var = "i",
                       .lo = std::make_unique<Pred>(pred_bool(true)),
                       .hi = std::make_unique<Pred>(pred_int("4")),
                       .body = std::make_unique<Pred>(pred_bool(true))}};
    if (!is_diag(lower_predicate(bad_bound, ctx)))
    {
        fail("forall with Bool bound must fail");
    }
    // Sad: forall with an Int body fails closed.
    Pred bad_body{.span = Span{},
                  .node = curlee::parser::PredForall{
                      .var = "i",
                      .lo = std::make_unique<Pred>(pred_int("0")),
                      .hi = std::make_unique<Pred>(pred_int("4")),
                      .body = std::make_unique<Pred>(pred_int("1"))}};
    if (!is_diag(lower_predicate(bad_body, ctx)))
    {
        fail("forall with Int body must fail");
    }
    // Sad: array read without array_reads sink fails closed.
    LoweringContext no_reads(solver.context());
    Pred read_pred{.span = Span{},
                   .node = curlee::parser::PredIndex{
                       .array = "a",
                       .index = std::make_unique<Pred>(pred_int("0"))}};
    if (!is_diag(lower_predicate(read_pred, no_reads)))
    {
        fail("array read without sink must fail");
    }
    // Sad: index with a Bool index fails closed.
    Pred bad_index{.span = Span{},
                   .node = curlee::parser::PredIndex{
                       .array = "a",
                       .index = std::make_unique<Pred>(pred_bool(true))}};
    if (!is_diag(lower_predicate(bad_index, ctx)))
    {
        fail("array read with Bool index must fail");
    }
}

static void check_pred_calls_old_member()
{
    using namespace curlee::verification;
    Solver solver;
    LoweringContext ctx(solver.context());
    ctx.int_vars.emplace("x", solver.context().int_const("x_new"));
    ctx.old_int_vars.emplace("x", solver.context().int_const("x_old"));
    ctx.bool_vars.emplace("b", solver.context().bool_const("b_new"));
    ctx.old_bool_vars.emplace("b", solver.context().bool_const("b_old"));
    Pred old_pred{.span = Span{},
                  .node = curlee::parser::PredOld{
                      .inner = std::make_unique<Pred>(pred_name("b"))}};
    if (is_diag(lower_predicate(old_pred, ctx)))
    {
        fail("old(name) must lower against old bindings");
    }
    // Ghost call: unknown callee and arity mismatch fail; valid call lowers.
    GhostFnTable ghosts;
    ghosts.emplace("sq", GhostFnSig{.result = curlee::types::TypeKind::Int,
                                    .params = {curlee::types::TypeKind::Int},
                                    .param_names = {"v"},
                                    .body = nullptr});
    ctx.ghost_fns = &ghosts;
    std::vector<Pred> call_args;
    call_args.push_back(pred_int("3"));
    Pred call_ok{.span = Span{},
                 .node = curlee::parser::PredCall{.callee = "sq",
                                                  .args = std::move(call_args)}};
    if (is_diag(lower_predicate_int(call_ok, ctx)))
    {
        fail("known ghost call must lower");
    }
    Pred call_unknown{.span = Span{},
                      .node = curlee::parser::PredCall{.callee = "nope",
                                                       .args = {}}};
    if (!is_diag(lower_predicate(call_unknown, ctx)))
    {
        fail("unknown ghost call must fail");
    }
    Pred call_arity{.span = Span{},
                    .node = curlee::parser::PredCall{.callee = "sq", .args = {}}};
    if (!is_diag(lower_predicate(call_arity, ctx)))
    {
        fail("ghost call arity mismatch must fail");
    }
    std::vector<Pred> len_args;
    len_args.push_back(pred_name("x"));
    Pred len_no_meta{.span = Span{},
                     .node = curlee::parser::PredCall{
                         .callee = "len", .args = std::move(len_args)}};
    if (!is_diag(lower_predicate(len_no_meta, ctx)))
    {
        fail("len without array meta must fail");
    }
    // Member read on a tracked struct field lowers; unknown field fails.
    std::unordered_map<std::string_view, StructFieldValue> p_fields;
    p_fields.emplace("x", StructFieldValue{.expr = solver.context().int_const("p_x"),
                                           .kind = curlee::types::TypeKind::Int});
    ctx.struct_field_vars.insert_or_assign("p", std::move(p_fields));
    Pred member{.span = Span{},
                .node = curlee::parser::PredMember{
                    .base = std::make_unique<Pred>(pred_name("p")),
                    .field = "x"}};
    if (is_diag(lower_predicate_int(member, ctx)))
    {
        fail("struct member read must lower");
    }
    Pred member_bad{.span = Span{},
                    .node = curlee::parser::PredMember{
                        .base = std::make_unique<Pred>(pred_name("p")),
                        .field = "zzz"}};
    if (!is_diag(lower_predicate(member_bad, ctx)))
    {
        fail("unknown struct field must fail");
    }
    // Float mention scan: plain int pred has none, float var has one.
    ctx.float_vars.insert("f");
    if (predicate_mentions_float(pred_name("x"), ctx))
    {
        fail("int name must not mention float");
    }
    if (!predicate_mentions_float(pred_name("f"), ctx))
    {
        fail("float var must mention float");
    }
    Pred float_lit{.span = Span{},
                   .node = curlee::parser::PredFloat{.lexeme = "1.5"}};
    if (!predicate_mentions_float(float_lit, ctx))
    {
        fail("float literal must mention float");
    }
}

struct TypedFixture
{
    std::shared_ptr<std::string> source;
    curlee::parser::Program program;
    curlee::types::TypeInfo type_info;
};

static TypedFixture typecheck_or_fail(std::string src, const char* what)
{
    auto owned = std::make_shared<std::string>(std::move(src));
    const auto lexed = curlee::lexer::lex(*owned);
    if (!std::holds_alternative<std::vector<curlee::lexer::Token>>(lexed))
    {
        fail(std::string("lex failed: ") + what);
    }
    const auto& toks = std::get<std::vector<curlee::lexer::Token>>(lexed);
    auto parsed = curlee::parser::parse(toks);
    if (!std::holds_alternative<curlee::parser::Program>(parsed))
    {
        fail(std::string("parse failed: ") + what);
    }
    auto program = std::get<curlee::parser::Program>(std::move(parsed));
    auto typed = curlee::types::type_check(program);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(typed))
    {
        fail(std::string("type-check failed: ") + what);
    }
    return {std::move(owned), std::move(program),
            std::get<curlee::types::TypeInfo>(std::move(typed))};
}

static bool cost_is_diag(const curlee::verification::CostResult& cost,
                         const char* fragment)
{
    if (!std::holds_alternative<curlee::diag::Diagnostic>(cost))
    {
        return false;
    }
    return std::get<curlee::diag::Diagnostic>(cost).message.find(fragment) !=
           std::string::npos;
}

static void check_cost_model()
{
    using namespace curlee::verification;
    // Happy: straight-line function has a numeral cost.
    {
        auto fixture = typecheck_or_fail(
            "fn main() -> Int { let x: Int = 1; return x; }\n", "cost happy");
        z3::context z3ctx;
        LoweringContext lowering(z3ctx);
        CostModel model(z3ctx);
        const std::unordered_map<std::string_view, CostModel::FuelEntry> table;
        const auto cost = model.cost_function(fixture.program.functions.front(),
                                              lowering, table);
        if (!std::holds_alternative<z3::expr>(cost))
        {
            fail("straight-line cost must succeed");
        }
    }
    // Sad: a loop without decreases fails closed.
    {
        auto fixture = typecheck_or_fail(
            "fn main() -> Int { let i: Int = 0;\n"
            "  while (i < 3) { i = i + 1; } return i; }\n",
            "cost loop");
        z3::context z3ctx;
        LoweringContext lowering(z3ctx);
        lowering.int_vars.emplace("i", z3ctx.int_const("i"));
        CostModel model(z3ctx);
        const std::unordered_map<std::string_view, CostModel::FuelEntry> table;
        const auto cost = model.cost_function(fixture.program.functions.front(),
                                              lowering, table);
        if (!cost_is_diag(cost, "decreases"))
        {
            fail("loop without decreases must fail closed on decreases");
        }
    }
    // Happy: a loop with decreases costs successfully.
    {
        auto fixture = typecheck_or_fail(
            "fn main() -> Int { let i: Int = 0;\n"
            "  while (i < 3) [ decreases 3 - i; ] { i = i + 1; } return i; }\n",
            "cost loop decreases");
        z3::context z3ctx;
        LoweringContext lowering(z3ctx);
        lowering.int_vars.emplace("i", z3ctx.int_const("i"));
        CostModel model(z3ctx);
        const std::unordered_map<std::string_view, CostModel::FuelEntry> table;
        const auto cost = model.cost_function(fixture.program.functions.front(),
                                              lowering, table);
        if (!std::holds_alternative<z3::expr>(cost))
        {
            fail("loop with decreases must cost: " +
                 std::get<curlee::diag::Diagnostic>(cost).message);
        }
    }
    // Sad: direct recursion fails closed as unbounded.
    {
        auto fixture = typecheck_or_fail(
            "fn f(n: Int) -> Int [ fuel 100; ] { return f(n); }\n"
            "fn main() -> Int [ fuel 100; ] { return f(1); }\n",
            "cost recursion");
        z3::context z3ctx;
        LoweringContext lowering(z3ctx);
        CostModel model(z3ctx);
        std::unordered_map<std::string_view, CostModel::FuelEntry> table;
        // Register f with its declared bound so the call reaches recursion
        // detection instead of the missing-fuel path.
        const auto& f_fn = fixture.program.functions.front();
        table.emplace("f", CostModel::FuelEntry{.declared_bound =
                                                    &f_fn.fuel_bound.value(),
                                                .decl = &f_fn,
                                                .is_extern = false});
        const auto cost =
            model.cost_function(fixture.program.functions.back(), lowering, table);
        if (!cost_is_diag(cost, "recursive") && !cost_is_diag(cost, "fuel"))
        {
            fail("recursive call must fail closed");
        }
    }
    // Sad: call to a callee with no fuel entry fails closed.
    {
        auto fixture = typecheck_or_fail(
            "fn helper() -> Int { return 1; }\n"
            "fn main() -> Int { return helper(); }\n",
            "cost missing fuel");
        z3::context z3ctx;
        LoweringContext lowering(z3ctx);
        CostModel model(z3ctx);
        const std::unordered_map<std::string_view, CostModel::FuelEntry> table;
        const auto cost = model.cost_function(fixture.program.functions.back(),
                                              lowering, table);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(cost))
        {
            fail("call without fuel entry must fail closed");
        }
    }
}

int main()
{
    check_pred_basics();
    check_pred_forall_index();
    check_pred_calls_old_member();
    check_cost_model();
    std::cout << "OK\n";
    return 0;
}
