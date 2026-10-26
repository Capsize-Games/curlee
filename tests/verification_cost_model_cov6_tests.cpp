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

static void check_long_call_lower_arg_fails()
{
auto typed = parse_and_typecheck(
    "fn helper_with_a_long_name_12345(x: Int) -> Int [ fuel x + 1; ] {\n"
    "  return x;\n"
    "}\n");
const auto& callee = typed.program.functions.front();
const curlee::verification::CostModel::FuelEntry entry{&*callee.fuel_bound,
                                                       &callee};
const std::unordered_map<std::string_view,
                         curlee::verification::CostModel::FuelEntry>
    fuel_table{{"helper_with_a_long_name_12345", entry}};
z3::context context;
curlee::verification::LoweringContext lowering(context);
curlee::verification::CostModel model(
    context,
    [](const curlee::parser::Expr&,
       const curlee::verification::LoweringContext&)
        -> std::optional<z3::expr> { return std::nullopt; });
curlee::parser::Expr arg;
arg.node = curlee::parser::IntExpr{.lexeme = "5"};
std::vector<curlee::parser::Expr> args;
args.push_back(std::move(arg));
const auto caller = make_direct_call_function(
    std::move(args), "helper_with_a_long_name_12345");
const auto cost = model.cost_function(caller, lowering, fuel_table);
if (!cost_is_diagnostic(cost, "cannot lower call argument"))
{
    fail("an unlowerable call argument must fail closed");
}
}

static void check_long_callee_name_without_fuel()
{
auto program = parse_and_typecheck(
    "fn helper_with_a_long_name_12345() -> Int { return 1; }\n"
    "fn main() -> Int [ fuel 100; ] {\n"
    "  return helper_with_a_long_name_12345();\n"
    "}\n");
const auto result = curlee::verification::verify(
    program.program, program.type_info);
if (std::holds_alternative<curlee::verification::Verified>(result) ||
    !has_message(std::get<std::vector<curlee::diag::Diagnostic>>(result),
                 "no fuel cost computable"))
{
    fail("a fuel-annotated caller must reject a callee without fuel");
}
}

static void check_long_self_call_fails_closed()
{
auto typed = parse_and_typecheck(
    "fn my_very_long_function_name_12345() -> Int {\n"
    "  return my_very_long_function_name_12345();\n"
    "}\n");
z3::context context;
curlee::verification::LoweringContext lowering(context);
curlee::verification::CostModel model(context);
const std::unordered_map<std::string_view,
                         curlee::verification::CostModel::FuelEntry>
    fuel_table;
const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                      fuel_table);
if (!cost_is_diagnostic(cost, "recursive call"))
{
    fail("a direct self-call must fail closed as recursive");
}
}

static void check_member_variant_without_mention()
{
auto typed = parse_and_typecheck(
    "struct Pair { a: Int; }\n"
    "fn main() -> Int {\n"
    "  let i: Int = 0;\n"
    "  let p: Pair = Pair { a: 5 };\n"
    "  let n: Int = 10;\n"
    "  while (i < n)\n"
    "    [ decreases p.a; ]\n"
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
    fail("a member variant over untracked struct state must fail closed");
}
}

static void check_mutual_recursion_fails_closed()
{
auto typed = parse_and_typecheck(
    "fn a(x: Int) -> Int [ fuel x + 1; ] { return b(x); }\n"
    "fn b(x: Int) -> Int [ fuel x + 1; ] { return a(x); }\n");
const auto& first = typed.program.functions.front();
const auto& second = typed.program.functions.back();
if (!first.fuel_bound.has_value() || !second.fuel_bound.has_value())
{
    fail("fuel fixture did not parse fuel bounds");
}
const curlee::verification::CostModel::FuelEntry first_entry{
    &*first.fuel_bound, &first};
const curlee::verification::CostModel::FuelEntry second_entry{
    &*second.fuel_bound, &second};
const std::unordered_map<std::string_view,
                         curlee::verification::CostModel::FuelEntry>
    fuel_table{{"a", first_entry}, {"b", second_entry}};
z3::context context;
curlee::verification::LoweringContext lowering(context);
curlee::verification::CostModel model(context);
const auto cost = model.cost_function(typed.program.functions.front(),
                                      lowering, fuel_table);
if (!cost_is_diagnostic(cost, "recursive call"))
{
    fail("mutually recursive calls must fail closed as recursive");
}
}

