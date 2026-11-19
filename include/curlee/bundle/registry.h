// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <variant>

/**
 * @file registry.h
 * @brief Minimal local bundle distribution: naming, layout,
 * publish and install against a filesystem registry.
 *
 * A registry is a plain directory tree holding versioned bundle
 * files. No network transport, publisher identity, or signing is
 * established here. Bundle hashes verify integrity only, never
 * authenticity (see docs/bundle-distribution.md).
 */

namespace curlee::bundle
{

/** @brief Error from registry validation or IO (empty = ok). */
struct RegistryError
{
    std::string message;
};

/** @brief Validate a bundle name (alnum start, `[A-Za-z0-9._-]`). */
[[nodiscard]] bool valid_bundle_name(std::string_view name);

/** @brief Validate a bundle version (`MAJOR.MINOR.PATCH`). */
[[nodiscard]] bool valid_bundle_version(std::string_view version);

/** @brief Registry path for a name (`<root>/<name>/<v>.bundle`). */
[[nodiscard]] std::filesystem::path registry_bundle_path(
    const std::string& root, const std::string& name,
    const std::string& version);

/**
 * @brief Copy a verified bundle into the registry (empty = ok).
 *
 * Versions are immutable: an existing entry is kept unless force
 * is set, in which case it is overwritten.
 */
[[nodiscard]] RegistryError publish_bundle(
    const std::string& root, const std::string& name,
    const std::string& version, const std::string& src_path,
    bool force);

/** @brief Copy a registry bundle to dest, verifying it (empty=ok). */
[[nodiscard]] RegistryError install_bundle(
    const std::string& root, const std::string& name,
    const std::string& version, const std::string& dest_path);

} // namespace curlee::bundle
