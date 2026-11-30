// SPDX-License-Identifier: Apache-2.0
// Coverage round 3b (src/verification/checker.cpp remainder): white-box and
// end-to-end drives for arms the round-2 report still counts as missed.
// Every test below names the behavior it proves (happy/sad/bad); the cited
// checker.cpp sites are verified against the base-commit source before
// writing (the round-2 line numbers shifted under issue #327 extractions,
// and the coverage binaries predate them, so each target below was
// re-verified in current source).
#include <cstdint>
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/ast.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type.h>
#include <curlee/verification/checker.h>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include "verification_checker_test_support.h"

#define private public
#include "../src/verification/checker.cpp"
#undef private

namespace cc3b
{
namespace parser = curlee::parser;
namespace ver = curlee::verification;
using namespace curlee::verification;
using curlee::lexer::TokenKind;
using curlee::source::Span;
using curlee::types::TypeKind;
using V = curlee::verification::Verifier;
using Expr = parser::Expr;
using ExprNode = decltype(Expr::node);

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

static Expr mk(ExprNode node)
{
    Expr e;
    e.span = Span{.start = 0, .end = 1};
    e.node = std::move(node);
    return e;
}

static std::unique_ptr<Expr> ptr(ExprNode node)
{
    return std::make_unique<Expr>(mk(std::move(node)));
}

static std::unique_ptr<Expr> int_p(const char* lex)
{
    return ptr(parser::IntExpr{.lexeme = lex});
}

static std::unique_ptr<Expr> name_p(const char* n)
{
    return ptr(parser::NameExpr{.name = n});
}

static Expr box_new_expr()
{
    parser::BoxNewExpr box;
    box.element_name = "Int";
    box.length = int_p("2");
    box.initial = int_p("5");
    return mk(std::move(box));
}

static Expr ptr_of_expr()
{
    parser::PtrOfExpr p;
    p.target = name_p("q");
    return mk(std::move(p));
}

static Expr ptr_read_expr()
{
    parser::PtrReadExpr p;
    p.base = name_p("p");
    return mk(std::move(p));
}

static Expr ptr_addr_expr()
{
    parser::PtrAddrExpr p;
    p.base = name_p("p");
    return mk(std::move(p));
}

// Happy: every fixed-size element width maps, and non-sized kinds decline.
static void addr_elem_byte_size_arms()
{
    using curlee::verification::Verifier;
    check(Verifier::addr_elem_byte_size(TypeKind::U8).value_or(0) == 1,
          "u8 width");
    check(Verifier::addr_elem_byte_size(TypeKind::U16).value_or(0) == 2,
          "u16 width");
    check(Verifier::addr_elem_byte_size(TypeKind::U32).value_or(0) == 4,
          "u32 width");
    check(Verifier::addr_elem_byte_size(TypeKind::U64).value_or(0) == 8,
          "u64 width");
    check(Verifier::addr_elem_byte_size(TypeKind::Int).value_or(0) == 8,
          "int width");
    check(Verifier::addr_elem_byte_size(TypeKind::F32).value_or(0) == 4,
          "f32 width");
    check(Verifier::addr_elem_byte_size(TypeKind::F64).value_or(0) == 8,
          "f64 width");
    check(!Verifier::addr_elem_byte_size(TypeKind::Bool).has_value(),
          "bool has no width");
    check(!Verifier::addr_elem_byte_size(TypeKind::String).has_value(),
          "string has no width");
}

// Sad: malformed numerals decline before Z3 sees them; valid ones lower.
static void try_int_val_arms()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    check(!v.try_int_val("").has_value(), "empty numeral declines");
    check(!v.try_int_val("-").has_value(), "bare minus declines");
    check(!v.try_int_val("12a").has_value(), "alpha suffix declines");
    check(!v.try_int_val("1.5").has_value(), "float spelling declines");
    check(v.try_int_val("42").has_value(), "plain numeral lowers");
    check(v.try_int_val("-7").has_value(), "negative numeral lowers");
    check(v.try_int_val("9999999999999999999999999").has_value(),
          "wide numeral lowers as a bignum");
}

// Bad: popping with no scope open is a silent no-op, never a crash.
static void pop_empty_scope()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.pop_scope();
    check(v.scopes_.empty(), "empty pop leaves no scope");
    check(v.dead_ptr_objects_.empty(), "empty pop expires nothing");
}

// Happy: shadowing an array binding retires the shadowed object id.
static void expire_shadowed_array()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.array_meta_.insert_or_assign(
        "q", ver::ArrayMeta{.elem_kind = TypeKind::Int,
                            .len = 2,
                            .binding_id = 7,
                            .box_ok = std::nullopt});
    v.push_scope();
    v.array_meta_.insert_or_assign(
        "q", ver::ArrayMeta{.elem_kind = TypeKind::Int,
                            .len = 2,
                            .binding_id = 9,
                            .box_ok = std::nullopt});
    v.pop_scope();
    check(v.dead_ptr_objects_.count(9) != 0, "shadowed id retired");
    check(v.dead_ptr_objects_.count(7) == 0, "outer id survives");
}

// Sad: `addr_of` provenance over a group with no inner term declines,
// and over a plain name delegates to the (empty) table.
static void addr_provenance_group_arms()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    {
        parser::GroupExpr g;
        g.inner = nullptr;
        check(!v.addr_provenance_of(mk(std::move(g))).has_value(),
              "null group inner declines");
    }
    {
        parser::GroupExpr g;
        g.inner = name_p("q");
        check(!v.addr_provenance_of(mk(std::move(g))).has_value(),
              "unknown name has no provenance");
    }
}

static void expect_lower_diag(V& v, Expr e, const char* needle,
                              const char* what)
{
    const auto r = v.lower_expr(e);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(r))
    {
        fail(std::string("expected a diagnostic for ") + what);
    }
    if (std::get<curlee::diag::Diagnostic>(r).message.find(needle) ==
        std::string::npos)
    {
        fail(std::string("expected '") + needle + "' for " + what + "; got '" +
             std::get<curlee::diag::Diagnostic>(r).message + "'");
    }
}

static Expr box_call(const char* callee, std::vector<Expr> args)
{
    parser::CallExpr c;
    c.callee = name_p(callee);
    c.args = std::move(args);
    return mk(std::move(c));
}

// Sad: a Box allocation is an owner, never a scalar verification value.
static void box_new_scalar_rejected()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    expect_lower_diag(v, box_new_expr(),
                      "Box allocation cannot be used as a scalar",
                      "box_new scalar");
}

