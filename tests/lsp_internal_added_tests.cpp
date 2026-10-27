// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include <cassert>
#include <curlee/diag/diagnostic.h>
#include <curlee/lexer/token.h>
#include <curlee/parser/ast.h>
#include <curlee/source/source_file.h>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

#define main curlee_lsp_main
#include "../src/lsp/lsp.cpp"
#undef main

static curlee::source::Span hover_span()
{
    return {.start = 0, .end = 10};
}

static curlee::source::LineMap hover_map()
{
    return curlee::source::LineMap{
        std::string_view{"fn f() -> Int { return 0; }"}};
}

static void check_null_callee_hover()
{
    using curlee::parser::Expr;
    const auto span = hover_span();
    const auto map = hover_map();
    curlee::parser::Program program;
    curlee::parser::Function function;
    function.name = "f";
    curlee::parser::Stmt statement;
    statement.span = span;
    statement.node = curlee::parser::ExprStmt{
        .expr = Expr{
            .id = 60,
            .span = span,
            .node = curlee::parser::CallExpr{.callee = nullptr, .args = {}}}};
    function.body.stmts.push_back(std::move(statement));
    program.functions.push_back(std::move(function));
    Analysis analysis;
    analysis.program = std::move(program);
    if (build_call_hover(analysis, "fn f() -> Int { return 0; }", map, 5)
            .has_value())
    {
        fail("expected null-callee hover to be empty");
    }
}

static void check_unknown_callee_hover()
{
    using curlee::parser::Expr;
    const auto span = hover_span();
    const auto map = hover_map();
    curlee::parser::Program program;
    curlee::parser::Function function;
    function.name = "f";
    Expr target{.id = 61,
                .span = span,
                .node = curlee::parser::NameExpr{.name = "missing_fn"}};
    curlee::parser::Stmt statement;
    statement.span = span;
    statement.node = curlee::parser::ExprStmt{
        .expr = Expr{.id = 62,
                     .span = span,
                     .node = curlee::parser::CallExpr{
                         .callee = std::make_unique<Expr>(std::move(target)),
                         .args = {}}}};
    function.body.stmts.push_back(std::move(statement));
    program.functions.push_back(std::move(function));
    Analysis analysis;
    analysis.program = std::move(program);
    if (build_call_hover(analysis, "fn f() -> Int { return 0; }", map, 5)
            .has_value())
    {
        fail("expected unknown-callee hover to be empty");
    }
}

static void check_static_hover_value()
{
    const auto map = hover_map();
    curlee::parser::Program program;
    curlee::parser::StaticVarDecl declaration;
    declaration.name = "s";
    declaration.value.id = 63;
    declaration.value.span = hover_span();
    declaration.value.node = curlee::parser::IntExpr{.lexeme = "7"};
    program.statics.push_back(std::move(declaration));
    Analysis analysis;
    analysis.program = std::move(program);
    (void)build_expr_hover(analysis, map, 5);
}

static curlee::parser::Pred name_predicate(const char* name)
{
    return curlee::parser::Pred{
        .span = {}, .node = curlee::parser::PredName{.name = name}};
}

static void check_predicate_stringification()
{
    using curlee::parser::Pred;
    curlee::parser::PredCall call_node;
    call_node.callee = "f";
    call_node.args.push_back(name_predicate("x"));
    call_node.args.push_back(
        Pred{.span = {}, .node = curlee::parser::PredBool{.value = true}});
    Pred call_pred{.span = {}, .node = std::move(call_node)};
    std::unordered_map<std::string, std::string> subst{{"x", "7"}};
    if (pred_to_string(call_pred) != "f(x, true)")
    {
        fail("expected call predicate to render");
    }
    if (pred_to_string_with_subst(call_pred, subst) != "f(7, true)")
    {
        fail("expected call predicate to substitute");
    }

    Pred member_base = name_predicate("p");
    Pred member{.span = {},
                .node = curlee::parser::PredMember{
                    .base = std::make_unique<Pred>(std::move(member_base)),
                    .field = "x"}};
    if (pred_to_string(member) != "p.x")
    {
        fail("expected member predicate to render");
    }
    if (pred_to_string_with_subst(member, subst) != "p.x")
    {
        fail("expected member predicate to substitute its base");
    }

    Pred floating{.span = {},
                  .node = curlee::parser::PredFloat{.lexeme = "1.5"}};
    if (pred_to_string(floating) != "<pred>")
    {
        fail("expected float predicate fallback rendering");
    }
    if (pred_to_string_with_subst(floating, subst) != "1.5")
    {
        fail("expected float predicate to render its lexeme with subst");
    }
}

