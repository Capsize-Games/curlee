// SPDX-License-Identifier: Apache-2.0
#pragma once

// Internal helpers extracted from resolver.cpp (package plumbing):
// dotted-path joining, member-chain collection and module-search
// option construction. Not a public interface.
#include <curlee/parser/ast.h>
#include <curlee/resolver/module_loader.h>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace curlee::resolver::detail
{

inline std::string join_path(
    const std::vector<std::string_view>& parts)
{
    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i)
    {
        out += std::string(parts[i]);
        if (i + 1 < parts.size())
        {
            out += '.';
        }
    }
    return out;
}

inline bool collect_member_chain(
    const curlee::parser::Expr& expr,
    std::vector<std::string_view>& out)
{
    using curlee::parser::MemberExpr;
    using curlee::parser::NameExpr;
    if (const auto* name = std::get_if<NameExpr>(&expr.node))
    {
        out.push_back(name->name);
        return true;
    }
    if (const auto* mem = std::get_if<MemberExpr>(&expr.node))
    {
        if (mem->base == nullptr)
        {
            return false;
        }
        if (!collect_member_chain(*mem->base, out))
        {
            return false;
        }
        out.push_back(mem->member);
        return true;
    }
    return false;
}

inline ModuleSearchOptions make_search_options(
    const std::filesystem::path& base,
    const std::optional<std::filesystem::path>& entry_dir,
    const std::vector<std::filesystem::path>& stdlib_roots,
    const std::vector<PackageRoot>& packages)
{
    ModuleSearchOptions opts;
    opts.importing_file_dir = base;
    if (entry_dir.has_value())
    {
        opts.entry_dir = *entry_dir;
    }
    opts.stdlib_roots = stdlib_roots;
    opts.packages = packages;
    opts.debug_trace =
        std::getenv("CURLEE_DEBUG_IMPORTS") != nullptr;
    return opts;
}

} // namespace curlee::resolver::detail