// Sad: `box_ok` arity and shape failures name the exact problem.
static void box_ok_arity_arms()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    expect_lower_diag(v, box_call("box_ok", {}),
                      "box_ok expects exactly one argument", "box_ok empty");
    {
        std::vector<Expr> args;
        args.push_back(mk(parser::NameExpr{"a"}));
        args.push_back(mk(parser::NameExpr{"b"}));
        expect_lower_diag(v, box_call("box_ok", std::move(args)),
                          "box_ok expects exactly one argument",
                          "box_ok pair");
    }
    {
        std::vector<Expr> args;
        args.push_back(mk(parser::IntExpr{"7"}));
        expect_lower_diag(v, box_call("box_ok", std::move(args)),
                          "box_ok expects a Box binding name",
                          "box_ok non-name");
    }
    {
        std::vector<Expr> args;
        args.push_back(mk(parser::NameExpr{"zz"}));
        expect_lower_diag(v, box_call("box_ok", std::move(args)),
                          "box_ok expects a Box<[T]> binding",
                          "box_ok unknown");
    }
}

// Sad: `box_ok` over a plain (non-Box) array names the Box requirement.
static void box_ok_plain_array()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.array_meta_.insert_or_assign(
        "a", ver::ArrayMeta{.elem_kind = TypeKind::Int,
                            .len = 2,
                            .binding_id = 3,
                            .box_ok = std::nullopt});
    std::vector<Expr> args;
    args.push_back(mk(parser::NameExpr{"a"}));
    expect_lower_diag(v, box_call("box_ok", std::move(args)),
                      "box_ok expects a Box<[T]> binding",
                      "box_ok plain array");
}

// Happy: `box_free` lowers to a Unit truth value.
static void box_free_unit()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    std::vector<Expr> args;
    args.push_back(mk(parser::NameExpr{"b"}));
    const auto r = v.lower_expr(box_call("box_free", std::move(args)));
    if (!std::holds_alternative<ExprValue>(r))
    {
        fail("expected box_free to lower");
    }
    const auto& value = std::get<ExprValue>(r);
    check(value.kind == TypeKind::Unit, "box_free is Unit");
    check(value.expr.is_bool(), "box_free lowers to Bool");
}

// Sad: pointer/box shapes carry no global, opaque, port-opaque, or float
// reading, and no branch facts.
static void visitor_fallthrough_arms()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    std::vector<Expr> nodes;
    nodes.push_back(box_new_expr());
    nodes.push_back(ptr_of_expr());
    nodes.push_back(ptr_read_expr());
    nodes.push_back(ptr_addr_expr());
    for (const auto& node : nodes)
    {
        check(!v.expr_is_global_read(node), "no global read");
        check(!v.expr_is_opaque_read(node), "no opaque read");
        check(!v.expr_is_port_opaque_read(node), "no port opaque read");
        check(!v.expr_has_float_comparison(node), "no float comparison");
        std::optional<ver::BranchFacts> out;
        check(!v.lower_condition_facts(node, out), "no branch facts");
        check(!out.has_value(), "facts stay empty");
    }
    {
        parser::ArrayLiteralExpr arr;
        arr.is_list = true;
        arr.list_elements.push_back(mk(parser::NameExpr{"x"}));
        const Expr list = mk(std::move(arr));
        check(!v.expr_is_global_read(list), "list has no global read");
        check(!v.expr_is_opaque_read(list), "list has no opaque read");
        check(!v.expr_is_port_opaque_read(list), "list has no port read");
    }
}

// Sad: a state predicate that matches nothing, or names no live binding,
// discharges to false without a diagnostic.
static void discharge_state_predicate_miss()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    parser::CallExpr call;
    call.callee = name_p("f");
    FunctionSig sig;
    sig.decl = nullptr;
    parser::Pred pred{.span = Span{},
                      .node = parser::PredBool{.value = true}};
    check(!v.discharge_call_state_predicate(pred, call, sig, "requires"),
          "non-state pred with no decl declines");
}

// Sad: a state predicate over an untracked parameter, a non-name argument,
// or an unbound name discharges to false without a diagnostic.
static void discharge_state_predicate_shapes()
{
    auto state_pred = []() {
        parser::PredCall call;
        call.callee = "state";
        call.args.push_back(
            parser::Pred{.span = Span{},
                         .node = parser::PredName{.name = "f"}});
        parser::PredBinary bin;
        bin.op = TokenKind::EqualEqual;
        bin.lhs = std::make_unique<parser::Pred>(
            parser::Pred{.span = Span{}, .node = std::move(call)});
        bin.rhs = std::make_unique<parser::Pred>(parser::Pred{
            .span = Span{}, .node = parser::PredName{.name = "Open"}});
        return parser::Pred{.span = Span{}, .node = std::move(bin)};
    };
    auto fn_with_param = [](const char* param) {
        parser::Function fn;
        fn.name = "f";
        parser::Function::Param p;
        p.name = param;
        fn.params.push_back(std::move(p));
        return fn;
    };
    // Parameter list without the tracked name: index misses.
    {
        curlee::types::TypeInfo type_info;
        V v(type_info);
        parser::Function fn = fn_with_param("g");
        parser::CallExpr call;
        call.callee = name_p("f");
        call.args.push_back(mk(parser::NameExpr{"f"}));
        FunctionSig sig;
        sig.decl = &fn;
        check(!v.discharge_call_state_predicate(state_pred(), call, sig,
                                                "requires"),
              "unknown param declines");
    }
    // Non-name call argument: no binding to consult.
    {
        curlee::types::TypeInfo type_info;
        V v(type_info);
        parser::Function fn = fn_with_param("f");
        parser::CallExpr call;
        call.callee = name_p("f");
        call.args.push_back(mk(parser::IntExpr{"1"}));
        FunctionSig sig;
        sig.decl = &fn;
        check(!v.discharge_call_state_predicate(state_pred(), call, sig,
                                                "requires"),
              "non-name arg declines");
    }
    // Name argument with no tracked state: silent miss.
    {
        curlee::types::TypeInfo type_info;
        V v(type_info);
        parser::Function fn = fn_with_param("f");
        parser::CallExpr call;
        call.callee = name_p("f");
        call.args.push_back(mk(parser::NameExpr{"f"}));
        FunctionSig sig;
        sig.decl = &fn;
        check(!v.discharge_call_state_predicate(state_pred(), call, sig,
                                                "requires"),
              "untracked name declines");
    }
}

