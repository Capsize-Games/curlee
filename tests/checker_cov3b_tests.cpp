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

static void check_diag_has(V& v, const char* needle, const char* what)
{
    for (const auto& d : v.diags_)
    {
        if (d.message.find(needle) != std::string::npos)
        {
            return;
        }
    }
    fail(std::string("expected a diagnostic containing '") + needle +
         "' for " + what);
}

static void check_no_diags(V& v, const char* what)
{
    if (!v.diags_.empty())
    {
        fail(std::string("expected no diagnostics for ") + what + "; got '" +
             v.diags_.front().message + "'");
    }
}

static z3::expr heavy_nonlinear_goal(V& v)
{
    auto& ctx = v.solver_.context();
    z3::expr goal = ctx.bool_val(true);
    for (int i = 0; i < 200; ++i)
    {
        z3::expr xi = ctx.int_const(("cov5a_gap_n" + std::to_string(i)).c_str());
        goal = goal && ((xi * xi) == (i + 1));
    }
    return goal;
}

static void force_unknown(V& v)
{
    z3::params p(v.solver_.context());
    p.set("rlimit", static_cast<unsigned>(1));
    v.solver_.solver_.set(p);
}

static void seed_phys_array(V& v, const char* arr, TypeKind kind,
                             std::uint64_t len, std::uint64_t id)
{
    v.array_meta_.insert_or_assign(
        arr, ver::ArrayMeta{.elem_kind = kind, .len = len, .binding_id = id});
}

static void track_addr(V& v, const char* bind, const char* arr)
{
    parser::AddrOfExpr aof;
    aof.target = name_p(arr);
    v.track_addr_assignment(bind, mk(std::move(aof)));
}

static void seed_addr_eq(V& v, const char* bind, const z3::expr& base)
{
    z3::expr sym = v.solver_.context().int_const(bind);
    v.lower_ctx_.int_vars.insert_or_assign(bind, sym);
    v.facts_.push_back(sym == base);
}

// Sad: a physical write the solver cannot decide reports the write form of
// the unknown diagnostic (covers the is_write arm of the Unknown path).
static void phys_write_unknown_cov5a()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    force_unknown(v);
    seed_phys_array(v, "pq", TypeKind::U8, 16, 41);
    track_addr(v, "pa", "pq");
    seed_addr_eq(v, "pa", v.addr_of_const("pq", 41));
    v.facts_.push_back(heavy_nonlinear_goal(v));
    Expr w = mk(parser::RuntimePhysWriteExpr{.op = "phys_write_u8",
                                            .addr = name_p("pa"),
                                            .value = int_p("1")});
    const auto r = v.lower_expr(w);
    if (!std::holds_alternative<ExprValue>(r))
    {
        fail("expected a prov-unknown write to lower");
    }
    check(std::get<ExprValue>(r).kind == TypeKind::Unit, "unknown write is Unit");
    check(v.diags_.size() == 1, "unknown write reports once");
    check_diag_has(v, "physical memory write out of bounds for 'pq'",
                   "unknown write text");
    check_diag_has(v, "cannot prove access within 16 bytes",
                   "unknown write bounds");
    check_diag_has(v, "solver returned unknown", "unknown write suffix");
}

// Happy: with bounds checking disabled (the cost-model pricing mode) a
// provenance-carrying write lowers silently to Unit (covers the disabled
// arm, which must never emit bounds diagnostics).
static void phys_cost_model_silent_cov5a()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    seed_phys_array(v, "pq", TypeKind::U8, 16, 41);
    track_addr(v, "pa", "pq");
    seed_addr_eq(v, "pa", v.addr_of_const("pq", 41));
    v.bounds_check_enabled_ = false;
    Expr w = mk(parser::RuntimePhysWriteExpr{.op = "phys_write_u8",
                                            .addr = name_p("pa"),
                                            .value = int_p("1")});
    const auto r = v.lower_expr(w);
    if (!std::holds_alternative<ExprValue>(r))
    {
        fail("expected the pricing-mode write to lower");
    }
    check(std::get<ExprValue>(r).kind == TypeKind::Unit, "silent write is Unit");
    check_no_diags(v, "pricing-mode write");
}

// Sad (white-box, forged type): a ghost function whose parameter has an
// unsupported element type stops at the parameter check.
static void ghost_bad_param_cov5a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "ghost fn g(x: Box<[Int]>) -> Int { return x; }\n"
        "fn main() -> Int { return 0; }\n",
        "ghost bad param");
    static const std::string bad_elem = "String";
    for (auto& fn : program.functions)
    {
        if (fn.name != "g")
        {
            continue;
        }
        for (auto& p : fn.params)
        {
            p.type.type_arg = bad_elem;
        }
    }
    check(!program.functions.empty(), "ghost function parsed");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    ver::GhostBodyTable empty;
    v.register_ghost_fn(program.functions.front(), TypeKind::Int, empty);
    check(v.diags_.size() == 1, "bad ghost param reports once");
    check_diag_has(v, "Box element type 'String' is not supported",
                   "bad ghost param text");
}

// Sad (white-box): a ghost function with a String parameter fails closed
// even when the result is a modelled scalar.
static void ghost_string_param_cov5a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "ghost fn h(x: String) -> Int { return 1; }\n"
        "fn main() -> Int { return 0; }\n",
        "ghost string param");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    ver::GhostBodyTable empty;
    v.register_ghost_fn(program.functions.front(), TypeKind::Int, empty);
    check(v.diags_.size() == 1, "string ghost param reports once");
    check_diag_has(v, "verification does not support type 'String'",
                   "string ghost param text");
}

// Sad (white-box, forged type): a ghost function whose parameter cannot be
// supported never reaches ghost registration (covers the !ok arm with a
// ghost declarator).
static void ghost_bad_param_signature_cov5a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "ghost fn g(x: Box<[Int]>) -> Int { return x; }\n"
        "fn main() -> Int { return 0; }\n",
        "ghost bad param signature");
    static const std::string bad_elem = "String";
    for (auto& fn : program.functions)
    {
        if (fn.name != "g")
        {
            continue;
        }
        for (auto& p : fn.params)
        {
            p.type.type_arg = bad_elem;
        }
    }
    curlee::types::TypeInfo type_info;
    V v(type_info);
    ver::GhostBodyTable empty;
    v.register_signature(program.functions.front(), empty);
    check(v.functions_.find("g") == v.functions_.end(),
          "bad ghost signature is not registered");
    check(!v.diags_.empty(), "bad ghost signature reports");
}

static parser::LetStmt* find_box_let(curlee::parser::Program& program,
                                   const char* what)
{
    for (auto& s : program.functions.front().body.stmts)
    {
        if (auto* l = std::get_if<parser::LetStmt>(&s.node))
        {
            return l;
        }
    }
    fail(std::string("expected a box let for ") + what);
    return nullptr;
}

// Sad (white-box, forged shape): a Box allocation with no length binds
// without a length fact instead of crashing (covers the null-length arm).
static void box_null_length_cov5a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn f() -> Int { let b: Box<[Int]> = box_new::<Int>(2, 5); "
        "box_free(b); return 0; }\n",
        "box null length");
    parser::LetStmt* let = find_box_let(program, "null length");
    auto* box =
        std::get_if<parser::BoxNewExpr>(&let->value.node);
    check(box != nullptr, "box allocation present");
    box->length.reset();
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.check_box_let(*let);
    check_no_diags(v, "null-length box binds");
    check(v.array_meta_.count("b") != 0, "null-length box tracked");
}

