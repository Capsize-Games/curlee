// SPDX-License-Identifier: Apache-2.0
#pragma once

// Install-layout discovery for the Curlee CLI (issue #388).
//
// A complete install looks like:
//
//   <prefix>/bin/curlee
//   <prefix>/bin/curlee_lsp
//   <prefix>/share/curlee/runtime/<rt.c, rt.h, ...>
//   <prefix>/share/curlee/stdlib/v1/std/*.curlee
//   <prefix>/include/curlee/...
//
// The helpers below let an installed binary find its runtime and
// stdlib (`<exe>/../share/curlee`) without environment variables or
// flags. Nonexistent candidates are harmless: the resolver and the
// runtime lookup skip roots that do not exist.
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace curlee::cli::detail
{
namespace fs = std::filesystem;

// Directories the running executable was launched from. Uses the same
// /proc/self/exe + /proc/self/cmdline sources as the runtime lookup
// always has: /proc is present on every supported (Linux) host.
inline std::vector<fs::path> current_exe_dirs()
{
    std::vector<fs::path> exe_dirs;
    std::error_code ec;
    if (const fs::path exe = fs::read_symlink("/proc/self/exe", ec);
        !ec)  // GCOVR_EXCL_BR_LINE: dead
    {
        exe_dirs.push_back(exe.parent_path());
    }
    if (std::ifstream cmdline{"/proc/self/cmdline",
                              std::ios::binary})  // GCOVR_EXCL_BR_LINE: dead
    {
        std::string argv0;
        std::getline(cmdline, argv0, '\0');
        const fs::path invoked(argv0);
        if (invoked.is_absolute() &&
            invoked.has_parent_path())  // GCOVR_EXCL_BR_LINE: parentle
        {
            exe_dirs.push_back(invoked.parent_path());
        }
    }
    return exe_dirs;
}

// Default stdlib search roots: explicit CURLEE_STDLIB_ROOT entries
// first, then the exe-relative install-layout candidates. Callers
// append --stdlib-root values after these.
inline std::vector<fs::path> default_stdlib_roots()
{
    std::vector<fs::path> roots;

    if (const char* env_p = std::getenv("CURLEE_STDLIB_ROOT"))
    {
        std::string env_s(env_p);
        std::size_t start = 0;
        while (start < env_s.size())
        {
            std::size_t end = env_s.find(':', start);
            if (end == std::string::npos)
            {
                end = env_s.size();
            }

            if (end > start)
            {
                roots.push_back(fs::path(env_s.substr(start, end - start)));
            }

            start = end + 1;
        }
    }
    // The /proc/self/exe and cmdline directories can spell the same
    // directory twice (absolute invocation outside a symlinked build
    // tree, or bind mounts presenting one tree under two paths).
    // Dedupe the appended candidates so one install prefix never
    // resolves the same module twice (which the resolver would report
    // as ambiguous). Equivalence is by device + inode so symlinked
    // and bind-mounted duplicates collapse; lexical fallback keeps
    // the order deterministic.
    const std::size_t env_count = roots.size();
    for (const fs::path& dir : current_exe_dirs())
    {
        roots.push_back(dir / ".." / "share" / "curlee" / "stdlib" / "v1");
    }
    std::vector<fs::path> unique_roots(
        roots.begin(), roots.begin() + static_cast<std::ptrdiff_t>(env_count));
    for (auto it = roots.begin() + static_cast<std::ptrdiff_t>(env_count);
         it != roots.end(); ++it)
    {
        bool duplicate = false;
        std::error_code ec;
        for (const fs::path& kept : unique_roots)
        {
            if (fs::equivalent(*it, kept, ec) && !ec)
            {
                duplicate = true;
                break;
            }
            ec.clear();
        }
        if (!duplicate)
        {
            unique_roots.push_back(*it);
        }
    }
    return unique_roots;
}

}  // namespace curlee::cli::detail
