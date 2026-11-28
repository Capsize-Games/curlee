// SPDX-License-Identifier: Apache-2.0
#pragma once

// Internal String-binding helpers for the verifier (checker.cpp).
// Extracted from checker.cpp: fresh String symbols, String variable
// declaration/assignment, call-site and result String binding, and
// String state clear/save. Not a public interface. Namespace
// checker_detail matches checker_pred_text.h / checker_call_helpers.h.
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <curlee/types/type.h>
#include <curlee/verification/predicate_lowering.h>

namespace curlee::verification::checker_detail
{

inline z3::expr fresh_string_symbol(z3::context& ctx,
                                    std::string_view name,
                                    std::size_t& counter)
{
    const std::string sym_name =
        std::string(name) + "@" + std::to_string(counter++);
    return ctx.string_const(sym_name.c_str());
}

inline void declare_string_binding(LoweringContext& ctx,
                                   std::string_view name,
                                   std::size_t& counter)
{
    auto sym = fresh_string_symbol(ctx.ctx, name, counter);
    ctx.string_vars.insert_or_assign(name, sym);
}

inline void assign_string_binding(LoweringContext& ctx,
                                  std::vector<z3::expr>& facts,
                                  std::string_view name,
                                  std::size_t& counter,
                                  const z3::expr& value)
{
    auto fresh = fresh_string_symbol(ctx.ctx, name, counter);
    ctx.string_vars.insert_or_assign(name, fresh);
    facts.push_back(fresh == value);
}

inline std::optional<z3::expr> lookup_string_binding(
    const LoweringContext& ctx, std::string_view name)
{
    if (auto it = ctx.string_vars.find(name);
        it != ctx.string_vars.end())
    {
        return it->second;
    }
    return std::nullopt;
}

inline bool signature_involves_string(
    curlee::types::TypeKind result,
    const std::vector<curlee::types::TypeKind>& params)
{
    using curlee::types::TypeKind;
    if (result == TypeKind::String)
    {
        return true;
    }
    for (const TypeKind kind : params)
    {
        if (kind == TypeKind::String)
        {
            return true;
        }
    }
    return false;
}

inline void bind_call_string_param(LoweringContext& call_ctx,
                                   z3::context& ctx,
                                   std::string_view param_name,
                                   const std::string& sym_name,
                                   const z3::expr& arg,
                                   std::vector<z3::expr>& facts)
{
    auto sym = ctx.string_const(sym_name.c_str());
    call_ctx.string_vars.emplace(param_name, sym);
    facts.push_back(sym == arg);
}

inline z3::expr bind_result_string(LoweringContext& ctx,
                                   z3::context& zctx,
                                   const std::string& name)
{
    auto result = zctx.string_const(name.c_str());
    ctx.result_string = result;
    return result;
}

inline void clear_string_bindings(LoweringContext& ctx)
{
    ctx.result_string.reset();
    ctx.string_vars.clear();
    ctx.old_string_vars.clear();
}

inline void save_old_string_bindings(LoweringContext& ctx)
{
    ctx.old_string_vars = ctx.string_vars;
}

inline void copy_string_bindings(LoweringContext& dst,
                                 const LoweringContext& src)
{
    dst.string_vars.insert(src.string_vars.begin(),
                           src.string_vars.end());
}

inline bool is_string_kind(curlee::types::TypeKind kind)
{
    return kind == curlee::types::TypeKind::String;
}

} // namespace curlee::verification::checker_detail
