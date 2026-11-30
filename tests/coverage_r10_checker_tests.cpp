// SPDX-License-Identifier: Apache-2.0
// Coverage round 10 (FINAL residual, checker + verification rest):
// reachable arms left uncovered in the fresh gcovr JSON
// (/tmp/r10/checker_before.json, coverage.sh filters, full ctest).
// Direct predicate_lowering / cost_model / static-effects API drives
// plus verify() programs. Artifact arms are excluded in the sources.
#include "../src/verification/checker_literals.h"
#include "../src/verification/predicate_lowering_string.h"
#include "../src/verification/static_effects_detail.h"
#include "../src/verification/total_expr_totality.h"
#include "verification_checker_test_support.h"
#include "verification_cost_model_test_support.h"
#include <curlee/verification/cost_model.h>
#include <curlee/verification/ghost_unfold.h>
#include <curlee/verification/predicate_lowering.h>
#include <curlee/verification/solver.h>
#include <curlee/verification/static_effects.h>
#include <curlee/verification/total_expr_pred.h>

static void check(bool v, const char* what)
{
    if (!v)
    {
        std::cerr << "FAIL: " << what << "\n";
        std::exit(1);
    }
}
using curlee::parser::Expr;
using curlee::parser::Pred;
using curlee::source::Span;
namespace cd = curlee::verification::checker_detail;
namespace ver = curlee::verification;
using curlee::lexer::TokenKind;

static Pred pred(auto node)
{
    return Pred{.span = Span{}, .node = std::move(node)};
}
static Pred p_int(const char* t)
{
    return pred(curlee::parser::PredInt{std::string(t)});
}
static Pred p_bool(bool v)
{
    return pred(curlee::parser::PredBool{v});
}
static Pred p_name(const char* n)
{
    return pred(curlee::parser::PredName{n});
}
static Pred p_float(const char* t)
{
    return pred(curlee::parser::PredFloat{t});
}
static Pred p_string(const char* t)
{
    return pred(curlee::parser::PredString{std::string_view(t)});
}
static Pred p_call(const char* c, std::vector<Pred> args)
{
    return pred(curlee::parser::PredCall{c, std::move(args)});
}
static Pred p_call1(const char* c, Pred arg)
{
    std::vector<Pred> args;
    args.push_back(std::move(arg));
    return p_call(c, std::move(args));
}
static Pred p_call2(const char* c, Pred first, Pred second)
{
    std::vector<Pred> args;
    args.push_back(std::move(first));
    args.push_back(std::move(second));
    return p_call(c, std::move(args));
}
static Pred p_bin(TokenKind op, Pred lhs, Pred rhs)
{
    return pred(curlee::parser::PredBinary{
        op, std::make_unique<Pred>(std::move(lhs)),
        std::make_unique<Pred>(std::move(rhs))});
}
static bool is_diag(const ver::LoweringResult& r)
{
    return std::holds_alternative<curlee::diag::Diagnostic>(r);
}

static ver::LoweringContext base_ctx(ver::Solver& s)
{
    ver::LoweringContext ctx(s.context());
    ctx.int_vars.emplace("x", s.context().int_const("x"));
    ctx.bool_vars.emplace("b", s.context().bool_const("b"));
    ctx.old_int_vars.emplace("x", s.context().int_const("old_x"));
    ver::FloatTerm ft{s.context().real_val("3/2"),
                      s.context().real_val(0)};
    ft.exact = true;
    ft.lexeme = "1.5";
    ctx.float_terms.emplace("f", ft);
    ctx.float_vars.insert("u");
    ctx.result_float = ft;
    return ctx;
}

