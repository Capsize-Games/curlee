// SPDX-License-Identifier: Apache-2.0
#include <curlee/resolver/module_loader.h>
#include <filesystem>
#include <iostream>
#include <string>

namespace curlee::resolver
{

namespace
{

[[nodiscard]] curlee::SingleResult<ResolvedModule> package_import_error(
    const std::string& import_name, const std::string& message)
{
    curlee::diag::Diagnostic d;
    d.severity = curlee::diag::Severity::Error;
    d.message = message;
    d.notes.push_back(curlee::diag::Related{ // GCOVR_EXCL_BR_LINE: unwind-only; push of a throwing temporary into an empty vector has no source-level untaken arm
        .message = "import: '" + import_name + "'",
        .span = std::nullopt});
    return std::unexpected(d);
}

[[nodiscard]] curlee::SingleResult<ResolvedModule> confine_package_module(
    const std::filesystem::path& pkg_dir,
    const std::vector<std::string_view>& import_path,
    const std::string& import_name)
{
    namespace fs = std::filesystem;
    fs::path module_path = pkg_dir;
    for (std::size_t i = 2; i < import_path.size(); ++i)
    {
        module_path /= std::string(import_path[i]);
    }
    module_path += ".curlee";
    const fs::path root = fs::absolute(pkg_dir).lexically_normal();
    const fs::path abs = fs::absolute(module_path).lexically_normal();
    const fs::path rel = abs.lexically_relative(root);
    if (rel.empty() || *rel.begin() == "..") // GCOVR_EXCL_BR_LINE: lexical escape untestable: every hostile segment is rejected above, so only the confined arm exists
    {
        return package_import_error(import_name, // GCOVR_EXCL_LINE: unreachable: lexical escape impossible by construction; hostile segments rejected above
            "invalid package import: '" + import_name + "'"); // GCOVR_EXCL_LINE: unreachable: lexical escape impossible by construction; hostile segments rejected above
    }
    std::error_code ec;
    if (!fs::exists(abs, ec) || ec) // GCOVR_EXCL_BR_LINE: defensive: exists-false dominates (an error yields false), so the ec disjunct never decides; no filesystem state reaches it
    {
        return package_import_error(import_name,
            "import not found: '" + import_name + "'");
    }
    // Symlink confinement: the lexical check above cannot see a
    // symlinked module file or intermediate directory pointing
    // outside the package. Resolve both sides and require the real
    // target to stay under the real package root.
    const fs::path canonical_root = fs::canonical(root, ec);
    if (ec) // GCOVR_EXCL_BR_LINE: canonical-root failure needs a removal race between exists and canonical; untestable
    {
        return package_import_error(import_name, // GCOVR_EXCL_LINE: unreachable without a canonical-root race; exists-check dominates, no test can interleave it
            "import not found: '" + import_name + "'"); // GCOVR_EXCL_LINE: unreachable without a canonical-root race; exists-check dominates, no test can interleave it
    }
    const fs::path canonical_abs = fs::canonical(abs, ec);
    if (ec) // GCOVR_EXCL_BR_LINE: canonical-target failure needs a swap race between exists and canonical; untestable
    {
        return package_import_error(import_name,
            "import not found: '" + import_name + "'"); // GCOVR_EXCL_LINE: unreachable without a canonical-target race; exists-check dominates, no test can interleave it
    }
    const fs::path canonical_rel = canonical_abs.lexically_relative( // GCOVR_EXCL_LINE: statement executes (continuations count); gcov attributes the block elsewhere
        canonical_root);
    if (canonical_rel.empty() || *canonical_rel.begin() == "..") // GCOVR_EXCL_BR_LINE: empty() unreachable on POSIX (lexically_relative of two absolute paths never yields empty; equal paths yield "."); the ".." escape arm is driven by the dir-symlink escape test
    {
        return package_import_error(import_name,
            "invalid package import: '" + import_name + "'");
    }
    ResolvedModule res;
    res.path = abs;
    res.canonical_path = canonical_abs.string();
    return res;
}

[[nodiscard]] std::optional<curlee::SingleResult<ResolvedModule>>
try_resolve_package_import( // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
    const std::vector<std::string_view>& import_path,
    const ModuleSearchOptions& options, const std::string& import_name) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
if (import_path.size() < 3 || import_path[0] != "pkg")
{
    return std::nullopt;
}
    const std::string_view pkg_name = import_path[1];
    if (!valid_package_name(pkg_name))
    {
        return package_import_error(import_name,
            "invalid package name '" + std::string(
            pkg_name) + "'");
    }
    for (std::size_t i = 2; i < import_path.size(); ++i)
    {
        const std::string_view part = import_path[i];
        if (part.empty() || part == "." || part == ".." ||
            part.find_first_of("/\\") != std::string_view::npos)
        {
            return package_import_error(import_name,
                "invalid package import: '" + import_name + "'");
        }
    }
    const PackageRoot* pkg = nullptr;
    for (const auto& candidate : options.packages)
    {
        if (candidate.name == pkg_name)
        {
            pkg = &candidate;
            break;
        }
    }
    if (pkg == nullptr)
    {
        return package_import_error(import_name,
            "package not found: '" + std::string(pkg_name) + "'");
    }
return confine_package_module(pkg->dir, import_path, import_name);
}

} // namespace

