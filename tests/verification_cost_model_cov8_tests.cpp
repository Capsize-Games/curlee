// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary

#include <curlee/compiler/emitter.h>
#include <curlee/diag/diagnostic.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include <curlee/verification/checker.h>
#include <curlee/verification/cost_model.h>
#include "../src/verification/cost_model_helpers.h"
#include <curlee/vm/vm.h>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

namespace
{

[[noreturn]] void fail(std::string_view message)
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

TypedProgram parse_and_typecheck(std::string source)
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

void bind_top_level_int_lets(const curlee::parser::Function& fn,
                             curlee::verification::LoweringContext& lowering,
                             z3::context& context)
{
    for (const auto& stmt : fn.body.stmts)
    {
        if (const auto* let = std::get_if<curlee::parser::LetStmt>(&stmt.node))
        {
            lowering.int_vars.emplace(
                let->name,
                context.int_const(std::string(let->name).c_str()));
        }
    }
}

curlee::parser::WhileStmt* find_top_level_while(curlee::parser::Function& fn)
{
    for (auto& stmt : fn.body.stmts)
    {
        if (auto* loop = std::get_if<curlee::parser::WhileStmt>(&stmt.node))
        {
            return loop;
        }
    }
    return nullptr;
}

std::string while_decreases_program(const std::string& cond,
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
           body + "  }\n"
           "  return i;\n"
           "}\n";
}
bool cost_is_diagnostic(const curlee::verification::CostResult& cost,
                        std::string_view fragment)
{
    if (!std::holds_alternative<curlee::diag::Diagnostic>(cost))
    {
        return false;
    }
    return std::get<curlee::diag::Diagnostic>(cost).message.find(fragment) !=
           std::string::npos;
}

} // namespace

static void check_unary_operand_costs()
{
auto typed = parse_and_typecheck(
    "fn main() -> Int {\n"
    "  return -(1 + 2);\n"
    "}\n");
z3::context context;
curlee::verification::LoweringContext lowering(context);
curlee::verification::CostModel model(context);
const std::unordered_map<std::string_view,
                         curlee::verification::CostModel::FuelEntry>
    fuel_table;
const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                      fuel_table);
if (!std::holds_alternative<z3::expr>(cost))
{
    fail("a negated sum should have a bounded static cost");
}
// Return (1) + negation (1) + binary (1) + leaves (1 + 1).
int value = 0;
if (!std::get<z3::expr>(cost).simplify().is_numeral_i(value) || value != 5)
{
    fail("a negated sum should cost exactly 5");
}
}

static void check_unary_variant_without_mention()
{
auto typed = parse_and_typecheck(
    "fn main() -> Int {\n"
    "  let i: Int = 0;\n"
    "  let n: Int = 10;\n"
    "  while (i < n)\n"
    "    [ decreases -(n - i); ]\n"
    "  {\n"
    "    let q: Int = 1;\n"
    "    i = i + 1;\n"
    "  }\n"
    "  return i;\n"
    "}\n");
z3::context context;
curlee::verification::LoweringContext lowering(context);
bind_top_level_int_lets(typed.program.functions.back(), lowering, context);
curlee::verification::CostModel model(context);
const std::unordered_map<std::string_view,
                         curlee::verification::CostModel::FuelEntry>
    fuel_table;
const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                      fuel_table);
if (!std::holds_alternative<z3::expr>(cost))
{
    fail("a unary variant over unshadowed names should have a cost");
}
}

static void check_unnamed_callee_cost_fails_closed()
{
z3::context context;
curlee::verification::LoweringContext lowering(context);
curlee::verification::CostModel model(context);
const std::unordered_map<std::string_view,
                         curlee::verification::CostModel::FuelEntry>
    fuel_table;
curlee::parser::Expr callee;
callee.node = curlee::parser::IntExpr{.lexeme = "0"};
curlee::parser::CallExpr call;
call.callee = std::make_unique<curlee::parser::Expr>(std::move(callee));
curlee::parser::Expr expr;
expr.node = std::move(call);
curlee::parser::Stmt stmt;
stmt.node = curlee::parser::ExprStmt{std::move(expr)};
curlee::parser::Function fn;
fn.name = "main";
fn.body.stmts.push_back(std::move(stmt));
const auto cost = model.cost_function(fn, lowering, fuel_table);
if (!cost_is_diagnostic(cost, "calls must name a function directly"))
{
    fail("an unnamed callee must fail closed");
}
}

static void check_while_body_let_without_mention()
{
auto typed = parse_and_typecheck(while_decreases_program(
    "i < n", "    let q: Int = 1;\n    i = i + 1;\n"));
z3::context context;
curlee::verification::LoweringContext lowering(context);
bind_top_level_int_lets(typed.program.functions.back(), lowering, context);
curlee::verification::CostModel model(context);
const std::unordered_map<std::string_view,
                         curlee::verification::CostModel::FuelEntry>
    fuel_table;
const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                      fuel_table);
if (!std::holds_alternative<z3::expr>(cost))
{
    fail("a loop body binding an unrelated name should have a cost");
}
}

static void check_while_loop_entry_ctx_hit()
{
auto typed = parse_and_typecheck(while_decreases_program(
    "i < n", "    i = i + 1;\n"));
z3::context context;
curlee::verification::LoweringContext lowering(context);
bind_top_level_int_lets(typed.program.functions.back(), lowering, context);
curlee::verification::CostModel model(context);
const std::unordered_map<std::string_view,
                         curlee::verification::CostModel::FuelEntry>
    fuel_table;
auto* loop =
    find_top_level_while(typed.program.functions.back());
if (loop == nullptr)
{
    fail("while fixture did not parse a loop");
}
curlee::verification::LoopEntryCtxMap entry_ctxs;
entry_ctxs.emplace(loop, lowering);
const auto cost =
    model.cost_function(typed.program.functions.back(), lowering, fuel_table,
                        &entry_ctxs);
if (!std::holds_alternative<z3::expr>(cost))
{
    fail("a loop with a recorded entry map should have a symbolic cost");
}
}

static void check_while_without_decreases_fails_closed()
{
auto typed = parse_and_typecheck(
    "fn main() -> Int {\n"
    "  let i: Int = 0;\n"
    "  let n: Int = 10;\n"
    "  while (i < n)\n"
    "  {\n"
    "    i = i + 1;\n"
    "  }\n"
    "  return i;\n"
    "}\n");
z3::context context;
curlee::verification::LoweringContext lowering(context);
bind_top_level_int_lets(typed.program.functions.back(), lowering, context);
curlee::verification::CostModel model(context);
const std::unordered_map<std::string_view,
                         curlee::verification::CostModel::FuelEntry>
    fuel_table;
const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                      fuel_table);
if (!cost_is_diagnostic(cost, "decreases"))
{
    fail("a loop without a decreases variant must fail closed");
}
}

int main()
{
    check_unary_operand_costs();
    check_unary_variant_without_mention();
    check_unnamed_callee_cost_fails_closed();
    check_while_body_let_without_mention();
    check_while_loop_entry_ctx_hit();
    check_while_without_decreases_fails_closed();
    std::cout << "verification_cost_model_cov8_tests: all passed\n";
    return 0;
}