// Sad (white-box, forged shape): a Box allocation with no initial value
// binds without per-slot facts (covers the null-initial arm).
static void box_null_initial_cov5a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn f() -> Int { let b: Box<[Int]> = box_new::<Int>(2, 5); "
        "box_free(b); return 0; }\n",
        "box null initial");
    parser::LetStmt* let = find_box_let(program, "null initial");
    auto* box =
        std::get_if<parser::BoxNewExpr>(&let->value.node);
    check(box != nullptr, "box allocation present");
    box->initial.reset();
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.check_box_let(*let);
    check_no_diags(v, "null-initial box binds");
    check(v.array_meta_.count("b") != 0, "null-initial box tracked");
}

// Happy: a Box initial value read from another binding still binds the
// owner, but contributes no per-slot facts (covers the non-literal arm).
static void box_nonliteral_init_cov5a()
{
    expect_verified_ok(
        "fn f() -> Int { let n: Int = 5; "
        "let b: Box<[Int]> = box_new::<Int>(2, n); box_free(b); return 0; }\n"
        "fn main() -> Int { return 0; }\n",
        "non-literal box initial verifies");
}

// Sad (white-box, forged initial): a non-Int Box initial value binds the
// owner without a narrowing check (covers the non-Int-kind arm).
static void box_bool_init_cov5a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn f() -> Int { let b: Box<[Int]> = box_new::<Int>(2, 5); "
        "box_free(b); return 0; }\n",
        "box bool initial");
    parser::LetStmt* let = find_box_let(program, "bool initial");
    auto* box =
        std::get_if<parser::BoxNewExpr>(&let->value.node);
    check(box != nullptr, "box allocation present");
    box->initial = ptr(parser::BoolExpr{true});
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.check_box_let(*let);
    check_no_diags(v, "bool-initial box binds");
    check(v.array_meta_.count("b") != 0, "bool-initial box tracked");
}

// Sad (white-box): moving from an untracked name binds a fresh owner
// instead of aliasing anything (covers the meta-miss arm).
static void box_move_untracked_cov5a()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.bind_box_from_value("b2", mk(parser::NameExpr{"ghost"}), TypeKind::Int);
    check_no_diags(v, "untracked box move");
    const auto it = v.array_meta_.find("b2");
    check(it != v.array_meta_.end(), "moved box tracked");
    check(it->second.is_box, "moved box is a box");
}

// Sad (white-box, seeded state): moving from a live non-Box array binds a
// fresh owner and leaves the source alone (covers the non-box arm).
static void box_move_plain_array_cov5a()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.array_meta_.insert_or_assign(
        "a", ver::ArrayMeta{.elem_kind = TypeKind::Int,
                            .len = 2,
                            .binding_id = 3,
                            .box_ok = std::nullopt});
    v.lower_ctx_.array_vars.insert_or_assign(
        "a", v.solver_.context().int_const("arr_a"));
    v.bind_box_from_value("b2", mk(parser::NameExpr{"a"}), TypeKind::Int);
    check_no_diags(v, "plain-array box move");
    check(v.array_meta_.count("a") != 0, "source array survives");
    const auto it = v.array_meta_.find("b2");
    check(it != v.array_meta_.end(), "moved box tracked");
    check(it->second.is_box, "moved box is a box");
}

// Sad (white-box, seeded state): moving from a Box entry with no array
// term binds a fresh owner instead of aliasing (covers the term-miss arm).
static void box_move_missing_term_cov5a()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.array_meta_.insert_or_assign(
        "a", ver::ArrayMeta{.elem_kind = TypeKind::Int,
                            .len = 2,
                            .binding_id = 3,
                            .is_box = true,
                            .box_ok = std::nullopt});
    v.bind_box_from_value("b2", mk(parser::NameExpr{"a"}), TypeKind::Int);
    check_no_diags(v, "termless box move");
    check(v.array_meta_.count("b2") != 0, "moved box tracked");
}

// Sad (white-box, seeded state): a self-move rebinds a fresh owner
// without erasing the entry first (covers the self-name arm).
static void box_move_self_cov5a()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.array_meta_.insert_or_assign(
        "b", ver::ArrayMeta{.elem_kind = TypeKind::Int,
                            .len = 2,
                            .binding_id = 3,
                            .is_box = true,
                            .box_ok = std::nullopt});
    v.lower_ctx_.array_vars.insert_or_assign(
        "b", v.solver_.context().int_const("arr_b"));
    v.bind_box_from_value("b", mk(parser::NameExpr{"b"}), TypeKind::Int);
    check_no_diags(v, "self box move");
    check(v.array_meta_.count("b") != 0, "self-moved box tracked");
}

// Bad: assigning an unsupported kind is a silent no-op, never a crash and
// never a binding (covers the fallthrough arm).
static void assign_unsupported_kind_cov5a()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.assign_var("u", TypeKind::Unit, v.solver_.context().bool_val(true));
    check(v.lower_ctx_.int_vars.count("u") == 0, "unit has no int binding");
    check(v.lower_ctx_.bool_vars.count("u") == 0, "unit has no bool binding");
    check(v.lower_ctx_.string_vars.count("u") == 0,
          "unit has no string binding");
}

// Sad (white-box): a predicate with a bare name on the left and a state
// call on the right is not a state predicate (covers the swapped-side arm).
static void match_state_swapped_sides_cov5a()
{
    parser::PredCall call;
    call.callee = "state";
    call.args.push_back(
        parser::Pred{.span = Span{}, .node = parser::PredName{.name = "f"}});
    parser::PredBinary bin;
    bin.op = TokenKind::EqualEqual;
    bin.lhs = std::make_unique<parser::Pred>(
        parser::Pred{.span = Span{}, .node = parser::PredBool{.value = true}});
    bin.rhs = std::make_unique<parser::Pred>(
        parser::Pred{.span = Span{}, .node = std::move(call)});
    const auto got = V::match_state_predicate(
        parser::Pred{.span = Span{}, .node = std::move(bin)});
    check(!got.has_value(), "bool-vs-state is not a state predicate");
}

// Sad (white-box, seeded state): a state predicate that does not hold is
// diagnosed as not satisfied (covers the mismatch arm).
static void discharge_predicate_fails_cov5a()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.state_vars_.insert_or_assign("f", "Closed");
    parser::PredCall call;
    call.callee = "state";
    call.args.push_back(
        parser::Pred{.span = Span{}, .node = parser::PredName{.name = "f"}});
    parser::PredBinary bin;
    bin.op = TokenKind::EqualEqual;
    bin.lhs = std::make_unique<parser::Pred>(
        parser::Pred{.span = Span{}, .node = std::move(call)});
    bin.rhs = std::make_unique<parser::Pred>(
        parser::Pred{.span = Span{}, .node = parser::PredName{.name = "Open"}});
    parser::Pred pred{.span = Span{}, .node = std::move(bin)};
    check(v.discharge_state_predicate(pred, Span{}), "mismatch is handled");
    check_diag_has(v, "is not satisfied", "mismatch text");
    check_diag_has(v, "== 'Open'", "mismatch expected state");
}

