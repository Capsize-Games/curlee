// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Coverage for the remaining find_* null-pointer branches: every
// optional child is null here, so each `if (child)` takes its skip
// branch in both find_expr_at and find_call_expr_at, and the
// BreakStmt/ContinueStmt arms of the statement walkers are taken.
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

// Include the LSP implementation directly so we can unit-test internal helpers
// (JsonParser/json_serialize/pred_to_string/etc.) deterministically.
#define main curlee_lsp_main
#include "../src/lsp/lsp.cpp"
#undef main

static void check_null_child_find_branches()
{
    using curlee::parser::Expr;

    const auto span = curlee::source::Span{.start = 0, .end = 10};

    // Remaining find_* null-pointer branches: every optional child
    // is null here, so each `if (child)` takes its skip branch in
    // both find_expr_at and find_call_expr_at.
    Expr phys_read{.id = 12,
                   .span = span,
                   .node = curlee::parser::PhysReadExpr{.base = nullptr}};
    (void)find_expr_at(phys_read, 1, nullptr);
    (void)find_call_expr_at(phys_read, 1, nullptr);

    Expr phys_write{.id = 13,
                    .span = span,
                    .node = curlee::parser::PhysWriteExpr{.base = nullptr,
                                                          .value = nullptr}};
    (void)find_expr_at(phys_write, 1, nullptr);
    (void)find_call_expr_at(phys_write, 1, nullptr);

    Expr rt_read{.id = 14,
                 .span = span,
                 .node = curlee::parser::RuntimePhysReadExpr{
                     .op = "phys_read_u8", .addr = nullptr}};
    (void)find_expr_at(rt_read, 1, nullptr);
    (void)find_call_expr_at(rt_read, 1, nullptr);

    Expr rt_write{.id = 15,
                  .span = span,
                  .node = curlee::parser::RuntimePhysWriteExpr{
                      .op = "phys_write_u8", .addr = nullptr,
                      .value = nullptr}};
    (void)find_expr_at(rt_write, 1, nullptr);
    (void)find_call_expr_at(rt_write, 1, nullptr);

    Expr addr_of{.id = 16,
                 .span = span,
                 .node = curlee::parser::AddrOfExpr{.target = nullptr}};
    (void)find_expr_at(addr_of, 1, nullptr);
    (void)find_call_expr_at(addr_of, 1, nullptr);

    Expr index_null{.id = 17,
                    .span = span,
                    .node = curlee::parser::IndexExpr{.base = nullptr,
                                                      .index = nullptr}};
    (void)find_expr_at(index_null, 1, nullptr);
    (void)find_call_expr_at(index_null, 1, nullptr);

    Expr array_null{.id = 18,
                    .span = span,
                    .node = curlee::parser::ArrayLiteralExpr{
                        .value = nullptr}};
    (void)find_expr_at(array_null, 1, nullptr);
    (void)find_call_expr_at(array_null, 1, nullptr);
}

static void check_break_continue_stmt_walkers()
{
    using curlee::parser::Stmt;

    const auto span = curlee::source::Span{.start = 0, .end = 10};

    Stmt break_stmt{.span = span,
                    .node = curlee::parser::BreakStmt{}};
    Stmt continue_stmt{.span = span,
                       .node = curlee::parser::ContinueStmt{}};

    const curlee::parser::Expr* best = nullptr;
    find_call_exprs_in_stmt(break_stmt, 1, best);
    find_call_exprs_in_stmt(continue_stmt, 1, best);

    best = nullptr;
    find_exprs_in_stmt(break_stmt, 1, best);
    find_exprs_in_stmt(continue_stmt, 1, best);
}

int main()
{
    check_null_child_find_branches();
    check_break_continue_stmt_walkers();
    std::cout << "OK\n";
    return 0;
}