static void check_len_ghost_arms()
{
    ver::Solver solver;
    auto ctx = base_ctx(solver);
    check(is_diag(ver::lower_predicate_int(p_call("len", {}), ctx)),
          "len arity");
    check(is_diag(ver::lower_predicate_int(
              p_call1("len", p_int("1")), ctx)),
          "len non-name");
    check(is_diag(ver::lower_predicate_int(
              p_call1("len", p_name("a")), ctx)),
          "len no meta");
    std::unordered_map<std::string_view, ver::ArrayMeta> meta;
    meta.emplace("a", ver::ArrayMeta{.len = 4});
    ctx.array_meta = &meta;
    check(is_diag(ver::lower_predicate_int(
              p_call1("len", p_name("zz")), ctx)),
          "len unknown array");
    check(is_diag(ver::lower_predicate_int(p_call("nope", {}), ctx)),
          "call without ghost table");
    ver::GhostFnTable ghosts;
    ghosts.emplace("one", ver::GhostFnSig{
                              .result = curlee::types::TypeKind::Int,
                              .params = {curlee::types::TypeKind::Int},
                              .param_names = {"v"}});
    ghosts.emplace("pred", ver::GhostFnSig{
                               .result = curlee::types::TypeKind::Bool,
                               .params = {curlee::types::TypeKind::Int},
                               .param_names = {"v"}});
    ghosts.emplace("unit", ver::GhostFnSig{
                               .result = curlee::types::TypeKind::Unit});
    ctx.ghost_fns = &ghosts;
    check(is_diag(ver::lower_predicate_int(p_call("nope", {}), ctx)),
          "unknown ghost");
    check(is_diag(ver::lower_predicate_int(p_call("one", {}), ctx)),
          "ghost arity zero");
    check(is_diag(ver::lower_predicate_int(
              p_call2("one", p_int("1"), p_int("2")), ctx)),
          "ghost arity two");
    check(is_diag(ver::lower_predicate_int(
              p_call1("one", p_bool(true)), ctx)),
          "ghost arg type mismatch");
    check(is_diag(ver::lower_predicate_int(
              p_call1("one", p_name("zz")), ctx)),
          "ghost arg lowering fails");
    check(is_diag(ver::lower_predicate_int(p_call("unit", {}), ctx)),
          "ghost unit result");
    check(!is_diag(ver::lower_predicate_int(
              p_call1("one", p_int("3")), ctx)),
          "ghost int application");
    check(!is_diag(ver::lower_predicate(
              p_call1("pred", p_int("3")), ctx)),
          "ghost bool application");
}

static void check_unfold_arms()
{
    ver::Solver solver;
    auto ctx = base_ctx(solver);
    ver::GhostFnTable ghosts;
    auto body_ok = std::make_shared<const Pred>(p_bin(
        TokenKind::Plus, p_name("v"), p_int("1")));
    ghosts.emplace("inc", ver::GhostFnSig{
                              .result = curlee::types::TypeKind::Int,
                              .params = {curlee::types::TypeKind::Int},
                              .param_names = {"v"},
                              .body = body_ok});
    auto body_err = std::make_shared<const Pred>(p_name("zz"));
    ghosts.emplace("bad", ver::GhostFnSig{
                              .result = curlee::types::TypeKind::Int,
                              .params = {curlee::types::TypeKind::Int},
                              .param_names = {"v"},
                              .body = body_err});
    auto body_bool = std::make_shared<const Pred>(p_bool(true));
    ghosts.emplace("wrong", ver::GhostFnSig{
                                .result = curlee::types::TypeKind::Int,
                                .params = {curlee::types::TypeKind::Int},
                                .param_names = {"v"},
                                .body = body_bool});
    ctx.ghost_fns = &ghosts;
    check(!is_diag(ver::lower_predicate_int(
              p_call1("inc", p_int("2")), ctx)),
          "unfold success");
    check(is_diag(ver::lower_predicate_int(
              p_call1("bad", p_int("2")), ctx)),
          "unfold body error");
    check(is_diag(ver::lower_predicate_int(
              p_call1("wrong", p_int("2")), ctx)),
          "unfold wrong return kind");
}

