// SPDX-License-Identifier: Apache-2.0
// Coverage round 8 (other files): both-arm tests for REACHABLE
// branches in include/curlee/types/type.h,
// src/types/type_check_helpers.h, src/verification/total_expr_pred.cpp
// and src/verification/static_frames.cpp (fresh gcovr JSON /tmp/r8.json).
#include "../src/types/type_check_helpers.h"
#include "../src/verification/static_effects_detail.h"
#include <curlee/types/type.h>
#include <curlee/verification/total_expr_pred.h>
#include <cstdlib>
#include <iostream>

static void check(bool v, const char* what)
{
    if (!v)
    {
        std::cerr << "FAIL: " << what << "\n";
        std::exit(1);
    }
}
using curlee::parser::Expr;
using curlee::types::Type;
using curlee::types::TypeKind;
namespace det = curlee::types::type_check_detail;
namespace ver = curlee::verification;

static Expr expr(auto node)
{
    Expr e;
    e.node = std::move(node);
    return e;
}
static Expr int_expr(const char* lex)
{
    return expr(curlee::parser::IntExpr{std::string(lex)});
}
static Expr name_expr(std::string_view n)
{
    return expr(curlee::parser::NameExpr{n});
}
static Expr boxed_expr(Expr e)
{
    auto p = std::make_unique<Expr>(std::move(e));
    return expr(curlee::parser::GroupExpr{std::move(p)});
}

static void check_type_h()
{
    using namespace curlee::types;
    check(!(Type{TypeKind::Int} == Type{TypeKind::Bool}), "L87 kind diff");
    check(Type{TypeKind::Int} == Type{TypeKind::Int}, "L87 kind same");
    check(Type{TypeKind::Capability, "A"} == Type{TypeKind::Capability, "A"},
          "L93 name eq");
    check(!(Type{TypeKind::Capability, "A"} == Type{TypeKind::Capability, "B"}),
          "L93 name ne");
    check(!(Type{.kind = TypeKind::Phys, .element_kind = TypeKind::U8} ==
            Type{.kind = TypeKind::Phys, .element_kind = TypeKind::U16}),
          "L105 elem kind ne");
    check(!(Type{.kind = TypeKind::Phys,
                 .element_kind = TypeKind::U8,
                 .element_name = "X"} ==
            Type{.kind = TypeKind::Phys,
                 .element_kind = TypeKind::U8,
                 .element_name = "Y"}),
          "L105 elem name ne");
    check(Type{.kind = TypeKind::Phys,
               .element_kind = TypeKind::U8,
               .element_name = "X"} ==
              Type{.kind = TypeKind::Phys,
                   .element_kind = TypeKind::U8,
                   .element_name = "X"},
          "L105 phys eq");
    check(to_string(static_cast<TypeKind>(99)) == "<unknown>", "L181 unknown");
    check(to_string(TypeKind::Int) == "Int", "L181 valid");
    const Type arr_named{.kind = TypeKind::Array,
                         .element_kind = TypeKind::U8,
                         .element_name = "U8",
                         .array_len = std::uint64_t{4}};
    check(to_display_string(arr_named) == "[U8; 4]", "L215 named+len");
    const Type arr_kind{.kind = TypeKind::Array, .element_kind = TypeKind::U16};
    check(to_display_string(arr_kind) == "[U16; <unknown>]", "L215/223 kind");
    Type slice = arr_named;
    slice.is_slice = true;
    check(to_display_string(slice) == "&[U8]", "slice display");
    check(to_display_string(Type{TypeKind::Int}) == "Int", "non-array display");
    for (auto k : {TypeKind::Int, TypeKind::U8, TypeKind::U16, TypeKind::U32,
                   TypeKind::U64})
        check(is_array_element_kind(k), "L234 true arm");
    check(!is_array_element_kind(TypeKind::Bool), "L234 false arm");
}