// End-to-end helpers over the public verify API.
static void expect_diag_substr(const char* source, const char* needle,
                               const char* what)
{
    const auto r =
        checker_test_support::verify_program(source, what);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(r))
    {
        fail(std::string("expected a diagnostic for ") + what);
    }
    if (!checker_test_support::has_message_substr(
            std::get<std::vector<curlee::diag::Diagnostic>>(r), needle))
    {
        fail(std::string("expected '") + needle + "' for " + what);
    }
}

static void expect_verified_ok(const char* source, const char* what)
{
    const auto r =
        checker_test_support::verify_program(source, what);
    if (!std::holds_alternative<ver::Verified>(r))
    {
        fail(std::string("expected success for ") + what);
    }
}

// Sad: returning a tracked Box under ensures binds `result` to the Box.
static void box_return_bound_ensures()
{
    expect_diag_substr(
        "fn make() -> Box<[Int]>\n"
        "  [ ensures box_ok(result); ]\n"
        "{ let b: Box<[Int]> = box_new::<Int>(2, 5); return b; }\n"
        "fn main() -> Int { return 0; }\n",
        "ensures clause not satisfied", "bound box return ensures");
}

// Sad: returning a fresh allocation binds a symbolic `result` instead.
static void box_return_unbound_ensures()
{
    expect_diag_substr(
        "fn make() -> Box<[Int]>\n"
        "  [ ensures box_ok(result); ]\n"
        "{ return box_new::<Int>(2, 5); }\n"
        "fn main() -> Int { return 0; }\n",
        "ensures clause not satisfied", "unbound box return ensures");
}

// Happy: a String `let` binds through the string table, and reassignment
// rebinds it.
static void string_let_binding()
{
    expect_verified_ok("fn main() -> Int { let s: String = \"hi\"; s = \"bye\"; "
                       "return 0; }\n",
                       "string let verifies");
}

// Happy: a plain struct-typed name's field reads through the field table.
static void struct_field_read()
{
    expect_verified_ok(
        "struct Pt { x: Int; }\n"
        "fn f() -> Int [ ensures result == 3; ]\n"
        "{ let p: Pt = Pt{ x: 3 }; return p.x; }\n"
        "fn main() -> Int { return f(); }\n",
        "struct field read verifies");
}

// Sad (white-box, forged type): a Box of an unsupported element type fails
// closed at the binding. End to end the type checker rejects `Box<[String]>`
// first, so the forged `type_arg` drives the verifier arm directly.
static void box_bad_element_type()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    parser::TypeName bad;
    bad.span = Span{};
    bad.name = "Box";
    bad.is_box = true;
    bad.type_arg = std::string_view{"String"};
    const auto got = v.supported_type(bad);
    check(!got.has_value(), "bad box element declines");
    check(v.diags_.size() == 1, "one diagnostic recorded");
    check(v.diags_.front().message.find(
              "Box element type 'String' is not supported") !=
              std::string::npos,
          "box string element names the type");
}

// Sad: a nested block is outside the straight-line equivalence fragment.
static void equiv_nested_block()
{
    expect_diag_substr(
        "fn a(x: Int) -> Int { { let y: Int = x + 1; } return x + 1; }\n"
        "fn b(x: Int) -> Int { return x + 1; }\n"
        "equiv a == b forall x where x >= 0;\n"
        "fn main() -> Int { return 0; }\n",
        "uses a nested block", "equiv nested block validator");
}

// Sad: a loop body is outside the straight-line fragment on both paths.
static void equiv_loop_body()
{
    expect_diag_substr(
        "fn a(x: Int) -> Int { let i: Int = 0; while (i < x) { i = i + 1; } "
        "return i; }\n"
        "fn b(x: Int) -> Int { return x; }\n"
        "equiv a == b forall x where x >= 0;\n"
        "fn main() -> Int { return 0; }\n",
        "equivalence requires straight-line single-return bodies",
        "equiv loop product");
}

// Sad: a guard that is not a Bool predicate cannot be assumed.
static void equiv_non_bool_guard()
{
    expect_diag_substr(
        "fn a(x: Int) -> Int { return x + 1; }\n"
        "fn b(x: Int) -> Int { return x + 1; }\n"
        "equiv a == b forall x where x;\n"
        "fn main() -> Int { return 0; }\n",
        "cannot use the 'where' guard", "equiv int guard validator");
}

// Sad: String signatures stay outside the equivalence fragment.
static void equiv_string_signatures()
{
    expect_diag_substr(
        "fn a(s: String) -> String { return s; }\n"
        "fn b(s: String) -> String { return s; }\n"
        "equiv a == b forall s where s == \"x\";\n"
        "fn main() -> Int { return 0; }\n",
        "equiv functions must have supported signatures",
        "equiv string params product");
}

// Sad (white-box, forged AST): an `equiv` side whose return value cannot
// lower reports the body, because check_function stays clean while the
// side context cannot model the allocation.
static void equiv_forged_box_return()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn a(x: Int) -> Int { return x; }\n"
        "fn b(x: Int) -> Int { return x; }\n"
        "equiv a == b forall x where x >= 0;\n",
        "equiv forged box return");
    for (auto& fn : program.functions)
    {
        if (fn.name != "a")
        {
            continue;
        }
        for (auto& s : fn.body.stmts)
        {
            if (auto* ret = std::get_if<parser::ReturnStmt>(&s.node))
            {
                ret->value = box_new_expr();
            }
        }
    }
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    check(!program.equivs.empty(), "equiv present");
    const std::size_t before = v.diags_.size();
    v.check_equiv_decl(program.equivs.front(), program);
    bool found = false;
    for (std::size_t i = before; i < v.diags_.size(); ++i)
    {
        if (v.diags_[i].message.find("could not lower the body") !=
            std::string::npos)
        {
            found = true;
        }
    }
    check(found, "forged box return reports the body");
}

// Sad (white-box, forged AST): an `equiv` naming a function the program
// does not declare reports the unknown side.
static void equiv_forged_unknown_rhs()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn a(x: Int) -> Int { return x; }\n"
        "fn b(x: Int) -> Int { return x; }\n"
        "equiv a == b forall x where x >= 0;\n",
        "equiv forged unknown rhs");
    check(!program.equivs.empty(), "equiv present");
    program.equivs.front().rhs = "ghost_missing";
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    const std::size_t before = v.diags_.size();
    v.check_equiv_decl(program.equivs.front(), program);
    bool found = false;
    for (std::size_t i = before; i < v.diags_.size(); ++i)
    {
        if (v.diags_[i].message.find("unknown function 'ghost_missing'") !=
            std::string::npos)
        {
            found = true;
        }
    }
    check(found, "forged unknown rhs reports the name");
}