// Sad (white-box, seeded state): a negated state predicate that does not
// hold names the negated expectation (covers the != arm).
static void discharge_predicate_fails_negated_cov5a()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.state_vars_.insert_or_assign("f", "Closed");
    parser::PredCall call;
    call.callee = "state";
    call.args.push_back(
        parser::Pred{.span = Span{}, .node = parser::PredName{.name = "f"}});
    parser::PredBinary bin;
    bin.op = TokenKind::BangEqual;
    bin.lhs = std::make_unique<parser::Pred>(
        parser::Pred{.span = Span{}, .node = std::move(call)});
    bin.rhs = std::make_unique<parser::Pred>(
        parser::Pred{.span = Span{}, .node = parser::PredName{.name = "Closed"}});
    parser::Pred pred{.span = Span{}, .node = std::move(bin)};
    check(v.discharge_state_predicate(pred, Span{}), "negated mismatch handled");
    check_diag_has(v, "!= 'Closed'", "negated mismatch text");
}

// Sad (white-box): a well-formed state predicate with no declaration
// context declines quietly (covers the null-decl arm).
static void discharge_call_null_decl_cov5a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn f(g: Int) -> Int [ requires state(g) == Open; ] { return g; }\n"
        "fn main() -> Int { return 0; }\n",
        "null decl discharge");
    const parser::Pred* pred = nullptr;
    for (const auto& fn : program.functions)
    {
        if (fn.name == "f" && !fn.requires_clauses.empty())
        {
            pred = &fn.requires_clauses.front();
        }
    }
    check(pred != nullptr, "requires clause present");
    parser::CallExpr call;
    call.callee = name_p("f");
    call.args.push_back(mk(parser::NameExpr{"x"}));
    FunctionSig sig;
    sig.decl = nullptr;
    curlee::types::TypeInfo type_info;
    V v(type_info);
    check(!v.discharge_call_state_predicate(*pred, call, sig, "requires"),
          "null decl declines");
    check_no_diags(v, "null decl stays quiet");
}

// Sad (white-box): a state predicate naming a parameter beyond the call
// arity declines quietly (covers the short-args arm).
static void discharge_call_short_args_cov5a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn f(g: Int, h: Int) -> Int [ requires state(h) == Open; ]\n"
        "{ return h; }\n"
        "fn main() -> Int { return f(1); }\n",
        "short args discharge");
    const parser::Function* decl = nullptr;
    const parser::CallExpr* call = nullptr;
    for (const auto& fn : program.functions)
    {
        if (fn.name == "f" && fn.params.size() == 2)
        {
            decl = &fn;
        }
        if (fn.name == "main")
        {
            for (const auto& s : fn.body.stmts)
            {
                if (const auto* ret =
                        std::get_if<parser::ReturnStmt>(&s.node))
                {
                    if (ret->value.has_value())
                    {
                        call = std::get_if<parser::CallExpr>(
                            &ret->value->node);
                    }
                }
            }
        }
    }
    check(decl != nullptr, "two-param declaration present");
    check(call != nullptr, "one-arg call present");
    const parser::Pred* pred = nullptr;
    if (!decl->requires_clauses.empty())
    {
        pred = &decl->requires_clauses.front();
    }
    check(pred != nullptr, "requires clause present");
    FunctionSig sig;
    sig.decl = decl;
    curlee::types::TypeInfo type_info;
    V v(type_info);
    check(!v.discharge_call_state_predicate(*pred, *call, sig, "requires"),
          "short args decline");
    check_no_diags(v, "short args stay quiet");
}

static curlee::parser::TypeName file_type(const char* state)
{
    curlee::parser::TypeName t;
    t.span = Span{};
    t.name = "File";
    t.state_args = {std::string_view(state)};
    return t;
}

static void seed_file_states(V& v)
{
    static curlee::parser::StateDecl file_decl;
    file_decl.span = Span{};
    file_decl.name = "File";
    file_decl.states = {"Open", "Closed"};
    v.state_decls_["File"] = &file_decl;
}

// Happy (white-box, forged decl): returning into a state with a leading
// plain parameter still moves the stateful parameters and `result`
// (covers the plain-first-param arms of both loops).
static void bind_return_transition_plain_first_cov5a()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    seed_file_states(v);
    curlee::parser::Function fn;
    fn.name = "f";
    curlee::parser::Function::Param x;
    x.name = "x";
    x.type.name = "Int";
    curlee::parser::Function::Param g;
    g.name = "g";
    g.type = file_type("Open");
    fn.params.push_back(std::move(x));
    fn.params.push_back(std::move(g));
    fn.return_type = file_type("Closed");
    v.bind_return_transition(fn);
    check(v.state_vars_.count("g") != 0, "stateful param moved");
    check(v.state_vars_.count("result") != 0, "result bound");
    check(v.state_vars_.count("x") == 0, "plain param untouched");
}

// Sad (white-box, forged decl): a call with fewer arguments than
// parameters stops at the missing positions instead of transitioning
// them (covers the plain-param and short-args arms of the transition
// loops; the trailing stateful parameter is safely skipped).
static void apply_state_transition_mixed_cov5a()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    seed_file_states(v);
    curlee::parser::Function fn;
    fn.name = "close2";
    curlee::parser::Function::Param x;
    x.name = "x";
    x.type.name = "Int";
    curlee::parser::Function::Param f;
    f.name = "f";
    f.type = file_type("Open");
    fn.params.push_back(std::move(x));
    fn.params.push_back(std::move(f));
    fn.return_type = file_type("Closed");
    parser::CallExpr call;
    call.callee = name_p("close2");
    call.args.push_back(mk(parser::NameExpr{"f"}));
    FunctionSig sig;
    sig.decl = &fn;
    v.apply_state_transition(call, sig);
    check_no_diags(v, "short call transitions quietly");
    check(v.state_vars_.count("f") == 0, "uncovered arg is skipped");
}

// Sad (white-box, forged value): a `write()` whose value is an integer
// proceeds to the element-kind check (covers the Int-value arm).
static void phys_write_int_value_cov5a()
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
    node.value = int_p("5");
    Expr e = mk(parser::BoolExpr{true});
    const auto r = v.lower_phys_write_expr(e, node);
    if (!std::holds_alternative<ExprValue>(r))
    {
        fail("expected an integer write value to lower");
    }
    check(std::get<ExprValue>(r).kind == TypeKind::Unit, "write is Unit");
    check_no_diags(v, "integer write value");
}

// Sad (white-box, forged callee): a call whose callee is not a name skips
// every builtin-name check and fails as an unsupported call (covers the
// null-callee-name arms of the box_ok/box_free checks).
static void phys_call_nonname_callee_cov5a()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    parser::CallExpr call;
    call.callee = int_p("1");
    const auto r = v.lower_expr(mk(std::move(call)));
    if (!std::holds_alternative<curlee::diag::Diagnostic>(r))
    {
        fail("expected a diagnostic for a non-name callee");
    }
    check(std::get<curlee::diag::Diagnostic>(r).message.find(
              "calls are not supported in verification expressions") !=
              std::string::npos,
          "non-name callee names the problem");
}

// Sad: a constant phys write outside the declared range reports the frame
// violation and names the covering-range fix (covers the known-range arm).
static void frame_known_range_direct_cov5a()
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