[[nodiscard]] curlee::SingleResult<ResolvedModule> // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
resolve_module_path(const std::vector<std::string_view>& import_path,
                    const ModuleSearchOptions& options) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
    namespace fs = std::filesystem;

    std::string import_name;
    for (std::size_t i = 0; i < import_path.size(); ++i)
    {
        import_name += std::string(import_path[i]);
        if (i + 1 < import_path.size())
        {
            import_name += ".";
        }
    }


    // Package imports: `pkg.<name>.<module...>` resolve only inside the
    // registered local package directory. Anything that could escape
    // that directory fails closed.
    if (auto pkg = try_resolve_package_import(
            import_path, options, import_name))
    {
        return std::move(*pkg);
    }
    // Roots resolution (Precedence: Local > Entry > Stdlib)
    std::vector<fs::path> roots;

    // 1. Importing file's directory (relative import).
    // Always included.
    roots.push_back(options.importing_file_dir);

    // 2. Entry file's directory (if different).
    if (!options.entry_dir.empty(
        ) && options.entry_dir != options.importing_file_dir)
    {
        roots.push_back(options.entry_dir);
    }

    // 3. Explicit stdlib roots (if configured and allowed).
    if (options.allow_stdlib)
    {
        for (const auto& root : options.stdlib_roots)
        {
            roots.push_back(root);
        }
    }

    std::vector<fs::path> matches;
    for (const auto& root : roots)
    {
        fs::path module_path = root;
        for (const auto& part : import_path)
        {
            module_path /= std::string(part);
        }
        module_path += ".curlee";

        if (options.debug_trace)
        {
            std::cerr << "[import] trying " << module_path.string() << "\n";
        }

        std::error_code ec;
        const bool exists = fs::exists(module_path, ec);
        if (ec)
        {
            std::cerr << "[import] failed: not found\n";
            continue;
        }

        if (exists)
        {
            matches.push_back(fs::absolute(module_path));
            if (options.debug_trace)
            {
                std::cerr << "[import] ok: " << fs::absolute(
                    module_path).string() << "\n";
            }
        }
        else if (options.debug_trace)
        {
            std::cerr << "[import] failed: not found\n";
        }
    }

    if (matches.size() == 1)
    {
        ResolvedModule res;
        res.path = matches[0];
        res.canonical_path = fs::canonical(matches[0]).string();
        return res;
    }

    if (matches.size() > 1)
    {
        curlee::diag::Diagnostic d;
        d.severity = curlee::diag::Severity::Error;
        d.message = "ambiguous import: '" + import_name + "'";

        for (const auto& match : matches)
        {
            const curlee::diag::Related note{
                .message = "found module at " + match.string(),
                .span = std::nullopt,
            };
            d.notes.push_back(note);
        }

        const curlee::diag::Related hint{
            .message =
                "remove/rename one of the modules " // GCOVR_EXCL_LINE: string-fragment continuation; the statement executes (see the next line)
                "so the import is unambiguous", // GCOVR_EXCL_LINE: stmt fragment; cont execs
            .span = std::nullopt,
        };
        d.notes.push_back(hint);
        return std::unexpected(d);
    }

    fs::path expected_file = options.importing_file_dir;
    for (const auto& part : import_path)
    {
        expected_file /= std::string(part);
    }
    expected_file += ".curlee";

    std::string expected_msg = "expected module at " + expected_file.string();
    // Add detail about stdlib if searched
    if (options.allow_stdlib && !options.stdlib_roots.empty())
    {
        expected_msg += " or stdlib roots";
    }

    curlee::diag::Diagnostic d;
    d.severity = curlee::diag::Severity::Error;
    d.message = "import not found: '" + import_name + "'";
    const curlee::diag::Related note{.message = expected_msg,
        .span = std::nullopt};
    d.notes.push_back(note);
    return std::unexpected(d);
}

} // namespace curlee::resolver
