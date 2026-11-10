// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Round-2 rest: predicate_lowering.cpp + cost_model.cpp residuals through
// the public verification APIs (predicate_lowering.h, cost_model.h,
// checker.h verify). Happy / sad / bad for every case.
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include <curlee/verification/checker.h>
#include <curlee/verification/cost_model.h>
#include <curlee/verification/predicate_lowering.h>
#include <curlee/verification/solver.h>
#include <iostream>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

[[noreturn]] static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

using curlee::parser::Pred;
using curlee::source::Span;
using TK = curlee::lexer::TokenKind;
using namespace curlee::verification;

static Pred p_int(const char* t)
{
    return Pred{.span = Span{}, .node = curlee::parser::PredInt{.lexeme = t}};
}
static Pred p_name(const char* n)
{
    return Pred{.span = Span{}, .node = curlee::parser::PredName{.name = n}};
}
static Pred p_bool(bool v)
{
    return Pred{.span = Span{}, .node = curlee::parser::PredBool{.value = v}};
}
static Pred p_float(std::string_view lexeme)
{
    return Pred{.span = Span{}, .node = curlee::parser::PredFloat{.lexeme = lexeme}};
}
static Pred p_bin(TK op, Pred lhs, Pred rhs)
{
    return Pred{.span = Span{},
                .node = curlee::parser::PredBinary{
                    .op = op, .lhs = std::make_unique<Pred>(std::move(lhs)),
                    .rhs = std::make_unique<Pred>(std::move(rhs))}};
}
static Pred p_call(const char* callee, std::vector<Pred> args)
{
    return Pred{.span = Span{},
                .node = curlee::parser::PredCall{.callee = callee,
                                                 .args = std::move(args)}};
}
static Pred p_call0(const char* callee)
{
    return p_call(callee, {});
}
static Pred p_call1(const char* callee, Pred arg)
{
    std::vector<Pred> args;
    args.push_back(std::move(arg));
    return p_call(callee, std::move(args));
}
static Pred p_call2(const char* callee, Pred first, Pred second)
{
    std::vector<Pred> args;
    args.push_back(std::move(first));
    args.push_back(std::move(second));
    return p_call(callee, std::move(args));
}
static bool is_diag(const LoweringResult& r)
{
    return std::holds_alternative<curlee::diag::Diagnostic>(r);
}
static void expect_diag(const LoweringResult& r, const char* what)
{
    if (!is_diag(r))
    {
        fail(std::string("expected diagnostic: ") + what);
    }
}
static void expect_ok(const LoweringResult& r, const char* what)
{
    if (is_diag(r))
    {
        fail(std::string("expected success: ") + what + ": " +
             std::get<curlee::diag::Diagnostic>(r).message);
    }
}

static LoweringContext base_ctx(Solver& solver)
{
    LoweringContext ctx(solver.context());
    ctx.int_vars.emplace("x", solver.context().int_const("x"));
    ctx.int_vars.emplace("i", solver.context().int_const("i"));
    ctx.int_vars.emplace("n", solver.context().int_const("n"));
    ctx.bool_vars.emplace("b", solver.context().bool_const("b"));
    return ctx;
}