// Sad (white-box): an indirect frame violation (a callee writing outside
// the caller's range) names the callee (covers the callee arm).
static void frame_known_range_indirect_cov5a()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    curlee::verification::FrameViolation violation;
    violation.function = "outer";
    violation.span = Span{};
    violation.callee = "writer";
    violation.is_phys = true;
    violation.range_start = 0x2000;
    violation.range_end = 0x2100;
    violation.range_unknown = false;
    const auto d = checker_detail::phys_frame_violation_diagnostic(violation);
    check(d.message.find("'outer' calls 'writer'") != std::string::npos,
          "indirect violation names caller and callee");
    check(d.message.find("physical addresses [8192..8448)") != std::string::npos,
          "indirect violation names the range");
    check(d.message.find("does not cover it") != std::string::npos,
          "indirect violation names the gap");
    bool has_cover_note = false;
    for (const auto& n : d.notes)
    {
        if (n.message.find("list a covering 'phys") != std::string::npos)
        {
            has_cover_note = true;
        }
    }
    check(has_cover_note, "indirect violation carries the fix note");
}

static curlee::parser::Function box_return_fn(bool with_return_type,
                                             bool with_type_arg)
{
    curlee::parser::Function fn;
    fn.name = "make";
    if (with_return_type)
    {
        curlee::parser::TypeName ret;
        ret.span = Span{};
        ret.name = "Box";
        ret.is_box = true;
        if (with_type_arg)
        {
            static const std::string int_elem = "Int";
            ret.type_arg = int_elem;
        }
        fn.return_type = std::move(ret);
    }
    fn.ensures.push_back(
        parser::Pred{.span = Span{}, .node = parser::PredBool{.value = true}});
    return fn;
}

static parser::ReturnStmt box_return_name(const char* name)
{
    parser::ReturnStmt s;
    s.value = mk(parser::NameExpr{name});
    return s;
}

// Sad (white-box, forged signature): returning a name from a function
// with no return type binds a fresh owner for `result` (covers the
// missing-return-type arm and the element-kind fallback).
static void box_result_no_return_type_cov5a()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    curlee::parser::Function fn = box_return_fn(false, false);
    parser::ReturnStmt s = box_return_name("x");
    const std::size_t facts_before = v.facts_.size();
    v.check_box_return(s, Span{}, &fn);
    check_no_diags(v, "typeless box return");
    check(v.facts_.size() > facts_before, "fresh owner constrained");
}

// Sad (white-box, forged signature): returning a name from a bare `Box`
// return binds a fresh Int-element owner (covers the missing-element arm).
static void box_result_bare_box_cov5a()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    curlee::parser::Function fn = box_return_fn(true, false);
    parser::ReturnStmt s = box_return_name("x");
    const std::size_t facts_before = v.facts_.size();
    v.check_box_return(s, Span{}, &fn);
    check_no_diags(v, "bare box return");
    check(v.facts_.size() > facts_before, "fresh owner constrained");
}

// Sad (white-box, seeded state): returning a tracked Box name with no
// array term binds a fresh owner instead of aliasing (covers the
// term-miss arm).
static void box_result_missing_term_cov5a()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.array_meta_.insert_or_assign(
        "x", ver::ArrayMeta{.elem_kind = TypeKind::Int,
                            .len = 2,
                            .binding_id = 9,
                            .is_box = true,
                            .box_ok = std::nullopt});
    curlee::parser::Function fn = box_return_fn(true, true);
    parser::ReturnStmt s = box_return_name("x");
    const std::size_t facts_before = v.facts_.size();
    v.check_box_return(s, Span{}, &fn);
    check_no_diags(v, "termless box return");
    check(v.facts_.size() > facts_before, "fresh owner constrained");
}

// Happy: returning a stateful local (tracked only in the member table,
// not the lowering context) skips the result-state alias (covers the
// untracked-name arm) and still verifies.
static void return_untracked_state_cov5a()
{
    expect_verified_ok(
        "state File { Open, Closed }\n"
        "extern fn open_raw() -> File<Open>;\n"
        "fn f() -> File<Open> {\n"
        "  let h: File<Open> = open_raw();\n"
        "  return h;\n"
        "}\n"
        "fn main() -> Int { return 0; }\n",
        "untracked state return verifies");
}

// Sad (white-box): a non-Int repeat literal records no per-slot facts
// (covers the non-Int-kind arm of the repeat path; Bool arrays are
// rejected by the type checker, so the function is driven directly).
static void bool_repeat_fact_skip_cov5a()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    z3::expr arr = v.fresh_array_symbol("arr_cov5a");
    const std::size_t before = v.facts_.size();
    v.add_array_let_repeat_facts(arr, mk(parser::BoolExpr{true}), 2);
    check(v.facts_.size() == before, "bool repeat records nothing");
    check_no_diags(v, "bool repeat skipped");
}

// Sad (white-box): non-Int list elements record no per-slot facts
// (covers the non-Int-kind arm of the list path).
static void bool_list_fact_skip_cov5a()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    z3::expr arr = v.fresh_array_symbol("arr_cov5b");
    parser::ArrayLiteralExpr list;
    list.is_list = true;
    list.list_elements.push_back(mk(parser::BoolExpr{true}));
    list.list_elements.push_back(mk(parser::BoolExpr{false}));
    const std::size_t before = v.facts_.size();
    v.add_array_let_list_facts(arr, list, 2);
    check(v.facts_.size() == before, "bool list records nothing");
    check_no_diags(v, "bool list skipped");
}

// Happy: a String call result binds through the string table (covers the
// String arm), including when the result is discarded (covers the
// null-out-result arm).
static void string_call_result_let_cov5a()
{
    expect_verified_ok(
        "fn ident(s: String) -> String [ ensures result == s; ] { return s; }\n"
        "fn main() -> Int {\n"
        "  ident(\"hi\");\n"
        "  let t: String = ident(\"hi\");\n"
        "  return 0;\n"
        "}\n",
        "string call results verify");
}

// Sad (white-box, forged type): an Int value bound to a U8 name records
// the equality without an address-ownership step (covers the
// Int-value/non-Int-core arm).
static void u8_let_int_value_cov5a()
{
    parser::LetStmt s;
    s.name = "y";
    s.type.name = "U8";
    s.value = mk(parser::IntExpr{"5"});
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.check_stmt_node(s, Span{}, TypeKind::Int);
    check_no_diags(v, "u8 let with int value");
    check(v.lower_ctx_.int_vars.count("y") != 0, "u8 let recorded");
}

// Happy: a float `let` has no scalar table to rebind and verifies
// (covers the string-lookup-miss arm of the rebind chain).
static void float_let_no_rebind_cov5a()
{
    expect_verified_ok("fn f() -> F32 { let t: F32 = 1.5; return t; }\n"
                       "fn main() -> Int { return 0; }\n",
                       "float let verifies");
}

// Happy (white-box, seeded state): assigning a fresh list to a tracked
// non-Box array falls through to the scalar paths without disturbing
// the array entry (covers the non-box arm).
static void array_reassign_fallthrough_cov5a()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.array_meta_.insert_or_assign(
        "a", ver::ArrayMeta{.elem_kind = TypeKind::Int,
                            .len = 2,
                            .binding_id = 3,
                            .box_ok = std::nullopt});
    v.lower_ctx_.array_vars.insert_or_assign(
        "a", v.solver_.context().int_const("arr_a"));
    parser::AssignStmt s;
    s.name = "a";
    parser::ArrayLiteralExpr list;
    list.is_list = true;
    list.list_elements.push_back(mk(parser::IntExpr{"3"}));
    list.list_elements.push_back(mk(parser::IntExpr{"4"}));
    s.value = mk(std::move(list));
    v.check_stmt_node(s, Span{}, TypeKind::Int);
    check_no_diags(v, "non-box array reassign");
    check(v.array_meta_.count("a") != 0, "reassigned array tracked");
}

