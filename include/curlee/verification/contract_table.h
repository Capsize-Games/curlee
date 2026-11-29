// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <curlee/parser/ast.h>
#include <curlee/types/type.h>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/**
 * @file contract_table.h
 * @brief Callee contract interfaces keyed by (qualified) function name.
 *
 * The verifier reasons about calls through the callee's published contract
 * (signature plus `requires`/`ensures`/fuel/ghost snapshots) instead of
 * inlining bodies. This table owns those interfaces: the merged-program view
 * is keyed by unqualified name (today's lookup behavior, preserved exactly),
 * while `qualified_key`/`lookup_qualified` carry the fully-qualified
 * `"module.fn"` form the cross-module composition pass (issue #265) uses to
 * attribute an interface to the module that publishes it.
 *
 * The map is ordered so iteration — and therefore any diagnostic order
 * derived from it — is deterministic.
 */

namespace curlee::verification
{

/** @brief A `&[T; N]` / `&mut [T; N]` / `&[T]` parameter's array shape. */
struct ArrayRefInfo
{
    curlee::types::TypeKind elem_kind = curlee::types::TypeKind::Int;
    std::uint64_t len = 0;
    bool is_slice = false;
    bool is_mut = false;
    // The element struct's name, set only when elem_kind == Struct.
    std::string_view struct_name{};
};

/**
 * @brief A callee's published contract: signature plus contract clauses.
 *
 * `decl` points at the defining `Function` AST, which owns the requires,
 * ensures, ghost snapshots and fuel clauses; it must outlive the table (the
 * parsed `Program` always does). `params` holds one entry per parameter and
 * `param_array_info` the parallel per-parameter array shape, if any.
 */
struct ContractInterface
{
    const curlee::parser::Function* decl = nullptr;
    std::vector<curlee::types::TypeKind> params;
    std::vector<std::optional<ArrayRefInfo>> param_array_info;
    // Capability name per parameter position (issue #345 phase 3):
    // the declared authority when that position is a `cap`
    // parameter, empty otherwise. The proof model erases
    // capabilities to Unit, so confinement keeps the names here.
    std::vector<std::string> param_cap_names;
    curlee::types::TypeKind result = curlee::types::TypeKind::Unit;

    // True when a parameter or the result is F32/F64 (issue #305). The
    // function is still registered and its body lowered so obligations that
    // do not depend on a float value are checked; only its own
    // requires/ensures are rejected and skipped at call sites.
    bool float_signature = false;

    // Pointers to the callee's contract-block ghost snapshots (name + source
    // expression), used at call sites to re-lower each snapshot's pre-state
    // value in the caller's context so inherited ensures can reference it.
    // Non-owning: the GhostLetStmt nodes live in the Program, which outlives
    // the verifier.
    std::vector<const curlee::parser::GhostLetStmt*> ghost_lets;
};

/** @brief Historical name for ContractInterface, kept for call-site code. */
using FunctionSig = ContractInterface;

/** @brief Callee contract interfaces keyed by function name. */
class ContractTable
{
  public:
    using Map = std::map<std::string, ContractInterface, std::less<>>;
    using iterator = Map::iterator;
    using const_iterator = Map::const_iterator;

    /** @brief Fully-qualified key for `name` published by `module_path`. */
    [[nodiscard]] static std::string qualified_key(
        std::string_view module_path, std::string_view name)
    {
        std::string key(module_path);
        key.push_back('.');
        key.append(name);
        return key;
    }

    // Map-parity insertion: keeps the FIRST interface published under `key`
    // (duplicate definitions are rejected upstream, by the resolver).
    template <typename... Args>
    std::pair<iterator, bool> emplace(Args&&... args)
    {
        return table_.emplace(std::forward<Args>(args)...);
    }

    // Map-parity lookup: heterogeneous, so string_views need no allocation.
    // Map-parity overwrite: replaces any interface published under `key`.
    template <typename K, typename V>
    std::pair<iterator, bool> insert_or_assign(K&& key, V&& value)
    {
        return table_.insert_or_assign(std::forward<K>(key),
                                       std::forward<V>(value));
    }

    // Map-parity removal, returning the count removed (0 or 1).
    std::size_t erase(std::string_view key)
    {
        // Associative containers offer no heterogeneous erase; the
        // allocation only happens on this test/maintenance path.
        return table_.erase(std::string(key));
    }

    // Map-parity lookup: heterogeneous, so string_views need no allocation.
    [[nodiscard]] iterator find(std::string_view key) {
         return table_.find(key); }
    [[nodiscard]] const_iterator find(std::string_view key) const
    {
        return table_.find(key);
    }
    [[nodiscard]] bool contains(std::string_view key) const
    {
        return table_.contains(key);
    }
    [[nodiscard]] iterator end() { return table_.end(); }
    [[nodiscard]] const_iterator end() const { return table_.end(); }
    [[nodiscard]] iterator begin() { return table_.begin(); }
    [[nodiscard]] const_iterator begin() const { return table_.begin(); }
    [[nodiscard]] bool empty() const { return table_.empty(); }
    [[nodiscard]] std::size_t size() const { return table_.size(); }

    /** @brief Convenience lookup returning null when `key` is absent. */
    [[nodiscard]] const ContractInterface* lookup(std::string_view key) const
    {
        const auto it = table_.find(key);
        if (it == table_.end())
        {
            return nullptr;
        }
        return &it->second;
    }

    /** @brief Convenience lookup by fully-qualified `"module.fn"` name. */
    [[nodiscard]] const ContractInterface* lookup_qualified(
        std::string_view module_path, std::string_view name) const
    {
        return lookup(qualified_key(module_path, name));
    }

  private:
    Map table_;
};

} // namespace curlee::verification