static void check_index_old_forall_arms()
{
    ver::Solver solver;
    auto ctx = base_ctx(solver);
    auto idx_a = pred(curlee::parser::PredIndex{
        "a", std::make_unique<Pred>(p_int("1"))});
    check(is_diag(ver::lower_predicate_int(idx_a, ctx)),
          "index without reads sink");
    std::vector<ver::ArrayRead> reads;
    ctx.array_reads = &reads;
    check(is_diag(ver::lower_predicate_int(idx_a, ctx)),
          "index unknown array");
    std::unordered_map<std::string_view, ver::ArrayMeta> meta;
    meta.emplace("a", ver::ArrayMeta{.len = 4});
    ctx.array_meta = &meta;
    check(is_diag(ver::lower_predicate_int(idx_a, ctx)),
          "index meta without var");
    ctx.array_vars.emplace("a", solver.context().constant(
        "a", solver.context().array_sort(solver.context().int_sort(),
                                         solver.context().int_sort())));
    auto idx_bad = pred(curlee::parser::PredIndex{
        "a", std::make_unique<Pred>(p_name("zz"))});
    check(is_diag(ver::lower_predicate_int(idx_bad, ctx)),
          "index expr fails");
    auto idx_bool = pred(curlee::parser::PredIndex{
        "a", std::make_unique<Pred>(p_bool(true))});
    check(is_diag(ver::lower_predicate_int(idx_bool, ctx)),
          "index must be int");
    ctx.read_guard = solver.context().bool_val(true);
    check(!is_diag(ver::lower_predicate_int(idx_a, ctx)),
          "index with guard");
    check(!reads.empty(), "index recorded read");
    auto old_x = pred(curlee::parser::PredOld{
        std::make_unique<Pred>(p_name("x"))});
    check(!is_diag(ver::lower_predicate_int(old_x, ctx)), "old int");
    auto forall = [&](Pred lo, Pred hi, Pred body) {
        return pred(curlee::parser::PredForall{
            "i", std::make_unique<Pred>(std::move(lo)),
            std::make_unique<Pred>(std::move(hi)),
            std::make_unique<Pred>(std::move(body))});
    };
    check(is_diag(ver::lower_predicate(
              forall(p_name("zz"), p_int("3"), p_bool(true)), ctx)),
          "forall lo fails");
    check(is_diag(ver::lower_predicate(
              forall(p_bool(true), p_int("3"), p_bool(true)), ctx)),
          "forall lo not int");
    check(is_diag(ver::lower_predicate(
              forall(p_int("0"), p_name("zz"), p_bool(true)), ctx)),
          "forall hi fails");
    check(is_diag(ver::lower_predicate(
              forall(p_int("0"), p_int("3"), p_name("zz")), ctx)),
          "forall body fails");
    check(is_diag(ver::lower_predicate(
              forall(p_int("0"), p_int("3"), p_int("1")), ctx)),
          "forall body not bool");
    auto read_body = p_bin(
        TokenKind::Greater,
        pred(curlee::parser::PredIndex{
            "a", std::make_unique<Pred>(p_name("i"))}),
        p_int("0"));
    check(!is_diag(ver::lower_predicate(
              forall(p_int("0"), p_int("3"), std::move(read_body)),
              ctx)),
          "forall with read");
    ver::Solver s2;
    auto plain = base_ctx(s2);
    check(!is_diag(ver::lower_predicate(
              pred(curlee::parser::PredForall{
                  "i", std::make_unique<Pred>(p_int("0")),
                  std::make_unique<Pred>(p_int("3")),
                  std::make_unique<Pred>(p_bool(true))}),
              plain)),
          "forall without reads sink");
}

