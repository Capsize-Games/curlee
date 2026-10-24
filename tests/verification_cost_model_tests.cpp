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

void bind_top_level_int_lets(const curlee::parser::Function& fn,
                             curlee::verification::LoweringContext& lowering,
                             z3::context& context)
{
    for (const auto& stmt : fn.body.stmts)
    {
        if (const auto* let = std::get_if<curlee::parser::LetStmt>(&stmt.node))
        {
            lowering.int_vars.emplace(let->name,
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

void check_if_cond_call_without_fuel()
{
    auto typed = parse_and_typecheck(
        "fn helper() -> Bool { return true; }\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                          fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("an if condition calling a fuel-less callee must fail closed");
    }
}

void check_then_block_call_without_fuel()
{
    auto typed = parse_and_typecheck(
        "fn helper() -> Int { return 1; }\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                          fuel_table);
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
    const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                          fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("an else-block calling a fuel-less callee must fail closed");
    }
}

void check_let_init_call_without_fuel()
{
    auto typed = parse_and_typecheck(
        "fn helper() -> Int { return 1; }\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                          fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a let initializer calling a fuel-less callee must fail closed");
    }
}

void check_assign_rhs_call_without_fuel()
{
    auto typed = parse_and_typecheck(
        "fn helper() -> Int { return 1; }\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                          fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("an assignment RHS calling a fuel-less callee must fail closed");
    }
}

void check_unary_call_without_fuel()
{
    auto typed = parse_and_typecheck(
        "fn helper() -> Int { return 1; }\n"
        "fn main() -> Int { return -helper(); }\n");
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table;
    const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                          fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a unary operand calling a fuel-less callee must fail closed");
    }
}

void check_binary_lhs_call_without_fuel()
{
    auto typed = parse_and_typecheck(
        "fn helper() -> Int { return 1; }\n"
        "fn main() -> Int { return helper() + 1; }\n");
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table;
    const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                          fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a binary LHS calling a fuel-less callee must fail closed");
    }
}

void check_binary_rhs_call_without_fuel()
{
    auto typed = parse_and_typecheck(
        "fn helper() -> Int { return 1; }\n"
        "fn main() -> Int { return 1 + helper(); }\n");
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table;
    const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                          fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a binary RHS calling a fuel-less callee must fail closed");
    }
}

void check_member_base_call_without_fuel()
{
    auto typed = parse_and_typecheck(
        "struct Pair { a: Int; }\n"
        "fn mk() -> Pair { return Pair { a: 1 }; }\n"
        "fn main() -> Int {\n"
        "  let v: Int = mk().a;\n"
        "  return v;\n"
        "}\n");
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table;
    const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                          fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a member base calling a fuel-less callee must fail closed");
    }
}

void check_struct_literal_cost()
{
    auto typed = parse_and_typecheck(
        "struct Pair { a: Int; b: Int; }\n"
        "fn main() -> Int {\n"
        "  let p: Pair = Pair { a: 1, b: 2 };\n"
        "  return p.a;\n"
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
        fail("a struct literal should have a bounded static cost");
    }
}

void check_index_cost_is_leaf()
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
}

void check_port_read_cost()
{
    auto typed = parse_and_typecheck(
        "fn main(pm: cap phys.mem) -> U16 {\n"
        "  unsafe {\n"
        "    return port_inw(0x3FD);\n"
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
        fail("a constant port read should have a bounded static cost");
    }
    int value = 0;
    if (!std::get<z3::expr>(cost).simplify().is_numeral_i(value) || value != 3)
    {
        fail("a constant port read should cost exactly 3 (return + port + in)");
    }
}

void check_port_write_cost()
{
    auto typed = parse_and_typecheck(
        "fn main(pm: cap phys.mem) -> Int {\n"
        "  unsafe {\n"
        "    port_outb(0x3FD, 0);\n"
        "  }\n"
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
        fail("a constant port write should have a bounded static cost");
    }
}

void check_phys_read_write_cost()
{
    auto typed = parse_and_typecheck(
        "fn main(pm: cap phys.mem) -> Unit [ ensures true; ] {\n"
        "  unsafe {\n"
        "    let fb: Phys<U32> = phys<U32>(0xFD00_0000);\n"
        "    fb.write(0xFF8800);\n"
        "    let v: U32 = fb.read();\n"
        "  }\n"
        "  return;\n"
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
        fail("phys read/write should have a bounded static cost");
    }
}