static void check_helpers()
{
    check(det::join_path({"a", "b", "c"}) == "a.b.c", "L34/36 join multi");
    check(det::join_path({"a"}) == "a", "L34 join single");
    check(det::join_path({}).empty(), "join empty");
    check(det::is_int_literal_expr(int_expr("3")), "int literal");
    check(det::is_int_literal_expr(boxed_expr(int_expr("3"))), "L77 group int");
    check(!det::is_int_literal_expr(boxed_expr(name_expr("x"))), "L77 grp name");
    check(!det::is_int_literal_expr(name_expr("x")), "non literal");
    check(det::plain_int_literal(boxed_expr(int_expr("7"))) != nullptr,
          "L95 group plain");
    check(det::plain_int_literal(name_expr("x")) == nullptr, "plain null");
    auto neg = expr(curlee::parser::UnaryExpr{
        curlee::lexer::TokenKind::Minus,
        std::make_unique<Expr>(int_expr("5"))});
    check(det::is_negated_int_literal_expr(neg), "L108 negated");
    auto plus = expr(curlee::parser::UnaryExpr{
        curlee::lexer::TokenKind::Plus,
        std::make_unique<Expr>(int_expr("5"))});
    check(!det::is_negated_int_literal_expr(plus), "L108 wrong op");
    check(!det::is_negated_int_literal_expr(int_expr("5")), "L108 not unary");
    check(det::parse_int_literal_value("1_000") == std::optional<std::uint64_t>{1000},
          "L127 underscore");
    check(det::parse_int_literal_value("0x10") == std::optional<std::uint64_t>{16},
          "L136 hex x");
    check(det::parse_int_literal_value("0X10") == std::optional<std::uint64_t>{16},
          "L137 hex X");
    check(!det::parse_int_literal_value("12a").has_value(), "L143 trailing");
    check(!det::parse_int_literal_value("18446744073709551616").has_value(),
          "L143 overflow");
    check(det::is_constant_int_literal("0xFF"), "const hex");
    check(det::is_constant_int_literal("123"), "const dec");
    check(!det::is_constant_int_literal(""), "L236 empty lexeme");
    check(!det::is_constant_int_literal("12g"), "L243/247 bad char");
    check(det::is_constant_int_literal("1_2"), "const underscore");
}

static void check_helpers_arrays()
{
    curlee::parser::ArrayLiteralExpr rep_node;
    rep_node.value = std::make_unique<Expr>(int_expr("0"));
    rep_node.count_lexeme = "8";
    auto rep = expr(std::move(rep_node));
    check(det::is_array_repeat_int_literal(rep), "repeat int");
    curlee::parser::ArrayLiteralExpr repn_node;
    repn_node.value = std::make_unique<Expr>(name_expr("x"));
    repn_node.count_lexeme = "8";
    auto rep_name = expr(std::move(repn_node));
    check(!det::is_array_repeat_int_literal(rep_name), "L202 repeat name");
    check(!det::is_array_repeat_int_literal(int_expr("1")), "L202 not array");
    std::vector<Expr> elems;
    elems.push_back(int_expr("1"));
    elems.push_back(int_expr("2"));
    curlee::parser::ArrayLiteralExpr list_node;
    list_node.is_list = true;
    list_node.list_elements = std::move(elems);
    auto list = expr(std::move(list_node));
    check(det::is_array_list_int_literals(list), "list ints");
    std::vector<Expr> elems2;
    elems2.push_back(int_expr("1"));
    elems2.push_back(name_expr("x"));
    curlee::parser::ArrayLiteralExpr list2_node;
    list2_node.is_list = true;
    list2_node.list_elements = std::move(elems2);
    auto list2 = expr(std::move(list2_node));
    check(!det::is_array_list_int_literals(list2), "L223 list non-int");
    curlee::parser::ArrayLiteralExpr empty_node;
    empty_node.is_list = true;
    auto empty_list = expr(std::move(empty_node));
    check(!det::is_array_list_int_literals(empty_list), "L217 empty list");
    check(!det::is_array_list_int_literals(rep), "L217 not list");
    const Type u64{TypeKind::U64};
    const Type intt{TypeKind::Int};
    check(det::u64_widening_from_int(u64, intt, int_expr("42")).ok, "L183 widen ok");
    check(!det::u64_widening_from_int(u64, intt, int_expr("4294967296")).ok,
          "L183 widen too big");
    check(det::u64_widening_from_int(u64, intt, name_expr("x")).ok,
          "widen non-literal");
    check(!det::u64_widening_from_int(intt, intt, int_expr("1")).ok,
          "widen wrong kinds");
}

static ver::NameSet names(std::initializer_list<std::string_view> xs)
{
    return ver::NameSet(xs.begin(), xs.end());
}
static bool converts(Expr e, ver::NameSet p, ver::NameSet g)
{
    return ver::total_expr_to_pred(e, p, g).has_value();
}
static Expr bin(curlee::lexer::TokenKind op, Expr l, Expr r)
{
    return expr(curlee::parser::BinaryExpr{
        op, std::make_unique<Expr>(std::move(l)),
        std::make_unique<Expr>(std::move(r))});
}