// Sad (white-box, forged table): a call whose callee has no usable
// declaration state reports nothing (covers the null-decl and
// typeless-decl arms of the result-state lookup).
static void call_result_state_forged_cov5a()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    {
        FunctionSig sig;
        sig.decl = nullptr;
        v.functions_.insert_or_assign("g", sig);
    }
    static curlee::parser::Function typeless;
    typeless.name = "h";
    {
        FunctionSig sig;
        sig.decl = &typeless;
        v.functions_.insert_or_assign("h", sig);
    }
    for (const char* name : {"g", "h"})
    {
        parser::CallExpr call;
        call.callee = name_p(name);
        check(v.call_result_state(call).empty(), "forged callee has no state");
    }
    check_no_diags(v, "forged result-state lookup");
}

// Sad (white-box, seeded state): assigning from a call with no stateful
// result drops the target's tracking (covers the empty-result arm).
static void retrack_call_plain_cov5a()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.lower_ctx_.state_vars.insert_or_assign(
        "f", v.solver_.context().int_const("st_f"));
    parser::AssignStmt s;
    s.name = "f";
    parser::CallExpr call;
    call.callee = name_p("plain");
    call.args.push_back(mk(parser::IntExpr{"1"}));
    s.value = mk(std::move(call));
    v.retrack_state_assignment(s);
    check(v.lower_ctx_.state_vars.count("f") == 0,
          "plain call result drops tracking");
}

static void check_equiv_diag(const char* source, const char* needle,
                            const char* what, bool use_product)
{
    auto program =
        checker_test_support::parse_program_or_fail(source, what);
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    if (use_product)
    {
        v.contract_table_ = build_milestone_contract_table(program);
        v.check_equiv(program.equivs.front());
    }
    else
    {
        v.check_equiv_decl(program.equivs.front(), program);
    }
    check(!v.diags_.empty(), "equiv screen reports");
    check_diag_has(v, needle, what);
}

static void forge_return_value(curlee::parser::Program& program,
                               const char* fn_name, Expr value)
{
    for (auto& fn : program.functions)
    {
        if (fn.name != fn_name)
        {
            continue;
        }
        for (auto& s : fn.body.stmts)
        {
            if (auto* ret = std::get_if<parser::ReturnStmt>(&s.node))
            {
                ret->value = std::move(value);
            }
        }
    }
}

// Sad (white-box, forged value): an `addr_of` in an equiv body is
// outside the fragment (covers the AddrOf arm).
static void equiv_addr_of_body_cov5a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn a(x: Int) -> Int { return x; }\n"
        "fn b(x: Int) -> Int { return x; }\n"
        "equiv a == b forall x where x >= 0;\n",
        "equiv addr_of body");
    parser::AddrOfExpr addr;
    addr.target = name_p("q");
    forge_return_value(program, "a", mk(std::move(addr)));
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    v.check_equiv_decl(program.equivs.front(), program);
    check_diag_has(v, "uses address-of", "addr_of body text");
}

// Sad (white-box, forged value): a `phys.read()` in an equiv body is
// outside the fragment (covers the PhysRead arm).
static void equiv_phys_read_body_cov5a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn a(x: Int) -> Int { return x; }\n"
        "fn b(x: Int) -> Int { return x; }\n"
        "equiv a == b forall x where x >= 0;\n",
        "equiv phys read body");
    parser::PhysReadExpr read;
    read.base = name_p("p");
    forge_return_value(program, "a", mk(std::move(read)));
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    v.check_equiv_decl(program.equivs.front(), program);
    check_diag_has(v, "uses address-of", "phys read body text");
}

// Sad (white-box, forged value): a runtime phys read in an equiv body is
// outside the fragment (covers the RuntimePhysRead arm).
static void equiv_runtime_phys_read_body_cov5a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn a(x: Int) -> Int { return x; }\n"
        "fn b(x: Int) -> Int { return x; }\n"
        "equiv a == b forall x where x >= 0;\n",
        "equiv runtime phys read body");
    parser::RuntimePhysReadExpr read;
    read.op = "phys_read_u8";
    read.addr = int_p("16");
    forge_return_value(program, "a", mk(std::move(read)));
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    v.check_equiv_decl(program.equivs.front(), program);
    check_diag_has(v, "uses address-of", "runtime phys read body text");
}

// Sad (white-box, forged value): a runtime phys write in an equiv body is
// outside the fragment (covers the RuntimePhysWrite arm).
static void equiv_runtime_phys_write_body_cov6c()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn a(x: Int) -> Int { return x; }\n"
        "fn b(x: Int) -> Int { return x; }\n"
        "equiv a == b forall x where x >= 0;\n",
        "equiv runtime phys write body");
    parser::RuntimePhysWriteExpr write;
    write.op = "phys_write_u8";
    write.addr = int_p("16");
    write.value = int_p("1");
    forge_return_value(program, "a", mk(std::move(write)));
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    v.check_equiv_decl(program.equivs.front(), program);
    check_diag_has(v, "uses address-of", "runtime phys write body text");
}

// Sad: a loop in an equiv body names the loop follow-up (covers the
// While arm of the body screen).
static void equiv_while_body_cov5a()
{
    check_equiv_diag(
        "fn a(x: Int) -> Int { while (x < 10) { x = x + 1; } return x; }\n"
        "fn b(x: Int) -> Int { return x; }\n"
        "equiv a == b forall x where x >= 0;\n"
        "fn main() -> Int { return 0; }\n",
        "uses a loop", "equiv while body", false);
}

// Sad: a branch in an equiv body names the control-flow exclusion
// (covers the If/Match arm of the body screen).
static void equiv_if_body_cov5a()
{
    check_equiv_diag(
        "fn a(x: Int) -> Int { if (x == 1) { return x; } return x; }\n"
        "fn b(x: Int) -> Int { return x; }\n"
        "equiv a == b forall x where x >= 0;\n"
        "fn main() -> Int { return 0; }\n",
        "uses control flow", "equiv if body", false);
}

// Sad: a call inside an index-assign index is still a call (covers the
// found-in-index arm of the body screen).
static void equiv_index_call_body_cov5a()
{
    check_equiv_diag(
        "fn a(x: Int) -> Int { a[f(x)] = 1; return x; }\n"
        "fn b(x: Int) -> Int { return x; }\n"
        "equiv a == b forall x where x >= 0;\n"
        "fn main() -> Int { return 0; }\n",
        "uses a function call", "equiv index call body", false);
}