static void check_float_mention_arms()
{
    ver::Solver solver;
    auto ctx = base_ctx(solver);
    check(ver::predicate_mentions_float(p_float("1.5"), ctx),
          "mention float literal");
    check(ver::predicate_mentions_float(p_name("result"), ctx),
          "mention result float");
    check(ver::predicate_mentions_float(p_name("f"), ctx),
          "mention modelled float");
    check(ver::predicate_mentions_float(p_name("u"), ctx),
          "mention unmodelled float");
    check(!ver::predicate_mentions_float(p_name("x"), ctx),
          "mention int name");
    check(ver::predicate_mentions_float(
              p_call1("g", p_float("2.5")), ctx),
          "mention call float arg");
    check(!ver::predicate_mentions_float(
              p_call1("g", p_int("2")), ctx),
          "mention call int arg");
    auto unary = pred(curlee::parser::PredUnary{
        TokenKind::Bang, std::make_unique<Pred>(p_float("1.5"))});
    check(ver::predicate_mentions_float(unary, ctx), "mention unary");
    check(ver::predicate_mentions_float(
              p_bin(TokenKind::Plus, p_int("1"), p_float("1.5")), ctx),
          "mention binary rhs");
    auto group = pred(curlee::parser::PredGroup{
        std::make_unique<Pred>(p_float("1.5"))});
    check(ver::predicate_mentions_float(group, ctx), "mention group");
    auto index = pred(curlee::parser::PredIndex{
        "a", std::make_unique<Pred>(p_float("1.5"))});
    check(ver::predicate_mentions_float(index, ctx), "mention index");
    auto oldp = pred(curlee::parser::PredOld{
        std::make_unique<Pred>(p_float("1.5"))});
    check(ver::predicate_mentions_float(oldp, ctx), "mention old");
    auto forall = pred(curlee::parser::PredForall{
        "i", std::make_unique<Pred>(p_int("0")),
        std::make_unique<Pred>(p_float("9.5")),
        std::make_unique<Pred>(p_bool(true))});
    check(ver::predicate_mentions_float(forall, ctx), "mention forall");
    auto member = pred(curlee::parser::PredMember{
        std::make_unique<Pred>(p_name("x")), "fld"});
    check(!ver::predicate_mentions_float(member, ctx),
          "mention member never float");
    // A string literal is never the float carrier: the PredString
    // instantiation falls through to false.
    check(!ver::predicate_mentions_float(p_string("\"s\""), ctx),
          "mention string never float");
    ver::FloatTerm one{solver.context().real_val(1),
                       solver.context().real_val(0)};
    one.exact = true;
    ver::FloatTerm two{solver.context().real_val(2),
                       solver.context().real_val(0)};
    two.exact = true;
    check(std::holds_alternative<curlee::diag::Diagnostic>(
              ver::float_binary_op(ctx, TokenKind::Percent, Span{},
                                   one, two)),
          "float percent diag");
    check(std::holds_alternative<curlee::diag::Diagnostic>(
              ver::float_relation(ctx, TokenKind::Plus, Span{},
                                  one, two)),
          "float relation bad op");
    ver::FloatTerm computed = two;
    computed.exact = false;
    check(std::holds_alternative<curlee::diag::Diagnostic>(
              ver::float_equality_facts(ctx, TokenKind::EqualEqual,
                                        Span{}, one, computed)),
          "float equality computed diag");
}

static void check_predicate_entry_arms()
{
    ver::Solver solver;
    auto ctx = base_ctx(solver);
    check(!is_diag(ver::lower_predicate(p_bool(true), ctx)),
          "lower_predicate bool");
    check(is_diag(ver::lower_predicate(p_int("1"), ctx)),
          "lower_predicate int diag");
    check(is_diag(ver::lower_predicate(p_name("zz"), ctx)),
          "lower_predicate unknown diag");
    // len(result) with no string result in scope misses the result fast
    // path and fails closed below: the result-introducing arm only fires
    // for string-typed results.
    check(is_diag(ver::lower_predicate(p_call1("len", p_name("result")), ctx)),
          "lower_predicate len result without string");
    // Quote-less lexemes cannot come from the lexer (read_quoted consumes
    // both quotes); the decoder still fails closed on forged input, whether
    // the opening or the closing quote is missing.
    {
        std::string error;
        check(!curlee::verification::string_detail::decode_string_literal(
                  "abc", error)
                   .has_value() &&
                  error == "malformed string literal",
              "decode quote-less literal fails closed");
    }
    {
        std::string error;
        check(!curlee::verification::string_detail::decode_string_literal(
                  "\"abc", error)
                   .has_value() &&
                  error == "malformed string literal",
              "decode unterminated literal fails closed");
    }
    std::vector<ver::FloatTerm> log;
    ctx.float_term_log = &log;
    auto obligation = ver::lower_predicate_obligation(p_bool(true), ctx);
    check(std::holds_alternative<ver::FloatClauseObligation>(obligation),
          "obligation with term log");
    check(!is_diag(ver::lower_predicate_int_named(p_int("7"), ctx,
                                                  "fuel")),
          "int_named ok");
    check(is_diag(ver::lower_predicate_int_named(p_bool(true), ctx,
                                                 "fuel")),
          "int_named not int");
    // Guarded lowering: the rhs of && is lowered under the lhs facts,
    // and a non-Bool lhs still reaches the guard helper first.
    std::vector<ver::ArrayRead> reads;
    std::unordered_map<std::string_view, ver::ArrayMeta> meta;
    meta.emplace("a", ver::ArrayMeta{.len = 4});
    ctx.array_meta = &meta;
    ctx.array_reads = &reads;
    ctx.array_vars.emplace("a", solver.context().constant(
        "a2", solver.context().array_sort(solver.context().int_sort(),
                                          solver.context().int_sort())));
    auto guarded = p_bin(
        TokenKind::AndAnd,
        p_bin(TokenKind::Greater, p_name("x"), p_int("0")),
        p_bin(TokenKind::Greater,
              pred(curlee::parser::PredIndex{
                  "a", std::make_unique<Pred>(p_int("0"))}),
              p_int("0")));
    check(!is_diag(ver::lower_predicate(guarded, ctx)), "guarded and");
    auto guarded_or = p_bin(
        TokenKind::OrOr,
        p_bin(TokenKind::Less, p_name("x"), p_int("0")),
        p_bin(TokenKind::Greater,
              pred(curlee::parser::PredIndex{
                  "a", std::make_unique<Pred>(p_int("1"))}),
              p_int("0")));
    check(!is_diag(ver::lower_predicate(guarded_or, ctx)), "guarded or");
}