void check_runtime_phys_cost()
{
    auto typed = parse_and_typecheck(
        "fn main(pm: cap phys.mem) -> Int {\n"
        "  unsafe {\n"
        "    let addr: Int = 4096;\n"
        "    let v: U8 = phys_read_u8(addr);\n"
        "    phys_write_u8(addr, v);\n"
        "  }\n"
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
        fail("runtime phys read/write should have a bounded static cost");
    }
}

void check_self_call_fails_closed()
{
    auto typed = parse_and_typecheck(
        "fn main() -> Int { return main(); }\n");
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

void check_extern_cost_is_zero()
{
    auto typed = parse_and_typecheck("extern fn halt() -> Int;\n");
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table;
    const auto cost = model.cost_function(typed.program.functions.front(), lowering,
                                          fuel_table);
    if (!std::holds_alternative<z3::expr>(cost))
    {
        fail("an extern body should cost zero, not a diagnostic");
    }
    int value = -1;
    if (!std::get<z3::expr>(cost).simplify().is_numeral_i(value) || value != 0)
    {
        fail("an extern body should cost exactly zero");
    }
}

curlee::parser::Function make_direct_call_function(std::vector<curlee::parser::Expr> args)
{
    curlee::parser::CallExpr call_node;
    call_node.callee = std::make_unique<curlee::parser::Expr>();
    call_node.callee->node = curlee::parser::NameExpr{.name = "h"};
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

void check_boundless_callee_entry()
{
    auto typed = parse_and_typecheck(
        "fn h(x: Int) -> Int { return x; }\n"
        "fn main() -> Int { return h(1); }\n");
    const auto& callee = typed.program.functions.front();
    const curlee::verification::CostModel::FuelEntry entry{nullptr, &callee};
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table{{"h", entry}};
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

void check_arg_count_mismatch()
{
    auto typed = parse_and_typecheck(
        "fn h(x: Int) -> Int [ fuel x + 1; ] { return x; }\n");
    const auto& callee = typed.program.functions.front();
    if (!callee.fuel_bound.has_value())
    {
        fail("fuel fixture did not parse a fuel bound");
    }
    const curlee::verification::CostModel::FuelEntry entry{&*callee.fuel_bound, &callee};
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table{{"h", entry}};
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const auto caller = make_direct_call_function({});
    const auto cost = model.cost_function(caller, lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "argument count mismatch"))
    {
        fail("calling with the wrong argument count must fail closed");
    }
}

void check_call_without_lower_fn()
{
    auto typed = parse_and_typecheck(
        "fn h(x: Int) -> Int [ fuel x + 1; ] { return x; }\n");
    const auto& callee = typed.program.functions.front();
    const curlee::verification::CostModel::FuelEntry entry{&*callee.fuel_bound, &callee};
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table{{"h", entry}};
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    curlee::parser::Expr arg;
    arg.node = curlee::parser::IntExpr{.lexeme = "5"};
    std::vector<curlee::parser::Expr> args;
    args.push_back(std::move(arg));
    const auto caller = make_direct_call_function(std::move(args));
    const auto cost = model.cost_function(caller, lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "cannot evaluate argument"))
    {
        fail("a call without an argument-lowering function must fail closed");
    }
}

void check_call_lower_arg_fails()
{
    auto typed = parse_and_typecheck(
        "fn h(x: Int) -> Int [ fuel x + 1; ] { return x; }\n");
    const auto& callee = typed.program.functions.front();
    const curlee::verification::CostModel::FuelEntry entry{&*callee.fuel_bound, &callee};
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table{{"h", entry}};
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(
        context,
        [](const curlee::parser::Expr&, const curlee::verification::LoweringContext&)
            -> std::optional<z3::expr> { return std::nullopt; });
    curlee::parser::Expr arg;
    arg.node = curlee::parser::IntExpr{.lexeme = "5"};
    std::vector<curlee::parser::Expr> args;
    args.push_back(std::move(arg));
    const auto caller = make_direct_call_function(std::move(args));
    const auto cost = model.cost_function(caller, lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "cannot lower call argument"))
    {
        fail("an unlowerable call argument must fail closed");
    }
}