// Happy: a state ensures clause that holds after a transition discharges
// without reaching the solver (covers the discharge-true arm).
static void stateful_ensures_discharge_cov5a()
{
    expect_verified_ok(
        "state File { Open, Closed }\n"
        "extern fn open_raw() -> File<Open>;\n"
        "extern fn close(f: File<Open>) -> File<Closed>;\n"
        "extern fn is_closed(f: File<Closed>) -> Bool\n"
        "  [ ensures state(f) == Closed; ensures result == true; ];\n"
        "fn main() -> Int {\n"
        "  let f: File<Open> = open_raw();\n"
        "  f = close(f);\n"
        "  let b: Bool = is_closed(f);\n"
        "  if (b) { return 1; }\n"
        "  return 0;\n"
        "}\n",
        "post-transition ensures discharge verifies");
}

// Sad: an equivalence over an extern function reports the assumed body
// (covers the extern arm).
static void extern_equiv_cov5a()
{
    check_equiv_diag(
        "extern fn e(x: Int) -> Int;\n"
        "fn a(x: Int) -> Int { return x; }\n"
        "equiv e == a forall x where x >= 0;\n"
        "fn main() -> Int { return 0; }\n",
        "assumed, not verified", "extern equiv", false);
}

// Sad: an equivalence over different arities reports the mismatch
// (covers the arity arm).
static void equiv_arity_mismatch_cov5a()
{
    check_equiv_diag(
        "fn a(x: Int) -> Int { return x; }\n"
        "fn b(x: Int, y: Int) -> Int { return x; }\n"
        "equiv a == b forall x where x >= 0;\n"
        "fn main() -> Int { return 0; }\n",
        "must have identical parameter and return types",
        "equiv arity mismatch", false);
}

// Sad: an equivalence over different result types reports the mismatch
// (covers the result arm).
static void equiv_result_mismatch_cov5a()
{
    check_equiv_diag(
        "fn a(x: Int) -> Int { return x; }\n"
        "fn b(x: Int) -> Bool { return x == 1; }\n"
        "equiv a == b forall x where x >= 0;\n"
        "fn main() -> Int { return 0; }\n",
        "must have identical parameter and return types",
        "equiv result mismatch", false);
}

// Sad (white-box, forged table): an equivalence whose right side lost
// its signature reports the missing check (covers the rhs-miss arm).
static void equiv_missing_rhs_sig_cov5a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn a(x: Int) -> Int { return x; }\n"
        "fn b(x: Int) -> Int { return x; }\n"
        "equiv a == b forall x where x >= 0;\n",
        "equiv missing rhs sig");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    v.functions_.erase("b");
    v.check_equiv_decl(program.equivs.front(), program);
    check_diag_has(v, "without a checked signature", "missing rhs sig text");
}

// Sad (white-box, forged table): a product check whose right contract
// lost its declaration reports the unknown function (covers the
// rhs-null-contract arm).
static void product_rhs_null_contract_cov5a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn a(x: Int) -> Int { return x; }\n"
        "fn b(x: Int) -> Int { return x; }\n"
        "equiv a == b forall x where x >= 0;\n",
        "product rhs null contract");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    v.contract_table_ = build_milestone_contract_table(program);
    v.contract_table_.find("b")->second.decl = nullptr;
    v.check_equiv(program.equivs.front());
    check_diag_has(v, "unknown function 'b'", "null contract text");
}

// Sad (white-box, forged table): a product check whose right side lost
// its signature reports the unsupported shape (covers the rhs-miss arm).
static void product_rhs_missing_sig_cov5a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn a(x: Int) -> Int { return x; }\n"
        "fn b(x: Int) -> Int { return x; }\n"
        "equiv a == b forall x where x >= 0;\n",
        "product rhs missing sig");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    v.contract_table_ = build_milestone_contract_table(program);
    v.functions_.erase("b");
    v.check_equiv(program.equivs.front());
    check_diag_has(v, "must have supported signatures", "missing sig text");
}

// Sad (white-box, forged table): a product check over a signature with
// no declaration stops quietly (covers the null-decl arm).
static void product_null_decl_quiet_cov5a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn a(x: Int) -> Int { return x; }\n"
        "fn b(x: Int) -> Int { return x; }\n"
        "equiv a == b forall x where x >= 0;\n",
        "product null decl");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    v.contract_table_ = build_milestone_contract_table(program);
    v.functions_.find("a")->second.decl = nullptr;
    const std::size_t before = v.diags_.size();
    v.check_equiv(program.equivs.front());
    check(v.diags_.size() == before, "null decl stops quietly");
}

// Sad (white-box, forged body): a side with a bare `return;` has no
// return value to relate (covers the missing-return arms).
static void equiv_bare_return_cov5a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn a(x: Int) -> Int { return x; }\n"
        "fn b(x: Int) -> Int { return x; }\n"
        "equiv a == b forall x where x >= 0;\n",
        "equiv bare return");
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
                ret->value.reset();
            }
        }
    }
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    v.check_equiv_decl(program.equivs.front(), program);
    check_diag_has(v, "could not determine a return value",
                   "bare return text");
}

// Sad (white-box, forged body): an Int `let` bound to an ill-typed
// predicate leaves the relational fragment (covers the unlowerable arm).
static void ghost_let_unlowerable_cov5a()
{
    check_equiv_diag(
        "fn a(x: Int) -> Int { let y: Bool = x + true; return y; }\n"
        "fn b(x: Int) -> Int { return x; }\n"
        "equiv a == b forall x where x >= 0;\n"
        "fn main() -> Int { return 0; }\n",
        "equivalence requires straight-line", "unlowerable equiv let", true);
}

static std::string heavy_guard_source()
{
    // Hundreds of linear disequalities: trivially consistent, but far
    // more preprocessing than an rlimit of 1 allows, so the product and
    // validator queries both report Unknown deterministically.
    std::string guard = "x >= 0";
    for (int k = 1; k <= 400; ++k)
    {
        guard += " && x != " + std::to_string(k);
    }
    return "fn legacy_sum(x: Int) -> Int { return x + 1; }\n"
           "fn buggy_sum(x: Int) -> Int { return x + 2; }\n"
           "equiv buggy_sum == legacy_sum forall x where " +
           guard +
           ";\n"
           "fn main() -> Int { return 0; }\n";
}

// Sad: a nonlinear product query the solver cannot close reports Unknown
// instead of hanging (covers the product Unknown arm).
static void equiv_unknown_product_cov5a()
{
    const std::string source = heavy_guard_source();
    auto program = checker_test_support::parse_program_or_fail(
        source, "equiv unknown product");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    force_unknown(v);
    v.collect_signatures(program);
    v.contract_table_ = build_milestone_contract_table(program);
    v.check_equiv(program.equivs.front());
    check_diag_has(v, "could not be proven (solver returned unknown)",
                   "product unknown text");
}

// Sad: a nonlinear validator query the solver cannot close reports
// Unknown instead of hanging (covers the validator Unknown arm).
static void equiv_unknown_validator_cov5a()
{
    const std::string source = heavy_guard_source();
    auto program = checker_test_support::parse_program_or_fail(
        source, "equiv unknown validator");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    force_unknown(v);
    v.collect_signatures(program);
    v.check_equiv_decl(program.equivs.front(), program);
    check_diag_has(v, "could not be proved (solver returned unknown",
                   "validator unknown text");
}

