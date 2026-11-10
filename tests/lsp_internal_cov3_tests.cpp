// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Rank-18 coverage for src/lsp/lsp.cpp: PredCall rendering in both
// pred_to_string and pred_to_string_with_subst (multi-arg, so the
// separator branch runs), and the lex-error early return in
// collect_diagnostics.
#include <curlee/parser/ast.h>
#include <curlee/source/source_file.h>
#include <cstdlib>
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>

#define main curlee_lsp_main
#include "../src/lsp/lsp.cpp"
#undef main

namespace
{

[[noreturn]] void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

void expect_eq(const std::string& got, const std::string& want,
               const std::string& what)
{
    if (got != want)
    {
        fail(what + ": got '" + got + "', want '" + want + "'");
    }
}

curlee::parser::Pred pred_int(const char* lexeme)
{
    return curlee::parser::Pred{
        .span = {}, .node = curlee::parser::PredInt{lexeme}};
}

curlee::parser::Pred pred_name(const char* name)
{
    return curlee::parser::Pred{
        .span = {}, .node = curlee::parser::PredName{name}};
}

curlee::parser::Pred pred_call()
{
    std::vector<curlee::parser::Pred> args;
    args.push_back(pred_int("1"));
    args.push_back(pred_name("x"));
    return curlee::parser::Pred{
        .span = {},
        .node = curlee::parser::PredCall{.callee = "ghost_f",
                                         .args = std::move(args)}};
}

void check_pred_call_to_string()
{
    expect_eq(pred_to_string(pred_call()), "ghost_f(1, x)",
              "pred_to_string(PredCall)");
}

void check_pred_call_to_string_with_subst()
{
    const std::unordered_map<std::string, std::string> subst{
        {"x", "y"}};
    expect_eq(pred_to_string_with_subst(pred_call(), subst),
              "ghost_f(1, y)", "pred_to_string_with_subst(PredCall)");
}

void check_collect_diagnostics_lex_error()
{
    const curlee::source::SourceFile file{
        .path = "lex_error.curlee",
        .contents = "fn main() -> Int { return \"unterminated; }\n"};
    const auto diags = collect_diagnostics(file);
    if (diags.empty())
    {
        fail("expected a diagnostic for an unterminated string");
    }
}

void check_collect_diagnostics_clean_source()
{
    const curlee::source::SourceFile file{
        .path = "clean.curlee",
        .contents = "fn main() -> Int { return 0; }\n"};
    const auto diags = collect_diagnostics(file);
    if (!diags.empty())
    {
        fail("clean source produced diagnostics");
    }
}

} // namespace

int main()
{
    check_pred_call_to_string();
    check_pred_call_to_string_with_subst();
    check_collect_diagnostics_lex_error();
    check_collect_diagnostics_clean_source();
    std::cout << "lsp_internal_cov3_tests: all passed\n";
    return 0;
}
