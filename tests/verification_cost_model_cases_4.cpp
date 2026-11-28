// SPDX-License-Identifier: Apache-2.0
#include "verification_cost_model_test_support.h"

using namespace cost_model_test;

void check_runtime_write_value_call_without_fuel()
{
    auto typed = parse_and_typecheck("fn helper() -> Int { return 1; }\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a runtime write value calling a fuel-less callee must fail "
             "closed");
    }
}

void check_nested_call_arg_without_fuel()
{
    auto typed = parse_and_typecheck(
        "fn h(x: Int) -> Int [ fuel x + 1; ] { return x; }\n"
        "fn u() -> Int { return 1; }\n"
        "fn main() -> Int { return h(u()); }\n");
    const auto& callee = typed.program.functions.front();
    const curlee::verification::CostModel::FuelEntry entry{&*callee.fuel_bound,
                                                           &callee};
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        fuel_table{{"h", entry}};
    z3::context context;
    curlee::verification::LoweringContext lowering(context);
    curlee::verification::CostModel model(context);
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "no fuel cost computable"))
    {
        fail("a nested call to a fuel-less callee must fail closed");
    }
}

void check_unary_success_cost()
{
    auto typed = parse_and_typecheck("fn main() -> Int {\n"
                                     "  let i: Int = 5;\n"
                                     "  return -i;\n"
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
        fail("a unary negation should have a bounded static cost");
    }
    // Let (1 + init leaf 1) + return (1) + negation (1) + name leaf (1).
    int value = 0;
    if (!std::get<z3::expr>(cost).simplify().is_numeral_i(value) || value != 5)
    {
        fail("a unary negation should cost exactly 5");
    }
}

void check_shadow_in_bare_block()
{
    auto typed = parse_and_typecheck("fn main() -> Int {\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "shadowed"))
    {
        fail("a decreases name shadowed in a bare block must fail closed");
    }
}

void check_shadow_in_ghost_let()
{
    auto typed = parse_and_typecheck("fn main() -> Int {\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "shadowed"))
    {
        fail("a decreases name shadowed in if branches must fail closed");
    }
}

void check_shadow_in_nested_while()
{
    auto typed = parse_and_typecheck("fn main() -> Int {\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "shadowed"))
    {
        fail("a decreases name shadowed in a nested loop must fail closed");
    }
}

void check_shadow_in_match_arm()
{
    auto typed = parse_and_typecheck("enum Mode { A; B; }\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "shadowed"))
    {
        fail("a decreases name shadowed in a match arm must fail closed");
    }
}

void check_shadow_in_unsafe_block()
{
    auto typed = parse_and_typecheck("fn main() -> Int {\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "shadowed"))
    {
        fail("a decreases name shadowed in an unsafe block must fail closed");
    }
}

void check_shadow_grouped_variant()
{
    auto typed = parse_and_typecheck("fn main() -> Int {\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "shadowed"))
    {
        fail("a grouped variant over a shadowed name must fail closed");
    }
}

void check_shadow_unary_variant()
{
    auto typed = parse_and_typecheck("fn main() -> Int {\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "shadowed"))
    {
        fail("a unary variant over a shadowed name must fail closed");
    }
}

void check_shadow_called_variant()
{
    auto typed =
        parse_and_typecheck("ghost fn idn(x: Int) -> Int { return x; }\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "shadowed"))
    {
        fail("a called variant over a shadowed name must fail closed");
    }
}

void check_shadow_indexed_variant()
{
    auto typed = parse_and_typecheck("fn main() -> Int {\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "shadowed"))
    {
        fail("an indexed variant over a shadowed name must fail closed");
    }
}

void check_shadow_member_variant()
{
    auto typed = parse_and_typecheck("struct Pair { a: Int; }\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "shadowed"))
    {
        fail("a member variant over a shadowed name must fail closed");
    }
}

void check_shadow_in_doubly_nested_block()
{
    auto typed = parse_and_typecheck("fn main() -> Int {\n"
                                     "  let i: Int = 0;\n"
                                     "  let n: Int = 10;\n"
                                     "  while (i < n)\n"
                                     "    [ decreases n - i; ]\n"
                                     "  {\n"
                                     "    { { let n: Int = 2; } }\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "shadowed"))
    {
        fail("a decreases name shadowed in a doubly nested block must "
             "fail closed");
    }
}

void check_shadow_nested_binary_variant()
{
    auto typed = parse_and_typecheck("fn main() -> Int {\n"
                                     "  let i: Int = 0;\n"
                                     "  let n: Int = 10;\n"
                                     "  while (i < n)\n"
                                     "    [ decreases ((n - i) + 0); ]\n"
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
    const auto cost = model.cost_function(typed.program.functions.back(),
                                          lowering, fuel_table);
    if (!cost_is_diagnostic(cost, "shadowed"))
    {
        fail("a nested binary variant over a shadowed name must fail "
             "closed");
    }
}

void run_cost_model_case_group_4()
{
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
    check_shadow_in_doubly_nested_block();
    check_shadow_nested_binary_variant();
}