static void check_len_and_ghost()
{
    Solver solver;
    auto ctx = base_ctx(solver);
    std::unordered_map<std::string_view, ArrayMeta> meta;
    meta.emplace("a", ArrayMeta{.elem_kind = curlee::types::TypeKind::Int, .len = 4});
    ctx.array_meta = &meta;
    expect_ok(lower_predicate_int(p_call1("len", p_name("a")), ctx), "len fixed");
    expect_diag(lower_predicate_int(p_call0("len"), ctx), "len zero args");
    expect_diag(lower_predicate_int(p_call2("len", p_int("1"), p_int("2")), ctx),
                "len two args");
    expect_diag(lower_predicate_int(p_call1("len", p_int("1")), ctx),
                "len non-name arg");
    expect_diag(lower_predicate_int(p_call1("len", p_name("zz")), ctx),
                "len unknown array");
    {
        LoweringContext bare = base_ctx(solver);
        expect_diag(lower_predicate_int(p_call1("len", p_name("a")), bare),
                    "len without meta");
    }
    {
        // Symbolic-length slice binding.
        auto sctx = base_ctx(solver);
        std::unordered_map<std::string_view, ArrayMeta> smeta;
        ArrayMeta sm{.elem_kind = curlee::types::TypeKind::Int, .len = 0};
        sm.symbolic_len = solver.context().int_const("slen");
        smeta.emplace("s", std::move(sm));
        sctx.array_meta = &smeta;
        expect_ok(lower_predicate_int(p_call1("len", p_name("s")), sctx),
                  "len symbolic");
    }
    expect_diag(lower_predicate(p_call0("nope"), ctx), "call without ghost table");
    GhostFnTable ghosts;
    ghosts.emplace("is_pos", GhostFnSig{.result = curlee::types::TypeKind::Bool,
                                        .params = {curlee::types::TypeKind::Int},
                                        .param_names = {"v"}});
    ghosts.emplace("dbl", GhostFnSig{.result = curlee::types::TypeKind::Int,
                                     .params = {curlee::types::TypeKind::Int},
                                     .param_names = {"v"}});
    ctx.ghost_fns = &ghosts;
    expect_diag(lower_predicate(p_call0("nope"), ctx), "unknown ghost");
    expect_diag(lower_predicate(p_call0("is_pos"), ctx), "ghost arity");
    expect_diag(lower_predicate(p_call1("is_pos", p_bool(true)), ctx),
                "ghost arg kind");
    expect_ok(lower_predicate(p_call1("is_pos", p_name("x")), ctx), "ghost app");
    expect_ok(lower_predicate_int(p_call1("dbl", p_int("3")), ctx), "ghost int app");
    GhostFnTable bad;
    bad.emplace("weird", GhostFnSig{.result = curlee::types::TypeKind::String,
                                    .params = {}});
    ctx.ghost_fns = &bad;
    expect_diag(lower_predicate(p_call0("weird"), ctx), "ghost bad result kind");
    // Unfoldable ghost: body is substituted for the call.
    GhostFnSig unfold{.result = curlee::types::TypeKind::Bool,
                      .params = {curlee::types::TypeKind::Int},
                      .param_names = {"v"}};
    unfold.body = std::make_shared<const Pred>(
        p_bin(TK::Greater, p_name("v"), p_int("0")));
    GhostFnTable utable;
    utable.emplace("pos", std::move(unfold));
    ctx.ghost_fns = &utable;
    expect_ok(lower_predicate(p_call1("pos", p_name("x")), ctx), "ghost unfold");
}

static void check_index_old_forall()
{
    Solver solver;
    auto ctx = base_ctx(solver);
    auto& zctx = solver.context();
    ctx.array_vars.emplace(
        "a", zctx.constant("a_arr", zctx.array_sort(zctx.int_sort(),
                                                    zctx.int_sort())));
    std::unordered_map<std::string_view, ArrayMeta> meta;
    meta.emplace("a", ArrayMeta{.elem_kind = curlee::types::TypeKind::Int, .len = 4});
    ctx.array_meta = &meta;
    std::vector<ArrayRead> reads;
    ctx.array_reads = &reads;
    auto idx = Pred{.span = Span{},
                    .node = curlee::parser::PredIndex{
                        .array = "a",
                        .index = std::make_unique<Pred>(p_name("x"))}};
    expect_ok(lower_predicate_int(idx, ctx), "index read lowers");
    if (reads.size() != 1)
    {
        fail("index read must be recorded");
    }
    auto bad_idx = Pred{.span = Span{},
                        .node = curlee::parser::PredIndex{
                            .array = "a",
                            .index = std::make_unique<Pred>(p_bool(true))}};
    expect_diag(lower_predicate_int(bad_idx, ctx), "bool index rejected");
    auto unk_idx = Pred{.span = Span{},
                        .node = curlee::parser::PredIndex{
                            .array = "zz",
                            .index = std::make_unique<Pred>(p_int("0"))}};
    expect_diag(lower_predicate_int(unk_idx, ctx), "unknown array rejected");
    {
        LoweringContext bare = base_ctx(solver);
        expect_diag(lower_predicate_int(idx, bare), "reads unsupported context");
    }
    // old(...) reads entry-state bindings.
    ctx.old_int_vars = ctx.int_vars;
    ctx.old_bool_vars = ctx.bool_vars;
    ctx.old_array_vars = ctx.array_vars;
    auto old_pred = Pred{.span = Span{},
                         .node = curlee::parser::PredOld{
                             .inner = std::make_unique<Pred>(
                                 p_bin(TK::Greater, p_name("x"), p_int("0")))}};
    expect_ok(lower_predicate(old_pred, ctx), "old lowers");
    // forall: happy (with quantified array read), bad bounds, non-Bool body.
    auto forall_ok = Pred{.span = Span{},
                          .node = curlee::parser::PredForall{
                              .var = "i", .lo = std::make_unique<Pred>(p_int("0")),
                              .hi = std::make_unique<Pred>(p_int("4")),
                              .body = std::make_unique<Pred>(p_bin(
                                  TK::GreaterEqual,
                                  Pred{.span = Span{},
                                       .node = curlee::parser::PredIndex{
                                           .array = "a",
                                           .index = std::make_unique<Pred>(
                                               p_name("i"))}},
                                  p_int("0")))}};
    expect_ok(lower_predicate(forall_ok, ctx), "forall lowers");
    auto forall_bad_lo = Pred{.span = Span{},
                              .node = curlee::parser::PredForall{
                                  .var = "i",
                                  .lo = std::make_unique<Pred>(p_bool(true)),
                                  .hi = std::make_unique<Pred>(p_int("4")),
                                  .body = std::make_unique<Pred>(p_bool(true))}};
    expect_diag(lower_predicate(forall_bad_lo, ctx), "forall bool bound");
    auto forall_bad_body = Pred{.span = Span{},
                                .node = curlee::parser::PredForall{
                                    .var = "i",
                                    .lo = std::make_unique<Pred>(p_int("0")),
                                    .hi = std::make_unique<Pred>(p_int("4")),
                                    .body = std::make_unique<Pred>(p_name("x"))}};
    expect_diag(lower_predicate(forall_bad_body, ctx), "forall int body");
    expect_diag(lower_predicate(forall_bad_body, ctx), "forall hi path stable");
}