void check_call_with_bound_substitution()
{
    auto typed = parse_and_typecheck(
        "fn h(x: Int) -> Int [ fuel x + 1; ] { return x; }\n");
    const auto& callee = typed.program.functions.front();
    const curlee::verification::CostModel::FuelEntry entry{&*callee.fuel_bound, &callee};
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table{{"h", entry}};
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(
        context,
        [&context](const curlee::parser::Expr&,
                   const curlee::verification::LoweringContext&)
            -> std::optional<z3::expr> { return context.int_val(5); });
    curlee::parser::Expr arg;
    arg.node = curlee::parser::IntExpr{.lexeme = "5"};
    std::vector<curlee::parser::Expr> args;
    args.push_back(std::move(arg));
    const auto caller = make_direct_call_function(std::move(args));
    const auto cost = model.cost_function(caller, lowering, fuel_table);
    if (!std::holds_alternative<z3::expr>(cost))
    {
        fail("a call with a lowerable bound should have a bounded cost");
    }
    // Call (1) + argument leaf (1) + substituted bound (5 + 1).
    int value = 0;
    if (!std::get<z3::expr>(cost).simplify().is_numeral_i(value) || value != 8)
    {
        fail("a substituted fuel bound should cost exactly 8");
    }
}

void check_call_bound_without_decl()
{
    auto typed = parse_and_typecheck(
        "fn h(x: Int) -> Int [ fuel x + 1; ] { return x; }\n"
        "fn main() -> Int { return h(1); }\n");
    const auto& callee = typed.program.functions.front();
    const curlee::verification::CostModel::FuelEntry entry{&*callee.fuel_bound, nullptr};
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table{{"h", entry}};
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                          fuel_table);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(cost))
    {
        fail("a bound over names with no declaration must fail closed");
    }
}

std::string while_decreases_program(const std::string& cond, const std::string& body)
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

void check_while_variant_needs_bindings()
{
    auto typed = parse_and_typecheck(while_decreases_program("i < n", "    i = i + 1;\n"));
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
        fail("a variant over unbound names must fail closed");
    }
}

void check_while_cond_call_without_fuel()
{
    auto typed =
        parse_and_typecheck(while_decreases_program("helper()", "    i = i + 1;\n"));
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
        fail("a loop condition calling a fuel-less callee must fail closed");
    }
}

void check_while_body_call_without_fuel()
{
    auto typed = parse_and_typecheck(
        "fn helper() -> Int { return 1; }\n"
        "fn main() -> Int {\n"
        "  let i: Int = 0;\n"
        "  let n: Int = 10;\n"
        "  while (i < n)\n"
        "    [ decreases n - i; ]\n"
        "  {\n"
        "    return helper();\n"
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

void check_while_symbolic_cost()
{
    auto typed = parse_and_typecheck(while_decreases_program("i < n", "    i = i + 1;\n"));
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
        fail("a decreases-annotated loop should have a symbolic cost");
    }
}

void check_while_loop_entry_ctx_fallback()
{
    auto typed = parse_and_typecheck(while_decreases_program("i < n", "    i = i + 1;\n"));
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    bind_top_level_int_lets(typed.program.functions.back(), lowering, context);
    curlee::verification::CostModel model(context);
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table;
    const curlee::verification::LoopEntryCtxMap empty_entry_ctxs;
    const auto cost =
        model.cost_function(typed.program.functions.back(), lowering, fuel_table,
                            &empty_entry_ctxs);
    if (!std::holds_alternative<z3::expr>(cost))
    {
        fail("a loop missing from the entry map should fall back to the passed ctx");
    }
}

void check_bare_block_cost()
{
    auto typed = parse_and_typecheck(
        "fn main() -> Int {\n"
        "  { let x: Int = 1; }\n"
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
        fail("a bare block statement should have a bounded static cost");
    }
}

void check_null_block_stmt_cost_is_zero()
{
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table;
    curlee::parser::Stmt stmt;
    stmt.node = curlee::parser::BlockStmt{nullptr};
    curlee::parser::Function fn;
    fn.name = "main";
    fn.body.stmts.push_back(std::move(stmt));
    const auto cost = model.cost_function(fn, lowering, fuel_table);
    if (!std::holds_alternative<z3::expr>(cost))
    {
        fail("a null block statement should cost zero, not a diagnostic");
    }
    int value = -1;
    if (!std::get<z3::expr>(cost).simplify().is_numeral_i(value) || value != 0)
    {
        fail("a null block statement should cost exactly zero");
    }
}

void check_ghost_let_cost_is_zero()
{
    auto typed = parse_and_typecheck(
        "fn main() -> Int {\n"
        "  ghost let g = 1;\n"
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
        fail("a ghost let should have a bounded static cost");
    }
}

void check_struct_field_call_without_fuel()
{
    auto typed = parse_and_typecheck(
        "struct Pair { a: Int; }\n"
        "fn helper() -> Int { return 1; }\n"
        "fn main() -> Int {\n"
        "  let p: Pair = Pair { a: helper() };\n"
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
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a struct field calling a fuel-less callee must fail closed");
    }
}

void check_phys_base_call_without_fuel()
{
    auto typed = parse_and_typecheck(
        "fn mk() -> Phys<U32> { return phys<U32>(0x1000); }\n"
        "fn main(pm: cap phys.mem) -> U32 {\n"
        "  unsafe {\n"
        "    return mk().read();\n"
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
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a phys base calling a fuel-less callee must fail closed");
    }
}

void check_phys_write_base_call_without_fuel()
{
    auto typed = parse_and_typecheck(
        "fn mk() -> Phys<U32> { return phys<U32>(0x1000); }\n"
        "fn main(pm: cap phys.mem) -> Unit [ ensures true; ] {\n"
        "  unsafe {\n"
        "    mk().write(0);\n"
        "  }\n"
        "  return;\n"
        "}\n");
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table;
    const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                          fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a phys write base calling a fuel-less callee must fail closed");
    }
}

