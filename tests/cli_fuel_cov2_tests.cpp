// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Coverage for fuel-adjacent verifier edges: a repeat-hidden call to
// a fuel-less function fails closed, a siteless frame violation is
// reported with an empty span, and the total-expression converter
// edge arms convert to nothing (or to the supported unary form).
#include <cstdlib>
#include <curlee/cli/cli.h>
#include <curlee/diag/diagnostic.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/ast.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include <curlee/verification/checker.h>
#include <curlee/verification/total_expr_pred.h>
#include <filesystem>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "../src/verification/static_effects_detail.h"

namespace fs = std::filesystem;

[[noreturn]] static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static bool has_message(const std::vector<curlee::diag::Diagnostic>& diags,
                        std::string_view fragment)
{
    for (const auto& d : diags)
    {
        if (d.message.find(fragment) != std::string::npos)
        {
            return true;
        }
    }
    return false;
}

static curlee::verification::VerificationResult
verify_inline(const std::string& source)
{
    const auto lexed = curlee::lexer::lex(source);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        fail("inline fixture did not lex");
    }
    const auto& tokens =
        std::get<std::vector<curlee::lexer::Token>>(lexed);
    auto parsed = curlee::parser::parse(tokens);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            parsed))
    {
        fail("inline fixture did not parse");
    }
    auto program = std::get<curlee::parser::Program>(std::move(parsed));
    const auto typed = curlee::types::type_check(program);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            typed))
    {
        fail("inline fixture did not type-check");
    }
    return curlee::verification::verify(
        program, std::get<curlee::types::TypeInfo>(typed));
}

static void check_repeat_fuelless_call_fails_closed()
{
    // A repeat array whose value calls a fuel-less function fails closed
    // through the repeat-value cost arm: the parser accepts the shape, so
    // only the cost walk can reject it.
    const auto result = verify_inline(
        "fn helper() -> Int { return 1; }\n"
        "fn main() -> Int [ fuel 100; ] {\n"
        "  let a: [Int; 2] = [helper(); 2];\n"
        "  return a[0];\n"
        "}\n");
    if (std::holds_alternative<curlee::verification::Verified>(result) ||
        !has_message(
            std::get<std::vector<curlee::diag::Diagnostic>>(result),
            "no fuel cost computable"))
    {
        fail("repeat-hidden fuel-less call must fail closed");
    }
}

static void check_frame_violation_without_site()
{
    // A forged body whose direct set names a static with no recorded write
    // site takes the violation_of fall-through: the write is reported with
    // an empty span and no callee.
    curlee::parser::Program program;
    curlee::parser::Function fn;
    fn.name = "f";
    program.functions.push_back(std::move(fn));

    curlee::verification::detail::Bodies bodies;
    curlee::verification::BodyEffects body;
    body.direct.insert("x");
    bodies.emplace("f", std::move(body));

    curlee::verification::detail::Sets declared;
    declared.emplace("f", curlee::verification::StaticNames{});
    const curlee::verification::detail::Sets writes;

    const auto out = curlee::verification::detail::frame_violations(
        program, bodies, declared, writes);
    if (out.size() != 1 || out[0].function != "f" ||
        out[0].static_name != "x" || !out[0].callee.empty() ||
        out[0].span.start != 0 || out[0].span.end != 0)
    {
        fail("expected one siteless violation for f/x");
    }
}

static curlee::parser::Expr int_expr(std::string lexeme)
{
    curlee::parser::Expr out;
    out.node = curlee::parser::IntExpr{std::move(lexeme)};
    return out;
}

static std::unique_ptr<curlee::parser::Expr> box_expr(
    curlee::parser::Expr e)
{
    return std::make_unique<curlee::parser::Expr>(std::move(e));
}

static void check_total_converter_unary_arms()
{
    using curlee::parser::Expr;
    using curlee::verification::total_expr_to_pred;
    const curlee::verification::NameSet no_params;
    const curlee::verification::NameSet no_ghosts;

    // A non-decimal lexeme has no predicate counterpart.
    if (total_expr_to_pred(int_expr("xyz"), no_params,
                           no_ghosts)
            .has_value())
    {
        fail("expected a non-decimal integer to convert to nothing");
    }

    // A group around a call to an unknown function converts to nothing.
    {
        Expr callee;
        callee.node = curlee::parser::NameExpr{"nope"};
        Expr call;
        call.node = curlee::parser::CallExpr{box_expr(std::move(callee)),
                                             {}};
        Expr group;
        group.node =
            curlee::parser::GroupExpr{box_expr(std::move(call))};
        if (total_expr_to_pred(group, no_params, no_ghosts).has_value())
        {
            fail("expected an unknown group call to convert to nothing");
        }
    }

    // A supported unary operator over a literal converts.
    {
        Expr neg;
        neg.node = curlee::parser::UnaryExpr{
            curlee::lexer::TokenKind::Minus, box_expr(int_expr("5"))};
        const auto converted =
            total_expr_to_pred(neg, no_params, no_ghosts);
        if (!converted.has_value() ||
            !std::holds_alternative<curlee::parser::PredUnary>(
                converted->node))
        {
            fail("expected a negated literal to convert to a unary");
        }
    }

    // An unsupported unary operator converts to nothing, as does a unary
    // over an unconvertible operand.
    {
        Expr plus;
        plus.node = curlee::parser::UnaryExpr{
            curlee::lexer::TokenKind::Plus, box_expr(int_expr("5"))};
        if (total_expr_to_pred(plus, no_params, no_ghosts).has_value())
        {
            fail("expected an unsupported unary to convert to nothing");
        }
        Expr text;
        text.node = curlee::parser::StringExpr{"hi"};
        Expr bang;
        bang.node = curlee::parser::UnaryExpr{
            curlee::lexer::TokenKind::Bang, box_expr(std::move(text))};
        if (total_expr_to_pred(bang, no_params, no_ghosts).has_value())
        {
            fail("expected a unary over text to convert to nothing");
        }
    }
}

static void check_total_converter_binary_and_call_arms()
{
    using curlee::parser::Expr;
    using curlee::verification::total_expr_to_pred;
    const curlee::verification::NameSet no_params;
    const curlee::verification::NameSet no_ghosts;

    // A binary operator with an unconvertible side converts to nothing.
    {
        Expr text;
        text.node = curlee::parser::StringExpr{"hi"};
        Expr sum;
        sum.node = curlee::parser::BinaryExpr{
            curlee::lexer::TokenKind::Plus, box_expr(std::move(text)),
            box_expr(int_expr("1"))};
        if (total_expr_to_pred(sum, no_params, no_ghosts).has_value())
        {
            fail("expected a binary over text to convert to nothing");
        }
    }

    // A call to a function outside the ghost set converts to nothing.
    {
        Expr callee;
        callee.node = curlee::parser::NameExpr{"nope"};
        std::vector<Expr> args;
        args.push_back(int_expr("1"));
        Expr call;
        call.node = curlee::parser::CallExpr{box_expr(std::move(callee)),
                                             std::move(args)};
        if (total_expr_to_pred(call, no_params, no_ghosts).has_value())
        {
            fail("expected a non-ghost call to convert to nothing");
        }
    }
}

int main()
{
    check_repeat_fuelless_call_fails_closed();
    check_frame_violation_without_site();
    check_total_converter_unary_arms();
    check_total_converter_binary_and_call_arms();

    std::cout << "OK\n";
    return 0;
}