static void check_literals_and_totality()
{
    check(!cd::parse_array_length_lexeme("0x").has_value(),
          "bare hex prefix");
    check(!cd::parse_array_length_lexeme("0Xg").has_value(),
          "bad hex digits");
    check(cd::parse_array_length_lexeme("0xff") == 255, "hex value");
    check(cd::mul_decimal_small("999", 16) == "15984", "mul carry");
    check(cd::mul_decimal_small("5", 2) == "10", "mul small");
    check(cd::add_decimal_small("999", 15) == "1014", "add carry");
    check(cd::add_decimal_small("100", 0) == "100", "add zero");
    check(curlee::verification::detail::decimal_of("0XFF") == "255",
          "decimal_of hex cap");
    ver::NameSet params{"x"}, ghosts{};
    auto expr = [](auto node) {
        Expr e;
        e.node = std::move(node);
        return e;
    };
    auto e_int = [&](const char* t) {
        return expr(curlee::parser::IntExpr{std::string(t)});
    };
    auto e_name = [&](const char* n) {
        return expr(curlee::parser::NameExpr{n});
    };
    auto binary = [&](TokenKind op, Expr lhs, Expr rhs) {
        return expr(curlee::parser::BinaryExpr{
            op, std::make_unique<Expr>(std::move(lhs)),
            std::make_unique<Expr>(std::move(rhs))});
    };
    auto grouped = [&](Expr inner) {
        return expr(curlee::parser::GroupExpr{
            std::make_unique<Expr>(std::move(inner))});
    };
    auto negated = [&](Expr inner) {
        return expr(curlee::parser::UnaryExpr{
            TokenKind::Minus,
            std::make_unique<Expr>(std::move(inner))});
    };
    check(ver::total_expr_to_pred(
              binary(TokenKind::Slash, e_name("x"), grouped(e_int("2"))),
              params, ghosts)
              .has_value(),
          "grouped nonzero divisor");
    check(!ver::total_expr_to_pred(
               binary(TokenKind::Percent, e_name("x"), negated(e_int("2"))),
               params, ghosts)
               .has_value(),
          "negated divisor not literal");
    check(!ver::total_expr_to_pred(
               binary(TokenKind::Percent, e_name("x"), e_int("0")),
               params, ghosts)
               .has_value(),
          "zero percent divisor");
    check(ver::total_expr_to_pred(
              binary(TokenKind::Star, negated(grouped(e_int("3"))),
                     e_name("x")),
              params, ghosts)
              .has_value(),
          "literal star factor");
    check(!ver::total_expr_to_pred(
               binary(TokenKind::Star, e_name("x"), e_name("x")), params,
               ghosts)
               .has_value(),
          "param times param not total");
}