void check_phys_write_value_call_without_fuel()
{
    auto typed = parse_and_typecheck(
        "fn helper() -> Int { return 1; }\n"
        "fn main(pm: cap phys.mem) -> Unit [ ensures true; ] {\n"
        "  unsafe {\n"
        "    let fb: Phys<U32> = phys<U32>(0xFD00_0000);\n"
        "    fb.write(helper());\n"
        "  }\n"
        "  return;\n"
        "}\n");
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table;
    const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                          fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a phys write value calling a fuel-less callee must fail closed");
    }
}

void check_port_arg_call_without_fuel()
{
    auto typed = parse_and_typecheck(
        "fn helper() -> Int { return 1; }\n"
        "fn main(pm: cap phys.mem) -> U16 {\n"
        "  unsafe {\n"
        "    return port_inw(helper());\n"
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
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a port address calling a fuel-less callee must fail closed");
    }
}

void check_port_out_value_call_without_fuel()
{
    auto typed = parse_and_typecheck(
        "fn helper() -> Int { return 1; }\n"
        "fn main(pm: cap phys.mem) -> Int {\n"
        "  unsafe {\n"
        "    port_outb(0x3FD, helper());\n"
        "  }\n"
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
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a port write value calling a fuel-less callee must fail closed");
    }
}

void check_runtime_read_addr_call_without_fuel()
{
    auto typed = parse_and_typecheck(
        "fn helper() -> Int { return 1; }\n"
        "fn main(pm: cap phys.mem) -> Int {\n"
        "  unsafe {\n"
        "    let v: U8 = phys_read_u8(helper());\n"
        "    return 0;\n"
        "  }\n"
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
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a runtime read address calling a fuel-less callee must fail closed");
    }
}

void check_runtime_write_addr_call_without_fuel()
{
    auto typed = parse_and_typecheck(
        "fn helper() -> Int { return 1; }\n"
        "fn main(pm: cap phys.mem) -> Int {\n"
        "  unsafe {\n"
        "    phys_write_u8(helper(), 0);\n"
        "  }\n"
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
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a runtime write address calling a fuel-less callee must fail closed");
    }
}

void check_runtime_write_value_call_without_fuel()
{
    auto typed = parse_and_typecheck(
        "fn helper() -> Int { return 1; }\n"
        "fn main(pm: cap phys.mem) -> Int {\n"
        "  unsafe {\n"
        "    phys_write_u8(4096, helper());\n"
        "  }\n"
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
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a runtime write value calling a fuel-less callee must fail closed");
    }
}

