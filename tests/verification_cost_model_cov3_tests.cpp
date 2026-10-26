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

static void check_call_without_params()
{
auto typed = parse_and_typecheck(
    "fn h() -> Int [ fuel 5; ] { return 1; }\n"
    "fn main() -> Int { return h(); }\n");
const auto& callee = typed.program.functions.front();
if (!callee.fuel_bound.has_value())
{
    fail("fuel fixture did not parse a fuel bound");
}
const curlee::verification::CostModel::FuelEntry entry{&*callee.fuel_bound,
                                                       &callee};
const std::unordered_map<std::string_view,
                         curlee::verification::CostModel::FuelEntry>
    fuel_table{{"h", entry}};
z3::context context;
curlee::verification::LoweringContext lowering(context);
curlee::verification::CostModel model(context);
const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                      fuel_table);
if (!std::holds_alternative<z3::expr>(cost))
{
    fail("a call without parameters should have a bounded cost");
}
// Return (1) + call (1) + bound (5).
int value = 0;
if (!std::get<z3::expr>(cost).simplify().is_numeral_i(value) || value != 7)
{
    fail("a call without parameters should cost exactly 7");
}
}

static void check_called_variant_without_mention()
{
auto typed = parse_and_typecheck(
    "ghost fn idn(x: Int) -> Int { return x; }\n"
    "fn main() -> Int {\n"
    "  let i: Int = 0;\n"
    "  let n: Int = 10;\n"
    "  while (i < n)\n"
    "    [ decreases idn(i); ]\n"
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
if (!std::holds_alternative<curlee::diag::Diagnostic>(cost))
{
    fail("a called variant without ghost lowering must fail closed");
}
}

static void check_continue_loop_cost_is_bounded()
{
auto typed = parse_and_typecheck(
    "fn main() -> Int {\n"
    "  let i: Int = 0;\n"
    "  let n: Int = 10;\n"
    "  while (i < n)\n"
    "    [ decreases n - i; ]\n"
    "  {\n"
    "    i = i + 1;\n"
    "    continue;\n"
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
    fail("a loop body with continue should have a bounded cost");
}
}

static void check_diamond_calls_share_callee()
{
auto typed = parse_and_typecheck(
    "fn d() -> Int [ fuel 5; ] { return 1; }\n"
    "fn b() -> Int [ fuel 5; ] { return d(); }\n"
    "fn c() -> Int [ fuel 5; ] { return d(); }\n"
    "fn a() -> Int { return b() + c(); }\n");
const auto& fn_d = typed.program.functions[0];
const auto& fn_b = typed.program.functions[1];
const auto& fn_c = typed.program.functions[2];
if (!fn_d.fuel_bound.has_value() || !fn_b.fuel_bound.has_value() ||
    !fn_c.fuel_bound.has_value())
{
    fail("fuel fixture did not parse fuel bounds");
}
const curlee::verification::CostModel::FuelEntry entry_d{&*fn_d.fuel_bound,
                                                         &fn_d};
const curlee::verification::CostModel::FuelEntry entry_b{&*fn_b.fuel_bound,
                                                         &fn_b};
const curlee::verification::CostModel::FuelEntry entry_c{&*fn_c.fuel_bound,
                                                         &fn_c};
const std::unordered_map<std::string_view,
                         curlee::verification::CostModel::FuelEntry>
    fuel_table{{"b", entry_b}, {"c", entry_c}, {"d", entry_d}};
z3::context context;
curlee::verification::LoweringContext lowering(context);
curlee::verification::CostModel model(context);
const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                      fuel_table);
if (!std::holds_alternative<z3::expr>(cost))
{
    fail("a diamond call graph should have a bounded static cost");
}
// Return (1) + binary (1) + calls (1 + 5) + (1 + 5).
int value = 0;
if (!std::get<z3::expr>(cost).simplify().is_numeral_i(value) ||
    value != 14)
{
    fail("a diamond call graph should cost exactly 14");
}
}

static void check_empty_while_body_cost_is_bounded()
{
auto typed = parse_and_typecheck(
    "fn main() -> Int {\n"
    "  let i: Int = 0;\n"
    "  let n: Int = 10;\n"
    "  while (i < n)\n"
    "    [ decreases n - i; ]\n"
    "  {\n"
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
    fail("a loop with an empty body should have a bounded cost");
}
}

static void check_exprstmt_in_loop_without_fuel()
{
auto typed = parse_and_typecheck(
    "fn helper() -> Int { return 1; }\n"
    "fn main() -> Int {\n"
    "  let i: Int = 0;\n"
    "  let n: Int = 10;\n"
    "  while (i < n)\n"
    "    [ decreases n - i; ]\n"
    "  {\n"
    "    helper();\n"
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
if (!cost_is_diagnostic(cost, "no fuel cost computable"))
{
    fail("a loop body calling a fuel-less callee must fail closed");
}
}

static void check_extern_table_entry_is_skipped()
{
auto typed = parse_and_typecheck(
    "fn h() -> Int [ fuel 5; ] { return 1; }\n"
    "fn main() -> Int { return h(); }\n");
const auto& callee = typed.program.functions.front();
if (!callee.fuel_bound.has_value())
{
    fail("fuel fixture did not parse a fuel bound");
}
const curlee::verification::CostModel::FuelEntry entry{&*callee.fuel_bound,
                                                       &callee, true};
const std::unordered_map<std::string_view,
                         curlee::verification::CostModel::FuelEntry>
    fuel_table{{"h", entry}};
z3::context context;
curlee::verification::LoweringContext lowering(context);
curlee::verification::CostModel model(context);
const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                      fuel_table);
if (!std::holds_alternative<z3::expr>(cost))
{
    fail("an extern table entry should still have a bounded cost");
}
// Return (1) + call (1) + bound (5).
int value = 0;
if (!std::get<z3::expr>(cost).simplify().is_numeral_i(value) || value != 7)
{
    fail("an extern table entry should cost exactly 7");
}
}

static void check_float_leaf_cost()
{
auto typed = parse_and_typecheck(
    "fn main() -> Int {\n"
    "  let f: F32 = 1.5;\n"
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
    fail("a float literal should have a bounded static cost");
}
// Let (1 + float leaf 0) + return (1) + int leaf (1).
int value = 0;
if (!std::get<z3::expr>(cost).simplify().is_numeral_i(value) || value != 3)
{
    fail("a float literal should cost exactly 3");
}
}

int main()
{
    check_call_without_params();
    check_called_variant_without_mention();
    check_continue_loop_cost_is_bounded();
    check_diamond_calls_share_callee();
    check_empty_while_body_cost_is_bounded();
    check_exprstmt_in_loop_without_fuel();
    check_extern_table_entry_is_skipped();
    check_float_leaf_cost();
    std::cout << "verification_cost_model_cov3_tests: all passed\n";
    return 0;
}