static void check_cost_arms()
{
    namespace cm = cost_model_test;
    auto cost_ok = [](const std::string& src, bool want_expr,
                      const char* what) {
        auto prog = cm::parse_and_typecheck(src);
        z3::context zctx;
        ver::LoweringContext lowering(zctx);
        lowering.int_vars.emplace("i", zctx.int_const("i"));
        lowering.int_vars.emplace("n", zctx.int_const("n"));
        ver::CostModel model(zctx);
        const std::unordered_map<std::string_view,
                                 ver::CostModel::FuelEntry>
            table;
        auto res = model.cost_function(prog.program.functions.back(),
                                       lowering, table);
        check(std::holds_alternative<z3::expr>(res) == want_expr, what);
    };
    auto ok = [&](const std::string& src, const char* what) {
        cost_ok(src, true, what);
    };
    auto diag = [&](const std::string& src, const char* what) {
        cost_ok(src, false, what);
    };
    ok("fn main() -> Int [ fuel 100; ] { let i: Int = 0;\n"
       "  while (i < 3) [ decreases 3 - i; ] { i = i + 1; }\n"
       "  return i; }\n",
       "cost while with decreases");
    diag("fn main() -> Int [ fuel 100; ] { let i: Int = 0;\n"
         "  while (i < 3) { i = i + 1; } return i; }\n",
         "cost while without decreases");
    diag("fn main() -> Int [ fuel 100; ] { let i: Int = 0;\n"
         "  while (i < 3) [ decreases 3 - i; ] { let i: Int = 9; }\n"
         "  return i; }\n",
         "cost shadowed variant");
    diag("fn helper() -> Int { return 1; }\n"
         "fn main() -> Int [ fuel 100; ] { let i: Int = 0;\n"
         "  while (helper() < 3) [ decreases 3; ] { i = i + 1; }\n"
         "  return i; }\n",
         "cost while cond call");
    diag("fn helper() -> Int { return 1; }\n"
         "fn main() -> Int [ fuel 100; ] {\n"
         "  if (helper() > 0) { return 1; } return 0; }\n",
         "cost if cond call");
    diag("fn helper() -> Int { return 1; }\n"
         "fn main() -> Int [ fuel 100; ] {\n"
         "  if (1 > 0) { return helper(); } return 0; }\n",
         "cost if then call");
    diag("fn helper() -> Int { return 1; }\n"
         "fn main() -> Int [ fuel 100; ] {\n"
         "  if (1 > 0) { return 1; } else { return helper(); } }\n",
         "cost if else call");
    ok("fn main() -> Int [ fuel 100; ] {\n"
       "  if (1 > 0) { return 1; } else { return 2; } }\n",
       "cost if else");
    ok("fn main(pm: cap phys.mem) -> Int [ fuel 100; ] {\n"
       "  unsafe { } return 3; }\n",
       "cost unsafe empty");
    diag("fn helper() -> Int { return 1; }\n"
         "fn main(pm: cap phys.mem) -> Int [ fuel 100; ] { unsafe {\n"
         "  port_outb(helper(), 0); } return 0; }\n",
         "cost port port call");
    diag("fn helper() -> Int { return 1; }\n"
         "fn main(pm: cap phys.mem) -> Int [ fuel 100; ] { unsafe {\n"
         "  port_outb(0x3FD, helper()); } return 0; }\n",
         "cost port value call");
    ok("fn main(pm: cap phys.mem) -> Int [ fuel 100; ] { unsafe {\n"
       "  return port_inw(0x3FD); } }\n",
       "cost port in");
    diag("fn helper() -> Int { return 1; }\n"
         "fn main(pm: cap phys.mem) -> Int [ fuel 100; ] { unsafe {\n"
         "  let v: U8 = phys_read_u8(helper()); return 0; } }\n",
         "cost phys read addr call");
    // Box allocation reaches cost_expr's BoxNewExpr arm through the leaf
    // fallthrough: a returned box prices the binding, and a let-bound box
    // traverses the arm before the uncalibrated box_free call fails closed.
    ok("fn main() -> Box<[Int]> [ fuel 100; ] {\n"
       "  return box_new::<Int>(2, 5); }\n",
       "cost box_new return leaf");
    diag("fn main() -> Int [ fuel 100; ] {\n"
         "  let b: Box<[Int]> = box_new::<Int>(2, 5);\n"
         "  box_free(b);\n"
         "  return 0; }\n",
         "cost box_new let then uncalibrated box_free");
    // A string-literal decreases variant walks pred_mentions_name's
    // PredString arm (never a shadowed name) before the Int lowering fails
    // closed; the let in the body is what forces the mentions walk to run.
    diag("fn main() -> Int [ fuel 100; ] { let i: Int = 0;\n"
         "  while (i < 3) [ decreases \"s\"; ] { let q: Int = 9; i = i + 1; }\n"
         "  return i; }\n",
         "cost string decreases not int");
    ok(cost_model_test::match_program(100), "cost match");
}