// Sad (issue #385): a slow equiv query through the default solver policy
// stays bounded and fails closed without any forcing. The pair genuinely
// differs (x = 0 satisfies the guard with outputs 1 vs 2), so a clean
// pass is impossible: the verdict is either a counterexample ("does not
// hold") or a solver-unknown error — never a silent pass, never a hang.
static void equiv_slow_query_bounded_policy()
{
    const std::string source = heavy_guard_source();
    auto program = checker_test_support::parse_program_or_fail(
        source, "equiv slow query bounded");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    v.check_equiv_decl(program.equivs.front(), program);
    check(!v.diags_.empty(), "slow query reports instead of passing");
    bool closed = false;
    for (const auto& d : v.diags_)
    {
        if (d.message.find("does not hold") != std::string::npos ||
            d.message.find("differ on some input") != std::string::npos ||
            d.message.find("could not be proved") != std::string::npos ||
            d.message.find("unknown") != std::string::npos)
        {
            closed = true;
        }
    }
    check(closed, "slow query fails closed (counterexample or unknown)");
}

// Sad (white-box): a by-value Box argument that is not a binding name
// cannot move the owner, so the callee view stays unbound (covers the
// non-name Box argument arm; the type checker only admits live names,
// so the binder is driven directly). A name argument binds by contrast.
static void box_param_temp_move_cov5a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn take(b: Box<[Int]>) -> Int { box_free(b); return 0; }\n"
        "fn main() -> Int { return 0; }\n",
        "box param binder seed");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    const auto sig_it = v.functions_.find("take");
    check(sig_it != v.functions_.end(), "box callee registered");
    const FunctionSig& sig = sig_it->second;
    auto run_bind = [&](Expr arg) {
        parser::CallExpr call;
        call.callee = name_p("take");
        call.args.push_back(std::move(arg));
        LoweringContext ctx(v.solver_.context());
        std::unordered_map<std::string_view, ver::ArrayMeta> metas;
        v.bind_contract_arrays(call, sig, ctx, metas);
        return metas.count("b") != 0;
    };
    {
        V w(type_info);
        w.array_meta_.insert_or_assign(
            "caller_box", ver::ArrayMeta{.elem_kind = TypeKind::Int,
                                         .len = 2,
                                         .binding_id = 3,
                                         .is_box = true,
                                         .box_ok = std::nullopt});
        w.lower_ctx_.array_vars.insert_or_assign(
            "caller_box", w.solver_.context().int_const("arr_cb"));
        parser::CallExpr call;
        call.callee = name_p("take");
        call.args.push_back(mk(parser::NameExpr{"caller_box"}));
        LoweringContext ctx(w.solver_.context());
        std::unordered_map<std::string_view, ver::ArrayMeta> metas;
        w.bind_contract_arrays(call, sig, ctx, metas);
        check(metas.count("b") != 0, "name box arg binds the callee view");
    }
    parser::BoxNewExpr fresh;
    fresh.element_name = "Int";
    fresh.length = int_p("2");
    fresh.initial = int_p("5");
    check(!run_bind(mk(std::move(fresh))), "temp box arg stays unbound");
}

// Sad (white-box): a stateful-param call whose argument was never tracked
// stays quiet (covers the untracked-name miss arm of the requires-time
// state mirroring: the Struct-typed argument lowers without a lowering
// context entry, so the state lookup misses and nothing is inherited).
static void untracked_state_arg_call_cov6a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "state File { Open, Closed }\n"
        "fn g(f: File<Open>) -> Int { return 0; }\n"
        "fn main() -> Int { return 0; }\n",
        "untracked state arg call");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_state_decls(program);
    v.collect_signatures(program);
    auto it = v.functions_.find("g");
    check(it != v.functions_.end(), "stateful callee registered");
    parser::CallExpr call;
    call.callee = name_p("g");
    call.args.push_back(mk(parser::NameExpr{"untracked_arg"}));
    const std::size_t before = v.diags_.size();
    v.check_call(call);
    check(v.diags_.size() == before, "untracked state arg stays quiet");
    check(v.lower_ctx_.state_vars.count("untracked_arg") == 0,
          "untracked arg gains no tracking");
}

// Sad (white-box): a String-result call with no result capture stays
// quiet (covers the null-out-result arm: the bound result symbol is
// simply not stored anywhere, and the inherited ensures is assumed).
static void string_call_null_out_result_cov6a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn ident(s: String) -> String [ ensures result == s; ] "
        "{ return s; }\n"
        "fn main() -> Int { return 0; }\n",
        "string call null out result");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    auto it = v.functions_.find("ident");
    check(it != v.functions_.end(), "string callee registered");
    parser::CallExpr call;
    call.callee = name_p("ident");
    call.args.push_back(mk(parser::StringExpr{"\"hi\""}));
    const std::size_t before = v.diags_.size();
    v.check_call(call);
    check(v.diags_.size() == before, "discarded string result stays quiet");
}

// Sad (white-box): a state transition over a contract-less signature
// stops quietly (covers the null-decl arm of the transition guard).
static void state_transition_null_decl_cov6a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "state File { Open, Closed }\n"
        "fn close(f: File<Open>) -> File<Closed> { return f; }\n"
        "fn main() -> Int { return 0; }\n",
        "state transition null decl");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_state_decls(program);
    v.collect_signatures(program);
    auto it = v.functions_.find("close");
    check(it != v.functions_.end(), "close signature present");
    parser::CallExpr call;
    call.callee = name_p("close");
    call.args.push_back(mk(parser::NameExpr{"missing_arg"}));
    FunctionSig sig;
    sig.decl = nullptr;
    const std::size_t before = v.diags_.size();
    v.apply_state_transitions(call, sig);
    check(v.diags_.size() == before, "null decl stays quiet");
}

// Sad (white-box, forged table): a product check whose left contract
// is intact but whose right signature lost its declaration stops
// quietly (covers the rhs-null-decl arm).
static void product_rhs_null_decl_cov6a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn a(x: Int) -> Int { return x; }\n"
        "fn b(x: Int) -> Int { return x; }\n"
        "equiv a == b forall x where x >= 0;\n",
        "product rhs null decl");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    v.contract_table_ = build_milestone_contract_table(program);
    v.functions_.find("b")->second.decl = nullptr;
    const std::size_t before = v.diags_.size();
    v.check_equiv(program.equivs.front());
    check(v.diags_.size() == before, "null rhs decl stops quietly");
}

// Sad (white-box): returning a stateful-typed name the lowering context
// never tracked skips the result-state alias quietly (covers the
// struct-return miss arm: no entry, no alias, no diagnostic).
static void struct_return_untracked_state_cov6a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "state File { Open, Closed }\n"
        "fn f() -> File<Closed> { return f; }\n"
        "fn main() -> Int { return 0; }\n",
        "struct return untracked state");
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_state_decls(program);
    v.collect_signatures(program);
    const curlee::parser::Function* func = nullptr;
    for (const auto& fn : program.functions)
    {
        if (fn.name == "f")
        {
            func = &fn;
        }
    }
    check(func != nullptr, "stateful function present");
    parser::ReturnStmt ret;
    ret.value = mk(parser::NameExpr{"ghost_result"});
    const std::size_t before = v.diags_.size();
    v.check_struct_return(ret, Span{}, func);
    check(v.diags_.size() == before, "untracked state return stays quiet");
}