// Sad (white-box, forged type): a Box `let` with a bad element kind, or
// with no element kind at all, declines without a diagnostic.
static void box_let_bad_elem_arms()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn f() -> Int { let b: Box<[Int]> = box_new::<Int>(2, 5); "
        "box_free(b); return 0; }\n",
        "box let forged");
    static const std::string bad_elem = "String";
    parser::LetStmt* let = nullptr;
    for (auto& s : program.functions.front().body.stmts)
    {
        if (auto* l = std::get_if<parser::LetStmt>(&s.node))
        {
            let = l;
        }
    }
    check(let != nullptr, "box let present");
    {
        curlee::types::TypeInfo type_info;
        V v(type_info);
        let->type.type_arg = bad_elem;
        const std::size_t before = v.diags_.size();
        v.check_box_let(*let);
        check(v.diags_.size() == before, "bad box let stays quiet");
    }
    {
        curlee::types::TypeInfo type_info;
        V v(type_info);
        let->type.type_arg = std::nullopt;
        const std::size_t before = v.diags_.size();
        v.check_box_let(*let);
        check(v.diags_.size() == before, "kind-less box let stays quiet");
    }
}

// Sad (white-box, forged value): a `write()` whose value cannot lower
// reports the value problem.
static void phys_write_value_lower_fail()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    parser::PhysWriteExpr node;
    {
        parser::PhysExpr base;
        base.element_kind = "U32";
        base.lexeme = "0x1000";
        node.base = ptr(std::move(base));
    }
    Expr boxed = box_new_expr();
    node.value = std::make_unique<Expr>(std::move(boxed));
    const auto r = v.lower_phys_write_expr(mk(parser::BoolExpr{true}), node);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(r))
    {
        fail("expected a diagnostic for box write value");
    }
    check(std::get<curlee::diag::Diagnostic>(r).message.find(
              "Box allocation cannot be used as a scalar") != std::string::npos,
          "write value names the box problem");
}

// Sad (white-box, forged lexeme): an undecodable string literal reports the
// decoding problem instead of reaching the solver.
static void string_decode_error()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    parser::StringExpr node;
    node.lexeme = "\"\\q\"";
    const auto r = v.lower_string_expr(node, Span{});
    if (!std::holds_alternative<curlee::diag::Diagnostic>(r))
    {
        fail("expected a diagnostic for bad escape");
    }
    check(std::get<curlee::diag::Diagnostic>(r).message.find(
              "unsupported escape") != std::string::npos,
          "bad escape names the problem");
}

// Sad: registering a ghost function with a String result fails closed.
static void ghost_string_result()
{
    auto program = checker_test_support::parse_program_or_fail(
        "ghost fn g(x: Int) -> String { return \"hi\"; }\n"
        "fn main() -> Int { return 0; }\n",
        "ghost string result");
    check(!program.functions.empty(), "ghost function parsed");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    ver::GhostBodyTable empty;
    v.register_ghost_fn(program.functions.front(), TypeKind::String, empty);
    check(v.diags_.size() == 1, "ghost string reports once");
    check(v.diags_.front().message.find(
              "verification does not support type 'String'") !=
              std::string::npos,
          "ghost string names the type");
}

// Sad: the product fragment owns Int/Bool signatures only; a U8 side
// declines the relational check.
static void equiv_total_fragment_kinds()
{
    FunctionSig ints;
    ints.params = {TypeKind::Int};
    ints.result = TypeKind::Int;
    FunctionSig bools;
    bools.params = {TypeKind::Bool};
    bools.result = TypeKind::Bool;
    FunctionSig bytes;
    bytes.params = {TypeKind::U8};
    bytes.result = TypeKind::U8;
    check(V::equiv_in_total_fragment(ints, ints), "int fragment holds");
    check(!V::equiv_in_total_fragment(ints, bytes), "u8 side declines");
    check(!V::equiv_in_total_fragment(bytes, ints), "u8 lhs declines");
    check(!V::equiv_in_total_fragment(ints, bools), "mixed result declines");
}

// Sad (white-box, no type check): an `equiv` whose bound variables do not
// match the parameter lists reports the mismatch in the product check.
// End to end the type checker rejects this shape first.
static void equiv_product_arity_mismatch()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn a(x: Int) -> Int { return x + 1; }\n"
        "fn b(x: Int) -> Int { return x + 1; }\n"
        "equiv a == b forall x, y where x >= 0;\n",
        "equiv arity mismatch");
    check(!program.equivs.empty(), "equiv present");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    v.contract_table_ = build_milestone_contract_table(program);
    v.check_equiv(program.equivs.front());
    bool found = false;
    for (const auto& d : v.diags_)
    {
        if (d.message.find("equiv bound variables must match") !=
            std::string::npos)
        {
            found = true;
        }
    }
    check(found, "arity mismatch reports the bound variables");
}

// Happy: `ptr_of` over a tracked array lowers to a Ptr value.
static void ptr_of_tracked_array()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.array_meta_.insert_or_assign(
        "q", ver::ArrayMeta{.elem_kind = TypeKind::Int,
                            .len = 2,
                            .binding_id = 11,
                            .box_ok = std::nullopt});
    const auto r = v.lower_expr(ptr_of_expr());
    if (!std::holds_alternative<ExprValue>(r))
    {
        fail("expected ptr_of to lower");
    }
    check(std::get<ExprValue>(r).kind == TypeKind::Ptr, "ptr_of is Ptr");
}

// Happy (white-box, direct call): rebinding a String name stores a fresh
// string symbol. Production callers only pass Int/Bool here, so the
// end-to-end assign router never reaches this arm.
static void assign_var_string_arm()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    const z3::expr value =
        v.solver_.context().string_val("hi");
    v.assign_var("s", TypeKind::String, value);
    check(v.lower_ctx_.string_vars.count("s") != 0, "string rebound");
}

// Sad (white-box, forged type): a Box annotation without an element type
// cannot resolve an element kind.
static void box_missing_element_type()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    parser::TypeName bare;
    bare.span = Span{};
    bare.name = "Box";
    bare.is_box = true;
    bare.type_arg = std::nullopt;
    const auto got = v.supported_type(bare);
    check(!got.has_value(), "bare box declines");
    check(v.diags_.size() == 1, "bare box reports once");
}

