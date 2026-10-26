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

curlee::parser::Function make_direct_call_function(
    std::vector<curlee::parser::Expr> args, std::string_view callee = "h")
{
    curlee::parser::CallExpr call_node;
    call_node.callee = std::make_unique<curlee::parser::Expr>();
    call_node.callee->node = curlee::parser::NameExpr{.name = callee};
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

static void check_index_assign_loop_cost_is_bounded()
{
auto typed = parse_and_typecheck(
    "fn main() -> Int {\n"
    "  let i: Int = 0;\n"
    "  let n: Int = 10;\n"
    "  let a: [Int; 2] = [1, 2];\n"
    "  while (i < n)\n"
    "    [ decreases n - i; ]\n"
    "  {\n"
    "    a[0] = 5;\n"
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
    fail("a loop body with an index store should have a bounded cost");
}
}

static void check_index_base_cost_failure_propagates()
{
z3::context context;
curlee::verification::LoweringContext lowering(context);
curlee::verification::CostModel model(context);
const std::unordered_map<std::string_view,
                         curlee::verification::CostModel::FuelEntry>
    fuel_table;
curlee::parser::Expr callee;
callee.node = curlee::parser::NameExpr{.name = "missing"};
curlee::parser::CallExpr call;
call.callee = std::make_unique<curlee::parser::Expr>(std::move(callee));
curlee::parser::Expr base;
base.node = std::move(call);
curlee::parser::Expr index;
index.node = curlee::parser::IntExpr{.lexeme = "0"};
curlee::parser::IndexExpr idx;
idx.base = std::make_unique<curlee::parser::Expr>(std::move(base));
idx.index = std::make_unique<curlee::parser::Expr>(std::move(index));
curlee::parser::Expr expr;
expr.node = std::move(idx);
curlee::parser::Stmt stmt;
stmt.node = curlee::parser::ExprStmt{std::move(expr)};
curlee::parser::Function fn;
fn.name = "main";
fn.body.stmts.push_back(std::move(stmt));
const auto cost = model.cost_function(fn, lowering, fuel_table);
if (!cost_is_diagnostic(cost, "no fuel cost computable"))
{
    fail("an index over an uncostable base must fail closed");
}
}

static void check_index_cost_recurses()
{
auto typed = parse_and_typecheck(
    "fn main() -> Int {\n"
    "  let a: [Int; 2] = [1, 2];\n"
    "  return a[0];\n"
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
    fail("an index read should have a bounded static cost");
}
int exact_cost = 0;
if (!std::get<z3::expr>(cost).simplify().is_numeral_i(exact_cost) ||
    exact_cost != 8)
{
    fail("a literal array plus index read should cost exactly 8");
}
}

static void check_index_index_cost_failure_propagates()
{
z3::context context;
curlee::verification::LoweringContext lowering(context);
curlee::verification::CostModel model(context);
const std::unordered_map<std::string_view,
                         curlee::verification::CostModel::FuelEntry>
    fuel_table;
curlee::parser::Expr base;
base.node = curlee::parser::IntExpr{.lexeme = "1"};
curlee::parser::Expr callee;
callee.node = curlee::parser::NameExpr{.name = "missing"};
curlee::parser::CallExpr call;
call.callee = std::make_unique<curlee::parser::Expr>(std::move(callee));
curlee::parser::Expr index;
index.node = std::move(call);
curlee::parser::IndexExpr idx;
idx.base = std::make_unique<curlee::parser::Expr>(std::move(base));
idx.index = std::make_unique<curlee::parser::Expr>(std::move(index));
curlee::parser::Expr expr;
expr.node = std::move(idx);
curlee::parser::Stmt stmt;
stmt.node = curlee::parser::ExprStmt{std::move(expr)};
curlee::parser::Function fn;
fn.name = "main";
fn.body.stmts.push_back(std::move(stmt));
const auto cost = model.cost_function(fn, lowering, fuel_table);
if (!cost_is_diagnostic(cost, "no fuel cost computable"))
{
    fail("an index with an uncostable index must fail closed");
}
}

static void check_indexed_variant_without_mention()
{
auto typed = parse_and_typecheck(
    "fn main() -> Int {\n"
    "  let i: Int = 0;\n"
    "  let n: Int = 1;\n"
    "  let a: [Int; 4] = [1, 2, 3, 4];\n"
    "  while (i < n)\n"
    "    [ decreases a[n]; ]\n"
    "  {\n"
    "    let q: Int = 2;\n"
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
    fail("an indexed variant over unmodeled array state must fail closed");
}
}

static void check_ingest_array_costs_construction_only()
{
auto typed = parse_and_typecheck(
    "fn main() -> Int {\n"
    "  let a: [Int; 2] = [1, 2];\n"
    "  return a[0];\n"
    "}\n");
// Forge the ingest form by hand: the parser only produces it for
// module-level statics, which the cost walk never visits, so flip a
// list literal to execute the ingest arm directly.
auto& stmts = typed.program.functions.back().body.stmts;
auto* let_stmt = std::get_if<curlee::parser::LetStmt>(&stmts[0].node);
if (let_stmt == nullptr)
{
    fail("expected a let statement to forge into ingest form");
}
auto* array = std::get_if<curlee::parser::ArrayLiteralExpr>(
    &let_stmt->value.node);
if (array == nullptr)
{
    fail("expected an array literal to forge into ingest form");
}
array->is_list = false;
array->is_ingest = true;
array->list_elements.clear();
array->ingest_elements = {1, 2};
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
    fail("an ingest array should have a bounded static cost");
}
int exact_cost = 0;
const auto simplified = std::get<z3::expr>(cost).simplify();
if (!simplified.is_numeral_i(exact_cost))
{
    fail("an ingest array cost should be a numeral");
}
if (exact_cost < 1)
{
    fail("an ingest array should cost at least construction");
}
}

static void check_list_element_cost_fails_closed()
{
auto program = parse_and_typecheck(
    "fn helper() -> Int { return 1; }\n"
    "fn main() -> Int [ fuel 100; ] {\n"
    "  let a: [Int; 2] = [helper(), 0];\n"
    "  return a[0];\n"
    "}\n");
const auto result = curlee::verification::verify(
    program.program, program.type_info);
if (std::holds_alternative<curlee::verification::Verified>(result) ||
    !has_message(std::get<std::vector<curlee::diag::Diagnostic>>(result),
                 "no fuel cost computable"))
{
    fail("a list element calling a fuel-less callee must fail closed");
}
}

static void check_long_arg_count_mismatch()
{
auto typed = parse_and_typecheck(
    "fn helper_with_a_long_name_12345(x: Int) -> Int [ fuel x + 1; ] {\n"
    "  return x;\n"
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
    fuel_table{{"helper_with_a_long_name_12345", entry}};
z3::context context;
curlee::verification::LoweringContext lowering(context);
curlee::verification::CostModel model(context);
const auto caller =
    make_direct_call_function({}, "helper_with_a_long_name_12345");
const auto cost = model.cost_function(caller, lowering, fuel_table);
if (!cost_is_diagnostic(cost, "argument count mismatch"))
{
    fail("calling with the wrong argument count must fail closed");
}
}

int main()
{
    check_index_assign_loop_cost_is_bounded();
    check_index_base_cost_failure_propagates();
    check_index_cost_recurses();
    check_index_index_cost_failure_propagates();
    check_indexed_variant_without_mention();
    check_ingest_array_costs_construction_only();
    check_list_element_cost_fails_closed();
    check_long_arg_count_mismatch();
    std::cout << "verification_cost_model_cov5_tests: all passed\n";
    return 0;
}