// Sad (white-box, forged value): an equivalence side with no return
// statement on the right has no return value to relate (covers the
// missing-side-b-return arm).
static void equiv_no_return_rhs_cov6a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn a(x: Int) -> Int { return x; }\n"
        "fn b(x: Int) -> Int { return x; }\n"
        "equiv a == b forall x where x >= 0;\n",
        "equiv no return rhs");
    for (auto& fn : program.functions)
    {
        if (fn.name == "b")
        {
            fn.body.stmts.clear();
        }
    }
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    v.check_equiv_decl(program.equivs.front(), program);
    check_diag_has(v, "could not determine a return value",
                   "no-return rhs text");
}

// Sad (white-box, forged value): an equivalence side with a bare
// `return;` on the left has no return value to relate (covers the
// missing-side-a-value arm).
static void equiv_bare_return_lhs_cov6a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn a(x: Int) -> Int { return x; }\n"
        "fn b(x: Int) -> Int { return x; }\n"
        "equiv a == b forall x where x >= 0;\n",
        "equiv bare return lhs");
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
                ret->value.reset();
            }
        }
    }
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    v.check_equiv_decl(program.equivs.front(), program);
    check_diag_has(v, "could not determine a return value",
                   "bare lhs return text");
}

// Sad (white-box, forged value): an equivalence side with no return
// statement on the left has no return value to relate (covers the
// missing-side-a-return arm).
static void equiv_no_return_lhs_cov6a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn a(x: Int) -> Int { return x; }\n"
        "fn b(x: Int) -> Int { return x; }\n"
        "equiv a == b forall x where x >= 0;\n",
        "equiv no return lhs");
    for (auto& fn : program.functions)
    {
        if (fn.name == "a")
        {
            fn.body.stmts.clear();
        }
    }
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    v.check_equiv_decl(program.equivs.front(), program);
    check_diag_has(v, "could not determine a return value",
                   "no-return lhs text");
}

// Sad: an equivalence with an extern function on the right reports the
// assumed body (covers the rhs-extern arm).
static void extern_equiv_rhs_cov6a()
{
    check_equiv_diag(
        "fn a(x: Int) -> Int { return x + 1; }\n"
        "extern fn e(x: Int) -> Int;\n"
        "equiv a == e forall x where x >= 0;\n"
        "fn main() -> Int { return 0; }\n",
        "assumed, not verified", "extern rhs equiv", false);
}

// Sad (white-box, forged statement): a `match` in an equiv body names
// the control-flow exclusion (covers the Match arm of the body screen).
static void equiv_match_body_cov6a()
{
    auto program = checker_test_support::parse_program_or_fail(
        "fn a(x: Int) -> Int { return x; }\n"
        "fn b(x: Int) -> Int { return x; }\n"
        "equiv a == b forall x where x >= 0;\n",
        "equiv match body");
    for (auto& fn : program.functions)
    {
        if (fn.name != "a")
        {
            continue;
        }
        for (auto& s : fn.body.stmts)
        {
            parser::MatchStmt match;
            match.value = mk(parser::NameExpr{"x"});
            s.node = std::move(match);
        }
    }
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.collect_signatures(program);
    v.check_equiv_decl(program.equivs.front(), program);
    check_diag_has(v, "uses control flow", "match body text");
}

// Sad (white-box, forged type): a Bool `let` bound to an Int value
// records nothing and stays quiet (covers the Int-value/non-Int-core
// arm of the rebind chain).
static void bool_let_int_value_cov6a()
{
    parser::LetStmt s;
    s.name = "w";
    s.type.name = "Bool";
    s.value = mk(parser::IntExpr{"5"});
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.check_stmt_node(s, Span{}, TypeKind::Int);
    check_no_diags(v, "bool let with int value");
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
    cc3b::phys_write_unknown_cov5a();
    cc3b::phys_cost_model_silent_cov5a();
    cc3b::ghost_bad_param_cov5a();
    cc3b::ghost_string_param_cov5a();
    cc3b::ghost_bad_param_signature_cov5a();
    cc3b::box_null_length_cov5a();
    cc3b::box_null_initial_cov5a();

    cc3b::box_nonliteral_init_cov5a();
    cc3b::box_bool_init_cov5a();
    cc3b::box_move_untracked_cov5a();
    cc3b::box_move_plain_array_cov5a();
    cc3b::box_move_missing_term_cov5a();
    cc3b::box_move_self_cov5a();
    cc3b::assign_unsupported_kind_cov5a();
    cc3b::match_state_swapped_sides_cov5a();
    cc3b::discharge_predicate_fails_cov5a();
    cc3b::discharge_predicate_fails_negated_cov5a();
    cc3b::discharge_call_null_decl_cov5a();
    cc3b::discharge_call_short_args_cov5a();
    cc3b::bind_return_transition_plain_first_cov5a();
    cc3b::apply_state_transition_mixed_cov5a();
    cc3b::phys_write_int_value_cov5a();
    cc3b::phys_call_nonname_callee_cov5a();
    cc3b::frame_known_range_direct_cov5a();
    cc3b::frame_known_range_indirect_cov5a();
    cc3b::box_result_no_return_type_cov5a();
    cc3b::box_result_bare_box_cov5a();
    cc3b::box_result_missing_term_cov5a();
    cc3b::return_untracked_state_cov5a();
    cc3b::bool_repeat_fact_skip_cov5a();
    cc3b::bool_list_fact_skip_cov5a();
    cc3b::string_call_result_let_cov5a();
    cc3b::u8_let_int_value_cov5a();
    cc3b::float_let_no_rebind_cov5a();
    cc3b::array_reassign_fallthrough_cov5a();
    cc3b::call_result_state_forged_cov5a();
    cc3b::retrack_call_plain_cov5a();
    cc3b::equiv_addr_of_body_cov5a();
    cc3b::equiv_phys_read_body_cov5a();
    cc3b::equiv_runtime_phys_read_body_cov5a();
    cc3b::equiv_runtime_phys_write_body_cov6c();
    cc3b::equiv_while_body_cov5a();
    cc3b::equiv_if_body_cov5a();
    cc3b::equiv_index_call_body_cov5a();
    cc3b::stateful_ensures_discharge_cov5a();
    cc3b::extern_equiv_cov5a();
    cc3b::equiv_arity_mismatch_cov5a();
    cc3b::equiv_result_mismatch_cov5a();
    cc3b::equiv_missing_rhs_sig_cov5a();
    cc3b::product_rhs_null_contract_cov5a();
    cc3b::product_rhs_missing_sig_cov5a();
    cc3b::product_null_decl_quiet_cov5a();
    cc3b::equiv_bare_return_cov5a();
    cc3b::ghost_let_unlowerable_cov5a();
    cc3b::equiv_unknown_product_cov5a();
    cc3b::equiv_unknown_validator_cov5a();
    cc3b::equiv_slow_query_bounded_policy();
    cc3b::box_param_temp_move_cov5a();
    cc3b::untracked_state_arg_call_cov6a();
    cc3b::string_call_null_out_result_cov6a();
    cc3b::state_transition_null_decl_cov6a();
    cc3b::product_rhs_null_decl_cov6a();
    cc3b::struct_return_untracked_state_cov6a();
    cc3b::equiv_no_return_rhs_cov6a();
    cc3b::equiv_bare_return_lhs_cov6a();
    cc3b::equiv_no_return_lhs_cov6a();
    cc3b::extern_equiv_rhs_cov6a();
    cc3b::equiv_match_body_cov6a();
    cc3b::bool_let_int_value_cov6a();
    std::cout << "checker_cov3b_tests passed\n";
    return 0;
}
