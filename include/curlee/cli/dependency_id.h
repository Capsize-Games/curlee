// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <curlee/resolver/package.h>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace curlee::cli::detail
{

namespace fs = std::filesystem;

inline std::optional<fs::path> normalized_absolute(const fs::path& path)
{
    std::error_code error;
    const fs::path absolute = fs::absolute(path, error);
    if (error)
    {
        return std::nullopt;
    }
    return absolute.lexically_normal();
}

inline bool is_relative_inside(const fs::path& path, const fs::path& root)
{
    const fs::path relative = path.lexically_relative(root);
    if (relative.empty())
    {
        return false;
    }
    // begin()==end() needs an empty path; those return above.
    return relative.begin() == relative.end()
        || *relative.begin() != ".."; // GCOVR_EXCL_BR_LINE
}

inline std::string format_dependency_id(std::string_view prefix,
                                        const fs::path& relative_path)
{
    std::string relative = relative_path.generic_string();
    if (relative.ends_with(".curlee"))
    {
        relative.resize(relative.size() - std::string_view(".curlee").size());
    }
    return std::string(prefix) + relative;
}

inline std::optional<std::string>
stdlib_dependency_id(const fs::path& module,
                     const std::vector<fs::path>& roots)
{
    for (std::size_t index = 0; index < roots.size(); ++index)
    {
        const auto root = normalized_absolute(roots[index]);
        if (root && // GCOVR_EXCL_BR_LINE: no cwd
            is_relative_inside(module, *root))
        {
            return format_dependency_id("stdlib" + std::to_string(index) + "/",
                                        module.lexically_relative(*root));
        }
    }
    return std::nullopt;
}

inline std::optional<std::string> package_dependency_id(
    const fs::path& module_path,
    const std::vector<curlee::resolver::PackageRoot>& packages)
{
    const auto module = normalized_absolute(module_path);
    if (!module) // GCOVR_EXCL_BR_LINE: unreachable: absolute() fails only without a working directory; driving that in-process would mutate global cwd for the whole test binary
    {
        return std::nullopt; // GCOVR_EXCL_LINE: unreachable, see above
    }
    for (const auto& pkg : packages)
    {
        const auto root = normalized_absolute(pkg.dir);
        if (root && is_relative_inside(*module, *root)) // GCOVR_EXCL_BR_LINE: root disjunct unreachable (see above); the inside arms are driven by the package-import lock test
        {
            return format_dependency_id(
                "pkg/" + pkg.name + "@" + pkg.version + "/",
                module->lexically_relative(*root));
        }
    }
    return std::nullopt;
}

inline std::optional<std::string>
stable_dependency_id_for_path(const fs::path& module_path,
                              const fs::path& entry_dir,
                              const std::vector<fs::path>& stdlib_roots)
{
    const auto module = normalized_absolute(module_path);
    const fs::path effective_entry = entry_dir.empty() ? "." : entry_dir;
    const auto entry = normalized_absolute(effective_entry);
    if (!module || !entry)
    {
        return std::nullopt;
    }
    if (is_relative_inside(*module, *entry))
    {
        return format_dependency_id("entry/",
                                    module->lexically_relative(*entry));
    }
    return stdlib_dependency_id(*module, stdlib_roots);
}

} // namespace curlee::cli::detail
