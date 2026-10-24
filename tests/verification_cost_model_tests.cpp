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

std::string match_program(int fuel)
{
    return "enum Mode { A; B; }\n"
           "fn main() -> Int [ fuel " + std::to_string(fuel) + "; ] {\n"
           "  let result: Int = 0;\n"
           "  let mode: Mode = Mode::B;\n"
           "  match (mode) {\n"
           "    Mode::A => { result = 1; }\n"
           "    Mode::B => { result = 2; }\n"
           "  }\n"
           "  return result;\n"
           "}\n";
}

std::string payload_match_program(int fuel)
{
    return "enum Box { Empty; Value(Int); }\n"
           "fn choose(box: Box) -> Int [ fuel " + std::to_string(fuel) +
           "; ] {\n"
           "  match (box) {\n"
           "    Box::Empty => { return 0; }\n"
           "    Box::Value(payload) => { return payload; }\n"
           "  }\n"
           "  return 0;\n"
           "}\n";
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

void check_later_match_arm_cost()
{
    auto underbound = parse_and_typecheck(match_program(16));
    const auto rejected = curlee::verification::verify(
        underbound.program, underbound.type_info);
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
    auto emitted = curlee::compiler::emit_bytecode(
        bounded.program, &bounded.type_info);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(emitted))
    {
        fail("verified match fuel program did not emit");
    }
    curlee::vm::VM vm;
    const auto execution = vm.run(
        std::get<curlee::vm::Chunk>(emitted), std::size_t{17});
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
    const auto cost = model.cost_function(
        typed.program.functions.front(), lowering, fuel_table);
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

void check_missing_callee_fuel_fails_closed()
{
    auto program = parse_and_typecheck(
        "fn helper() -> Int { return 1; }\n"
        "fn main() -> Int [ fuel 100; ] { return helper(); }\n");
    const auto result = curlee::verification::verify(
        program.program, program.type_info);
    if (std::holds_alternative<curlee::verification::Verified>(result) ||
        !has_message(std::get<std::vector<curlee::diag::Diagnostic>>(result),
                     "no fuel cost computable"))
    {
        fail("a fuel-annotated caller must reject a callee without fuel");
    }
}

void check_match_scrutinee_fuel_fails_closed()
{
    auto program = parse_and_typecheck(
        "enum Mode { A; B; }\n"
        "fn helper() -> Mode { return Mode::A; }\n"
        "fn main() -> Int [ fuel 100; ] {\n"
        "  match (helper()) {\n"
        "    Mode::A => { return 1; }\n"
        "    Mode::B => { return 2; }\n"
        "  }\n"
        "}\n");
    const auto result = curlee::verification::verify(
        program.program, program.type_info);
    if (std::holds_alternative<curlee::verification::Verified>(result) ||
        !has_message(std::get<std::vector<curlee::diag::Diagnostic>>(result),
                     "no fuel cost computable"))
    {
        fail("a match scrutinee calling a fuel-less callee must fail closed");
    }
}

void check_match_arm_fuel_fails_closed()
{
    auto program = parse_and_typecheck(
        "enum Mode { A; B; }\n"
        "fn helper() -> Int { return 1; }\n"
        "fn main() -> Int [ fuel 100; ] {\n"
        "  let mode: Mode = Mode::A;\n"
        "  match (mode) {\n"
        "    Mode::A => { return helper(); }\n"
        "    Mode::B => { return 2; }\n"
        "  }\n"
        "}\n");
    const auto result = curlee::verification::verify(
        program.program, program.type_info);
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

} // namespace

int main()
{
    check_later_match_arm_cost();
    check_match_bound_against_vm_profile();
    check_later_payload_arm_cost();
    check_missing_callee_fuel_fails_closed();
    check_match_scrutinee_fuel_fails_closed();
    check_match_arm_fuel_fails_closed();
    check_null_body_arm_is_skipped();
    check_direct_call_name_forms();
    return 0;
}