static void check_static_and_verify_arms()
{
    namespace cm = cost_model_test;
    auto prog = cm::parse_and_typecheck(
        "static s: Int = 0;\n"
        "fn setter() -> Unit [ modifies; ] { s = 1; }\n"
        "fn reader() -> Int [ modifies s; ] { return s; }\n"
        "fn main() -> Int { setter(); return reader(); }\n");
    auto effects = ver::compute_static_effects(prog.program);
    check(!effects.frame_violations.empty(), "frame violation found");
    check(effects.frame_violations[0].static_name == "s",
          "frame violation names static");
    auto clean = cm::parse_and_typecheck(
        "static s: Int = 0;\n"
        "fn setter() -> Unit [ modifies s; ] { s = 1; }\n"
        "fn main() -> Int { setter(); return s; }\n");
    auto clean_fx = ver::compute_static_effects(clean.program);
    check(clean_fx.frame_violations.empty(), "declared frame clean");
    check(clean_fx.writes_of("setter").contains("s"), "writes_of hit");
    check(clean_fx.writes_of("nobody").empty(), "writes_of miss");
    check(clean_fx.touches_of("main").contains("s"), "touches_of hit");
    // Struct-array declarations through verify() (checker paths).
    auto struct_prog = checker_test_support::verify_program(
        "struct Pt { x: Int; y: Int; }\n"
        "fn f(a: &[Pt; 2]) -> Int { return a[0].x + a[1].y; }\n"
        "fn g() -> Int { let a: [Pt; 2] = [Pt{ x: 3, y: 4 }; 2];\n"
        "  return a[0].x; }\n"
        "fn main() -> Int { let m: [Pt; 2] = [Pt{ x: 1, y: 2 }; 2];\n"
        "  return f(&m) + g(); }\n",
        "struct arrays verify");
    (void)struct_prog;
    auto static_struct = checker_test_support::verify_program(
        "struct Pt { x: Int; }\n"
        "static a: [Pt; 2] = [Pt{ x: 1 }; 2];\n"
        "fn main() -> Int { return a[0].x; }\n",
        "static struct array verify");
    (void)static_struct;
    auto checked_idx = checker_test_support::verify_program(
        "struct Pt { x: Int; y: Int; }\n"
        "fn g(i: Int) -> Int { let a: [Pt; 2] = [Pt{ x: 3, y: 4 }; 2];\n"
        "  return a[i].x; }\n"
        "fn main() -> Int { return g(1); }\n",
        "checked struct index verify");
    (void)checked_idx;
    auto phys_prog = checker_test_support::verify_program(
        "fn main(pm: cap phys.mem) -> Int {\n"
        "  unsafe {\n"
        "    let fb: Phys<U32> = phys<U32>(0xFD000000);\n"
        "    fb.write(7);\n"
        "    let v: U32 = fb.read();\n"
        "    let addr: Int = 4096;\n"
        "    let b: U8 = phys_read_u8(addr);\n"
        "    phys_write_u8(addr, b);\n"
        "    return port_inw(0x3FD) + v;\n"
        "  }\n"
        "}\n",
        "phys and port verify");
    (void)phys_prog;
    auto ghost_prog = checker_test_support::verify_program(
        "ghost fn sq(v: Int) -> Int { return v * v; }\n"
        "fn f(x: Int) -> Int [ requires sq(x) >= 0; ] { return x; }\n"
        "fn main() -> Int { return f(3); }\n",
        "ghost contract verify");
    (void)ghost_prog;
}

int main()
{
    check_len_ghost_arms();
    check_unfold_arms();
    check_index_old_forall_arms();
    check_float_mention_arms();
    check_predicate_entry_arms();
    check_literals_and_totality();
    check_cost_arms();
    check_static_and_verify_arms();
    std::cout << "coverage_r10_checker_tests: all passed\n";
    return 0;
}