void check_nested_call_arg_without_fuel()
{
    auto typed = parse_and_typecheck(
        "fn h(x: Int) -> Int [ fuel x + 1; ] { return x; }\n"
        "fn u() -> Int { return 1; }\n"
        "fn main() -> Int { return h(u()); }\n");
    const auto& callee = typed.program.functions.front();
    const curlee::verification::CostModel::FuelEntry entry{&*callee.fuel_bound, &callee};
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table{{"h", entry}};
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const auto cost = model.cost_function(typed.program.functions.back(), lowering,
                                          fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a nested call to a fuel-less callee must fail closed");
    }
}

void check_unary_success_cost()
{
    auto typed = parse_and_typecheck(
        "fn main() -> Int {\n"
        "  let i: Int = 5;\n"
        "  return -i;\n"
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
        fail("a unary negation should have a bounded static cost");
    }
    // Let (1 + init leaf 1) + return (1) + negation (1) + name leaf (1).
    int value = 0;
    if (!std::get<z3::expr>(cost).simplify().is_numeral_i(value) || value != 5)
    {
        fail("a unary negation should cost exactly 5");
    }
}

// A loop body that shadows the `decreases` name inside a bare block is
// rejected before the variant is lowered.
void check_shadow_in_bare_block()
{
    auto typed = parse_and_typecheck(
        "fn main() -> Int {\n"
        "  let i: Int = 0;\n"
        "  let n: Int = 10;\n"
        "  while (i < n)\n"
        "    [ decreases n - i; ]\n"
        "  {\n"
        "    { let n: Int = 2; }\n"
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
        fail("a decreases name shadowed in a bare block must fail closed");
    }
}

void check_shadow_in_ghost_let()
{
    auto typed = parse_and_typecheck(
        "fn main() -> Int {\n"
        "  let i: Int = 0;\n"
        "  let n: Int = 10;\n"
        "  while (i < n)\n"
        "    [ decreases n - i; ]\n"
        "  {\n"
        "    ghost let n = 1;\n"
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
        fail("a decreases name shadowed by a ghost let must fail closed");
    }
}

void check_shadow_in_if_branches()
{
    auto typed = parse_and_typecheck(
        "fn main() -> Int {\n"
        "  let i: Int = 0;\n"
        "  let n: Int = 10;\n"
        "  while (i < n)\n"
        "    [ decreases n - i; ]\n"
        "  {\n"
        "    if (i < n) { let n: Int = 2; } else { let n: Int = 3; }\n"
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
        fail("a decreases name shadowed in if branches must fail closed");
    }
}

void check_shadow_in_nested_while()
{
    auto typed = parse_and_typecheck(
        "fn main() -> Int {\n"
        "  let i: Int = 0;\n"
        "  let n: Int = 10;\n"
        "  while (i < n)\n"
        "    [ decreases n - i; ]\n"
        "  {\n"
        "    while (i < n)\n"
        "      [ decreases n - i; ]\n"
        "    {\n"
        "      let n: Int = 2;\n"
        "      i = i + 1;\n"
        "    }\n"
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
        fail("a decreases name shadowed in a nested loop must fail closed");
    }
}

void check_shadow_in_match_arm()
{
    auto typed = parse_and_typecheck(
        "enum Mode { A; B; }\n"
        "fn main() -> Int {\n"
        "  let i: Int = 0;\n"
        "  let n: Int = 10;\n"
        "  while (i < n)\n"
        "    [ decreases n - i; ]\n"
        "  {\n"
        "    let m: Mode = Mode::A;\n"
        "    match (m) {\n"
        "      Mode::A => { let n: Int = 2; }\n"
        "      Mode::B => { i = i + 1; }\n"
        "    }\n"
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
        fail("a decreases name shadowed in a match arm must fail closed");
    }
}

void check_shadow_in_unsafe_block()
{
    auto typed = parse_and_typecheck(
        "fn main() -> Int {\n"
        "  let i: Int = 0;\n"
        "  let n: Int = 10;\n"
        "  while (i < n)\n"
        "    [ decreases n - i; ]\n"
        "  {\n"
        "    unsafe {\n"
        "      let n: Int = 2;\n"
        "    }\n"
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
        fail("a decreases name shadowed in an unsafe block must fail closed");
    }
}

