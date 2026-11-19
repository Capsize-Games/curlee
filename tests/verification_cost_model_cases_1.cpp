// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "verification_cost_model_test_support.h"

using namespace cost_model_test;

void check_later_match_arm_cost()
{
    auto underbound = parse_and_typecheck(match_program(16));
    const auto rejected =
        curlee::verification::verify(underbound.program, underbound.type_info);
    if (std::holds_alternative<curlee::verification::Verified>(rejected) ||
        !has_message(std::get<std::vector<curlee::diag::Diagnostic>>(rejected),
                     "fuel bound may be exceeded"))
    {
        fail("fuel 16 must reject the selected second-arm runtime path");
    }
}

void check_match_bound_against_vm_profile()
{
    auto bounded = parse_and_typecheck(match_program(17));
    const auto accepted =
        curlee::verification::verify(bounded.program, bounded.type_info);
    if (!std::holds_alternative<curlee::verification::Verified>(accepted))
    {
        fail("fuel 17 should cover the second match arm");
    }
    auto emitted =
        curlee::compiler::emit_bytecode(bounded.program, &bounded.type_info);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(emitted))
    {
        fail("verified match fuel program did not emit");
    }
    curlee::vm::VM vm;
    const auto execution =
        vm.run(std::get<curlee::vm::Chunk>(emitted), std::size_t{17});
    if (!execution.ok || execution.profile.steps != 17)
    {
        fail("the selected second match arm should execute exactly 17 steps");
    }
}

void check_later_payload_arm_cost()
{
    auto typed = parse_and_typecheck(payload_match_program(7));
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table;
    const auto cost = model.cost_function(typed.program.functions.front(),
                                          lowering, fuel_table);
    if (!std::holds_alternative<z3::expr>(cost))
    {
        fail("payload match should produce a bounded cost expression");
    }
    int exact_cost = 0;
    const auto simplified = std::get<z3::expr>(cost).simplify();
    if (!simplified.is_numeral_i(exact_cost) || exact_cost != 16)
    {
        fail("later payload arm should have exact static cost 16");
    }
}

void check_payload_fuel_bound_acceptance()
{
    auto underbound = parse_and_typecheck(payload_match_program(15));
    const auto rejected = curlee::verification::verify(
        underbound.program, underbound.type_info);
    if (std::holds_alternative<curlee::verification::Verified>(rejected) ||
        !has_message(
            std::get<std::vector<curlee::diag::Diagnostic>>(rejected),
            "fuel bound may be exceeded"))
    {
        fail("fuel 15 must reject below the payload arm static bound");
    }
    auto bounded = parse_and_typecheck(payload_match_program(16));
    const auto accepted = curlee::verification::verify(
        bounded.program, bounded.type_info);
    if (!std::holds_alternative<curlee::verification::Verified>(accepted))
    {
        fail("fuel 16 should cover the payload arm static bound");
    }
}

void check_payload_bound_against_vm_profile()
{
    // Enum construction fails closed in the cost model, so no verified
    // program can build the payload value: emit directly and compare
    // against the static bound instead. main costs 5 steps (const, wrap,
    // call, return, plus one call-frame step); choose executes 13 on the
    // selected payload path, within its static bound of 16 (which also
    // covers the unselected arm's 3 steps).
    auto typed = parse_and_typecheck(payload_main_program());
    auto emitted =
        curlee::compiler::emit_bytecode(typed.program, &typed.type_info);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            emitted))
    {
        fail("payload match fuel program did not emit");
    }
    curlee::vm::VM vm;
    const auto execution = vm.run(
        std::get<curlee::vm::Chunk>(emitted), std::size_t{18});
    if (!execution.ok || execution.profile.steps != 18 ||
        !(execution.value == curlee::vm::Value::int_v(7)))
    {
        fail("the selected payload arm should run 18 steps returning 7");
    }
}

