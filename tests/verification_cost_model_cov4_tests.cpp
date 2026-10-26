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

curlee::parser::Pred name_pred(std::string_view name)
{
    curlee::parser::Pred pred;
    pred.node = curlee::parser::PredName{name};
    return pred;
}

curlee::parser::Pred int_pred(std::string lexeme)
{
    curlee::parser::Pred pred;
    pred.node = curlee::parser::PredInt{std::move(lexeme)};
    return pred;
}

void set_forall_decreases(curlee::parser::WhileStmt& loop,
                          curlee::parser::Pred lo, curlee::parser::Pred hi,
                          curlee::parser::Pred body)
{
    curlee::parser::PredForall node{
        .var = "i",
        .lo = std::make_unique<curlee::parser::Pred>(std::move(lo)),
        .hi = std::make_unique<curlee::parser::Pred>(std::move(hi)),
        .body = std::make_unique<curlee::parser::Pred>(std::move(body))};
    loop.decreases = curlee::parser::Pred{
        .span = curlee::source::Span{}, .node = std::move(node)};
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

static void check_float_variant_without_mention()
{
auto typed = parse_and_typecheck(while_decreases_program(
    "i < n", "    let q: Int = 1;\n    i = i + 1;\n"));
auto* loop = find_top_level_while(typed.program.functions.back());
if (loop == nullptr)
{
    fail("while fixture did not parse a loop");
}
curlee::parser::Pred variant;
variant.node = curlee::parser::PredFloat{"1.5"};
loop->decreases = std::move(variant);
z3::context context;
curlee::verification::LoweringContext lowering(context);
curlee::verification::CostModel model(context);
const std::unordered_map<std::string_view,
                         curlee::verification::CostModel::FuelEntry>
    fuel_table;
const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                      fuel_table);
if (!std::holds_alternative<curlee::diag::Diagnostic>(cost))
{
    fail("a non-Int variant must fail closed");
}
}

static void check_forall_variant_body_shadowed()
{
auto typed = parse_and_typecheck(while_decreases_program(
    "i < n", "    let q: Int = 1;\n    i = i + 1;\n"));
auto* loop = find_top_level_while(typed.program.functions.back());
if (loop == nullptr)
{
    fail("while fixture did not parse a loop");
}
set_forall_decreases(*loop, int_pred("0"), name_pred("n"),
                     name_pred("q"));
z3::context context;
curlee::verification::LoweringContext lowering(context);
curlee::verification::CostModel model(context);
const std::unordered_map<std::string_view,
                         curlee::verification::CostModel::FuelEntry>
    fuel_table;
const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                      fuel_table);
if (!cost_is_diagnostic(cost, "shadowed"))
{
    fail("a quantified body over a shadowed name must fail closed");
}
}

static void check_forall_variant_hi_shadowed()
{
auto typed = parse_and_typecheck(while_decreases_program(
    "i < n", "    let q: Int = 1;\n    i = i + 1;\n"));
auto* loop = find_top_level_while(typed.program.functions.back());
if (loop == nullptr)
{
    fail("while fixture did not parse a loop");
}
set_forall_decreases(*loop, int_pred("0"), name_pred("q"),
                     name_pred("k"));
z3::context context;
curlee::verification::LoweringContext lowering(context);
curlee::verification::CostModel model(context);
const std::unordered_map<std::string_view,
                         curlee::verification::CostModel::FuelEntry>
    fuel_table;
const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                      fuel_table);
if (!cost_is_diagnostic(cost, "shadowed"))
{
    fail("a quantified bound over a shadowed name must fail closed");
}
}

static void check_forall_variant_lo_shadowed()
{
auto typed = parse_and_typecheck(while_decreases_program(
    "i < n", "    let q: Int = 1;\n    i = i + 1;\n"));
auto* loop = find_top_level_while(typed.program.functions.back());
if (loop == nullptr)
{
    fail("while fixture did not parse a loop");
}
set_forall_decreases(*loop, name_pred("q"), int_pred("0"),
                     name_pred("k"));
z3::context context;
curlee::verification::LoweringContext lowering(context);
curlee::verification::CostModel model(context);
const std::unordered_map<std::string_view,
                         curlee::verification::CostModel::FuelEntry>
    fuel_table;
const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                      fuel_table);
if (!cost_is_diagnostic(cost, "shadowed"))
{
    fail("a quantified bound over a shadowed name must fail closed");
}
}

static void check_forall_variant_without_mention()
{
auto typed = parse_and_typecheck(while_decreases_program(
    "i < n", "    let q: Int = 1;\n    i = i + 1;\n"));
auto* loop = find_top_level_while(typed.program.functions.back());
if (loop == nullptr)
{
    fail("while fixture did not parse a loop");
}
set_forall_decreases(*loop, int_pred("0"), name_pred("n"),
                     name_pred("k"));
z3::context context;
curlee::verification::LoweringContext lowering(context);
curlee::verification::CostModel model(context);
const std::unordered_map<std::string_view,
                         curlee::verification::CostModel::FuelEntry>
    fuel_table;
const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                      fuel_table);
if (!std::holds_alternative<curlee::diag::Diagnostic>(cost))
{
    fail("a quantified variant must fail closed as a fuel bound");
}
}

static void check_group_success_cost()
{
auto typed = parse_and_typecheck(
    "fn main() -> Int {\n"
    "  let x: Int = (1);\n"
    "  return x;\n"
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
    fail("a parenthesized expression should have a bounded static cost");
}
// Let (1 + group leaf 1) + return (1) + name leaf (1).
int value = 0;
if (!std::get<z3::expr>(cost).simplify().is_numeral_i(value) || value != 4)
{
    fail("a parenthesized expression should cost exactly 4");
}
}

static void check_grouped_variant_without_mention()
{
auto typed = parse_and_typecheck(
    "fn main() -> Int {\n"
    "  let i: Int = 0;\n"
    "  let n: Int = 10;\n"
    "  while (i < n)\n"
    "    [ decreases (n - i); ]\n"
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
    fail("a grouped variant over unshadowed names should have a cost");
}
}

static void check_if_else_success_cost()
{
auto typed = parse_and_typecheck(
    "fn main() -> Int {\n"
    "  if (true) { return 1; } else { return 2; }\n"
    "  return 0;\n"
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
    fail("an if/else should have a bounded static cost");
}
// Cond (2 + 1) + max(then 2, else 2) + return (1 + 1).
int value = 0;
if (!std::get<z3::expr>(cost).simplify().is_numeral_i(value) || value != 7)
{
    fail("an if/else should cost exactly 7");
}
}

static void check_if_in_loop_without_else()
{
auto typed = parse_and_typecheck(
    "fn main() -> Int {\n"
    "  let i: Int = 0;\n"
    "  let n: Int = 10;\n"
    "  while (i < n)\n"
    "    [ decreases n - i; ]\n"
    "  {\n"
    "    if (i < n) { i = i + 1; }\n"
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
    fail("an if without else in a loop should have a bounded cost");
}
}

int main()
{
    check_float_variant_without_mention();
    check_forall_variant_body_shadowed();
    check_forall_variant_hi_shadowed();
    check_forall_variant_lo_shadowed();
    check_forall_variant_without_mention();
    check_group_success_cost();
    check_grouped_variant_without_mention();
    check_if_else_success_cost();
    check_if_in_loop_without_else();
    std::cout << "verification_cost_model_cov4_tests: all passed\n";
    return 0;
}
