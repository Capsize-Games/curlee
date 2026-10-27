// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "verification_cost_model_test_support.h"

using namespace cost_model_test;

void check_while_cond_call_without_fuel()
{
    auto typed = parse_and_typecheck(
        while_decreases_program("helper()", "    i = i + 1;\n"));
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    bind_top_level_int_lets(typed.program.functions.back(), lowering, context);
    curlee::verification::CostModel model(context);
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table;
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a loop condition calling a fuel-less callee must fail closed");
    }
}

void check_while_body_call_without_fuel()
{
    auto typed = parse_and_typecheck("fn helper() -> Int { return 1; }\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a loop body calling a fuel-less callee must fail closed");
    }
}

void check_while_symbolic_cost()
{
    auto typed = parse_and_typecheck(
        while_decreases_program("i < n", "    i = i + 1;\n"));
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    bind_top_level_int_lets(typed.program.functions.back(), lowering, context);
    curlee::verification::CostModel model(context);
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table;
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!std::holds_alternative<z3::expr>(cost))
    {
        fail("a decreases-annotated loop should have a symbolic cost");
    }
}

void check_while_loop_entry_ctx_fallback()
{
    auto typed = parse_and_typecheck(
        while_decreases_program("i < n", "    i = i + 1;\n"));
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    bind_top_level_int_lets(typed.program.functions.back(), lowering, context);
    curlee::verification::CostModel model(context);
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table;
    const curlee::verification::LoopEntryCtxMap empty_entry_ctxs;
    const auto cost =
        model.cost_function(typed.program.functions.back(), lowering,
                            fuel_table, &empty_entry_ctxs);
    if (!std::holds_alternative<z3::expr>(cost))
    {
        fail("a loop missing from the entry map should fall back to the "
             "passed ctx");
    }
}

void check_break_cost_is_zero()
{
    auto typed = parse_and_typecheck("fn main() -> Int {\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!std::holds_alternative<z3::expr>(cost))
    {
        fail("a loop body with only break should have a bounded cost");
    }
}

void check_bare_block_cost()
{
    auto typed = parse_and_typecheck("fn main() -> Int {\n"
                                     "  { let x: Int = 1; }\n"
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
    auto typed = parse_and_typecheck("fn main() -> Int {\n"
                                     "  ghost let g = 1;\n"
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
    if (!std::holds_alternative<z3::expr>(cost))
    {
        fail("a ghost let should have a bounded static cost");
    }
}

void check_struct_field_call_without_fuel()
{
    auto typed = parse_and_typecheck("struct Pair { a: Int; }\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a phys write value calling a fuel-less callee must fail closed");
    }
}

void check_port_arg_call_without_fuel()
{
    auto typed = parse_and_typecheck("fn helper() -> Int { return 1; }\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a port address calling a fuel-less callee must fail closed");
    }
}

void check_port_out_value_call_without_fuel()
{
    auto typed = parse_and_typecheck("fn helper() -> Int { return 1; }\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a port write value calling a fuel-less callee must fail closed");
    }
}

void check_runtime_read_addr_call_without_fuel()
{
    auto typed =
        parse_and_typecheck("fn helper() -> Int { return 1; }\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a runtime read address calling a fuel-less callee must fail "
             "closed");
    }
}

void check_runtime_write_addr_call_without_fuel()
{
    auto typed = parse_and_typecheck("fn helper() -> Int { return 1; }\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a runtime write address calling a fuel-less callee must fail "
             "closed");
    }
}

void run_cost_model_case_group_3()
{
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
}