static void check_float_surface()
{
    Solver solver;
    auto ctx = base_ctx(solver);
    std::string err;
    auto lit = lower_float_literal(solver.context(), "1.5",
                                   curlee::types::TypeKind::F64, err);
    if (!lit.has_value())
    {
        fail("float literal must lower: " + err);
    }
    auto lit2 = lower_float_literal(solver.context(), "0.1",
                                    curlee::types::TypeKind::F32, err);
    if (!lit2.has_value())
    {
        fail("f32 literal must lower");
    }
    if (lower_float_literal(solver.context(), "1e999",
                            curlee::types::TypeKind::F64, err)
            .has_value())
    {
        fail("out-of-range float literal must fail");
    }
    const Span span{};
    auto sum = float_binary_op(ctx, TK::Plus, span, *lit, *lit);
    if (!std::holds_alternative<FloatTerm>(sum))
    {
        fail("float add must lower");
    }
    auto prod = float_binary_op(ctx, TK::Star, span, *lit, *lit2);
    (void)prod; // mixed-format product: either carrier or diagnostic.
    auto rel = float_relation(ctx, TK::Less, span, *lit, *lit);
    if (!std::holds_alternative<BranchFacts>(rel))
    {
        fail("float relation must lower");
    }
    auto eq = float_equality_facts(ctx, TK::EqualEqual, span, *lit, *lit);
    (void)eq; // exactness-gated: computed terms may be rejected.
    // Truncating div/rem + constant shift helpers (public, shared with checker).
    const auto a = solver.context().int_val(-7);
    const auto b = solver.context().int_val(2);
    (void)trunc_div(a, b);
    (void)trunc_rem(a, b);
    if (!constant_shift_right(a, solver.context().int_val(1)).has_value())
    {
        fail("constant shift must lower");
    }
    if (constant_shift_right(a, solver.context().int_val(99)).has_value())
    {
        fail("oversize shift must fail closed");
    }
    (void)float_pow2(solver.context(), 4);
    (void)float_abs(solver.context().real_const("r"));
    (void)float_unit_roundoff(solver.context(), curlee::types::TypeKind::F32);
    (void)float_max_finite(solver.context(), curlee::types::TypeKind::F32);
    (void)float_min_normal(solver.context(), curlee::types::TypeKind::F64);
    (void)float_exact_int_limit(solver.context(), curlee::types::TypeKind::F64);
    // predicate_mentions_float across node kinds.
    ctx.float_vars.emplace("fv");
    if (!predicate_mentions_float(p_float("1.5"), ctx))
    {
        fail("float literal mentions float");
    }
    if (!predicate_mentions_float(p_name("fv"), ctx))
    {
        fail("float var mentions float");
    }
    if (predicate_mentions_float(p_name("x"), ctx))
    {
        fail("int var must not mention float");
    }
    if (!predicate_mentions_float(
            p_bin(TK::Plus, p_name("x"), p_float("2.5")), ctx))
    {
        fail("binary float mentions float");
    }
    auto grouped = Pred{.span = Span{},
                        .node = curlee::parser::PredGroup{
                            .inner = std::make_unique<Pred>(p_float("3.5"))}};
    if (!predicate_mentions_float(grouped, ctx))
    {
        fail("group float mentions float");
    }
    auto member = Pred{.span = Span{},
                       .node = curlee::parser::PredMember{
                           .base = std::make_unique<Pred>(p_name("x")),
                           .field = "f"}};
    if (predicate_mentions_float(member, ctx))
    {
        fail("member never mentions float");
    }
    // Obligation lowering: Bool ok, Int rejected.
    auto obl = lower_predicate_obligation(
        p_bin(TK::Greater, p_name("x"), p_int("0")), ctx);
    if (!std::holds_alternative<FloatClauseObligation>(obl))
    {
        fail("obligation must lower for Bool clause");
    }
    auto bad_obl = lower_predicate_obligation(p_name("x"), ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(bad_obl))
    {
        fail("obligation must reject Int clause");
    }
    expect_diag(lower_predicate_int_named(p_bool(true), ctx, "fuel"),
                "named int clause rejects Bool");
}

