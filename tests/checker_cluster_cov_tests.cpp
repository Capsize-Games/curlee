// SPDX-License-Identifier: Apache-2.0
// Coverage cluster: residual arms in src/verification/checker.cpp and
// src/verification/predicate_lowering.cpp. Direct lowering-API checks for
// predicate error/edge arms the type checker shadows end to end,
// white-box Verifier checks for helpers no existing test names, and one
// end-to-end decreases case with no prior assertion.
#include <cstdlib>
#include <curlee/diag/diagnostic.h>
#include <curlee/lexer/lexer.h>
#include <curlee/lexer/token.h>
#include <curlee/parser/ast.h>
#include <curlee/parser/parser.h>
#include <curlee/source/span.h>
#include <curlee/types/type.h>
#include <curlee/types/type_check.h>
#include <curlee/verification/checker.h>
#include <curlee/verification/ghost_unfold.h>
#include <curlee/verification/predicate_lowering.h>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include "verification_checker_test_support.h"

#define private public
#include "../src/verification/checker.cpp"
#undef private

namespace cc
{
namespace parser = curlee::parser;
namespace ver = curlee::verification;
using curlee::lexer::TokenKind;
using curlee::source::Span;
using curlee::types::TypeKind;

[[noreturn]] static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static void check(bool v, const char* what)
{
    if (!v)
    {
        fail(what);
    }
}

template <typename Node>
static parser::Pred cc_pred(Node node)
{
    return parser::Pred{.span = Span{}, .node = std::move(node)};
}

static std::unique_ptr<parser::Pred> cc_ptr(parser::Pred pred)
{
    return std::make_unique<parser::Pred>(std::move(pred));
}

static parser::Pred cc_int(const char* text)
{
    return cc_pred(parser::PredInt{std::string(text)});
}

static parser::Pred cc_bool(bool value)
{
    return cc_pred(parser::PredBool{value});
}

static parser::Pred cc_name(const char* name)
{
    return cc_pred(parser::PredName{name});
}

static parser::Pred cc_float(const char* text)
{
    return cc_pred(parser::PredFloat{text});
}

static parser::Pred cc_string(const char* text)
{
    return cc_pred(parser::PredString{text});
}

static parser::Pred cc_call(const char* callee,
                            std::vector<parser::Pred> args)
{
    return cc_pred(
        parser::PredCall{callee, std::move(args)});
}

static parser::Pred cc_unary(TokenKind op, parser::Pred rhs)
{
    return cc_pred(parser::PredUnary{op, cc_ptr(std::move(rhs))});
}

static parser::Pred cc_bin(TokenKind op, parser::Pred lhs,
                           parser::Pred rhs)
{
    return cc_pred(parser::PredBinary{
        op, cc_ptr(std::move(lhs)), cc_ptr(std::move(rhs))});
}

static bool cc_is_diag(const ver::LoweringResult& result)
{
    return std::holds_alternative<curlee::diag::Diagnostic>(result);
}

static const curlee::diag::Diagnostic&
cc_diag(const ver::LoweringResult& result)
{
    return std::get<curlee::diag::Diagnostic>(result);
}

static void cc_expect_diag(const ver::LoweringResult& result,
                           const char* needle, const char* what)
{
    if (!cc_is_diag(result))
    {
        fail(std::string("expected a diagnostic for ") + what);
    }
    if (cc_diag(result).message.find(needle) == std::string::npos)
    {
        fail(std::string("expected '") + needle + "' for " + what +
             "; got '" + cc_diag(result).message + "'");
    }
}

static z3::expr cc_expr(const ver::LoweringResult& result,
                        const char* what)
{
    if (cc_is_diag(result))
    {
        fail(std::string("expected success for ") + what + "; got '" +
             cc_diag(result).message + "'");
    }
    return std::get<z3::expr>(result);
}

static ver::LoweringContext cc_ctx(ver::Solver& solver)
{
    ver::LoweringContext ctx(solver.context());
    ctx.int_vars.emplace("x", solver.context().int_const("x"));
    ctx.bool_vars.emplace("b", solver.context().bool_const("b"));
    return ctx;
}

// Sad: `%` on floats is a dedicated diagnostic, not the generic mix error.
static void float_percent_rejected()
{
    ver::Solver solver;
    auto ctx = cc_ctx(solver);
    cc_expect_diag(
        ver::lower_predicate(
            cc_bin(TokenKind::Percent, cc_float("1.5"),
                   cc_float("2.5")),
            ctx),
        "'%' is not supported on floating-point operands",
        "float percent");
}

// Sad: a float beside an Int/Bool names the actual fix (write a float).
static void float_int_mix_rejected()
{
    ver::Solver solver;
    auto ctx = cc_ctx(solver);
    cc_expect_diag(
        ver::lower_predicate(
            cc_bin(TokenKind::Greater, cc_float("1.5"), cc_int("1")),
            ctx),
        "cannot be compared", "float/int comparison mix");
    cc_expect_diag(
        ver::lower_predicate(
            cc_bin(TokenKind::Amp, cc_float("1.5"), cc_float("0.5")),
            ctx),
        "do not support floating-point operands", "float bitwise");
}

// Happy/sad: `&&` over Bools lowers with facts; over Ints it fails.
static void bool_junction_arms()
{
    ver::Solver solver;
    auto ctx = cc_ctx(solver);
    const z3::expr both = cc_expr(
        ver::lower_predicate(
            cc_bin(TokenKind::AndAnd, cc_name("b"), cc_name("b")),
            ctx),
        "bool conjunction");
    check(both.is_bool(), "conjunction lowers to Bool");
    const z3::expr either = cc_expr(
        ver::lower_predicate(
            cc_bin(TokenKind::OrOr, cc_name("b"), cc_name("b")), ctx),
        "bool disjunction");
    check(either.is_bool(), "disjunction lowers to Bool");
    cc_expect_diag(
        ver::lower_predicate(
            cc_bin(TokenKind::AndAnd, cc_int("1"), cc_bool(true)),
            ctx),
        "boolean operators expect Bool predicates",
        "int conjunction");
}

// Sad: `len`/`box_ok` outside an array-bearing clause name the clause.
static void len_box_ok_unavailable()
{
    ver::Solver solver;
    auto ctx = cc_ctx(solver);
    std::vector<parser::Pred> arg;
    arg.push_back(cc_name("x"));
    cc_expect_diag(
        ver::lower_predicate_int(cc_call("len", std::move(arg)),
                                 ctx),
        "len is unavailable in this predicate context",
        "len without array metadata");
    std::vector<parser::Pred> barg;
    barg.push_back(cc_name("b"));
    cc_expect_diag(
        ver::lower_predicate(cc_call("box_ok", std::move(barg)),
                              ctx),
        "box_ok is unavailable in this predicate context",
        "box_ok without array metadata");
}

// Happy: `len` over a string result and over both array-length shapes.
static void len_arms()
{
    ver::Solver solver;
    {
        auto ctx = cc_ctx(solver);
        ctx.result_string = solver.context().string_const("s");
        std::vector<parser::Pred> arg;
        arg.push_back(cc_name("result"));
        const z3::expr got = cc_expr(
            ver::lower_predicate_int(cc_call("len", std::move(arg)),
                                     ctx),
            "len of string result");
        check(got.is_int(), "string length lowers to Int");
    }
    {
        auto ctx = cc_ctx(solver);
        std::unordered_map<std::string_view, ver::ArrayMeta> meta;
        ver::ArrayMeta entry;
        entry.len = 4;
        entry.symbolic_len = solver.context().int_const("n");
        meta.emplace("a", entry);
        ctx.array_meta = &meta;
        std::vector<parser::Pred> arg;
        arg.push_back(cc_name("a"));
        const z3::expr got = cc_expr(
            ver::lower_predicate_int(cc_call("len", std::move(arg)),
                                     ctx),
            "len of symbolic slice");
        check(got.is_int(), "symbolic length lowers to Int");
    }
    {
        auto ctx = cc_ctx(solver);
        std::unordered_map<std::string_view, ver::ArrayMeta> meta;
        ver::ArrayMeta entry;
        entry.len = 4;
        meta.emplace("a", entry);
        ctx.array_meta = &meta;
        std::vector<parser::Pred> arg;
        arg.push_back(cc_name("a"));
        const z3::expr got = cc_expr(
            ver::lower_predicate_int(cc_call("len", std::move(arg)),
                                     ctx),
            "len of fixed array");
        check(got.is_int(), "fixed length lowers to Int");
    }
}

// Happy/sad: `box_ok` over a Box binding, an unknown name, a plain array.
static void box_ok_arms()
{
    ver::Solver solver;
    auto ctx = cc_ctx(solver);
    std::unordered_map<std::string_view, ver::ArrayMeta> meta;
    ver::ArrayMeta plain;
    plain.len = 2;
    meta.emplace("a", plain);
    ver::ArrayMeta boxed;
    boxed.is_box = true;
    boxed.box_ok = solver.context().bool_const("ok");
    meta.emplace("bx", boxed);
    ctx.array_meta = &meta;
    auto single = [](const char* name) {
        std::vector<parser::Pred> arg;
        arg.push_back(cc_name(name));
        return cc_call("box_ok", std::move(arg));
    };
    const z3::expr got =
        cc_expr(ver::lower_predicate(single("bx"), ctx), "box_ok");
    check(got.is_bool(), "box_ok lowers to Bool");
    cc_expect_diag(ver::lower_predicate(single("zz"), ctx),
                   "box_ok expects a Box", "box_ok unknown binding");
    cc_expect_diag(ver::lower_predicate(single("a"), ctx),
                   "box_ok expects a Box", "box_ok plain array");
}

// Bad: operator slots the parser never fills still fail closed by API.
static void unsupported_operators_rejected()
{
    ver::Solver solver;
    auto ctx = cc_ctx(solver);
    cc_expect_diag(
        ver::lower_predicate(
            cc_unary(TokenKind::Plus, cc_bool(true)), ctx),
        "unsupported unary operator in predicate",
        "bogus unary operator");
    cc_expect_diag(
        ver::lower_predicate(
            cc_bin(TokenKind::Arrow, cc_int("1"), cc_int("2")), ctx),
        "unsupported binary operator in predicate",
        "bogus binary operator");
}

// Happy/sad: forall over Int bounds with a Bool body; both rejections.
static void forall_arms()
{
    ver::Solver solver;
    auto ctx = cc_ctx(solver);
    ctx.int_vars.emplace("lo", solver.context().int_const("lo"));
    ctx.int_vars.emplace("hi", solver.context().int_const("hi"));
    auto body = []() {
        return cc_bin(TokenKind::LessEqual, cc_name("v"),
                      cc_name("hi"));
    };
    parser::PredForall ok;
    ok.var = "v";
    ok.lo = cc_ptr(cc_name("lo"));
    ok.hi = cc_ptr(cc_name("hi"));
    ok.body = cc_ptr(body());
    const z3::expr got = cc_expr(
        ver::lower_predicate(cc_pred(std::move(ok)), ctx),
        "forall happy path");
    check(got.is_bool(), "forall lowers to Bool");
    parser::PredForall bad_bounds;
    bad_bounds.var = "v";
    bad_bounds.lo = cc_ptr(cc_bool(true));
    bad_bounds.hi = cc_ptr(cc_name("hi"));
    bad_bounds.body = cc_ptr(body());
    cc_expect_diag(
        ver::lower_predicate(cc_pred(std::move(bad_bounds)), ctx),
        "bounds of a forall range must be Int", "forall bool bound");
    parser::PredForall bad_body;
    bad_body.var = "v";
    bad_body.lo = cc_ptr(cc_name("lo"));
    bad_body.hi = cc_ptr(cc_name("hi"));
    bad_body.body = cc_ptr(cc_int("3"));
    cc_expect_diag(
        ver::lower_predicate(cc_pred(std::move(bad_body)), ctx),
        "body of a forall must be a Bool predicate",
        "forall int body");
}

// Happy: an array read under `forall` is handed to the outer clause
// with the bound variable recorded.
static void forall_read_handover()
{
    ver::Solver solver;
    auto ctx = cc_ctx(solver);
    ctx.int_vars.emplace("lo", solver.context().int_const("lo"));
    ctx.int_vars.emplace("hi", solver.context().int_const("hi"));
    ctx.array_vars.emplace(
        "a", solver.context().constant(
                 "a", solver.context().array_sort(
                          solver.context().int_sort(),
                          solver.context().int_sort())));
    std::unordered_map<std::string_view, ver::ArrayMeta> meta;
    ver::ArrayMeta entry;
    entry.len = 4;
    meta.emplace("a", entry);
    ctx.array_meta = &meta;
    std::vector<ver::ArrayRead> reads;
    ctx.array_reads = &reads;
    parser::PredForall all;
    all.var = "v";
    all.lo = cc_ptr(cc_name("lo"));
    all.hi = cc_ptr(cc_name("hi"));
    all.body = cc_ptr(cc_bin(TokenKind::LessEqual,
                             cc_pred(parser::PredIndex{
                                 "a", cc_ptr(cc_name("v"))}),
                             cc_name("hi")));
    const z3::expr got = cc_expr(
        ver::lower_predicate(cc_pred(std::move(all)), ctx),
        "forall with array read");
    check(got.is_bool(), "quantified read lowers to Bool");
    check(reads.size() == 1, "quantified read is handed over");
    check(reads[0].bound_vars.size() == 1,
          "bound variable is recorded on the read");
}

// Happy/sad: array reads record the read; unknown arrays fail cleanly.
static void index_arms()
{
    ver::Solver solver;
    {
        auto ctx = cc_ctx(solver);
        cc_expect_diag(
            ver::lower_predicate_int(
                cc_pred(parser::PredIndex{"a", cc_ptr(cc_int("0"))}),
                ctx),
            "array element reads are not supported in this clause",
            "index without read support");
    }
    {
        auto ctx = cc_ctx(solver);
        ctx.array_vars.emplace(
            "a", solver.context().constant(
                     "a", solver.context().array_sort(
                              solver.context().int_sort(),
                              solver.context().int_sort())));
        std::unordered_map<std::string_view, ver::ArrayMeta> meta;
        ver::ArrayMeta entry;
        entry.len = 4;
        meta.emplace("a", entry);
        ctx.array_meta = &meta;
        std::vector<ver::ArrayRead> reads;
        ctx.array_reads = &reads;
        const z3::expr got = cc_expr(
            ver::lower_predicate_int(
                cc_pred(parser::PredIndex{"a", cc_ptr(cc_int("1"))}),
                ctx),
            "array read happy path");
        check(got.is_int(), "array read lowers to Int");
        check(reads.size() == 1, "array read is recorded");
    }
    {
        auto ctx = cc_ctx(solver);
        std::unordered_map<std::string_view, ver::ArrayMeta> meta;
        ctx.array_meta = &meta;
        std::vector<ver::ArrayRead> reads;
        ctx.array_reads = &reads;
        cc_expect_diag(
            ver::lower_predicate_int(
                cc_pred(parser::PredIndex{"zz", cc_ptr(cc_int("0"))}),
                ctx),
            "is not an array that a contract can read here",
            "index of unknown array");
    }
}

// Happy/sad: `old(x)` over entry state; unknown names fail cleanly.
static void old_arms()
{
    ver::Solver solver;
    {
        auto ctx = cc_ctx(solver);
        ctx.old_int_vars.emplace("x",
                                 solver.context().int_const("old_x"));
        parser::PredOld old;
        old.inner = cc_ptr(cc_name("x"));
        const z3::expr got = cc_expr(
            ver::lower_predicate_int(cc_pred(std::move(old)), ctx),
            "old of tracked int");
        check(got.is_int(), "old lowers to Int");
    }
    {
        auto ctx = cc_ctx(solver);
        parser::PredOld old;
        old.inner = cc_ptr(cc_name("zz"));
        cc_expect_diag(
            ver::lower_predicate_int(cc_pred(std::move(old)), ctx),
            "unknown predicate name 'zz'", "old of unknown name");
    }
}

// Happy/sad: every `result`/variable name shape resolves or fails closed.
static void name_arms()
{
    ver::Solver solver;
    {
        auto ctx = cc_ctx(solver);
        ctx.result_int = solver.context().int_const("ri");
        const z3::expr ri = cc_expr(
            ver::lower_predicate_int(cc_name("result"), ctx),
            "result int");
        check(ri.is_int(), "result int lowers to Int");
    }
    {
        auto ctx = cc_ctx(solver);
        ctx.result_bool = solver.context().bool_const("rb");
        const z3::expr rb = cc_expr(
            ver::lower_predicate(cc_name("result"), ctx),
            "result bool");
        check(rb.is_bool(), "result bool lowers to Bool");
    }
    {
        auto ctx = cc_ctx(solver);
        ctx.result_string = solver.context().string_const("rs");
        const z3::expr rs = cc_expr(
            ver::lower_predicate(
                cc_bin(TokenKind::EqualEqual, cc_name("result"),
                       cc_string("\"a\"")),
                ctx),
            "result string equality");
        check(rs.is_bool(), "result string compares to Bool");
    }
    auto ctx = cc_ctx(solver);
    ctx.state_codes.emplace("Open", solver.context().int_const("1"));
    ctx.float_vars.insert("u");
    const z3::expr rx = cc_expr(
        ver::lower_predicate_int(cc_name("x"), ctx), "int variable");
    check(rx.is_int(), "int variable lowers to Int");
    const z3::expr bb =
        cc_expr(ver::lower_predicate(cc_name("b"), ctx),
                "bool variable");
    check(bb.is_bool(), "bool variable lowers to Bool");
    cc_expect_diag(ver::lower_predicate(cc_name("zz"), ctx),
                   "unknown predicate name 'zz'", "unknown name");
    cc_expect_diag(ver::lower_predicate(cc_name("u"), ctx),
                   "cannot model the floating-point value 'u' here",
                   "unmodeled float name");
    const z3::expr code = cc_expr(
        ver::lower_predicate_int(cc_name("Open"), ctx), "state code");
    check(code.is_int(), "state code lowers to Int");
}

// Sad: mismatched equality and non-Int comparisons fail with their spans.
static void equality_comparison_rejected()
{
    ver::Solver solver;
    auto ctx = cc_ctx(solver);
    cc_expect_diag(
        ver::lower_predicate(
            cc_bin(TokenKind::EqualEqual, cc_int("1"),
                   cc_bool(true)),
            ctx),
        "equality expects matching predicate types",
        "mixed equality");
    cc_expect_diag(
        ver::lower_predicate(
            cc_bin(TokenKind::Less, cc_bool(true), cc_bool(false)),
            ctx),
        "comparison operators expect Int predicates",
        "bool comparison");
}

// Happy/sad: ghost calls validate callee, arity and result before lowering.
static void ghost_call_arms()
{
    ver::Solver solver;
    auto ctx = cc_ctx(solver);
    ver::GhostFnTable ghosts;
    ghosts.emplace("one", ver::GhostFnSig{
                              .result = TypeKind::Int,
                          });
    ver::GhostFnSig add;
    add.result = TypeKind::Int;
    add.params = {TypeKind::Int, TypeKind::Int};
    {
        parser::Pred body = cc_bin(TokenKind::Plus, cc_name("a"),
                                   cc_name("b"));
        add.body = std::make_shared<parser::Pred>(std::move(body));
        add.param_names = {"a", "b"};
    }
    ghosts.emplace("add", std::move(add));
    ver::GhostFnSig bad;
    bad.result = TypeKind::String;
    ghosts.emplace("bad", std::move(bad));
    ctx.ghost_fns = &ghosts;
    auto call = [](const char* callee,
                   std::vector<parser::Pred> args) {
        return cc_call(callee, std::move(args));
    };
    {
        std::vector<parser::Pred> empty;
        cc_expect_diag(ver::lower_predicate_int(
                           call("nope", std::move(empty)), ctx),
                       "unknown ghost function 'nope'",
                       "unknown ghost callee");
    }
    {
        std::vector<parser::Pred> one;
        one.push_back(cc_int("1"));
        cc_expect_diag(
            ver::lower_predicate_int(call("one", std::move(one)),
                                     ctx),
            "expects 0 argument(s), got 1", "ghost arity");
    }
    {
        std::vector<parser::Pred> empty;
        cc_expect_diag(ver::lower_predicate_int(
                           call("bad", std::move(empty)), ctx),
                       "must return Int or Bool in predicates",
                       "ghost string result");
    }
    {
        std::vector<parser::Pred> args;
        args.push_back(cc_int("1"));
        args.push_back(cc_int("2"));
        const z3::expr got = cc_expr(
            ver::lower_predicate_int(call("add", std::move(args)),
                                     ctx),
            "unfolded ghost body");
        check(got.is_int(), "unfolded ghost call lowers to Int");
    }
    {
        std::vector<parser::Pred> empty;
        const z3::expr got = cc_expr(
            ver::lower_predicate_int(call("one", std::move(empty)),
                                     ctx),
            "ghost application");
        check(got.is_int(), "ghost application lowers to Int");
    }
}

// Happy/sad: struct member access resolves fields or names the problem.
static void member_arms()
{
    ver::Solver solver;
    auto ctx = cc_ctx(solver);
    ctx.struct_field_vars["p"].emplace(
        "n", ver::StructFieldValue{solver.context().int_const("p_n"),
                                   TypeKind::Int});
    ctx.struct_field_vars["p"].emplace(
        "ok", ver::StructFieldValue{
                  solver.context().bool_const("p_ok"), TypeKind::Bool});
    auto member = [](parser::Pred base, const char* field) {
        return cc_pred(parser::PredMember{cc_ptr(std::move(base)),
                                          field});
    };
    const z3::expr n = cc_expr(
        ver::lower_predicate_int(member(cc_name("p"), "n"), ctx),
        "int field");
    check(n.is_int(), "int field lowers to Int");
    const z3::expr ok = cc_expr(
        ver::lower_predicate(member(cc_name("p"), "ok"), ctx),
        "bool field");
    check(ok.is_bool(), "bool field lowers to Bool");
    cc_expect_diag(ver::lower_predicate(member(cc_bool(true), "n"),
                                        ctx),
                   "requires a plain name base",
                   "non-name member base");
    cc_expect_diag(ver::lower_predicate(member(cc_name("q"), "n"),
                                        ctx),
                   "'q' is not a struct value here",
                   "non-struct member base");
    cc_expect_diag(ver::lower_predicate(member(cc_name("p"), "zz"),
                                        ctx),
                   "unknown or unmodeled struct field 'zz'",
                   "unknown member field");
}

// Happy/sad: strings compare for equality; other operators name support.
static void string_arms()
{
    ver::Solver solver;
    auto ctx = cc_ctx(solver);
    const z3::expr same = cc_expr(
        ver::lower_predicate(
            cc_bin(TokenKind::EqualEqual, cc_string("\"a\""),
                   cc_string("\"a\"")),
            ctx),
        "string equality");
    check(same.is_bool(), "string equality lowers to Bool");
    cc_expect_diag(
        ver::lower_predicate(
            cc_bin(TokenKind::Plus, cc_string("\"a\""),
                   cc_string("\"b\"")),
            ctx),
        "String concatenation is not supported",
        "string concatenation");
    cc_expect_diag(
        ver::lower_predicate(
            cc_bin(TokenKind::Less, cc_string("\"a\""),
                   cc_string("\"b\"")),
            ctx),
        "only ==, != and len() are supported", "string ordering");
}

// ---- White-box Verifier checks (checker.cpp internals) ----

template <typename Node>
static parser::Expr cc_enode(Node node)
{
    parser::Expr out;
    out.span = Span{.start = 0, .end = 1};
    out.node = std::move(node);
    return out;
}

static parser::Expr cc_ename(const char* name)
{
    return cc_enode(parser::NameExpr{name});
}

static parser::Expr cc_eint(const char* text)
{
    return cc_enode(parser::IntExpr{std::string(text)});
}

// Happy: the phys width table and the addr_of byte-size switch.
static void width_tables()
{
    using ver::Verifier;
    check(Verifier::phys_access_width("U8") == 1, "phys U8 width");
    check(Verifier::phys_access_width("U16") == 2, "phys U16 width");
    check(Verifier::phys_access_width("U32") == 4, "phys U32 width");
    check(Verifier::phys_access_width("U64") == 8, "phys U64 width");
    check(*Verifier::addr_elem_byte_size(TypeKind::U8) == 1,
          "addr U8 size");
    check(*Verifier::addr_elem_byte_size(TypeKind::U16) == 2,
          "addr U16 size");
    check(*Verifier::addr_elem_byte_size(TypeKind::U32) == 4,
          "addr U32 size");
    check(*Verifier::addr_elem_byte_size(TypeKind::U64) == 8,
          "addr U64 size");
    check(*Verifier::addr_elem_byte_size(TypeKind::Int) == 8,
          "addr Int size");
    check(*Verifier::addr_elem_byte_size(TypeKind::F32) == 4,
          "addr F32 size");
    check(*Verifier::addr_elem_byte_size(TypeKind::F64) == 8,
          "addr F64 size");
    check(!Verifier::addr_elem_byte_size(TypeKind::Bool).has_value(),
          "addr Bool has no size");
    check(!Verifier::addr_elem_byte_size(TypeKind::Array).has_value(),
          "addr Array has no size");
}

// Happy/sad: provenance resolution fails closed on every hollow shape.
static void provenance_edges()
{
    curlee::types::TypeInfo type_info;
    ver::Verifier v(type_info);
    auto none_of = [&](const parser::Expr& e) {
        return !v.ptr_provenance_of(e).has_value();
    };
    parser::GroupExpr null_group;
    check(none_of(cc_enode(std::move(null_group))),
          "null group has no provenance");
    parser::PtrOfExpr null_target;
    check(none_of(cc_enode(std::move(null_target))),
          "null ptr_of target has no provenance");
    {
        auto target = std::make_unique<parser::Expr>(cc_eint("3"));
        parser::PtrOfExpr num;
        num.target = std::move(target);
        check(none_of(cc_enode(std::move(num))),
              "non-name ptr_of has no provenance");
    }
    check(none_of(cc_ename("missing")),
          "unknown name has no provenance");
    {
        parser::BinaryExpr star;
        star.op = TokenKind::Star;
        check(none_of(cc_enode(std::move(star))),
              "non-offset binary has no provenance");
    }
    {
        ver::ArrayMeta meta;
        meta.elem_kind = TypeKind::U8;
        meta.len = 16;
        v.array_meta_["q"] = meta;
        auto target = std::make_unique<parser::Expr>(cc_ename("q"));
        parser::PtrOfExpr good;
        good.target = std::move(target);
        const auto prov = v.ptr_provenance_of(cc_enode(std::move(good)));
        check(prov.has_value(), "array ptr_of resolves");
        check(prov->num_elems == 16, "provenance carries the length");
    }
    {
        ver::ArrayMeta meta;
        meta.elem_kind = TypeKind::Bool;
        meta.len = 4;
        v.array_meta_["nope"] = meta;
        auto target = std::make_unique<parser::Expr>(cc_ename("nope"));
        parser::PtrOfExpr bad;
        bad.target = std::move(target);
        check(none_of(cc_enode(std::move(bad))),
              "non-ptr-kind array has no provenance");
    }
}

// Happy/sad: the silent pricing path resolves without diagnostics.
static void require_provenance_arms()
{
    curlee::types::TypeInfo type_info;
    {
        ver::Verifier v(type_info);
        v.bounds_check_enabled_ = false;
        const std::size_t before = v.diags_.size();
        check(!v.require_ptr_provenance(cc_ename("zz"), Span{},
                                        "read of")
                   .has_value(),
              "pricing path resolves silently");
        check(v.diags_.size() == before,
              "pricing path emits no diagnostics");
    }
    {
        ver::Verifier v(type_info);
        check(!v.require_ptr_provenance(cc_ename("zz"), Span{},
                                        "read of")
                   .has_value(),
              "unknown pointer fails closed");
        check(v.diags_.size() == 1, "one provenance diagnostic");
        check(v.diags_[0].message.find("re-derive the pointer") !=
                  std::string::npos,
              "provenance diagnostic names the fix");
    }
}

// Happy/sad/bad: narrowing probes, lets and stores over solver facts.
static void narrowing_arms()
{
    curlee::types::TypeInfo type_info;
    ver::Verifier v(type_info);
    z3::context& zctx = v.solver_.context();
    check(v.unproven_narrowing_stores().empty(),
          "no unproven stores on entry");
    v.lower_ctx_.int_vars.emplace("x", zctx.int_const("x"));
    check(!v.int32_range_proven(v.lower_ctx_.int_vars.at("x")),
          "unconstrained value proves no range");
    v.set_int32_tracking(true);
    v.note_int32_let("x", Span{});
    check(v.int32_dead_.contains("x"), "unproven let is dead");
    check(!v.int32_candidates_.contains("x"),
          "unproven let is not a candidate");
    v.int32_dead_.erase("x");
    v.facts_.push_back(zctx.int_const("x") >= 0 &&
                       zctx.int_const("x") <= 100);
    check(v.int32_range_proven(v.lower_ctx_.int_vars.at("x")),
          "pinned value proves its range");
    v.note_int32_let("x", Span{});
    check(v.int32_candidates_.contains("x"),
          "proven let is a candidate");
    v.note_int32_store("x");
    check(v.int32_candidates_.contains("x"),
          "proven store keeps its candidate");
    v.facts_.clear();
    v.note_int32_store("x");
    check(!v.int32_candidates_.contains("x"),
          "unproven store drops its candidate");
    check(v.int32_dead_.contains("x"), "unproven store is dead");
    v.note_int32_store("zz");
    check(!v.int32_dead_.contains("zz"),
          "unknown store is a silent no-op");
    v.int32_dead_.erase("x");
    v.note_int32_let("x", Span{});
    v.single_pass_depth_ = 1;
    v.note_int32_store("x");
    check(v.int32_dead_.contains("x"),
          "single-pass store never narrows");
    v.single_pass_depth_ = 0;
    v.set_int32_tracking(false);
    v.int32_dead_.erase("x");
    const std::size_t kept = v.int32_candidates_.size();
    v.note_int32_let("x", Span{});
    check(v.int32_candidates_.size() == kept,
          "disabled tracking records nothing");
    v.push_bounds_fact(zctx.int_const("y"), 0, 10);
    check(!v.facts_.empty(), "bounds fact is recorded");
}

// Happy/sad: the aliasing diagnostic names mutability on both sides.
static void aliasing_text()
{
    curlee::types::TypeInfo type_info;
    ver::Verifier v(type_info);
    const auto mut = v.aliasing_diagnostic(
        Span{}, parser::RefArgExpr{"buf", true});
    check(mut.message.find("'buf' is passed by &mut") !=
              std::string::npos,
          "mut aliasing names the binding");
    check(mut.message.find("the parameter and the static") !=
              std::string::npos,
          "mut aliasing names the conflict");
    const auto shared = v.aliasing_diagnostic(
        Span{}, parser::RefArgExpr{"buf", false});
    check(shared.message.find("'buf' is passed by & to") !=
              std::string::npos,
          "shared aliasing names the binding");
}

// Happy/sad: the single-child walker visits exactly one child level.
static void single_pred_child()
{
    curlee::types::TypeInfo type_info;
    ver::Verifier v(type_info);
    std::size_t seen = 0;
    auto visit = [&](parser::Pred& child) {
        (void)child;
        ++seen;
    };
    check(v.for_each_single_pred_child(
              cc_unary(TokenKind::Bang, cc_bool(true)), visit),
          "unary has a single child");
    check(seen == 1, "unary child visited once");
    check(v.for_each_single_pred_child(
              cc_pred(parser::PredGroup{cc_ptr(cc_bool(true))}),
              visit),
          "group has a single child");
    {
        parser::PredMember member;
        member.base = cc_ptr(cc_name("p"));
        member.field = "f";
        check(v.for_each_single_pred_child(cc_pred(std::move(member)),
                                           visit),
              "member has a single child");
    }
    {
        parser::PredIndex index;
        index.array = "a";
        index.index = cc_ptr(cc_int("0"));
        check(v.for_each_single_pred_child(cc_pred(std::move(index)),
                                           visit),
              "index has a single child");
    }
    {
        parser::PredOld old;
        old.inner = cc_ptr(cc_bool(false));
        check(v.for_each_single_pred_child(cc_pred(std::move(old)),
                                           visit),
              "old has a single child");
    }
    check(!v.for_each_single_pred_child(cc_bool(true), visit),
          "bool literal has no single child");
}

// Happy/sad: global reads see through groups; plain names do not.
static void global_read_arms()
{
    curlee::types::TypeInfo type_info;
    ver::Verifier v(type_info);
    v.opaque_global_vars_.insert("g");
    parser::GroupExpr wrap;
    wrap.inner = std::make_unique<parser::Expr>(cc_ename("g"));
    check(v.expr_is_global_read(cc_enode(std::move(wrap))),
          "grouped global read is global");
    check(!v.expr_is_global_read(cc_ename("h")),
          "plain name is not a global read");
    parser::GroupExpr hollow;
    check(!v.expr_is_global_read(cc_enode(std::move(hollow))),
          "empty group is not a global read");
    check(!v.expr_is_global_read(cc_eint("3")),
          "literal is not a global read");
}

// Happy: float comparisons are found under every transparent wrapper,
// and member/port nodes instantiate the fallthrough.
static void float_comparison_arms()
{
    curlee::types::TypeInfo type_info;
    type_info.expr_types[11] = curlee::types::Type{TypeKind::F32};
    type_info.expr_types[12] = curlee::types::Type{TypeKind::F32};
    type_info.expr_types[21] = curlee::types::Type{TypeKind::Int};
    type_info.expr_types[22] = curlee::types::Type{TypeKind::Int};
    ver::Verifier v(type_info);
    auto cmp = [&](std::size_t l, std::size_t r) {
        parser::Expr lhs = cc_enode(parser::FloatExpr{"1.5"});
        lhs.id = l;
        parser::Expr rhs = cc_enode(parser::FloatExpr{"2.5"});
        rhs.id = r;
        parser::BinaryExpr less;
        less.op = TokenKind::Less;
        less.lhs = std::make_unique<parser::Expr>(std::move(lhs));
        less.rhs = std::make_unique<parser::Expr>(std::move(rhs));
        return cc_enode(std::move(less));
    };
    check(v.expr_has_float_comparison(cmp(11, 12)),
          "float comparison is found");
    check(!v.expr_has_float_comparison(cmp(21, 22)),
          "int comparison is not a float comparison");
    parser::MemberExpr member;
    member.base = std::make_unique<parser::Expr>(cmp(11, 12));
    member.member = "f";
    check(!v.expr_has_float_comparison(cc_enode(std::move(member))),
          "member is not a float comparison");
    parser::PortIOExpr port;
    port.op = "port_inb";
    check(!v.expr_has_float_comparison(cc_enode(std::move(port))),
          "port node is not a float comparison");
    parser::GroupExpr group;
    group.inner = std::make_unique<parser::Expr>(cmp(11, 12));
    check(v.expr_has_float_comparison(cc_enode(std::move(group))),
          "grouped float comparison is found");
}

// Happy/sad: checked indices reject non-Ints and lower the rest.
static void checked_index_arms()
{
    curlee::types::TypeInfo type_info;
    ver::Verifier v(type_info);
    ver::ArrayMeta meta;
    meta.elem_kind = TypeKind::Int;
    meta.len = 4;
    {
        parser::Expr bad = cc_enode(parser::BoolExpr{true});
        const auto res =
            v.lower_checked_index(Span{}, "a", bad, meta);
        check(std::holds_alternative<curlee::diag::Diagnostic>(res),
              "bool index fails");
        check(std::get<curlee::diag::Diagnostic>(res).message.find(
                  "array index must be an Int expression") !=
                  std::string::npos,
              "bool index names the expectation");
    }
    {
        const auto res = v.lower_checked_index(Span{}, "a",
                                               cc_eint("1"), meta);
        check(std::holds_alternative<ver::ExprValue>(res),
              "int index lowers");
        check(std::get<ver::ExprValue>(res).kind == TypeKind::Int,
              "checked index stays Int");
    }
    {
        const auto res = v.lower_checked_index(Span{}, "a",
                                               cc_ename("zz"), meta);
        check(std::holds_alternative<curlee::diag::Diagnostic>(res),
              "unknown index name fails");
    }
}

// Happy: struct array reads are exact for locals, fresh for globals.
static void struct_array_read_arms()
{
    curlee::types::TypeInfo type_info;
    ver::Verifier v(type_info);
    z3::context& zctx = v.solver_.context();
    ver::ArrayMeta local;
    local.elem_kind = curlee::types::TypeKind::Struct;
    local.len = 2;
    const z3::expr term = zctx.constant(
        "arr", zctx.array_sort(zctx.int_sort(), zctx.int_sort()));
    ver::Verifier::StructArrayFieldRef local_ref{&local, term,
                                                 TypeKind::Int};
    const z3::expr picked =
        v.struct_array_read_term(local_ref, zctx.int_val(0));
    check(picked.is_int(), "local struct read selects an Int");
    ver::ArrayMeta global = local;
    global.global = true;
    ver::Verifier::StructArrayFieldRef global_ref{&global, term,
                                                  TypeKind::Int};
    const z3::expr fresh =
        v.struct_array_read_term(global_ref, zctx.int_val(0));
    check(fresh.is_int(), "global struct read is an Int symbol");
}

// Sad: a negative decreases value at loop entry names the obligation.
static void decreases_entry_rejected()
{
    using checker_test_support::has_message_substr;
    using checker_test_support::verify_program;
    const auto result = verify_program(
        "fn main() -> Int {\n"
        "  let i: Int = 0;\n"
        "  while (i < 8)\n"
        "    [ invariant i >= 0 && i <= 8;\n"
        "      decreases 0 - 5; ]\n"
        "  {\n"
        "    i = i + 1;\n"
        "  }\n"
        "  return 0;\n"
        "}\n",
        "negative decreases at entry");
    check(std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
              result),
          "negative decreases fails verification");
    check(has_message_substr(
              std::get<std::vector<curlee::diag::Diagnostic>>(result),
              "decreases expression must be non-negative at loop "
              "entry"),
          "decreases entry names its obligation");
}

} // namespace cc

int main()
{
    cc::float_percent_rejected();
    cc::float_int_mix_rejected();
    cc::bool_junction_arms();
    cc::len_box_ok_unavailable();
    cc::len_arms();
    cc::box_ok_arms();
    cc::unsupported_operators_rejected();
    cc::forall_arms();
    cc::forall_read_handover();
    cc::index_arms();
    cc::old_arms();
    cc::name_arms();
    cc::equality_comparison_rejected();
    cc::ghost_call_arms();
    cc::member_arms();
    cc::string_arms();
    cc::width_tables();
    cc::provenance_edges();
    cc::require_provenance_arms();
    cc::narrowing_arms();
    cc::aliasing_text();
    cc::single_pred_child();
    cc::global_read_arms();
    cc::float_comparison_arms();
    cc::checked_index_arms();
    cc::struct_array_read_arms();
    cc::decreases_entry_rejected();
    std::cout << "checker_cluster_cov_tests: all passed\n";
    return 0;
}