static void check_non_root_self_call_is_deferred()
{
auto typed = parse_and_typecheck(
    "fn a() -> Int { return b(); }\n"
    "fn b() -> Int [ fuel 5; ] { return b(); }\n");
const auto& callee = typed.program.functions.back();
if (!callee.fuel_bound.has_value())
{
    fail("fuel fixture did not parse a fuel bound");
}
const curlee::verification::CostModel::FuelEntry entry{&*callee.fuel_bound,
                                                       &callee};
const std::unordered_map<std::string_view,
                         curlee::verification::CostModel::FuelEntry>
    fuel_table{{"b", entry}};
z3::context context;
curlee::verification::LoweringContext lowering(context);
curlee::verification::CostModel model(context);
const auto cost = model.cost_function(typed.program.functions.front(),
                                      lowering, fuel_table);
if (!std::holds_alternative<z3::expr>(cost))
{
    fail("a cycle contained in a callee should defer to that callee");
}
// Return (1) + call (1) + bound (5).
int value = 0;
if (!std::get<z3::expr>(cost).simplify().is_numeral_i(value) || value != 7)
{
    fail("a deferred callee cycle should cost exactly 7");
}
}

static void check_null_arm_in_loop_is_skipped()
{
z3::context context;
curlee::verification::LoweringContext lowering(context);
curlee::verification::CostModel model(context);
const std::unordered_map<std::string_view,
                         curlee::verification::CostModel::FuelEntry>
    fuel_table;
curlee::parser::Expr value;
value.node = curlee::parser::IntExpr{.lexeme = "1"};
curlee::parser::MatchArm arm;
arm.pattern.enum_name = "Mode";
arm.pattern.variant_name = "A";
arm.body = nullptr;
curlee::parser::MatchStmt match_node;
match_node.value = std::move(value);
match_node.arms.push_back(std::move(arm));
curlee::parser::Stmt inner;
inner.node = std::move(match_node);
curlee::parser::Block body;
body.stmts.push_back(std::move(inner));
curlee::parser::Expr cond;
cond.node = curlee::parser::IntExpr{.lexeme = "1"};
curlee::parser::Pred variant;
variant.node = curlee::parser::PredInt{"10"};
curlee::parser::WhileStmt loop;
loop.cond = std::move(cond);
loop.body = std::make_unique<curlee::parser::Block>(std::move(body));
loop.decreases = std::move(variant);
curlee::parser::Stmt stmt;
stmt.node = std::move(loop);
curlee::parser::Function fn;
fn.name = "main";
fn.body.stmts.push_back(std::move(stmt));
const auto cost = model.cost_function(fn, lowering, fuel_table);
if (!std::holds_alternative<z3::expr>(cost))
{
    fail("a null match arm in a loop must be skipped, not an error");
}
}

static void check_null_block_in_loop_cost_is_bounded()
{
z3::context context;
curlee::verification::LoweringContext lowering(context);
curlee::verification::CostModel model(context);
const std::unordered_map<std::string_view,
                         curlee::verification::CostModel::FuelEntry>
    fuel_table;
curlee::parser::Stmt inner;
inner.node = curlee::parser::BlockStmt{nullptr};
curlee::parser::Block body;
body.stmts.push_back(std::move(inner));
curlee::parser::Expr cond;
cond.node = curlee::parser::IntExpr{.lexeme = "1"};
curlee::parser::Pred variant;
variant.node = curlee::parser::PredInt{"10"};
curlee::parser::WhileStmt loop;
loop.cond = std::move(cond);
loop.body = std::make_unique<curlee::parser::Block>(std::move(body));
loop.decreases = std::move(variant);
curlee::parser::Stmt stmt;
stmt.node = std::move(loop);
curlee::parser::Function fn;
fn.name = "main";
fn.body.stmts.push_back(std::move(stmt));
const auto cost = model.cost_function(fn, lowering, fuel_table);
if (!std::holds_alternative<z3::expr>(cost))
{
    fail("a null block in a loop should have a bounded cost");
}
}

int main()
{
    check_long_call_lower_arg_fails();
    check_long_callee_name_without_fuel();
    check_long_self_call_fails_closed();
    check_member_variant_without_mention();
    check_mutual_recursion_fails_closed();
    check_non_root_self_call_is_deferred();
    check_null_arm_in_loop_is_skipped();
    check_null_block_in_loop_cost_is_bounded();
    std::cout << "verification_cost_model_cov6_tests: all passed\n";
    return 0;
}