// Happy (white-box, forged value): a grouped allocation still binds.
static void box_let_grouped_value()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn f() -> Int { let b: Box<[Int]> = box_new::<Int>(2, 5); "
        "box_free(b); return 0; }\n",
        "box let grouped");
    parser::LetStmt* let = nullptr;
    for (auto& s : program.functions.front().body.stmts)
    {
        if (auto* l = std::get_if<parser::LetStmt>(&s.node))
        {
            let = l;
        }
    }
    check(let != nullptr, "box let present");
    parser::GroupExpr grouped;
    grouped.inner = std::make_unique<Expr>(std::move(let->value));
    let->value = Expr{};
    let->value.node = std::move(grouped);
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.check_box_let(*let);
    check(v.diags_.empty(), "grouped box binds cleanly");
    check(v.array_meta_.count("b") != 0, "grouped box tracked");
}

// Sad (white-box, forged length): a Box length that cannot lower reports
// the length problem instead of binding.
static void box_let_bad_length()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn f() -> Int { let b: Box<[Int]> = box_new::<Int>(2, 5); "
        "box_free(b); return 0; }\n",
        "box let bad length");
    parser::LetStmt* let = nullptr;
    for (auto& s : program.functions.front().body.stmts)
    {
        if (auto* l = std::get_if<parser::LetStmt>(&s.node))
        {
            let = l;
        }
    }
    check(let != nullptr, "box let present");
    if (auto* box = std::get_if<parser::BoxNewExpr>(&let->value.node))
    {
        box->length = name_p("nope");
    }
    else
    {
        fail("box allocation present");
    }
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.check_box_let(*let);
    check(!v.diags_.empty(), "bad length reports");
    if (auto* box = std::get_if<parser::BoxNewExpr>(&let->value.node))
    {
        box->length = int_p("2");
        box->initial = name_p("nope");
    }
    curlee::types::TypeInfo type_info2;
    V v2(type_info2);
    v2.check_box_let(*let);
    check(!v2.diags_.empty(), "bad initial reports");
}

// Sad (white-box, forged table): an `equiv` over a signature entry with no
// declaration stops at the declaration guard. Production collection always
// populates the declaration, so only a forged table reaches this arm.
static void equiv_null_decl_guard()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn a(x: Int) -> Int { return x + 1; }\n"
        "fn b(x: Int) -> Int { return x + 1; }\n"
        "equiv a == b forall x where x >= 0;\n",
        "equiv null decl");
    check(!program.equivs.empty(), "equiv present");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    v.contract_table_ = build_milestone_contract_table(program);
    auto sig_it = v.functions_.find("a");
    check(sig_it != v.functions_.end(), "signature present");
    sig_it->second.decl = nullptr;
    const std::size_t before = v.diags_.size();
    v.check_equiv(program.equivs.front());
    check(v.diags_.size() == before, "null decl stops quietly");
}

// Happy (white-box): walking builtin-child shapes visits their operands
// without recording obligations.
static void walk_builtin_obligation_arms()
{
    auto int_leaf = []() { return int_p("3"); };
    parser::PortIOExpr port;
    port.op = "port_inb";
    port.port = int_leaf();
    parser::PhysWriteExpr phys;
    phys.base = int_leaf();
    phys.value = int_leaf();
    parser::BinaryExpr both;
    both.op = TokenKind::Plus;
    both.lhs = ptr(std::move(port));
    both.rhs = ptr(std::move(phys));
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.walk_expr_for_obligations(mk(std::move(both)));
    check(v.diags_.empty(), "builtin walk stays quiet");
}

// Sad (white-box): a runtime-phys dereference with no provenance fails
// closed when discharged.
static void walk_runtime_phys_deref()
{
    parser::RuntimePhysReadExpr read;
    read.op = "phys_read_u8";
    read.addr = name_p("a");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.walk_expr_for_obligations(mk(std::move(read)));
    check(v.diags_.size() == 1, "unprovenanced deref reports once");
}

// Sad (white-box): a checked read with no tracked pointer fails closed
// when discharged: a missing provenance entry is never trusted.
static void walk_ptr_read_untracked()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.walk_expr_for_obligations(ptr_read_expr());
    check(v.diags_.size() == 1, "untracked read reports once");
}

// Happy (white-box, seeded state): assigning an untracked or unmodelled
// value to a state-tracked name erases the tracking.
static void retrack_untracked_erases()
{
    curlee::types::TypeInfo type_info;
    {
        V v(type_info);
        v.lower_ctx_.state_vars.insert_or_assign(
            "f", v.solver_.context().int_const("st_f"));
        parser::AssignStmt s;
        s.name = "f";
        s.value = mk(parser::NameExpr{"g"});
        v.retrack_state_assignment(s);
        check(v.lower_ctx_.state_vars.count("f") == 0,
              "untracked name erases tracking");
    }
    {
        V v(type_info);
        v.lower_ctx_.state_vars.insert_or_assign(
            "f", v.solver_.context().int_const("st_f"));
        parser::AssignStmt s;
        s.name = "f";
        s.value = mk(parser::IntExpr{"1"});
        v.retrack_state_assignment(s);
        check(v.lower_ctx_.state_vars.count("f") == 0,
              "unmodelled value erases tracking");
    }
}

// Happy: an F32 literal return lowers through the float literal path.
static void float_literal_return()
{
    expect_verified_ok("fn f() -> F32 { return 1.5; }\n"
                       "fn main() -> Int { return 0; }\n",
                       "f32 literal return verifies");
}

// Happy (white-box): a float literal lowers to its recorded kind, defaulting
// to F64 without recorded type info.
static void float_literal_lower()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    parser::FloatExpr lit;
    lit.lexeme = "1.5";
    const auto r = v.lower_expr(mk(std::move(lit)));
    if (!std::holds_alternative<ExprValue>(r))
    {
        fail("expected a float literal to lower");
    }
    check(std::get<ExprValue>(r).kind == TypeKind::F64,
          "unrecorded float defaults to F64");
}

// Sad (white-box, forged type): a by-value array annotation is outside the
// verifier fragment. End to end the type checker rejects this shape first.
static void box_array_by_value()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    parser::TypeName forged;
    forged.span = Span{};
    forged.name = "Int";
    forged.array_len = std::string{"2"};
    forged.is_ref = false;
    const auto got = v.supported_type(forged);
    check(!got.has_value(), "by-value array declines");
    check(v.diags_.size() == 1, "by-value array reports once");
    check(v.diags_.front().message.find("local 'let' bindings") !=
              std::string::npos,
          "by-value array names the rule");
}

// Sad: an `equiv` whose guard reads an array element fails the guard closed.
static void equiv_guard_over_array()
{
    expect_diag_substr(
        "fn s1(a: &[Int; 2]) -> Int { return a[0]; }\n"
        "fn s2(a: &[Int; 2]) -> Int { return a[0]; }\n"
        "equiv s1 == s2 forall a where a[0] >= 0;\n"
        "fn main() -> Int { return 0; }\n",
        "array element reads are not supported in this clause",
        "equiv array guard");
}