static curlee::parser::Expr int_leaf(curlee::source::Span span, std::size_t id)
{
    return curlee::parser::Expr{.id = id,
                                .span = span,
                                .node =
                                    curlee::parser::IntExpr{.lexeme = "0"}};
}

static void inspect_expression(curlee::parser::Expr& expr)
{
    const curlee::parser::Expr* best = nullptr;
    (void)find_expr_at(expr, 1, best);
    (void)find_call_expr_at(expr, 1, best);
}

static void check_physical_expression_recursion()
{
    using curlee::parser::Expr;
    const auto span = hover_span();
    Expr read{.id = 70,
              .span = span,
              .node = curlee::parser::PhysReadExpr{
                  .base = std::make_unique<Expr>(int_leaf(span, 700))}};
    inspect_expression(read);
    Expr write{.id = 71,
               .span = span,
               .node = curlee::parser::PhysWriteExpr{
                   .base = std::make_unique<Expr>(int_leaf(span, 710)),
                   .value = std::make_unique<Expr>(int_leaf(span, 711))}};
    inspect_expression(write);
    Expr runtime_read{
        .id = 72,
        .span = span,
        .node = curlee::parser::RuntimePhysReadExpr{
            .op = "phys_read_u8",
            .addr = std::make_unique<Expr>(int_leaf(span, 720))}};
    inspect_expression(runtime_read);
    Expr runtime_write{
        .id = 73,
        .span = span,
        .node = curlee::parser::RuntimePhysWriteExpr{
            .op = "phys_write_u8",
            .addr = std::make_unique<Expr>(int_leaf(span, 730)),
            .value = std::make_unique<Expr>(int_leaf(span, 731))}};
    inspect_expression(runtime_write);
    Expr address{.id = 74,
                 .span = span,
                 .node = curlee::parser::AddrOfExpr{
                     .target = std::make_unique<Expr>(int_leaf(span, 740))}};
    inspect_expression(address);
}

static void check_index_and_array_expression_recursion()
{
    using curlee::parser::Expr;
    const auto span = hover_span();
    Expr index{.id = 75,
               .span = span,
               .node = curlee::parser::IndexExpr{
                   .base = std::make_unique<Expr>(int_leaf(span, 750)),
                   .index = std::make_unique<Expr>(int_leaf(span, 751))}};
    inspect_expression(index);
    Expr array{.id = 76,
               .span = span,
               .node = curlee::parser::ArrayLiteralExpr{
                   .value = std::make_unique<Expr>(int_leaf(span, 760))}};
    inspect_expression(array);
}

static void inspect_statement(curlee::parser::Stmt& statement)
{
    const curlee::parser::Expr* best = nullptr;
    (void)find_exprs_in_stmt(statement, 1, best);
    (void)find_call_exprs_in_stmt(statement, 1, best);
}

static void check_statement_recursion()
{
    const auto span = hover_span();
    auto leaf = [span](std::size_t id) { return int_leaf(span, id); };
    curlee::parser::Stmt ghost_let;
    ghost_let.span = span;
    ghost_let.node = curlee::parser::GhostLetStmt{
        .name = "g", .type = std::nullopt, .value = leaf(770)};
    inspect_statement(ghost_let);
    curlee::parser::Stmt assign;
    assign.span = span;
    assign.node = curlee::parser::AssignStmt{.name = "x", .value = leaf(771)};
    inspect_statement(assign);
    curlee::parser::Stmt index_assign;
    index_assign.span = span;
    index_assign.node = curlee::parser::IndexAssignStmt{
        .name = "a", .index = leaf(772), .value = leaf(773)};
    inspect_statement(index_assign);

    curlee::parser::Block step_block;
    curlee::parser::Stmt step_call;
    step_call.span = span;
    step_call.node = curlee::parser::ExprStmt{.expr = leaf(774)};
    step_block.stmts.push_back(std::move(step_call));
    curlee::parser::Stmt while_statement;
    while_statement.span = span;
    while_statement.node = curlee::parser::WhileStmt{
        .cond = leaf(775),
        .body = std::make_unique<curlee::parser::Block>(),
        .continue_step =
            std::make_unique<curlee::parser::Block>(std::move(step_block))};
    inspect_statement(while_statement);
}

static void check_bad_source_diagnostic()
{
    const curlee::source::SourceFile bad{.path = "/tmp/bad.curlee",
                                         .contents = "@"};
    const auto diagnostics = collect_diagnostics(bad);
    if (diagnostics.size() != 1)
    {
        fail("expected exactly one diagnostic for bad input");
    }
}

int main()
{
    check_null_callee_hover();
    check_unknown_callee_hover();
    check_static_hover_value();
    check_predicate_stringification();
    check_physical_expression_recursion();
    check_index_and_array_expression_recursion();
    check_statement_recursion();
    check_bad_source_diagnostic();
    return 0;
}
