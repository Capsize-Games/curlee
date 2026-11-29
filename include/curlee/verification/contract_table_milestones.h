// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <curlee/parser/ast.h>
#include <string>
#include <unordered_map>
#include <vector>

/**
 * @file contract_table.h
 * @brief Uniform contract index over local and imported functions
 * (issue #265 M6).
 *
 * Cross-module composition needs one lookup that treats an entry-program
 * function and an imported (or seam-declared) function identically: the
 * caller's precondition check and postcondition inheritance must not care
 * where the callee was defined. This header is that index. Entries are
 * non-owning views over a merged Program (the CLI merge already unifies
 * imported modules into one Program, dependency-ordered and cycle-checked),
 * keyed by flat name for entry functions and by qualified `path.method` name
 * for explicit `interface` seams.
 */

namespace curlee::verification
{

/** @brief The composable contract of one function-like declaration. */
struct MilestoneContractInterface
{
    // The declaration itself (signature + requires + ensures + fuel +
    // ghost snapshots). Non-owning: the merged Program outlives the table.
    const curlee::parser::Function* decl = nullptr;
    // Owning module key: "<entry>" for entry-program functions, the dotted
    // interface path (e.g. "vec.vec") for seam-declared methods.
    std::string module;
};

/** @brief Contract index: flat or qualified name -> interface. */
using MilestoneContractTable = std::unordered_map<std::string,
     MilestoneContractInterface>;

/** @brief Join dotted interface path segments ("vec.vec"). */
[[nodiscard]] inline std::string join_milestone_interface_path(
    const std::vector<std::string_view>& path)
{
    std::string out;
    for (std::size_t i = 0; i < path.size(); ++i)
    {
        out += std::string(path[i]);
        if (i + 1 < path.size())
        {
            out += ".";
        }
    }
    return out;
}

/**
 * @brief Build the uniform contract index for a merged program.
 *
 * Entry functions are keyed by flat name; every interface method is keyed
 * by its qualified `path.method` name AND its flat method name (the merge
 * guarantees flat uniqueness, so the flat key is unambiguous and lets
 * seam-declared callees resolve exactly like local ones).
 */
[[nodiscard]] inline MilestoneContractTable
build_milestone_contract_table(const curlee::parser::Program& program)
{
    MilestoneContractTable table;
    for (const auto& f : program.functions)
    {
        table.emplace(std::string(f.name),
                      MilestoneContractInterface{.decl = &f,
                           .module = "<entry>"});
    }
    for (const auto& iface : program.interfaces)
    {
        const std::string path = join_milestone_interface_path(iface.path);
        for (const auto& m : iface.entries)
        {
            const std::string qualified = path + "." + std::string(m.name);
            table.emplace(qualified,
                          MilestoneContractInterface{.decl = &m,
                               .module = path});
            if (!table.contains(std::string(m.name)))
            {
                table.emplace(std::string(m.name),
                              MilestoneContractInterface{.decl = &m,
                                   .module = path});
            }
        }
    }
    return table;
}

} // namespace curlee::verification