// Sad: U8-element array parameters exercise every array-kind arm of the
// equivalence signature check (Int would short-circuit, Bool arrays never
// reach the verifier).
static void equiv_array_element_kinds()
{
    expect_diag_substr(
        "fn s1(a: &[U8; 2]) -> Int { return a[0]; }\n"
        "fn s2(a: &[U8; 2]) -> Int { return a[0]; }\n"
        "equiv s1 == s2 forall a where a[0] >= 0;\n"
        "fn main() -> Int { return 0; }\n",
        "array element reads are not supported in this clause",
        "equiv u8 array guard");
}

// Sad: a constant phys write outside the declared range reports the frame
// violation and names the covering-range fix (covers 7103/7105).
static void phys_frame_direct_violation()
{
    const auto r = checker_test_support::verify_program(
        "fn writer(pm: cap phys.mem) -> Unit [ modifies phys[0x1000..0x1100]; ] {\n"
        "  unsafe {\n"
        "    phys_write_u8(0x2000, 1);\n"
        "  }\n"
        "  return;\n"
        "}\n"
        "fn main() -> Int { return 0; }\n",
        "phys direct frame violation");
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(r))
    {
        fail("expected a diagnostic for phys direct frame violation");
    }
    const auto& diags =
        std::get<std::vector<curlee::diag::Diagnostic>>(r);
    if (!checker_test_support::has_message_substr(diags, "does not cover"))
    {
        fail("expected the phys frame message for direct violation");
    }
    if (!checker_test_support::any_note_has_substr(diags, "list a covering 'phys"))
    {
        fail("expected the covering-range note for direct violation");
    }
}

// Happy: an Int assigned differently on two branches joins to a fresh symbol
// (covers 11272, the int-join fresh lambda).
static void int_join_fresh()
{
    expect_verified_ok(
        "fn f(b: Bool) -> Int {\n"
        "  let x: Int = 0;\n"
        "  if (b) { x = 1; } else { x = 2; }\n"
        "  return x;\n"
        "}\n"
        "fn main() -> Int { return f(true); }\n",
        "int join across branches verifies");
}

// Sad: two `&mut` arrays that differ report both names, covering the
// `", "` separator in the goal note (covers 14055).
static void equiv_two_mut_arrays_refuted()
{
    const auto r = checker_test_support::verify_program(
        "fn awrite1(x: &mut [Int; 2], y: &mut [Int; 2]) -> Unit {\n"
        "  x[0] = 1;\n"
        "  y[0] = 1;\n"
        "  return;\n"
        "}\n"
        "fn awrite2(x: &mut [Int; 2], y: &mut [Int; 2]) -> Unit {\n"
        "  x[0] = 2;\n"
        "  y[0] = 2;\n"
        "  return;\n"
        "}\n"
        "equiv awrite1 == awrite2 forall x, y;\n"
        "fn main() -> Int { return 0; }\n",
        "two mut arrays refuted");
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(r))
    {
        fail("expected a diagnostic for two-mut-array refuted equiv");
    }
    if (!checker_test_support::has_message_substr(
            std::get<std::vector<curlee::diag::Diagnostic>>(r),
            "differ on some input"))
    {
        fail("expected the validator counterexample for two mut arrays");
    }
    if (!checker_test_support::any_note_has_substr(
            std::get<std::vector<curlee::diag::Diagnostic>>(r), "', '"))
    {
        fail("expected the goal note to list two arrays with a separator");
    }
}

// Sad (white-box): a state-transition call whose argument has no tracked
// state stops quietly (covers 8285, the missing-state-var continue).
static void state_transition_missing_state_var()
{
    auto program = checker_test_support::parse_program_or_fail(
        "state File { Open, Closed }\n"
        "fn close(f: File<Open>) -> File<Closed> { return f; }\n"
        "fn main() -> Int { return 0; }\n",
        "state transition missing var");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_state_decls(program);
    v.collect_signatures(program);
    auto it = v.functions_.find("close");
    check(it != v.functions_.end(), "close signature present");
    parser::CallExpr call;
    call.callee = name_p("close");
    call.args.push_back(mk(parser::NameExpr{"missing_arg"}));
    const std::size_t before = v.diags_.size();
    v.apply_state_transitions(call, it->second);
    check(v.diags_.size() == before, "missing state var stays quiet");
    check(v.lower_ctx_.state_vars.count("missing_arg") == 0,
          "missing arg gains no tracking");
}

// Sad (white-box): a state-transition call whose return code is absent stops
// quietly (covers 8290, the missing-code continue).
static void state_transition_missing_code()
{
    auto program = checker_test_support::parse_program_or_fail(
        "state File { Open, Closed }\n"
        "fn close(f: File<Open>) -> File<Closed> { return f; }\n"
        "fn main() -> Int { return 0; }\n",
        "state transition missing code");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_state_decls(program);
    v.collect_signatures(program);
    auto it = v.functions_.find("close");
    check(it != v.functions_.end(), "close signature present");
    // Seed the argument tracking, then drop the return-state code so the
    // code lookup misses.
    v.lower_ctx_.state_vars.insert_or_assign(
        "tracked", v.solver_.context().int_const("st_tracked"));
    v.state_code_exprs_.clear();
    parser::CallExpr call;
    call.callee = name_p("close");
    call.args.push_back(mk(parser::NameExpr{"tracked"}));
    const std::size_t before = v.diags_.size();
    v.apply_state_transitions(call, it->second);
    check(v.diags_.size() == before, "missing code stays quiet");
}

// Sad (white-box, forged arity): an `equiv` lhs whose total return lowers
// to a ghost call with the wrong arity fails closed (covers 8580/8581).
static void equiv_lhs_ghost_arity_fail()
{
    auto program = checker_test_support::parse_program_or_fail(
        "ghost fn g(x: Int) -> Int { return x; }\n"
        "fn a(x: Int) -> Int { return x; }\n"
        "fn b(x: Int) -> Int { return x; }\n"
        "equiv a == b forall x where x >= 0;\n"
        "fn main() -> Int { return 0; }\n",
        "equiv lhs ghost arity");
    for (auto& fn : program.functions)
    {
        if (fn.name != "a")
        {
            continue;
        }
        for (auto& s : fn.body.stmts)
        {
            if (auto* ret = std::get_if<parser::ReturnStmt>(&s.node))
            {
                parser::CallExpr call;
                call.callee = name_p("g");
                call.args.push_back(mk(parser::NameExpr{"x"}));
                call.args.push_back(mk(parser::NameExpr{"x"}));
                ret->value = mk(std::move(call));
            }
        }
    }
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    v.contract_table_ = build_milestone_contract_table(program);
    const std::size_t before = v.diags_.size();
    v.check_equiv(program.equivs.front());
    bool found = false;
    for (std::size_t i = before; i < v.diags_.size(); ++i)
    {
        if (v.diags_[i].message.find("expects 1 argument(s), got 2") !=
            std::string::npos)
        {
            found = true;
        }
    }
    check(found, "lhs ghost arity reports the mismatch");
}

