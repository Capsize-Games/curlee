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

bool has_message(const std::vector<curlee::diag::Diagnostic>& diagnostics,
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

} // namespace

static void check_null_unsafe_stmt_cost_is_zero()
{
z3::context context;
curlee::verification::LoweringContext lowering(context);
curlee::verification::CostModel model(context);
const std::unordered_map<std::string_view,
                         curlee::verification::CostModel::FuelEntry>
    fuel_table;
curlee::parser::Stmt stmt;
stmt.node = curlee::parser::UnsafeStmt{nullptr};
curlee::parser::Function fn;
fn.name = "main";
fn.body.stmts.push_back(std::move(stmt));
const auto cost = model.cost_function(fn, lowering, fuel_table);
if (!std::holds_alternative<z3::expr>(cost))
{
    fail("a null unsafe statement should cost zero, not a diagnostic");
}
int value = -1;
if (!std::get<z3::expr>(cost).simplify().is_numeral_i(value) || value != 0)
{
    fail("a null unsafe statement should cost exactly zero");
}
}

static void check_old_variant_shadowed()
{
auto typed = parse_and_typecheck(while_decreases_program(
    "i < n", "    let n: Int = 2;\n    i = i + 1;\n"));
auto* loop = find_top_level_while(typed.program.functions.back());
if (loop == nullptr)
{
    fail("while fixture did not parse a loop");
}
curlee::parser::PredOld old_node;
old_node.inner =
    std::make_unique<curlee::parser::Pred>(name_pred("n"));
curlee::parser::Pred variant;
variant.node = std::move(old_node);
loop->decreases = std::move(variant);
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
    fail("an old() variant over a shadowed name must fail closed");
}
}

static void check_old_variant_without_mention()
{
auto typed = parse_and_typecheck(while_decreases_program(
    "i < n", "    let q: Int = 1;\n    i = i + 1;\n"));
auto* loop = find_top_level_while(typed.program.functions.back());
if (loop == nullptr)
{
    fail("while fixture did not parse a loop");
}
curlee::parser::PredOld old_node;
old_node.inner =
    std::make_unique<curlee::parser::Pred>(name_pred("n"));
curlee::parser::Pred variant;
variant.node = std::move(old_node);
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
    fail("an old() variant over unbound entry state must fail closed");
}
}

static void check_refarg_cost()
{
auto typed = parse_and_typecheck(
    "fn bump(a: &[Int; 2]) -> Int [ fuel 10; ] {\n"
    "  return a[0];\n"
    "}\n"
    "fn main() -> Int {\n"
    "  let arr: [Int; 2] = [1, 2];\n"
    "  let r: Int = bump(&arr);\n"
    "  return r;\n"
    "}\n");
const auto& callee = typed.program.functions.front();
if (!callee.fuel_bound.has_value())
{
    fail("fuel fixture did not parse a fuel bound");
}
// No declaration: the constant bound lowers without substitution.
const curlee::verification::CostModel::FuelEntry entry{&*callee.fuel_bound,
                                                       nullptr};
const std::unordered_map<std::string_view,
                         curlee::verification::CostModel::FuelEntry>
    fuel_table{{"bump", entry}};
z3::context context;
curlee::verification::LoweringContext lowering(context);
curlee::verification::CostModel model(context);
const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                      fuel_table);
if (!std::holds_alternative<z3::expr>(cost))
{
    fail("a by-reference call should have a bounded static cost");
}
// Array let (1 + construct 1 + two literal elements) + call let
// (1 + call 1 + refarg leaf 1 + bound 10) + return (1 + 1).
int value = 0;
if (!std::get<z3::expr>(cost).simplify().is_numeral_i(value) ||
    value != 19)
{
    fail("a by-reference call should cost exactly 19");
}
}

static void check_repeat_value_call_cost()
{
auto underbound = parse_and_typecheck(
    "fn expensive(x: Int) -> Int [ fuel 10; ] { return x + 1; }\n"
    "fn main() -> Int [ fuel 17; ] {\n"
    "  let a: [Int; 2] = [expensive(1); 2];\n"
    "  return a[0];\n"
    "}\n");
const auto rejected = curlee::verification::verify(
    underbound.program, underbound.type_info);
if (std::holds_alternative<curlee::verification::Verified>(rejected) ||
    !has_message(std::get<std::vector<curlee::diag::Diagnostic>>(rejected),
                 "fuel bound may be exceeded"))
{
    fail("fuel 17 must reject the repeat-hidden call");
}
auto bounded = parse_and_typecheck(
    "fn expensive(x: Int) -> Int [ fuel 10; ] { return x + 1; }\n"
    "fn main() -> Int [ fuel 18; ] {\n"
    "  let a: [Int; 2] = [expensive(1); 2];\n"
    "  return a[0];\n"
    "}\n");
const auto accepted =
    curlee::verification::verify(bounded.program, bounded.type_info);
if (!std::holds_alternative<curlee::verification::Verified>(accepted))
{
    fail("fuel 18 should cover the repeat-hidden call");
}
}

static void check_shadow_rhs_variant()
{
auto typed = parse_and_typecheck(
    "fn main() -> Int {\n"
    "  let i: Int = 0;\n"
    "  let n: Int = 10;\n"
    "  while (i < n)\n"
    "    [ decreases i - n; ]\n"
    "  {\n"
    "    let n: Int = 2;\n"
    "    i = i + 1;\n"
    "  }\n"
    "  return i;\n"
    "}\n");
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
    fail("a decreases name shadowed on the right must fail closed");
}
}

static void check_shortcircuit_cost()
{
auto typed = parse_and_typecheck(
    "fn logic(a: Bool, b: Bool) -> Bool {\n"
    "  let c: Bool = a && b;\n"
    "  let d: Bool = a || b;\n"
    "  let g: Bool = (a);\n"
    "  return c;\n"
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
    fail("short-circuit operators should have a bounded static cost");
}
// (1 + 3 + 1 + 1) + (1 + 3 + 1 + 1) + (1 + 1) + (1 + 1).
int value = 0;
if (!std::get<z3::expr>(cost).simplify().is_numeral_i(value) ||
    value != 16)
{
    fail("short-circuit operators should cost exactly 16");
}
}

static void check_string_leaf_cost()
{
auto typed = parse_and_typecheck(
    "fn main() -> Int {\n"
    "  let s: String = \"hi\";\n"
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
    fail("a string literal should have a bounded static cost");
}
// Let (1 + string leaf 1) + return (1) + int leaf (1).
int value = 0;
if (!std::get<z3::expr>(cost).simplify().is_numeral_i(value) || value != 4)
{
    fail("a string literal should cost exactly 4");
}
}

int main()
{
    check_null_unsafe_stmt_cost_is_zero();
    check_old_variant_shadowed();
    check_old_variant_without_mention();
    check_refarg_cost();
    check_repeat_value_call_cost();
    check_shadow_rhs_variant();
    check_shortcircuit_cost();
    check_string_leaf_cost();
    std::cout << "verification_cost_model_cov7_tests: all passed\n";
    return 0;
}
