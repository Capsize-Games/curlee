// SPDX-License-Identifier: Apache-2.0
// Coverage round 10 (FINAL residual, lsp): PredCall arms of
// pred_to_string / pred_to_string_with_subst (0, 1 and many args,
// separator arm), the lex-error arm of collect_diagnostics, and
// build_call_hover with a CallExpr whose callee is null (the
// get_if<CallExpr> null arm is shadowed: find_call_expr_at only
// selects CallExpr nodes). Fresh gcovr: /tmp/r10.json.
#include <cstdlib>
#include <curlee/parser/ast.h>
#include <curlee/source/source_file.h>
#include <iostream>
#include <memory>
#include <string>
#include <unordered_map>

#define main curlee_lsp_main
#include "../src/lsp/lsp.cpp"
#undef main

static void check(bool ok, const char* what)
{
    if (!ok)
    {
        std::cerr << "FAIL: " << what << "\n";
        std::exit(1);
    }
}

static curlee::parser::Pred pred(auto node)
{
    curlee::parser::Pred p;
    p.node = std::move(node);
    return p;
}
static curlee::parser::Pred pred_name(const char* name)
{
    return pred(curlee::parser::PredName{name});
}
static curlee::parser::Pred pred_call(int args)
{
    curlee::parser::PredCall call;
    call.callee = "ghost_f";
    for (int i = 0; i < args; ++i)
        call.args.push_back(pred_name("x"));
    return pred(std::move(call));
}

static curlee::parser::Pred pred_str(const char* lexeme)
{
    return pred(curlee::parser::PredString{lexeme});
}

static void check_pred_strings()
{
    // String predicates render verbatim with substitutions and fall back
    // to the placeholder without them.
    check(pred_to_string(pred_str("\"hi\"")) == "<pred>",
          "pred string fallback");
    const std::unordered_map<std::string, std::string> no_subst;
    check(pred_to_string_with_subst(pred_str("\"hi\""), no_subst) == "\"hi\"",
          "subst string verbatim");
    check(pred_to_string(pred_call(0)) == "ghost_f()", "pred call 0");
    check(pred_to_string(pred_call(1)) == "ghost_f(x)", "pred call 1");
    check(pred_to_string(pred_call(3)) == "ghost_f(x, x, x)",
          "pred call 3 separator");
    const std::unordered_map<std::string, std::string> subst{
        {"x", "42"}};
    check(pred_to_string_with_subst(pred_call(0), subst) == "ghost_f()",
          "subst call 0");
    check(pred_to_string_with_subst(pred_call(2), subst) ==
              "ghost_f(42, 42)",
          "subst call 2 separator");
    // function_signature_to_string renders a refinement via
    // pred_to_string (its only non-recursive caller).
    curlee::parser::Function fn;
    fn.name = "f";
    curlee::parser::Function::Param param;
    param.name = "x";
    param.type = curlee::parser::TypeName{.name = "Int"};
    param.refinement = pred_call(2);
    fn.params.push_back(std::move(param));
    check(function_signature_to_string(fn).find("ghost_f(x, x)") !=
              std::string::npos,
          "signature refinement call");
}

static void check_collect_diagnostics_lex_error()
{
    const curlee::source::SourceFile bad{.path = "bad.curlee",
                                         .contents = "fn `"};
    const auto diags = collect_diagnostics(bad);
    check(!diags.empty(), "lex error diagnostic");
    const curlee::source::SourceFile good{
        .path = "ok.curlee",
        .contents = "fn main() -> Int { return 1; }\n"};
    check(collect_diagnostics(good).empty(), "clean diagnostics");
}

static void check_hover_null_callee()
{
    // A CallExpr with no callee: find_call_expr_at selects it (it
    // holds a CallExpr), then build_call_hover must bail out.
    Analysis analysis;
    curlee::parser::Function fn;
    fn.name = "main";
    curlee::parser::Expr call_expr;
    call_expr.span = curlee::source::Span{.start = 0, .end = 4};
    call_expr.node = curlee::parser::CallExpr{};
    curlee::parser::Stmt stmt;
    stmt.node = curlee::parser::ExprStmt{std::move(call_expr)};
    fn.body.stmts.push_back(std::move(stmt));
    analysis.program.functions.push_back(std::move(fn));
    const curlee::source::LineMap map{"f();"};
    const auto hover = build_call_hover(analysis, "f();", map, 1);
    check(!hover.has_value(), "null callee hover");
}

int main()
{
    check_pred_strings();
    check_collect_diagnostics_lex_error();
    check_hover_null_callee();
    std::cout << "coverage_r10_lsp_tests: all passed\n";
    return 0;
}