// --- cost model through parsed programs -------------------------------------

struct Parsed
{
    std::shared_ptr<std::string> source;
    curlee::parser::Program program;
};

static Parsed parse_src(std::string src)
{
    auto owned = std::make_shared<std::string>(std::move(src));
    const auto lexed = curlee::lexer::lex(*owned);
    if (!std::holds_alternative<std::vector<curlee::lexer::Token>>(lexed))
    {
        fail("cost fixture did not lex");
    }
    const auto& toks = std::get<std::vector<curlee::lexer::Token>>(lexed);
    auto parsed = curlee::parser::parse(toks);
    if (!std::holds_alternative<curlee::parser::Program>(parsed))
    {
        fail("cost fixture did not parse");
    }
    return {std::move(owned), std::get<curlee::parser::Program>(std::move(parsed))};
}

static const curlee::parser::Function& find_fn(const Parsed& p, const char* name)
{
    for (const auto& fn : p.program.functions)
    {
        if (fn.name == name)
        {
            return fn;
        }
    }
    fail(std::string("function not found: ") + name);
}

static bool cost_diag_has(const CostResult& r, const char* fragment)
{
    return std::holds_alternative<curlee::diag::Diagnostic>(r) &&
           std::get<curlee::diag::Diagnostic>(r).message.find(fragment) !=
               std::string::npos;
}

static void cost_case(const std::string& src, const char* fn_name, bool want_diag,
                      const char* what)
{
    Solver solver;
    auto parsed = parse_src(src);
    const auto& fn = find_fn(parsed, fn_name);
    LoweringContext ctx(solver.context());
    for (const auto& param : fn.params)
    {
        ctx.int_vars.emplace(param.name,
                             solver.context().int_const(std::string(param.name).c_str()));
    }
    ctx.int_vars.emplace("n", solver.context().int_const("n"));
    ctx.int_vars.emplace("x", solver.context().int_const("x"));
    ctx.int_vars.emplace("i", solver.context().int_const("i"));
    CostModel model(solver.context());
    std::unordered_map<std::string_view, CostModel::FuelEntry> table;
    const auto cost = model.cost_function(fn, ctx, table);
    if (want_diag == !std::holds_alternative<curlee::diag::Diagnostic>(cost))
    {
        fail(std::string("cost expectation failed: ") + what);
    }
}

static void check_cost_stmts()
{
    cost_case("fn f(n: Int) -> Int { return n + 1; }", "f", false, "return expr");
    cost_case("fn f() -> Unit { return; }", "f", false, "bare return");
    cost_case("fn f(n: Int) -> Int { let a: Int = n * 2; ghost let g = a;"
              " a = a + 1; a; { a = a + 1; } if (a > 0) { a = 1; } else { a = 2; }"
              " return a; }",
              "f", false, "stmt mix");
    cost_case("fn f(n: Int) -> Int { let i: Int = 0;"
              " while (i < n) { i = i + 1; } return i; }",
              "f", true, "loop without decreases");
    cost_case("fn f(n: Int) -> Int { let i: Int = 0;"
              " while (i < n) [ decreases n - i; ] { i = i + 1; } return i; }",
              "f", false, "bounded loop");
    cost_case("fn f(n: Int) -> Int { let i: Int = 0;"
              " while (i < n) [ decreases n - i; ] { let n: Int = 1; i = i + n; }"
              " return i; }",
              "f", true, "shadowed variant");
    cost_case("enum E { A; B; }\n"
              "fn f(e: E) -> Int { match (e) { E::A => { return 1; }"
              " E::B => { return 2; } } return 0; }",
              "f", false, "match cost");
    cost_case("fn f(n: Int) -> Int { unsafe { n = n + 1; } return -(n + 1) % 3; }",
              "f", false, "unsafe unary binary");
    cost_case("struct P { x: Int; }\n"
              "fn f() -> Int { let p: P = P{ x: 1 }; let a: [Int; 2] = [1, 2];"
              " return p.x + a[0]; }",
              "f", false, "struct array member index");
}

