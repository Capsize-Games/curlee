// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once
#include "../src/verification/cost_model_helpers.h"

#include <cstdlib>
#include <curlee/compiler/emitter.h>
#include <curlee/diag/diagnostic.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include <curlee/verification/checker.h>
#include <curlee/verification/cost_model.h>
#include <curlee/vm/vm.h>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

namespace cost_model_test
{

[[noreturn]] inline void fail(std::string_view message)
{
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
}

struct TypedProgram
{
    std::shared_ptr<std::string> source;
    curlee::parser::Program program;
    curlee::types::TypeInfo type_info;
};

inline TypedProgram parse_and_typecheck(std::string source)
{
    auto owned_source = std::make_shared<std::string>(std::move(source));
    const auto lexed = curlee::lexer::lex(*owned_source);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        fail("cost-model fixture did not lex");
    }
    const auto& tokens = std::get<std::vector<curlee::lexer::Token>>(lexed);
    auto parsed = curlee::parser::parse(tokens);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(parsed))
    {
        fail("cost-model fixture did not parse");
    }
    auto program = std::get<curlee::parser::Program>(std::move(parsed));
    auto typed = curlee::types::type_check(program);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(typed))
    {
        fail("cost-model fixture did not type-check");
    }
    return {std::move(owned_source), std::move(program),
            std::get<curlee::types::TypeInfo>(std::move(typed))};
}

inline std::string match_program(int fuel)
{
    return "enum Mode { A; B; }\n"
           "fn main() -> Int [ fuel " +
           std::to_string(fuel) +
           "; ] {\n"
           "  let result: Int = 0;\n"
           "  let mode: Mode = Mode::B;\n"
           "  match (mode) {\n"
           "    Mode::A => { result = 1; }\n"
           "    Mode::B => { result = 2; }\n"
           "  }\n"
           "  return result;\n"
           "}\n";
}

inline std::string payload_match_program(int fuel)
{
    return "enum Box { Empty; Value(Int); }\n"
           "fn choose(box: Box) -> Int [ fuel " +
           std::to_string(fuel) +
           "; ] {\n"
           "  match (box) {\n"
           "    Box::Empty => { return 0; }\n"
           "    Box::Value(payload) => { return payload; }\n"
           "  }\n"
           "  return 0;\n"
           "}\n";
}

inline std::string payload_main_program()
{
    return "enum Box { Empty; Value(Int); }\n"
           "fn choose(box: Box) -> Int {\n"
           "  match (box) {\n"
           "    Box::Empty => { return 0; }\n"
           "    Box::Value(payload) => { return payload; }\n"
           "  }\n"
           "  return 0;\n"
           "}\n"
           "fn main() -> Int {\n"
           "  return choose(Box::Value(7));\n"
           "}\n";
}

inline bool
has_message(const std::vector<curlee::diag::Diagnostic>& diagnostics,
            std::string_view fragment)
{
    for (const auto& diagnostic : diagnostics)
    {
        if (diagnostic.message.find(fragment) != std::string::npos)
        {
            return true;
        }
    }
    return false;
}

inline bool cost_is_diagnostic(const curlee::verification::CostResult& cost,
                               std::string_view fragment)
{
    if (!std::holds_alternative<curlee::diag::Diagnostic>(cost))
    {
        return false;
    }
    return std::get<curlee::diag::Diagnostic>(cost).message.find(fragment) !=
           std::string::npos;
}

inline curlee::parser::Function
make_direct_call_function(std::vector<curlee::parser::Expr> args)
{
    curlee::parser::CallExpr call_node;
    call_node.callee = std::make_unique<curlee::parser::Expr>();
    call_node.callee->node = curlee::parser::NameExpr{.name = "h"};
    call_node.args = std::move(args);
    curlee::parser::Expr call_expr;
    call_expr.node = std::move(call_node);
    curlee::parser::Stmt stmt;
    stmt.node = curlee::parser::ExprStmt{.expr = std::move(call_expr)};
    curlee::parser::Function fn;
    fn.name = "main";
    fn.body.stmts.push_back(std::move(stmt));
    return fn;
}

inline void
bind_top_level_int_lets(const curlee::parser::Function& fn,
                        curlee::verification::LoweringContext& lowering,
                        z3::context& context)
{
    for (const auto& stmt : fn.body.stmts)
    {
        if (const auto* let = std::get_if<curlee::parser::LetStmt>(&stmt.node))
        {
            lowering.int_vars.emplace(
                let->name, context.int_const(std::string(let->name).c_str()));
        }
    }
}

inline std::string while_decreases_program(const std::string& cond,
                                           const std::string& body)
{
    return "fn helper() -> Bool { return true; }\n"
           "fn main() -> Int {\n"
           "  let i: Int = 0;\n"
           "  let n: Int = 10;\n"
           "  while (" +
           cond +
           ")\n"
           "    [ decreases n - i; ]\n"
           "  {\n" +
           body +
           "  }\n"
           "  return i;\n"
           "}\n";
}

} // namespace cost_model_test
