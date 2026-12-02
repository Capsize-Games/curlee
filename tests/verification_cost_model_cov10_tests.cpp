// SPDX-License-Identifier: Apache-2.0
//
// Rank-17 coverage for src/verification/cost_model_helpers.h:
// recursive_call_in_fuel_graph on a two-function cycle that closes
// back on the root (active.size() > 1), plus a non-cyclic control.
#include <curlee/diag/diagnostic.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include <curlee/verification/cost_model.h>
#include "../src/verification/cost_model_helpers.h"
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

namespace
{

[[noreturn]] void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

curlee::parser::Program parse_typed(std::string source)
{
    // AST string_views alias the source text; own every fixture source
    // in process-lifetime (static) storage so the views stay valid for
    // the whole test run without leaking per LeakSanitizer.
    static std::vector<std::unique_ptr<std::string>> owned_sources;
    auto fixture = std::make_unique<std::string>(std::move(source));
    const std::string& src = *fixture;
    owned_sources.push_back(std::move(fixture));
    const auto lexed = curlee::lexer::lex(src);
    if (!std::holds_alternative<std::vector<curlee::lexer::Token>>(
            lexed))
    {
        fail("fixture did not lex");
    }
    const auto& tokens =
        std::get<std::vector<curlee::lexer::Token>>(lexed);
    auto parsed = curlee::parser::parse(tokens);
    if (!std::holds_alternative<curlee::parser::Program>(parsed))
    {
        fail("fixture did not parse");
    }
    auto program = std::get<curlee::parser::Program>(std::move(parsed));
    auto typed = curlee::types::type_check(program);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            typed))
    {
        fail("fixture did not type-check");
    }
    return program;
}

using FuelTable = std::unordered_map<
    std::string_view, curlee::verification::CostModel::FuelEntry>;

FuelTable fuel_table_for(const curlee::parser::Program& program)
{
    FuelTable table;
    for (const auto& fn : program.functions)
    {
        if (fn.fuel_bound.has_value())
        {
            table.emplace(fn.name,
                          curlee::verification::CostModel::FuelEntry{
                              &*fn.fuel_bound, &fn});
        }
    }
    return table;
}

const curlee::parser::Function& find_fn(
    const curlee::parser::Program& program, std::string_view name)
{
    for (const auto& fn : program.functions)
    {
        if (fn.name == name)
        {
            return fn;
        }
    }
    fail("fixture function not found");
}

void check_two_function_cycle_closes_on_root()
{
    auto program = parse_typed(
        "fn a(n: Int) -> Int [ fuel n; ] { return b(n); }\n"
        "fn b(n: Int) -> Int [ fuel n; ] { return a(n); }\n"
        "fn main() -> Int { return a(1); }\n");
    const auto table = fuel_table_for(program);
    const auto cycle = curlee::verification::cost_model_detail::
        recursive_call_in_fuel_graph(find_fn(program, "a"), table);
    if (!cycle.has_value())
    {
        fail("expected a recursive-cycle diagnostic for a <-> b");
    }
    if (cycle->message.find("recursive call") == std::string::npos)
    {
        fail("unexpected cycle diagnostic: " + cycle->message);
    }
}

void check_acyclic_chain_has_no_cycle()
{
    auto program = parse_typed(
        "fn leaf(n: Int) -> Int [ fuel n; ] { return n; }\n"
        "fn main() -> Int { return leaf(1); }\n");
    const auto table = fuel_table_for(program);
    const auto cycle = curlee::verification::cost_model_detail::
        recursive_call_in_fuel_graph(find_fn(program, "main"), table);
    if (cycle.has_value())
    {
        fail("acyclic fixture reported a cycle: " + cycle->message);
    }
}

} // namespace

int main()
{
    check_two_function_cycle_closes_on_root();
    check_acyclic_chain_has_no_cycle();
    std::cout << "verification_cost_model_cov10_tests: all passed\n";
    return 0;
}
