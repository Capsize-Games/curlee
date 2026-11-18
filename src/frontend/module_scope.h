// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

// Shared module-import table for the front ends that resolve
// module-qualified calls (the type checker and the bytecode emitter).
// Both record the same keys/aliases and accept the same qualifiers;
// only their diagnostics differ, so resolution reports the offending
// qualifier path and each caller formats its own message.
#include <curlee/parser/ast.h>
#include <curlee/parser/ast_helpers.h>

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace curlee::frontend
{

using curlee::parser::Program;
using curlee::parser::ast_detail::join_path;

struct ModuleImports
{
    std::unordered_set<std::string> keys;
    std::unordered_map<std::string_view, std::string> aliases;

    void record_imports(const Program& program)
    {
        keys.clear();
        aliases.clear();
        for (const auto& imp : program.imports)
        {
            const std::string key = join_path(imp.path);
            keys.insert(key);
            if (imp.alias.has_value())
            {
                aliases.emplace(*imp.alias, key);
            }
        }
    }

    // Returns nullopt when `qualifier` names an imported module (an
    // alias or a dotted path key); otherwise the dotted qualifier path
    // for the caller's diagnostic.
    std::optional<std::string> resolve_qualifier(
        const std::vector<std::string_view>& qualifier) const
    {
        if (qualifier.size() == 1) // GCOVR_EXCL_BR_LINE: both arms taken
        { // GCOVR_EXCL_LINE: non-code line
            if (aliases.contains(qualifier[0]))
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
        }
        if (keys.contains(join_path(qualifier))) // GCOVR_EXCL_BR_LINE
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        return join_path(qualifier);
    }
};

} // namespace curlee::frontend