// Sad (white-box, forged arity): an `equiv` rhs whose total return lowers
// to a ghost call with the wrong arity fails closed (covers 8588/8589).
static void equiv_rhs_ghost_arity_fail()
{
    auto program = checker_test_support::parse_program_or_fail(
        "ghost fn g(x: Int) -> Int { return x; }\n"
        "fn a(x: Int) -> Int { return x; }\n"
        "fn b(x: Int) -> Int { return x; }\n"
        "equiv a == b forall x where x >= 0;\n"
        "fn main() -> Int { return 0; }\n",
        "equiv rhs ghost arity");
    for (auto& fn : program.functions)
    {
        if (fn.name != "b")
        {
            continue;
        }
        for (auto& s : fn.body.stmts)
        {
            if (auto* ret = std::get_if<parser::ReturnStmt>(&s.node))
            {
                parser::CallExpr call;
                call.callee = name_p("g");
                call.args.push_back(mk(parser::NameExpr{"x"}));
                call.args.push_back(mk(parser::NameExpr{"x"}));
                call.args.push_back(mk(parser::NameExpr{"x"}));
                ret->value = mk(std::move(call));
            }
        }
    }
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    v.contract_table_ = build_milestone_contract_table(program);
    const std::size_t before = v.diags_.size();
    v.check_equiv(program.equivs.front());
    bool found = false;
    for (std::size_t i = before; i < v.diags_.size(); ++i)
    {
        if (v.diags_[i].message.find("expects 1 argument(s), got 3") !=
            std::string::npos)
        {
            found = true;
        }
    }
    check(found, "rhs ghost arity reports the mismatch");
}

// Happy (white-box): a loop-carried unmodelled float takes the nullopt arm
// of the cond-exit float snapshot (covers 12336).
static void fresh_cond_exit_float_unmodelled()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.lower_ctx_.float_vars.insert("uf");
    const std::unordered_set<std::string_view> assigned{"uf"};
    const std::unordered_set<std::string_view> shadowed;
    const auto exit = v.fresh_cond_exit_state(assigned, shadowed);
    check(exit.float_vars.count("uf") != 0, "unmodelled float exits");
    check(!exit.float_vars.at("uf").has_value(),
          "unmodelled float exits as nullopt");
}

// Happy (white-box, forged type): a `Box` parameter without an element type
// takes the nullopt element arm and skips binding (covers 12725). End to end
// the parser always sets `type_arg` for `Box<[...]>`, so only a forged AST
// reaches this arm.
static void box_param_bare_element()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn fb(b: Box<[Int]>) -> Int { return 0; }\n"
        "fn main() -> Int { return 0; }\n",
        "box bare param");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    parser::Function* target = nullptr;
    for (auto& fn : program.functions)
    {
        if (fn.name == "fb")
        {
            target = &fn;
        }
    }
    check(target != nullptr, "box function present");
    check(!target->params.empty(), "box param present");
    // Forge the parser-unreachable shape: `is_box` without `type_arg`.
    target->params.front().type.type_arg = std::nullopt;
    const std::size_t before = v.diags_.size();
    v.check_function(*target);
    check(v.diags_.size() == before, "bare box param stays quiet");
    check(v.array_meta_.count("b") == 0,
          "bare box param binds no array");
}

// Sad (white-box, forged type): an interface entry with a by-value array
// parameter fails parameter collection (covers 12998).
static void interface_entry_bad_param()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn foo(x: Int) -> Int { return x; }\n"
        "fn main() -> Int { return foo(1); }\n",
        "interface bad param impl");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    // Forged entry: same name, but a by-value array parameter the verifier
    // rejects (end to end the type checker shadows this shape).
    parser::Function entry;
    entry.name = "foo";
    parser::Function::Param bad;
    bad.name = "x";
    bad.type.name = "Int";
    bad.type.array_len = std::string{"2"};
    bad.type.is_ref = false;
    entry.params.push_back(std::move(bad));
    parser::TypeName ret;
    ret.name = "Int";
    entry.return_type = std::move(ret);
    parser::InterfaceDecl iface;
    iface.path = {"m"};
    const std::size_t before = v.diags_.size();
    v.check_interface_entry(iface, entry);
    check(v.diags_.size() > before, "bad entry param reports");
    check(checker_test_support::has_message_substr(
              std::vector<curlee::diag::Diagnostic>(
                  v.diags_.begin() + static_cast<std::ptrdiff_t>(before),
                  v.diags_.end()),
              "array types are only supported"),
          "bad entry param names the array rule");
}

// Helper: a refinement that reads an array the interface scalar context
// cannot model (`a` is never bound there), so lowering fails closed.
static parser::Pred bad_array_refinement()
{
    parser::Pred idx_lit;
    idx_lit.span = Span{};
    idx_lit.node = parser::PredInt{"0"};
    parser::PredIndex idx;
    idx.array = "a";
    idx.index = std::make_unique<parser::Pred>(std::move(idx_lit));
    parser::Pred lhs;
    lhs.span = Span{};
    lhs.node = std::move(idx);
    parser::Pred rhs;
    rhs.span = Span{};
    rhs.node = parser::PredInt{"0"};
    parser::PredBinary bin;
    bin.op = TokenKind::GreaterEqual;
    bin.lhs = std::make_unique<parser::Pred>(std::move(lhs));
    bin.rhs = std::make_unique<parser::Pred>(std::move(rhs));
    parser::Pred out;
    out.span = Span{};
    out.node = std::move(bin);
    return out;
}

// Sad (white-box, forged refinement): an interface entry whose parameter
// refinement reads an array fails lowering (covers 13118/13119).
static void interface_entry_refinement_fail()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn foo(x: Int) -> Int { return x; }\n"
        "fn main() -> Int { return foo(1); }\n",
        "interface entry refinement impl");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    parser::Function entry;
    entry.name = "foo";
    parser::Function::Param p;
    p.name = "x";
    p.type.name = "Int";
    p.refinement = bad_array_refinement();
    entry.params.push_back(std::move(p));
    parser::TypeName ret;
    ret.name = "Int";
    entry.return_type = std::move(ret);
    parser::InterfaceDecl iface;
    iface.path = {"m"};
    const std::size_t before = v.diags_.size();
    v.check_interface_entry(iface, entry);
    check(v.diags_.size() > before, "bad entry refinement reports");
    check(checker_test_support::has_message_substr(
              std::vector<curlee::diag::Diagnostic>(
                  v.diags_.begin() + static_cast<std::ptrdiff_t>(before),
                  v.diags_.end()),
              "is not an array"),
          "bad entry refinement names the array rule");
}