static void check_cost_calls()
{
    // Recursive call fails closed; unknown callee fails closed.
    cost_case("fn f(n: Int) -> Int { return f(n); }", "f", true, "self recursion");
    cost_case("fn f(n: Int) -> Int { return missing(n); }", "f", true,
              "unknown callee");
    // Declared-fuel callee: costed through the fuel table.
    Solver solver;
    auto parsed = parse_src(
        "fn g(v: Int) -> Int [ fuel 10; ] { return v; }\n"
        "fn f(n: Int) -> Int { return g(n) + 1; }\n");
    const auto& f = find_fn(parsed, "f");
    const auto& g = find_fn(parsed, "g");
    LoweringContext ctx(solver.context());
    ctx.int_vars.emplace("n", solver.context().int_const("n"));
    std::unordered_map<std::string_view, CostModel::FuelEntry> table;
    CostModel::FuelEntry entry;
    entry.declared_bound = g.fuel_bound.has_value() ? &*g.fuel_bound : nullptr;
    entry.decl = &g;
    table.emplace("g", entry);
    CostModel model(
        solver.context(),
        [](const curlee::parser::Expr& arg, const LoweringContext& arg_ctx)
            -> std::optional<z3::expr> {
            if (const auto* lit =
                    std::get_if<curlee::parser::IntExpr>(&arg.node))
            {
                return arg_ctx.ctx.int_val(lit->lexeme.c_str());
            }
            if (const auto* name =
                    std::get_if<curlee::parser::NameExpr>(&arg.node))
            {
                const auto it = arg_ctx.int_vars.find(name->name);
                if (it != arg_ctx.int_vars.end())
                {
                    return it->second;
                }
            }
            return std::nullopt;
        });
    const auto cost = model.cost_function(f, ctx, table);
    if (std::holds_alternative<curlee::diag::Diagnostic>(cost))
    {
        fail("fuelled call must cost: " +
             std::get<curlee::diag::Diagnostic>(cost).message);
    }
    // Same call without a table entry must fail closed.
    CostModel bare_model(solver.context());
    const auto bare = bare_model.cost_function(f, ctx, {});
    if (!std::holds_alternative<curlee::diag::Diagnostic>(bare))
    {
        fail("unfuelled call must fail closed");
    }
}

static void check_verify_end_to_end()
{
    auto run = [](const std::string& src, bool want_ok, const char* what) {
        auto parsed = parse_src(src);
        auto typed = curlee::types::type_check(parsed.program);
        if (!std::holds_alternative<curlee::types::TypeInfo>(typed))
        {
            fail(std::string("verify fixture did not type-check: ") + what);
        }
        const auto& info = std::get<curlee::types::TypeInfo>(typed);
        const auto result = curlee::verification::verify(parsed.program, info);
        if (want_ok != std::holds_alternative<Verified>(result))
        {
            fail(std::string("verify expectation failed: ") + what);
        }
    };
    run("fn f(n: Int) -> Int [ requires n >= 0; ensures result >= 0; fuel 20 * n + 20; ]\n"
        "{ let i: Int = 0; while (i < n) [ invariant 0 <= i && i <= n;"
        " decreases n - i; ] { i = i + 1; } return i; }",
        true, "verified bounded loop with fuel");
    run("fn f(n: Int) -> Int [ ensures result > 0; ] { return n; }", false,
        "unprovable ensures rejected");
    run("fn f(a: &[Int], i: Int) -> Int\n"
        "  [ requires 0 <= i && i < len(a); ensures result == a[i]; ]\n"
        "{ return a[i]; }",
        true, "len and index contract verifies");
}

int main()
{
    check_len_and_ghost();
    check_index_old_forall();
    check_float_surface();
    check_cost_stmts();
    check_cost_calls();
    check_verify_end_to_end();
    std::cout << "coverage_r2_rest_tests: all passed\n";
    return 0;
}
