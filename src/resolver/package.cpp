// SPDX-License-Identifier: Apache-2.0
#include <curlee/resolver/package.h>
#include <charconv>
#include <fstream>
#include <sstream>

namespace curlee::resolver
{

PackageManifest load_package_manifest(const std::filesystem::path& dir, std::string& error)
{
    PackageManifest out;
    out.dir = dir;
    const std::filesystem::path manifest_path = dir / "curlee.package";
    std::ifstream in(manifest_path, std::ios::binary);
    if (!in)
    {
        error = "failed to open package manifest: " + manifest_path.string();
        return out;
    }
    std::string line;
    if (!std::getline(in, line) || line != "CURLEE_PACKAGE_V1")
    {
        error = "invalid package manifest header: " + manifest_path.string();
        return out;
    }
    bool saw_format = false;
    int format_version = 0;
    while (std::getline(in, line))
    {
        if (line.empty())
        {
            continue;
        }
        const auto eq = line.find('=');
        if (eq == std::string::npos)
        {
            continue;
        }
        const std::string key = line.substr(0, eq);
        const std::string value = line.substr(eq + 1);
        if (key == "format_version")
        {
            const auto parsed =
                std::from_chars(value.data(), value.data() + value.size(), format_version);
            if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size())
            {
                error = "invalid package manifest format version: " + manifest_path.string();
                return out;
            }
            saw_format = true;
        }
        else if (key == "name")
        {
            out.name = value;
        }
        else if (key == "version")
        {
            out.version = value;
        }
    }
    if (!saw_format)
    {
        error = "missing package manifest format version: " + manifest_path.string();
        return out;
    }
    if (format_version != 1)
    {
        error = "unsupported package manifest format version: " +
                std::to_string(format_version) + " (supported: 1)";
        return out;
    }
    if (!valid_package_name(out.name))
    {
        error = "invalid package name '" + out.name + "'";
        return out;
    }
    if (!valid_package_version(out.version))
    {
        error = "invalid package version '" + out.version + "'";
        return out;
    }
    error.clear();
    return out;
}

} // namespace curlee::resolver
