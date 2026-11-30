// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cctype>
#include <filesystem>
#include <string>
#include <string_view>

/**
 * @file package.h
 * @brief Local source packages: a `curlee.package` manifest in a plain
 * directory, imported by name (`import pkg.<name>.<module>;`).
 *
 * v1.8 slice: local path packages only. No network fetching, no
 * publisher identity or signing. Integrity comes from the content
 * hash pins recorded by `curlee deps lock` (see docs/Packages.md).
 */

namespace curlee::resolver
{

/** @brief One registered local package (name@version -> directory). */
struct PackageRoot
{
    std::string name;
    std::string version;
    std::filesystem::path dir;
};

/** @brief Parsed package manifest. */
struct PackageManifest
{
    std::string name;
    std::string version;
    std::filesystem::path dir;
};

/** @brief Validate a package name (alnum start, `[A-Za-z0-9._-]`, 1-64). */
[[nodiscard]] inline bool valid_package_name(std::string_view name)
{
    if (name.empty() || name.size() > 64)
    {
        return false;
    }
    if (std::isalnum(static_cast<unsigned char>(name.front())) == 0)
    {
        return false;
    }
    for (const char c : name)
    {
        const auto u = static_cast<unsigned char>(c);
        if (std::isalnum(u) == 0 && c != '.' && c != '_' && c != '-')
        {
            return false;
        }
    }
    // A name must never look like a traversal step.
    return name != "." && name != ".."; // GCOVR_EXCL_BR_LINE: unreachable: "." and ".." fail the leading-alnum check above, so neither false arm exists; belt-and-braces
}

/** @brief Validate a package version (strict `MAJOR.MINOR.PATCH`). */
[[nodiscard]] inline bool valid_package_version(std::string_view version)
{
    if (version.empty() || version.size() > 32)
    {
        return false;
    }
    const std::size_t first = version.find('.');
    const std::size_t last = version.rfind('.');
    if (first == std::string_view::npos || first == last ||
        version.find('.', first + 1) != last)
    {
        return false;
    }
    const auto digit_run = [](std::string_view part) {
        if (part.empty())
        {
            return false;
        }
        for (const char c : part)
        {
            if (std::isdigit(static_cast<unsigned char>(c)) == 0)
            {
                return false;
            }
        }
        return true;
    };
    return digit_run(version.substr(0, first)) &&
           digit_run(version.substr(first + 1, last - first - 1)) &&
           digit_run(version.substr(last + 1));
}

/**
 * @brief Load and validate `<dir>/curlee.package`.
 * @return Manifest, or an error string (empty manifest name on error).
 */
[[nodiscard]] PackageManifest load_package_manifest(
    const std::filesystem::path& dir, std::string& error);

} // namespace curlee::resolver