void check_missing_callee_fuel_fails_closed()
{
    auto program = parse_and_typecheck(
        "fn helper() -> Int { return 1; }\n"
        "fn main() -> Int [ fuel 100; ] { return helper(); }\n");
    const auto result =
        curlee::verification::verify(program.program, program.type_info);
    if (std::holds_alternative<curlee::verification::Verified>(result) ||
        !has_message(std::get<std::vector<curlee::diag::Diagnostic>>(result),
                     "no fuel cost computable"))
    {
        fail("a fuel-annotated caller must reject a callee without fuel");
    }
}

void check_match_scrutinee_fuel_fails_closed()
{
    auto program =
        parse_and_typecheck("enum Mode { A; B; }\n"
                            "fn helper() -> Mode { return Mode::A; }\n"
                            "fn main() -> Int [ fuel 100; ] {\n"
                            "  match (helper()) {\n"
                            "    Mode::A => { return 1; }\n"
                            "    Mode::B => { return 2; }\n"
                            "  }\n"
                            "}\n");
    const auto result =
        curlee::verification::verify(program.program, program.type_info);
    if (std::holds_alternative<curlee::verification::Verified>(result) ||
        !has_message(std::get<std::vector<curlee::diag::Diagnostic>>(result),
                     "no fuel cost computable"))
    {
        fail("a match scrutinee calling a fuel-less callee must fail closed");
    }
}

void check_match_arm_fuel_fails_closed()
{
    auto program = parse_and_typecheck("enum Mode { A; B; }\n"
                                       "fn helper() -> Int { return 1; }\n"
                                       "fn main() -> Int [ fuel 100; ] {\n"
                                       "  let mode: Mode = Mode::A;\n"
                                       "  match (mode) {\n"
                                       "    Mode::A => { return helper(); }\n"
                                       "    Mode::B => { return 2; }\n"
                                       "  }\n"
                                       "}\n");
    const auto result =
        curlee::verification::verify(program.program, program.type_info);
    if (std::holds_alternative<curlee::verification::Verified>(result) ||
        !has_message(std::get<std::vector<curlee::diag::Diagnostic>>(result),
                     "no fuel cost computable"))
    {
        fail("a match arm calling a fuel-less callee must fail closed");
    }
}

void check_null_body_arm_is_skipped()
{
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table;
    curlee::parser::MatchStmt match_node;
    match_node.value.id = 0;
    match_node.value.node = curlee::parser::IntExpr{.lexeme = "1"};
    curlee::parser::MatchArm arm;
    arm.pattern.enum_name = "Mode";
    arm.pattern.variant_name = "A";
    arm.body = nullptr;
    match_node.arms.push_back(std::move(arm));
    curlee::parser::Stmt match_stmt;
    match_stmt.node = std::move(match_node);
    curlee::parser::Function fn;
    fn.name = "main";
    fn.body.stmts.push_back(std::move(match_stmt));
    const auto cost = model.cost_function(fn, lowering, fuel_table);
    if (!std::holds_alternative<z3::expr>(cost))
    {
        fail("a null-body arm must be skipped, not an error");
    }
}

void check_direct_call_name_forms()
{
    using curlee::verification::cost_model_detail::direct_call_name;
    if (direct_call_name(nullptr).has_value())
    {
        fail("expected direct_call_name(null) nullopt");
    }
    curlee::parser::Expr name_expr;
    name_expr.node = curlee::parser::NameExpr{.name = "helper"};
    if (direct_call_name(&name_expr) != std::string_view("helper"))
    {
        fail("expected direct_call_name(NameExpr) == helper");
    }
    curlee::parser::Expr member_base;
    member_base.node = curlee::parser::NameExpr{.name = "obj"};
    curlee::parser::MemberExpr member;
    member.base =
        std::make_unique<curlee::parser::Expr>(std::move(member_base));
    member.member = "method";
    curlee::parser::Expr member_expr;
    member_expr.node = std::move(member);
    if (direct_call_name(&member_expr) != std::string_view("method"))
    {
        fail("expected direct_call_name(MemberExpr) == method");
    }
    curlee::parser::Expr int_expr;
    int_expr.node = curlee::parser::IntExpr{.lexeme = "0"};
    if (direct_call_name(&int_expr).has_value())
    {
        fail("expected direct_call_name(IntExpr) nullopt");
    }
}

