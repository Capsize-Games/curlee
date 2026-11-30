// SPDX-License-Identifier: Apache-2.0
// Coverage round 9: src/verification/* (except checker.cpp),
// src/lexer/*, include/curlee/parser/*, include/curlee/verification/*.
// Both-arm tests for reachable residuals in fresh gcovr JSON
// (/tmp/r9_before.json); artifact arms are excluded in sources.
#include "../src/verification/checker_literals.h"
#include "../src/verification/static_effects_detail.h"
#include "../src/verification/total_expr_totality.h"
#include "verification_cost_model_test_support.h"
#include <curlee/parser/ast_walk.h>
#include <curlee/verification/ghost_unfold.h>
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

static Expr expr(auto node)
{
    Expr e;
    e.node = std::move(node);
    return e;
}
static Pred pred(auto node)
{
    return Pred{.span = Span{}, .node = std::move(node)};
}
static Pred p_int(const char* t)
{
    return pred(curlee::parser::PredInt{std::string(t)});
}
static Pred p_name(const char* n)
{
    return pred(curlee::parser::PredName{n});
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

static void check_literals()
{
    check(!cd::is_phys_address_literal(""), "phys empty");
    check(!cd::is_phys_address_literal("g"), "phys bad char");
    check(!cd::is_phys_address_literal("0y"), "phys bad marker");
    check(cd::is_phys_address_literal("0x1F"), "phys hex");
    check(cd::is_phys_address_literal("0X1f"), "phys hex cap");
    check(cd::is_phys_address_literal("1_000"), "phys dec");
    check(!cd::is_plain_decimal_literal(""), "plain empty");
    check(!cd::is_plain_decimal_literal("12a"), "plain alpha");
    check(cd::is_plain_decimal_literal("120"), "plain digits");
    check(!cd::parse_array_length_lexeme("").has_value(), "len empty");
    check(!cd::parse_array_length_lexeme("___").has_value(), "len usc");
    check(cd::parse_array_length_lexeme("0x10") == 16, "len hex");
    check(cd::parse_array_length_lexeme("0X10") == 16, "len hex cap");
    check(!cd::parse_array_length_lexeme("0").has_value(), "len zero");
    check(!cd::parse_array_length_lexeme("12a").has_value(), "len junk");
    check(cd::parse_array_length_lexeme("1_6") == 16, "len usc dec");
    check(curlee::verification::detail::decimal_of("") == std::nullopt, "dec empty");
    check(curlee::verification::detail::decimal_of("0x") == std::nullopt, "dec bare hex");
    check(curlee::verification::detail::decimal_of("0X1f") == "31", "dec hex cap");
    // A leading zero without a hex marker parses as plain decimal.
    check(curlee::verification::detail::decimal_of("0123") == "123", "dec leading zero");
    check(curlee::verification::detail::decimal_of("1_000") == "1000", "dec usc");
    check(curlee::verification::detail::decimal_of("zz") == std::nullopt, "dec junk");
}

static Expr e_int(const char* t)
{
    return expr(curlee::parser::IntExpr{std::string(t)});
}
static Expr e_name(const char* n)
{
    return expr(curlee::parser::NameExpr{n});
}
static void check_total_expr()
{
    ver::NameSet params{"x"}, ghosts{};
    auto star = expr(curlee::parser::BinaryExpr{
        curlee::lexer::TokenKind::Star,
        std::make_unique<Expr>(e_int("2")),
        std::make_unique<Expr>(e_name("x"))});
    check(ver::total_expr_to_pred(star, params, ghosts).has_value(),
          "star literal total");
    auto div_zero = expr(curlee::parser::BinaryExpr{
        curlee::lexer::TokenKind::Slash,
        std::make_unique<Expr>(e_name("x")),
        std::make_unique<Expr>(e_int("0"))});
    check(!ver::total_expr_to_pred(div_zero, params, ghosts).has_value(),
          "div zero nontotal");
    auto bad_int = e_int("9z");
    check(!ver::total_expr_to_pred(bad_int, params, ghosts).has_value(),
          "bad int nontotal");
    check(!ver::total_expr_to_pred(e_name("y"), params, ghosts).has_value(),
          "non-param nontotal");
}

static ver::LoweringContext base_ctx(ver::Solver& s)
{
    ver::LoweringContext ctx(s.context());
    ctx.int_vars.emplace("x", s.context().int_const("x"));
    ctx.bool_vars.emplace("b", s.context().bool_const("b"));
    return ctx;
}
static bool is_diag(const ver::LoweringResult& r)
{
    return std::holds_alternative<curlee::diag::Diagnostic>(r);
}
static void check_len_and_ghost()
{
    ver::Solver solver;
    auto ctx = base_ctx(solver);
    std::unordered_map<std::string_view, ver::ArrayMeta> meta;
    meta.emplace("a", ver::ArrayMeta{.len = 4});
    meta.emplace("s", ver::ArrayMeta{.symbolic_len = solver.context().int_const("sn")});
    check(is_diag(ver::lower_predicate_int(p_call("len", {}), ctx)),
          "len arity");
    check(is_diag(ver::lower_predicate_int(p_call1("len", p_int("1")), ctx)),
          "len non-name");
    check(is_diag(ver::lower_predicate_int(p_call1("len", p_name("x")), ctx)),
          "len no meta");
    ctx.array_meta = &meta;
    check(!is_diag(ver::lower_predicate_int(p_call1("len", p_name("a")), ctx)),
          "len fixed");
    check(!is_diag(ver::lower_predicate_int(p_call1("len", p_name("s")), ctx)),
          "len symbolic");
    check(is_diag(ver::lower_predicate_int(p_call1("len", p_name("zz")), ctx)),
          "len unknown");
    check(is_diag(ver::lower_predicate_int(p_call("nope", {}), ctx)),
          "call no ghost table");
    ver::GhostFnTable ghosts;
    ghosts.emplace("bad", ver::GhostFnSig{.result = curlee::types::TypeKind::Unit});
    ctx.ghost_fns = &ghosts;
    check(is_diag(ver::lower_predicate_int(p_call("bad", {}), ctx)),
          "ghost bad result kind");
    check(is_diag(ver::lower_predicate_int(p_call("ghost_nope", {}), ctx)),
          "ghost unknown");
}

static void check_index_forall_float()
{
    ver::Solver solver;
    auto ctx = base_ctx(solver);
    std::vector<ver::ArrayRead> reads;
    std::unordered_map<std::string_view, ver::ArrayMeta> meta;
    meta.emplace("a", ver::ArrayMeta{.len = 4});
    ctx.array_reads = &reads;
    ctx.array_meta = &meta;
    ctx.array_vars.emplace("a", solver.context().constant(
        "a", solver.context().array_sort(solver.context().int_sort(),
                                         solver.context().int_sort())));
    auto idx = pred(curlee::parser::PredIndex{
        "a", std::make_unique<Pred>(p_int("1"))});
    check(!is_diag(ver::lower_predicate_int(idx, ctx)), "index lowers");
    check(!reads.empty(), "index records read");
    auto bad_idx = pred(curlee::parser::PredIndex{
        "zz", std::make_unique<Pred>(p_int("1"))});
    check(is_diag(ver::lower_predicate_int(bad_idx, ctx)), "index unknown");
    auto forall_bad_hi = pred(curlee::parser::PredForall{
        "i", std::make_unique<Pred>(p_int("0")),
        std::make_unique<Pred>(pred(curlee::parser::PredBool{true})),
        std::make_unique<Pred>(pred(curlee::parser::PredBool{true}))});
    check(is_diag(ver::lower_predicate(forall_bad_hi, ctx)), "forall hi");
    check(!ver::predicate_mentions_float(p_name("x"), ctx), "mention int");
    auto member = pred(curlee::parser::PredMember{
        std::make_unique<Pred>(p_name("x")), "f"});
    check(!ver::predicate_mentions_float(member, ctx), "mention member");
    auto obligation = ver::lower_predicate_obligation(
        pred(curlee::parser::PredBool{true}), ctx);
    check(std::holds_alternative<ver::FloatClauseObligation>(obligation),
          "obligation bool");
    check(std::holds_alternative<curlee::diag::Diagnostic>(
              ver::lower_predicate_obligation(p_int("1"), ctx)),
          "obligation int fails");
    ver::FloatTerm one{solver.context().real_val(1),
                       solver.context().real_val(0)};
    one.exact = true;
    ver::FloatTerm two{solver.context().real_val(2),
                       solver.context().real_val(0)};
    two.exact = true;
    auto rel = ver::float_relation(ctx, curlee::lexer::TokenKind::Less,
                                   Span{}, one, two);
    check(std::holds_alternative<ver::BranchFacts>(rel), "float relation");
    auto eq = ver::float_equality_facts(
        ctx, curlee::lexer::TokenKind::EqualEqual, Span{}, one, two);
    check(std::holds_alternative<ver::BranchFacts>(eq), "float equality");
    auto bin = ver::float_binary_op(ctx, curlee::lexer::TokenKind::Plus,
                                    Span{}, one, two);
    check(std::holds_alternative<ver::FloatTerm>(bin), "float binary");
}

static void check_walk_and_ghost_unfold()
{
    int visits = 0;
    auto visit = [&](const Expr&) { ++visits; };
    curlee::parser::ArrayLiteralExpr arr_node;
    arr_node.list_elements.push_back(e_int("1"));
    auto arr = expr(std::move(arr_node));
    curlee::parser::for_each_subexpr(arr, visit);
    auto grp = expr(curlee::parser::GroupExpr{
        std::make_unique<Expr>(e_int("2"))});
    curlee::parser::for_each_subexpr(grp, visit);
    auto str = expr(curlee::parser::StringExpr{"hi"});
    curlee::parser::for_each_subexpr(str, visit);
    check(visits >= 3, "walk visits leaves");
    // cov5-C walker-times-node-type matrix: every remaining Expr
    // variant through this caller's visit lambda, with exact counts.
    auto walk_expect = [&](Expr e, int want, const char* what)
    {
        visits = 0;
        curlee::parser::for_each_subexpr(e, visit);
        check(visits == want, what);
    };
    auto boxed = [&](Expr e)
    {
        return std::make_unique<Expr>(std::move(e));
    };
    walk_expect(expr(curlee::parser::FloatExpr{"1.5"}), 1, "walk Float");
    walk_expect(expr(curlee::parser::BoolExpr{true}), 1, "walk Bool");
    walk_expect(expr(curlee::parser::NameExpr{"x"}), 1, "walk Name");
    walk_expect(expr(curlee::parser::ScopedNameExpr{"m", "x"}), 1,
                "walk ScopedName");
    walk_expect(expr(curlee::parser::PhysExpr{"U32", "4096"}), 1,
                "walk Phys");
    walk_expect(expr(curlee::parser::RefArgExpr{"a", true}), 1,
                "walk RefArg");
    {
        curlee::parser::UnaryExpr u;
        u.op = curlee::lexer::TokenKind::Minus;
        u.rhs = boxed(e_int("2"));
        walk_expect(expr(std::move(u)), 2, "walk Unary");
    }
    {
        curlee::parser::BinaryExpr b;
        b.op = curlee::lexer::TokenKind::Plus;
        b.lhs = boxed(e_int("1"));
        b.rhs = boxed(e_int("2"));
        walk_expect(expr(std::move(b)), 3, "walk Binary");
    }
    {
        curlee::parser::CallExpr c;
        c.callee = boxed(expr(curlee::parser::NameExpr{"f"}));
        c.args.push_back(e_int("3"));
        walk_expect(expr(std::move(c)), 3, "walk Call");
    }
    {
        walk_expect(expr(curlee::parser::MemberExpr{
                        boxed(expr(curlee::parser::NameExpr{"s"})), "x"}),
                    2, "walk Member");
    }
    {
        walk_expect(expr(curlee::parser::IndexExpr{
                        boxed(expr(curlee::parser::NameExpr{"a"})),
                        boxed(e_int("0"))}),
                    3, "walk Index");
    }
    {
        curlee::parser::PhysReadExpr r;
        r.base = boxed(expr(curlee::parser::NameExpr{"p"}));
        walk_expect(expr(std::move(r)), 2, "walk PhysRead");
    }
    {
        curlee::parser::PhysWriteExpr w;
        w.base = boxed(expr(curlee::parser::NameExpr{"p"}));
        w.value = boxed(e_int("9"));
        walk_expect(expr(std::move(w)), 3, "walk PhysWrite");
    }
    {
        curlee::parser::PortIOExpr in_port;
        in_port.op = "port_inb";
        in_port.port = boxed(e_int("1"));
        walk_expect(expr(std::move(in_port)), 2, "walk PortIO in");
    }
    {
        curlee::parser::PortIOExpr out_port;
        out_port.op = "port_outb";
        out_port.port = boxed(e_int("1"));
        out_port.value = boxed(e_int("2"));
        walk_expect(expr(std::move(out_port)), 3, "walk PortIO out");
    }
    {
        curlee::parser::RuntimePhysReadExpr r;
        r.op = "phys_read_u8";
        r.addr = boxed(e_int("16"));
        walk_expect(expr(std::move(r)), 2, "walk RuntimePhysRead");
    }
    {
        curlee::parser::RuntimePhysWriteExpr w;
        w.op = "phys_write_u8";
        w.addr = boxed(e_int("16"));
        w.value = boxed(e_int("7"));
        walk_expect(expr(std::move(w)), 3, "walk RuntimePhysWrite");
    }
    {
        curlee::parser::AddrOfExpr a;
        a.target = boxed(expr(curlee::parser::NameExpr{"q"}));
        walk_expect(expr(std::move(a)), 2, "walk AddrOf");
    }
    {
        curlee::parser::StructLiteralExpr lit;
        lit.type_name = "P";
        curlee::parser::StructLiteralExprField field;
        field.name = "x";
        field.value = boxed(e_int("1"));
        lit.fields.push_back(std::move(field));
        walk_expect(expr(std::move(lit)), 2, "walk StructLiteral");
    }
    {
        curlee::parser::BoxNewExpr b;
        b.element_name = "Int";
        b.length = boxed(e_int("2"));
        b.initial = boxed(e_int("0"));
        walk_expect(expr(std::move(b)), 3, "walk BoxNew");
    }
    {
        walk_expect(expr(curlee::parser::BoxNewExpr{}), 1,
                    "walk BoxNew empty");
    }
    {
        curlee::parser::PtrOfExpr p;
        p.target = boxed(expr(curlee::parser::NameExpr{"q"}));
        walk_expect(expr(std::move(p)), 2, "walk PtrOf");
    }
    {
        curlee::parser::PtrReadExpr p;
        p.base = boxed(expr(curlee::parser::NameExpr{"q"}));
        walk_expect(expr(std::move(p)), 2, "walk PtrRead");
    }
    {
        curlee::parser::PtrAddrExpr p;
        p.base = boxed(expr(curlee::parser::NameExpr{"q"}));
        walk_expect(expr(std::move(p)), 2, "walk PtrAddr");
    }
    curlee::parser::Program prog;
    curlee::parser::Function g;
    g.name = "truthy";
    g.is_ghost = true;
    g.return_type = curlee::parser::TypeName{.name = "Bool"};
    curlee::parser::Stmt ret;
    ret.node = curlee::parser::ReturnStmt{
        .value = expr(curlee::parser::BoolExpr{true})};
    g.body.stmts.push_back(std::move(ret));
    prog.functions.push_back(std::move(g));
    check(ver::unfoldable_ghost_bodies(prog).contains("truthy"),
          "ghost bool leaf qualifies");
}

static void check_cost_end_to_end()
{
    auto loop_prog = cost_model_test::parse_and_typecheck(
        "fn main() -> Int [ fuel 100; ] {\n"
        "  let i: Int = 0;\n"
        "  while (i < 3) { i = i + 1; }\n"
        "  return i;\n}\n");
    auto res = ver::verify(loop_prog.program, loop_prog.type_info);
    check(!std::holds_alternative<ver::Verified>(res),
          "while without decreases fails fuel");
    auto rec_prog = cost_model_test::parse_and_typecheck(
        "fn ping(n: Int) -> Int [ fuel 10; ] { return pong(n); }\n"
        "fn pong(n: Int) -> Int [ fuel 10; ] { return ping(n); }\n"
        "fn main() -> Int [ fuel 100; ] { return ping(1); }\n");
    auto rec = ver::verify(rec_prog.program, rec_prog.type_info);
    check(!std::holds_alternative<ver::Verified>(rec),
          "mutual recursion fails fuel");
}

int main()
{
    check_literals();
    check_total_expr();
    check_len_and_ghost();
    check_index_forall_float();
    check_walk_and_ghost_unfold();
    check_cost_end_to_end();
    return 0;
}