static void check_total_pred()
{
    using curlee::lexer::TokenKind;
    check(converts(int_expr("42"), {}, {}), "L53 int ok");
    check(converts(int_expr("0x10"), {}, {}), "int hex ok");
    check(!converts(int_expr("99999999999999999999999999"), {}, {}),
          "L53 int overflow");
    check(!converts(int_expr(""), {}, {}), "L53 int empty");
    check(converts(name_expr("x"), names({"x"}), {}), "L66 name in params");
    check(!converts(name_expr("y"), names({"x"}), {}), "L67 name not param");
    check(converts(boxed_expr(int_expr("1")), {}, {}), "L74 group ok");
    auto bad_group = boxed_expr(expr(curlee::parser::StringExpr{"\"s\""}));
    check(!converts(std::move(bad_group), {}, {}), "L76 group bad");
    auto bang = expr(curlee::parser::UnaryExpr{
        TokenKind::Bang, std::make_unique<Expr>(name_expr("x"))});
    check(converts(std::move(bang), names({"x"}), {}), "L83 bang ok");
    auto plus_u = expr(curlee::parser::UnaryExpr{
        TokenKind::Plus, std::make_unique<Expr>(int_expr("1"))});
    check(!converts(std::move(plus_u), {}, {}), "L83 unary unsupported");
    check(converts(bin(TokenKind::Plus, int_expr("1"), int_expr("2")), {}, {}),
          "L96 binary plus");
    check(converts(bin(TokenKind::Slash, int_expr("4"), int_expr("2")), {}, {}),
          "binary div nonzero");
    check(!converts(bin(TokenKind::Slash, int_expr("4"), int_expr("0")), {}, {}),
          "L96 div zero");
    check(!converts(bin(TokenKind::Star, name_expr("a"), name_expr("b")),
                    names({"a", "b"}), {}),
          "L96 star params");
    check(!converts(bin(TokenKind::Plus, name_expr("z"), int_expr("1")), {}, {}),
          "L96 missing operand");
    check(!converts(expr(curlee::parser::StringExpr{"\"s\""}), {}, {}),
          "other expr kind");
}

static void check_total_calls()
{
    using curlee::lexer::TokenKind;
    (void)TokenKind::Plus;
    std::vector<Expr> args;
    args.push_back(int_expr("1"));
    auto call = expr(curlee::parser::CallExpr{
        std::make_unique<Expr>(name_expr("ghost1")), std::move(args)});
    check(converts(std::move(call), {}, names({"ghost1"})), "L111 ghost call");
    std::vector<Expr> args2;
    args2.push_back(int_expr("1"));
    auto call2 = expr(curlee::parser::CallExpr{
        std::make_unique<Expr>(name_expr("real")), std::move(args2)});
    check(!converts(std::move(call2), {}, names({"ghost1"})), "L111 non-ghost");
    std::vector<Expr> args3;
    args3.push_back(expr(curlee::parser::StringExpr{"\"s\""}));
    auto call3 = expr(curlee::parser::CallExpr{
        std::make_unique<Expr>(name_expr("ghost1")), std::move(args3)});
    check(!converts(std::move(call3), {}, names({"ghost1"})), "call bad arg");
    auto call4 = expr(curlee::parser::CallExpr{
        std::make_unique<Expr>(boxed_expr(name_expr("ghost1"))), {}});
    check(!converts(std::move(call4), {}, names({"ghost1"})), "L111 callee group");
}

static void check_static_frames()
{
    namespace d = curlee::verification::detail;
    curlee::parser::Function f;
    f.name = "fn1";
    check(!d::declared_frame(f, {}).has_value(), "L80 no modifies");
    f.modifies = std::vector<curlee::parser::ModifiesEntry>{
        curlee::parser::ModifiesName{{}, "s1"},
        curlee::parser::ModifiesName{{}, "s2"}};
    auto frame = d::declared_frame(f, {"s1"});
    check(frame.has_value() && frame->contains("s1") && !frame->contains("s2"),
          "declared frame filter");
    curlee::parser::Program prog;
    curlee::parser::Function g;
    g.name = "writer";
    prog.functions.push_back(std::move(g));
    curlee::verification::BodyEffects body;
    body.direct = {"s1"};
    body.write_sites = {{"s1", {}}};
    d::Bodies bodies{{"writer", body}};
    d::Sets declared{{"writer", {}}};
    d::Sets writes{{"writer", {"s1"}}};
    auto v = d::frame_violations(prog, bodies, declared, writes);
    check(v.size() == 1 && v[0].static_name == "s1", "L20 write-site violation");
    curlee::verification::BodyEffects body2;
    body2.callees = {"callee"};
    body2.call_sites = {{"callee", {}}};
    d::Bodies bodies2{{"writer", body2}};
    d::Sets writes2{{"callee", {"s9"}}};
    auto v2 = d::frame_violations(prog, bodies2, declared, writes2);
    check(v2.size() == 1 && v2[0].static_name == "s9", "L27/28 call-site violation");
    d::Sets writes3{{"other", {"s9"}}};
    auto v3 = d::frame_violations(prog, bodies2, declared, writes3);
    check(v3.empty(), "L27 callee not in writes");
}

int main()
{
    check_type_h();
    check_helpers();
    check_helpers_arrays();
    check_total_pred();
    check_total_calls();
    check_static_frames();
    std::cout << "coverage_r8_other: all passed\n";
    return 0;
}
