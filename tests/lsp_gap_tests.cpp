// SPDX-License-Identifier: Apache-2.0
//
// Gap tests for src/lsp/lsp.cpp: the lexer-error arm of
// collect_diagnostics, multi-argument predicate calls (lines
// 112/122/202/212) and null-port port-I/O nodes (lines 627/760). The
// implementation is included directly, like lsp_internal_tests.cpp.

#include <curlee/diag/diagnostic.h>
#include <curlee/lexer/lexer.h>
#include <curlee/lexer/token.h>
#include <curlee/parser/ast.h>
#include <curlee/parser/ast_walk.h>
#include <curlee/source/source_file.h>
#include <iostream>
#include <memory>
#include <string>
#include <variant>

namespace
{

int g_failures = 0;

void expect(bool cond, const std::string& what)
{
    if (!cond)
    {
        std::cerr << "FAIL: " << what << "\n";
        ++g_failures;
    }
}

} // namespace

#define main curlee_lsp_main
#include "../src/lsp/lsp.cpp"
#undef main

namespace
{

void case_lexer_error()
{
    // "`" is not lexable (issue #263 made "@" a punctuation token, so it
    // no longer takes this arm): collect_diagnostics must take the
    // lexer-error arm (lines 480-484) and return one diagnostic.
    const auto lexed = curlee::lexer::lex("`\n");
    expect(std::holds_alternative<curlee::diag::Diagnostic>(lexed),
           "lex(`) is a diagnostic");
    const curlee::source::SourceFile file{.path = "gap.curlee",
                                          .contents = "`\n"};
    const auto diags = collect_diagnostics(file);
    expect(diags.size() == 1, "lex error yields one diagnostic");
}

void case_analyze_lexer_error()
{
    // analyze() maps a lexer failure to nullopt (the early arm of
    // analyze in src/lsp/lsp.cpp): unlexable bytes never reach the
    // parser, while valid content analyzes fine.
    const curlee::source::SourceFile bad{.path = "gap.curlee",
                                        .contents = "`\n"};
    expect(!analyze(bad).has_value(), "analyze(`) is nullopt");
    const curlee::source::SourceFile good{
        .path = "gap.curlee", .contents = "fn main() -> Int { return 0; }\n"};
    expect(analyze(good).has_value(), "analyze(valid) succeeds");
}

void case_two_arg_call()
{
    // A call with two arguments iterates the printing loop and takes
    // the comma arm in both pred_to_string variants.
    curlee::parser::Pred arg0;
    arg0.node = curlee::parser::PredBool{true};
    curlee::parser::Pred arg1;
    arg1.node = curlee::parser::PredBool{false};
    curlee::parser::PredCall call;
    call.callee = "f";
    call.args.push_back(std::move(arg0));
    call.args.push_back(std::move(arg1));
    curlee::parser::Pred pred;
    pred.node = std::move(call);
    expect(pred_to_string(pred) == "f(true, false)",
           "pred_to_string call args");
    expect(pred_to_string_with_subst(pred, {}) == "f(true, false)",
           "pred_to_string_with_subst call args");
}

void case_arity_arms()
{
    // Empty and single-argument calls take the loop-skip and
    // no-comma arms in both pred_to_string variants.
    curlee::parser::PredCall bare_call;
    bare_call.callee = "g";
    curlee::parser::Pred bare;
    bare.node = std::move(bare_call);
    expect(pred_to_string(bare) == "g()", "pred_to_string no args");
    expect(pred_to_string_with_subst(bare, {}) == "g()",
           "pred_to_string_with_subst no args");

    curlee::parser::Pred solo;
    solo.node = curlee::parser::PredBool{true};
    curlee::parser::PredCall solo_call;
    solo_call.callee = "h";
    solo_call.args.push_back(std::move(solo));
    curlee::parser::Pred one;
    one.node = std::move(solo_call);
    expect(pred_to_string(one) == "h(true)", "pred_to_string one arg");
    expect(pred_to_string_with_subst(one, {}) == "h(true)",
           "pred_to_string_with_subst one arg");

    // A long callee name overflows SSO, taking the heap-growth arms
    // in both pred_to_string variants.
    curlee::parser::Pred long_arg;
    long_arg.node = curlee::parser::PredBool{false};
    curlee::parser::PredCall long_call;
    long_call.callee = "a_very_long_function_name_overflowing_sso";
    long_call.args.push_back(std::move(long_arg));
    curlee::parser::Pred long_pred;
    long_pred.node = std::move(long_call);
    const std::string long_expect =
        "a_very_long_function_name_overflowing_sso(false)";
    expect(pred_to_string(long_pred) == long_expect,
           "pred_to_string long name");
    expect(pred_to_string_with_subst(long_pred, {}) == long_expect,
           "pred_to_string_with_subst long name");
}

void case_null_port()
{
    // An in-port node has a null port: the port arm is skipped and
    // the value decides the result in both finders.
    curlee::parser::Expr value;
    value.span = curlee::source::Span{.start = 5, .end = 6};
    value.node = curlee::parser::IntExpr{.lexeme = "1"};
    curlee::parser::PortIOExpr port_io;
    port_io.op = "port_inb";
    port_io.port = nullptr;
    port_io.value =
        std::make_unique<curlee::parser::Expr>(std::move(value));
    curlee::parser::Expr expr;
    expr.span = curlee::source::Span{.start = 5, .end = 6};
    const curlee::parser::Expr* value_ptr = port_io.value.get();
    expr.node = std::move(port_io);
    expect(find_expr_at(expr, 5, nullptr) == &expr,
           "find_expr_at null port");
    expect(value_ptr != nullptr, "value pointer is set");
    expect(find_call_expr_at(expr, 5, nullptr) == nullptr,
           "find_call_expr_at null port");
}

void case_string_walker()
{
    // A StringExpr owns no sub-expressions: the walker visits the node
    // itself once through the generic subexprs_of overload, and a
    // string nested in a group is visited with its parent.
    curlee::parser::Expr str;
    str.node = curlee::parser::StringExpr{.lexeme = "\"hi\""};
    int visits = 0;
    auto visit = [&](const curlee::parser::Expr& sub)
    {
        (void)sub;
        ++visits;
    };
    curlee::parser::for_each_subexpr(str, visit);
    expect(visits == 1, "StringExpr visits once");

    curlee::parser::GroupExpr group;
    group.inner =
        std::make_unique<curlee::parser::Expr>(std::move(str));
    curlee::parser::Expr grouped;
    grouped.node = std::move(group);
    visits = 0;
    curlee::parser::for_each_subexpr(grouped, visit);
    expect(visits == 2, "grouped StringExpr visits twice");

    // cov5-C walker-times-node-type matrix: every remaining Expr
    // variant through this caller's visit lambda, with exact counts.
    auto walk_expect = [&](curlee::parser::Expr e, int want,
                           const std::string& what)
    {
        visits = 0;
        curlee::parser::for_each_subexpr(e, visit);
        expect(visits == want, what);
    };
    auto boxed = [](curlee::parser::Expr e)
    {
        return std::make_unique<curlee::parser::Expr>(std::move(e));
    };
    auto leaf = [](auto node)
    {
        curlee::parser::Expr e;
        e.node = std::move(node);
        return e;
    };
    auto name = [&](const char* id)
    {
        return leaf(curlee::parser::NameExpr{.name = id});
    };
    auto int_lit = [&]()
    {
        return leaf(curlee::parser::IntExpr{.lexeme = "1"});
    };
    walk_expect(leaf(curlee::parser::IntExpr{.lexeme = "1"}), 1,
                "walk Int");
    walk_expect(leaf(curlee::parser::FloatExpr{.lexeme = "1.5"}), 1,
                "walk Float");
    walk_expect(leaf(curlee::parser::BoolExpr{.value = true}), 1,
                "walk Bool");
    walk_expect(name("x"), 1, "walk Name");
    walk_expect(leaf(curlee::parser::ScopedNameExpr{.lhs = "m",
                                                    .rhs = "x"}),
                1, "walk ScopedName");
    walk_expect(leaf(curlee::parser::PhysExpr{.element_kind = "U32",
                                              .lexeme = "4096"}),
                1, "walk Phys");
    walk_expect(leaf(curlee::parser::RefArgExpr{.name = "a",
                                                .is_mut = true}),
                1, "walk RefArg");
    {
        curlee::parser::UnaryExpr u;
        u.op = curlee::lexer::TokenKind::Minus;
        u.rhs = boxed(int_lit());
        walk_expect(leaf(std::move(u)), 2, "walk Unary");
    }
    {
        curlee::parser::BinaryExpr b;
        b.op = curlee::lexer::TokenKind::Plus;
        b.lhs = boxed(int_lit());
        b.rhs = boxed(int_lit());
        walk_expect(leaf(std::move(b)), 3, "walk Binary");
    }
    {
        curlee::parser::CallExpr c;
        c.callee = boxed(name("f"));
        c.args.push_back(int_lit());
        walk_expect(leaf(std::move(c)), 3, "walk Call");
    }
    {
        curlee::parser::MemberExpr m;
        m.base = boxed(name("s"));
        m.member = "x";
        walk_expect(leaf(std::move(m)), 2, "walk Member");
    }
    {
        curlee::parser::IndexExpr i;
        i.base = boxed(name("a"));
        i.index = boxed(int_lit());
        walk_expect(leaf(std::move(i)), 3, "walk Index");
    }
    {
        curlee::parser::PhysReadExpr r;
        r.base = boxed(name("p"));
        walk_expect(leaf(std::move(r)), 2, "walk PhysRead");
    }
    {
        curlee::parser::PhysWriteExpr w;
        w.base = boxed(name("p"));
        w.value = boxed(int_lit());
        walk_expect(leaf(std::move(w)), 3, "walk PhysWrite");
    }
    {
        curlee::parser::PortIOExpr in_port;
        in_port.op = "port_inb";
        in_port.port = boxed(int_lit());
        walk_expect(leaf(std::move(in_port)), 2, "walk PortIO in");
    }
    {
        curlee::parser::PortIOExpr out_port;
        out_port.op = "port_outb";
        out_port.port = boxed(int_lit());
        out_port.value = boxed(int_lit());
        walk_expect(leaf(std::move(out_port)), 3, "walk PortIO out");
    }
    {
        curlee::parser::RuntimePhysReadExpr r;
        r.op = "phys_read_u8";
        r.addr = boxed(int_lit());
        walk_expect(leaf(std::move(r)), 2, "walk RuntimePhysRead");
    }
    {
        curlee::parser::RuntimePhysWriteExpr w;
        w.op = "phys_write_u8";
        w.addr = boxed(int_lit());
        w.value = boxed(int_lit());
        walk_expect(leaf(std::move(w)), 3, "walk RuntimePhysWrite");
    }
    {
        curlee::parser::AddrOfExpr a;
        a.target = boxed(name("q"));
        walk_expect(leaf(std::move(a)), 2, "walk AddrOf");
    }
    {
        curlee::parser::StructLiteralExpr lit;
        lit.type_name = "P";
        curlee::parser::StructLiteralExprField field;
        field.name = "x";
        field.value = boxed(int_lit());
        lit.fields.push_back(std::move(field));
        walk_expect(leaf(std::move(lit)), 2, "walk StructLiteral");
    }
    {
        curlee::parser::ArrayLiteralExpr arr;
        arr.value = boxed(int_lit());
        arr.count_lexeme = "2";
        walk_expect(leaf(std::move(arr)), 2, "walk ArrayLiteral");
    }
    {
        curlee::parser::ArrayLiteralExpr list;
        list.is_list = true;
        list.list_elements.push_back(int_lit());
        walk_expect(leaf(std::move(list)), 2, "walk ArrayLiteral list");
    }
    {
        curlee::parser::BoxNewExpr b;
        b.element_name = "Int";
        b.length = boxed(int_lit());
        b.initial = boxed(int_lit());
        walk_expect(leaf(std::move(b)), 3, "walk BoxNew");
    }
    walk_expect(leaf(curlee::parser::BoxNewExpr{}), 1, "walk BoxNew empty");
    walk_expect(leaf(curlee::parser::PtrOfExpr{boxed(name("q"))}), 2,
                "walk PtrOf");
    walk_expect(leaf(curlee::parser::PtrReadExpr{boxed(name("q"))}), 2,
                "walk PtrRead");
    walk_expect(leaf(curlee::parser::PtrAddrExpr{boxed(name("q"))}), 2,
                "walk PtrAddr");
    walk_expect(leaf(curlee::parser::TryExpr{boxed(name("o"))}), 2,
                "walk Try");
    walk_expect(leaf(curlee::parser::TryExpr{}), 1, "walk Try null");
}

} // namespace

int main()
{
    case_lexer_error();
    case_analyze_lexer_error();
    case_two_arg_call();
    case_arity_arms();
    case_null_port();
    case_string_walker();

    if (g_failures != 0)
    {
        return 1;
    }
    std::cout << "lsp_gap_tests: all passed\n";
    return 0;
}