void check_if_cond_call_without_fuel()
{
    auto typed = parse_and_typecheck("fn helper() -> Bool { return true; }\n"
                                     "fn main() -> Int {\n"
                                     "  if (helper()) { return 1; }\n"
                                     "  return 0;\n"
                                     "}\n");
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table;
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("an if condition calling a fuel-less callee must fail closed");
    }
}

void check_then_block_call_without_fuel()
{
    auto typed = parse_and_typecheck("fn helper() -> Int { return 1; }\n"
                                     "fn main() -> Int {\n"
                                     "  if (true) { return helper(); }\n"
                                     "  return 0;\n"
                                     "}\n");
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table;
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a then-block calling a fuel-less callee must fail closed");
    }
}

void check_else_block_call_without_fuel()
{
    auto typed = parse_and_typecheck(
        "fn helper() -> Int { return 2; }\n"
        "fn main() -> Int {\n"
        "  if (true) { return 1; } else { return helper(); }\n"
        "  return 0;\n"
        "}\n");
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table;
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("an else-block calling a fuel-less callee must fail closed");
    }
}

void check_let_init_call_without_fuel()
{
    auto typed = parse_and_typecheck("fn helper() -> Int { return 1; }\n"
                                     "fn main() -> Int {\n"
                                     "  let x: Int = helper();\n"
                                     "  return x;\n"
                                     "}\n");
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table;
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a let initializer calling a fuel-less callee must fail closed");
    }
}

void check_assign_rhs_call_without_fuel()
{
    auto typed = parse_and_typecheck("fn helper() -> Int { return 1; }\n"
                                     "fn main() -> Int {\n"
                                     "  let i: Int = 0;\n"
                                     "  i = helper();\n"
                                     "  return i;\n"
                                     "}\n");
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table;
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("an assignment RHS calling a fuel-less callee must fail closed");
    }
}

void check_unary_call_without_fuel()
{
    auto typed =
        parse_and_typecheck("fn helper() -> Int { return 1; }\n"
                            "fn main() -> Int { return -helper(); }\n");
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table;
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a unary operand calling a fuel-less callee must fail closed");
    }
}

void check_binary_lhs_call_without_fuel()
{
    auto typed =
        parse_and_typecheck("fn helper() -> Int { return 1; }\n"
                            "fn main() -> Int { return helper() + 1; }\n");
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table;
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a binary LHS calling a fuel-less callee must fail closed");
    }
}

void check_binary_rhs_call_without_fuel()
{
    auto typed =
        parse_and_typecheck("fn helper() -> Int { return 1; }\n"
                            "fn main() -> Int { return 1 + helper(); }\n");
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table;
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a binary RHS calling a fuel-less callee must fail closed");
    }
}

void run_cost_model_case_group_1()
{
    check_later_match_arm_cost();
    check_match_bound_against_vm_profile();
    check_later_payload_arm_cost();
    check_payload_fuel_bound_acceptance();
    check_payload_bound_against_vm_profile();
    check_missing_callee_fuel_fails_closed();
    check_match_scrutinee_fuel_fails_closed();
    check_match_arm_fuel_fails_closed();
    check_null_body_arm_is_skipped();
    check_direct_call_name_forms();
    check_if_cond_call_without_fuel();
    check_then_block_call_without_fuel();
    check_else_block_call_without_fuel();
    check_let_init_call_without_fuel();
    check_assign_rhs_call_without_fuel();
    check_unary_call_without_fuel();
    check_binary_lhs_call_without_fuel();
    check_binary_rhs_call_without_fuel();
}