void check_shadow_grouped_variant()
{
    auto typed = parse_and_typecheck(
        "fn main() -> Int {\n"
        "  let i: Int = 0;\n"
        "  let n: Int = 10;\n"
        "  while (i < n)\n"
        "    [ decreases (n - i); ]\n"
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
        fail("a grouped variant over a shadowed name must fail closed");
    }
}

void check_shadow_unary_variant()
{
    auto typed = parse_and_typecheck(
        "fn main() -> Int {\n"
        "  let i: Int = 0;\n"
        "  let n: Int = 10;\n"
        "  while (i < n)\n"
        "    [ decreases -(n - i); ]\n"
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
        fail("a unary variant over a shadowed name must fail closed");
    }
}

void check_shadow_called_variant()
{
    auto typed = parse_and_typecheck(
        "ghost fn idn(x: Int) -> Int { return x; }\n"
        "fn main() -> Int {\n"
        "  let i: Int = 0;\n"
        "  let n: Int = 10;\n"
        "  while (i < n)\n"
        "    [ decreases idn(n); ]\n"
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
        fail("a called variant over a shadowed name must fail closed");
    }
}

void check_shadow_indexed_variant()
{
    auto typed = parse_and_typecheck(
        "fn main() -> Int {\n"
        "  let i: Int = 0;\n"
        "  let n: Int = 1;\n"
        "  let a: [Int; 4] = [1, 2, 3, 4];\n"
        "  while (i < n)\n"
        "    [ decreases a[n]; ]\n"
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
        fail("an indexed variant over a shadowed name must fail closed");
    }
}

void check_shadow_member_variant()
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
        "    let p: Pair = Pair { a: 1 };\n"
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
        fail("a member variant over a shadowed name must fail closed");
    }
}

void check_break_cost_is_zero()
{
    auto typed = parse_and_typecheck(
        "fn main() -> Int {\n"
        "  let i: Int = 0;\n"
        "  let n: Int = 10;\n"
        "  while (i < n)\n"
        "    [ decreases n - i; ]\n"
        "  {\n"
        "    break;\n"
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
        fail("a loop body with only break should have a bounded cost");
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
    check_if_cond_call_without_fuel();
    check_then_block_call_without_fuel();
    check_else_block_call_without_fuel();
    check_let_init_call_without_fuel();
    check_assign_rhs_call_without_fuel();
    check_unary_call_without_fuel();
    check_binary_lhs_call_without_fuel();
    check_binary_rhs_call_without_fuel();
    check_member_base_call_without_fuel();
    check_struct_literal_cost();
    check_index_cost_is_leaf();
    check_port_read_cost();
    check_port_write_cost();
    check_phys_read_write_cost();
    check_runtime_phys_cost();
    check_self_call_fails_closed();
    check_extern_cost_is_zero();
    check_boundless_callee_entry();
    check_arg_count_mismatch();
    check_call_without_lower_fn();
    check_call_lower_arg_fails();
    check_call_with_bound_substitution();
    check_call_bound_without_decl();
    check_while_variant_needs_bindings();
    check_while_cond_call_without_fuel();
    check_while_body_call_without_fuel();
    check_while_symbolic_cost();
    check_while_loop_entry_ctx_fallback();
    check_break_cost_is_zero();
    check_bare_block_cost();
    check_null_block_stmt_cost_is_zero();
    check_ghost_let_cost_is_zero();
    check_struct_field_call_without_fuel();
    check_phys_base_call_without_fuel();
    check_phys_write_base_call_without_fuel();
    check_phys_write_value_call_without_fuel();
    check_port_arg_call_without_fuel();
    check_port_out_value_call_without_fuel();
    check_runtime_read_addr_call_without_fuel();
    check_runtime_write_addr_call_without_fuel();
    check_runtime_write_value_call_without_fuel();
    check_nested_call_arg_without_fuel();
    check_unary_success_cost();
    check_shadow_in_bare_block();
    check_shadow_in_ghost_let();
    check_shadow_in_if_branches();
    check_shadow_in_nested_while();
    check_shadow_in_match_arm();
    check_shadow_in_unsafe_block();
    check_shadow_grouped_variant();
    check_shadow_unary_variant();
    check_shadow_called_variant();
    check_shadow_indexed_variant();
    check_shadow_member_variant();
    return 0;
}
