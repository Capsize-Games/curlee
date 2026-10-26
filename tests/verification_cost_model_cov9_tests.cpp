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

static void check_call_with_two_params()
{
// Reconstructed: wave original lost in a split accident; verified by run.
auto typed = parse_and_typecheck(
    "fn h(a: Int, b: Int) -> Int [ fuel a + b; ] { return a; }\n"
    "fn main() -> Int { return h(1, 2); }\n");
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
if (!std::holds_alternative<z3::expr>(cost))
{
    fail("a call with two parameters should have a bounded cost");
}
int value = 0;
if (!std::get<z3::expr>(cost).simplify().is_numeral_i(value) || value != 7)
{
    fail("a call with two parameters should cost exactly 7");
}
}

static void check_if_without_else_success_cost()
{
// Reconstructed: wave original lost in a split accident; verified by run.
auto typed = parse_and_typecheck(
    "fn main() -> Int {\n"
    "  if (true) { return 1; }\n"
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
    fail("an if without else should have a bounded static cost");
}
int value = 0;
if (!std::get<z3::expr>(cost).simplify().is_numeral_i(value) || value != 7)
{
    fail("an if without else should cost exactly 7");
}
}

static void check_long_boundless_callee_entry()
{
// Reconstructed: wave original lost in a split accident; verified by run.
auto typed = parse_and_typecheck(
    "fn helper_with_a_long_name_12345(x: Int) -> Int { return x; }\n"
    "fn main() -> Int { return helper_with_a_long_name_12345(1); }\n");
const auto& callee = typed.program.functions.front();
const curlee::verification::CostModel::FuelEntry entry{nullptr, &callee};
const std::unordered_map<std::string_view,
                         curlee::verification::CostModel::FuelEntry>
    fuel_table{{"helper_with_a_long_name_12345", entry}};
z3::context context;
curlee::verification::LoweringContext lowering(context);
curlee::verification::CostModel model(context);
const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                      fuel_table);
if (!cost_is_diagnostic(cost, "has no declared fuel bound"))
{
    fail("a table entry without a declared bound must fail closed");
}
}

static void check_null_unsafe_in_loop_cost_is_bounded()
{
// Reconstructed: wave original lost in a split accident; verified by run.
auto typed = parse_and_typecheck(while_decreases_program(
    "i < n", "    i = i + 1;\n"));
auto* loop = find_top_level_while(typed.program.functions.back());
if (loop == nullptr)
{
    fail("while fixture did not parse a loop");
}
curlee::parser::Stmt unsafe_stmt;
unsafe_stmt.node = curlee::parser::UnsafeStmt{nullptr};
loop->body->stmts.push_back(std::move(unsafe_stmt));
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
    fail("a null unsafe block in a loop should have a bounded cost");
}
}

static void check_struct_null_field_value_skipped()
{
// Reconstructed: wave original lost in a split accident; verified by run.
auto typed = parse_and_typecheck(
    "struct Pair { a: Int; b: Int; }\n"
    "fn main() -> Pair {\n"
    "  return Pair { a: 1, b: 2 };\n"
    "}\n");
auto& ret = typed.program.functions.back().body.stmts.front();
auto* ret_stmt = std::get_if<curlee::parser::ReturnStmt>(&ret.node);
if (ret_stmt == nullptr || !ret_stmt->value.has_value())
{
    fail("struct fixture did not parse a return");
}
auto* literal = std::get_if<curlee::parser::StructLiteralExpr>(
    &ret_stmt->value->node);
if (literal == nullptr || literal->fields.size() != 2)
{
    fail("struct fixture did not parse a two-field literal");
}
literal->fields[1].value = nullptr;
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
    fail("a struct literal should have a bounded static cost");
}
}

} // namespace

int main()
{
    check_call_with_two_params();
    check_if_without_else_success_cost();
    check_long_boundless_callee_entry();
    check_null_unsafe_in_loop_cost_is_bounded();
    check_struct_null_field_value_skipped();
    std::cout << "verification_cost_model_cov9_tests: all passed\n";
    return 0;
}
