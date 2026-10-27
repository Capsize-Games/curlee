// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "verification_cost_model_test_support.h"

using namespace cost_model_test;

void check_member_base_call_without_fuel()
{
    auto typed =
        parse_and_typecheck("struct Pair { a: Int; }\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a member base calling a fuel-less callee must fail closed");
    }
}

void check_struct_literal_cost()
{
    auto typed = parse_and_typecheck("struct Pair { a: Int; b: Int; }\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!std::holds_alternative<z3::expr>(cost))
    {
        fail("a struct literal should have a bounded static cost");
    }
}

void check_index_cost_is_leaf()
{
    auto typed = parse_and_typecheck("fn main() -> Int {\n"
                                     "  let a: [Int; 2] = [1, 2];\n"
                                     "  return a[0];\n"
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
        fail("an index read should have a bounded static cost");
    }
}

void check_port_read_cost()
{
    auto typed = parse_and_typecheck("fn main(pm: cap phys.mem) -> U16 {\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!std::holds_alternative<z3::expr>(cost))
    {
        fail("a constant port read should have a bounded static cost");
    }
    int value = 0;
    if (!std::get<z3::expr>(cost).simplify().is_numeral_i(value) || value != 3)
    {
        fail(
            "a constant port read should cost exactly 3 (return + port + in)");
    }
}

void check_port_write_cost()
{
    auto typed = parse_and_typecheck("fn main(pm: cap phys.mem) -> Int {\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!std::holds_alternative<z3::expr>(cost))
    {
        fail("phys read/write should have a bounded static cost");
    }
}

void check_runtime_phys_cost()
{
    auto typed = parse_and_typecheck("fn main(pm: cap phys.mem) -> Int {\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!std::holds_alternative<z3::expr>(cost))
    {
        fail("runtime phys read/write should have a bounded static cost");
    }
}

void check_self_call_fails_closed()
{
    auto typed = parse_and_typecheck("fn main() -> Int { return main(); }\n");
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table;
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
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
    const auto cost = model.cost_function(typed.program.functions.front(),
                                          lowering, fuel_table);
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

void check_boundless_callee_entry()
{
    auto typed = parse_and_typecheck("fn h(x: Int) -> Int { return x; }\n"
                                     "fn main() -> Int { return h(1); }\n");
    const auto& callee = typed.program.functions.front();
    const curlee::verification::CostModel::FuelEntry entry{nullptr, &callee};
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table{{"h", entry}};
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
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
    const curlee::verification::CostModel::FuelEntry entry{&*callee.fuel_bound,
                                                           &callee};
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
    const curlee::verification::CostModel::FuelEntry entry{&*callee.fuel_bound,
                                                           &callee};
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
    const curlee::verification::CostModel::FuelEntry entry{&*callee.fuel_bound,
                                                           &callee};
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table{{"h", entry}};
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
    const curlee::verification::CostModel::FuelEntry entry{&*callee.fuel_bound,
                                                           &callee};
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
    const curlee::verification::CostModel::FuelEntry entry{&*callee.fuel_bound,
                                                           nullptr};
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table{{"h", entry}};
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(cost))
    {
        fail("a bound over names with no declaration must fail closed");
    }
}

void check_while_variant_needs_bindings()
{
    auto typed = parse_and_typecheck(
        while_decreases_program("i < n", "    i = i + 1;\n"));
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table;
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(cost))
    {
        fail("a variant over unbound names must fail closed");
    }
}

void run_cost_model_case_group_2()
{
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
}