// Sad (white-box, forged refinement): an implementation whose parameter
// refinement reads an array fails lowering (covers 13144/13145).
static void interface_impl_refinement_fail()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn foo(x: Int where a[0] >= 0) -> Int { return x; }\n"
        "fn main() -> Int { return 0; }\n",
        "interface impl refinement impl");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    // Entry is clean; the implementation carries the bad refinement.
    parser::Function entry;
    entry.name = "foo";
    parser::Function::Param p;
    p.name = "x";
    p.type.name = "Int";
    entry.params.push_back(std::move(p));
    parser::TypeName ret;
    ret.name = "Int";
    entry.return_type = std::move(ret);
    parser::InterfaceDecl iface;
    iface.path = {"m"};
    const std::size_t before = v.diags_.size();
    v.check_interface_entry(iface, entry);
    check(v.diags_.size() > before, "bad impl refinement reports");
    check(checker_test_support::has_message_substr(
              std::vector<curlee::diag::Diagnostic>(
                  v.diags_.begin() + static_cast<std::ptrdiff_t>(before),
                  v.diags_.end()),
              "is not an array"),
          "bad impl refinement names the array rule");
}

// Sad (white-box, forged type): an interface entry with a by-value array
// return fails result support (covers 13010).
static void interface_entry_bad_return()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn foo(x: Int) -> Int { return x; }\n"
        "fn main() -> Int { return foo(1); }\n",
        "interface bad return impl");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    parser::Function entry;
    entry.name = "foo";
    parser::Function::Param good;
    good.name = "x";
    good.type.name = "Int";
    entry.params.push_back(std::move(good));
    parser::TypeName bad_ret;
    bad_ret.name = "Int";
    bad_ret.array_len = std::string{"2"};
    bad_ret.is_ref = false;
    entry.return_type = std::move(bad_ret);
    parser::InterfaceDecl iface;
    iface.path = {"m"};
    const std::size_t before = v.diags_.size();
    v.check_interface_entry(iface, entry);
    check(v.diags_.size() > before, "bad entry return reports");
    check(checker_test_support::has_message_substr(
              std::vector<curlee::diag::Diagnostic>(
                  v.diags_.begin() + static_cast<std::ptrdiff_t>(before),
                  v.diags_.end()),
              "array types are only supported"),
          "bad entry return names the array rule");
}

// Sad: a pair that provably differs reports the mismatch with a model.
static void equiv_refuted_pair()
{
    const auto r = checker_test_support::verify_program(
        "fn legacy_sum(x: Int) -> Int { return x + 1; }\n"
        "fn buggy_sum(x: Int) -> Int { return x + 2; }\n"
        "equiv buggy_sum == legacy_sum forall x where x == 3;\n"
        "fn main() -> Int { return 0; }\n",
        "equiv refuted pair");
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(r))
    {
        fail("expected a diagnostic for refuted equiv");
    }
    if (!checker_test_support::has_message_substr(
            std::get<std::vector<curlee::diag::Diagnostic>>(r),
            "differ on some input"))
    {
        fail("expected the validator counterexample for refuted equiv");
    }
    if (!checker_test_support::has_message_substr(
            std::get<std::vector<curlee::diag::Diagnostic>>(r),
            "does not hold"))
    {
        fail("expected the product counterexample for refuted equiv");
    }
}

} // namespace cc3b

int main()
{
    cc3b::addr_elem_byte_size_arms();
    cc3b::try_int_val_arms();
    cc3b::pop_empty_scope();
    cc3b::expire_shadowed_array();
    cc3b::addr_provenance_group_arms();
    cc3b::box_new_scalar_rejected();
    cc3b::box_ok_arity_arms();
    cc3b::box_ok_plain_array();
    cc3b::box_free_unit();
    cc3b::visitor_fallthrough_arms();
    cc3b::discharge_state_predicate_miss();
    cc3b::discharge_state_predicate_shapes();
    cc3b::box_return_bound_ensures();
    cc3b::box_return_unbound_ensures();
    cc3b::string_let_binding();
    cc3b::struct_field_read();
    cc3b::box_bad_element_type();
    cc3b::equiv_nested_block();
    cc3b::equiv_loop_body();
    cc3b::equiv_non_bool_guard();
    cc3b::equiv_string_signatures();
    cc3b::equiv_forged_box_return();
    cc3b::equiv_forged_unknown_rhs();
    cc3b::box_let_bad_elem_arms();
    cc3b::phys_write_value_lower_fail();
    cc3b::string_decode_error();
    cc3b::ghost_string_result();
    cc3b::equiv_total_fragment_kinds();
    cc3b::equiv_product_arity_mismatch();
    cc3b::ptr_of_tracked_array();
    cc3b::assign_var_string_arm();
    cc3b::box_missing_element_type();
    cc3b::box_let_grouped_value();
    cc3b::box_let_bad_length();
    cc3b::equiv_null_decl_guard();
    cc3b::walk_builtin_obligation_arms();
    cc3b::walk_runtime_phys_deref();
    cc3b::walk_ptr_read_untracked();
    cc3b::retrack_untracked_erases();
    cc3b::float_literal_return();
    cc3b::float_literal_lower();
    cc3b::box_array_by_value();
    cc3b::equiv_guard_over_array();
    cc3b::equiv_array_element_kinds();
    cc3b::phys_frame_direct_violation();
    cc3b::state_transition_missing_state_var();
    cc3b::state_transition_missing_code();
    cc3b::equiv_lhs_ghost_arity_fail();
    cc3b::equiv_rhs_ghost_arity_fail();
    cc3b::fresh_cond_exit_float_unmodelled();
    cc3b::box_param_bare_element();
    cc3b::interface_entry_bad_param();
    cc3b::interface_entry_bad_return();
    cc3b::interface_entry_refinement_fail();
    cc3b::interface_impl_refinement_fail();
    cc3b::int_join_fresh();
    cc3b::equiv_two_mut_arrays_refuted();
    cc3b::equiv_refuted_pair();
    std::cout << "checker_cov3b_tests passed\n";
    return 0;
}
