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

static void check_addrof_cost()
{
auto typed = parse_and_typecheck(
    "fn main(pm: cap phys.mem) -> Int {\n"
    "  let buf: [U8; 16] = [0; 16];\n"
    "  unsafe {\n"
    "    let a: Int = addr_of(buf);\n"
    "    return a;\n"
    "  }\n"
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
    fail("an address-of should have a bounded static cost");
}
// Array let (1 + construct 1 + one literal repeat value) + unsafe let
// (1 + addr leaf 1) + return (1 + 1).
int value = 0;
if (!std::get<z3::expr>(cost).simplify().is_numeral_i(value) || value != 7)
{
    fail("an address-of should cost exactly 7");
}
}

static void check_array_literal_hides_call_fails()
{
// A call nested in a list element must be charged: at fuel 18 the
// clause is still exceeded (before the array/index recursion this
// program verified at fuel 12, below the true cost).
auto underbound = parse_and_typecheck(
    "fn expensive(x: Int) -> Int [ fuel 10; ] { return x + 1; }\n"
    "fn main() -> Int [ fuel 18; ] {\n"
    "  let a: [Int; 2] = [expensive(1), 0];\n"
    "  return a[0];\n"
    "}\n");
const auto rejected = curlee::verification::verify(
    underbound.program, underbound.type_info);
if (std::holds_alternative<curlee::verification::Verified>(rejected) ||
    !has_message(std::get<std::vector<curlee::diag::Diagnostic>>(rejected),
                 "fuel bound may be exceeded"))
{
    fail("fuel 18 must reject the array-hidden call");
}
auto bounded = parse_and_typecheck(
    "fn expensive(x: Int) -> Int [ fuel 10; ] { return x + 1; }\n"
    "fn main() -> Int [ fuel 19; ] {\n"
    "  let a: [Int; 2] = [expensive(1), 0];\n"
    "  return a[0];\n"
    "}\n");
const auto accepted =
    curlee::verification::verify(bounded.program, bounded.type_info);
if (!std::holds_alternative<curlee::verification::Verified>(accepted))
{
    fail("fuel 19 should cover the array-hidden call");
}
}

static void check_binary_in_index_cost()
{
auto underbound = parse_and_typecheck(
    "fn main() -> Int [ fuel 12; ] {\n"
    "  let a: [Int; 3] = [10, 20, 30];\n"
    "  let i: Int = 1;\n"
    "  return a[i + 1];\n"
    "}\n");
const auto rejected = curlee::verification::verify(
    underbound.program, underbound.type_info);
if (std::holds_alternative<curlee::verification::Verified>(rejected) ||
    !has_message(std::get<std::vector<curlee::diag::Diagnostic>>(rejected),
                 "fuel bound may be exceeded"))
{
    fail("fuel 12 must reject the computed index");
}
auto bounded = parse_and_typecheck(
    "fn main() -> Int [ fuel 13; ] {\n"
    "  let a: [Int; 3] = [10, 20, 30];\n"
    "  let i: Int = 1;\n"
    "  return a[i + 1];\n"
    "}\n");
const auto accepted =
    curlee::verification::verify(bounded.program, bounded.type_info);
if (!std::holds_alternative<curlee::verification::Verified>(accepted))
{
    fail("fuel 13 should cover the computed index");
}
}

static void check_bool_variant_without_mention()
{
auto typed = parse_and_typecheck(while_decreases_program(
    "i < n", "    let q: Int = 1;\n    i = i + 1;\n"));
auto* loop = find_top_level_while(typed.program.functions.back());
if (loop == nullptr)
{
    fail("while fixture did not parse a loop");
}
curlee::parser::Pred variant;
variant.node = curlee::parser::PredBool{true};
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

static void check_call_with_binary_argument()
{
auto typed = parse_and_typecheck(
    "fn h(x: Int) -> Int [ fuel x + 1; ] { return x; }\n"
    "fn main() -> Int { return h(1 + 2); }\n");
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
curlee::verification::CostModel model(
    context,
    [&context](const curlee::parser::Expr& arg,
               const curlee::verification::LoweringContext&)
        -> std::optional<z3::expr>
    {
        const auto* lit =
            std::get_if<curlee::parser::IntExpr>(&arg.node);
        if (lit == nullptr)
        {
            return std::nullopt;
        }
        return context.int_val(std::stoi(std::string(lit->lexeme)));
    });
const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                      fuel_table);
if (!cost_is_diagnostic(cost, "cannot lower call argument"))
{
    fail("an unlowerable compound argument must fail closed");
}
}

static void check_call_with_caller_scope_substitution()
{
auto typed = parse_and_typecheck(
    "fn h(x: Int) -> Int [ fuel x + 1; ] { return x; }\n"
    "fn main() -> Int {\n"
    "  let y: Int = 5;\n"
    "  return h(y);\n"
    "}\n");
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
bind_top_level_int_lets(typed.program.functions.back(), lowering, context);
lowering.result_int = context.int_val(0);
lowering.result_bool = context.bool_val(true);
lowering.bool_vars.emplace("b", context.bool_const("b"));
curlee::verification::GhostFnTable ghost_table;
ghost_table.emplace("idn", curlee::verification::GhostFnSig{});
lowering.ghost_fns = &ghost_table;
curlee::verification::CostModel model(
    context,
    [](const curlee::parser::Expr& arg,
       const curlee::verification::LoweringContext& sub)
        -> std::optional<z3::expr>
    {
        const auto* name =
            std::get_if<curlee::parser::NameExpr>(&arg.node);
        if (name == nullptr)
        {
            return std::nullopt;
        }
        const auto it = sub.int_vars.find(name->name);
        if (it == sub.int_vars.end())
        {
            return std::nullopt;
        }
        return it->second;
    });
const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                      fuel_table);
if (!std::holds_alternative<z3::expr>(cost))
{
    fail("a call substituting caller scope should have a bounded cost");
}
}

int main()
{
    check_addrof_cost();
    check_array_literal_hides_call_fails();
    check_binary_in_index_cost();
    check_bool_variant_without_mention();
    check_call_with_binary_argument();
    check_call_with_caller_scope_substitution();
    std::cout << "verification_cost_model_cov2_tests: all passed\n";
    return 0;
}
