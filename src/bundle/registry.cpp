// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include <cctype>
#include <curlee/bundle/bundle.h>
#include <curlee/bundle/registry.h>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <variant>

namespace curlee::bundle
{
namespace
{

bool is_name_char(char c)
{
    const auto u = static_cast<unsigned char>(c);
    return std::isalnum(u) != 0 || c == '.' || c == '_' ||
        c == '-';
}

bool is_digit_run(std::string_view part)
{
    if (part.empty())
    {
        return false;
    }
    for (const char c : part)
    {
        const auto u = static_cast<unsigned char>(c);
        if (std::isdigit(u) == 0)
        {
            return false;
        }
    }
    return true;
}

RegistryError check_ref(const std::string& name,
                        const std::string& version)
{
    if (!valid_bundle_name(name))
    {
        return RegistryError{"invalid bundle name '" + name + "'"};
    }
    if (!valid_bundle_version(version))
    {
        return RegistryError{"invalid bundle version '" + version +
                             "'"};
    }
    return RegistryError{""};
}

RegistryError ensure_dir(const std::filesystem::path& dir,
                         std::string_view what)
{
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec)
    {
        return RegistryError{"failed to create " +
                             std::string(what) + " directory '" +
                             dir.string() + "': " + ec.message()};
    }
    return RegistryError{""};
}

std::variant<Bundle, RegistryError> load_source_bundle(
    const std::string& name, const std::string& version,
    const std::string& src_path)
{
    if (const auto bad = check_ref(name, version);
        !bad.message.empty())
    {
        return bad;
    }
    const auto loaded = read_bundle(src_path);
    if (const auto* err = std::get_if<BundleError>(&loaded))
    {
        return RegistryError{"source bundle invalid: " +
                             err->message};
    }
    return std::get<Bundle>(loaded);
}

RegistryError verify_registry_entry(
    const std::filesystem::path& src, const std::string& label)
{
    if (!std::filesystem::exists(src))
    {
        return RegistryError{"bundle " + label +
                             " not found in registry"};
    }
    const auto loaded = read_bundle(src.string());
    if (const auto* err = std::get_if<BundleError>(&loaded))
    {
        return RegistryError{"registry bundle invalid: " +
                             err->message};
    }
    return RegistryError{""};
}

RegistryError copy_bundle_file(const std::string& src,
                               const std::filesystem::path& dest,
                               bool force, std::string_view action)
{
    std::error_code ec;
    const auto opts = force
        ? std::filesystem::copy_options::overwrite_existing
        : std::filesystem::copy_options::none;
    std::filesystem::copy_file(src, dest, opts, ec);
    if (ec)
    {
        return RegistryError{"failed to " + std::string(action) +
                             " bundle: " + ec.message()};
    }
    return RegistryError{""};
}

} // namespace

bool valid_bundle_name(std::string_view name)
{
    if (name.empty() || name.size() > 64)
    {
        return false;
    }
    const auto first = static_cast<unsigned char>(name.front());
    if (std::isalnum(first) == 0)
    {
        return false;
    }
    for (const char c : name)
    {
        if (!is_name_char(c))
        {
            return false;
        }
    }
    return true;
}

bool valid_bundle_version(std::string_view version)
{
    if (version.empty() || version.size() > 32)
    {
        return false;
    }
    const std::size_t first = version.find('.');
    const std::size_t last = version.rfind('.');
    const bool two_dots = first != std::string_view::npos &&
        first != last && version.find('.', first + 1) == last;
    if (!two_dots)
    {
        return false;
    }
    return is_digit_run(version.substr(0, first)) &&
        is_digit_run(version.substr(first + 1, last - first - 1)) &&
        is_digit_run(version.substr(last + 1));
}

std::filesystem::path registry_bundle_path(
    const std::string& root, const std::string& name,
    const std::string& version)
{
    return std::filesystem::path(root) / name /
        (version + ".bundle");
}

RegistryError publish_bundle(const std::string& root,
                             const std::string& name,
                             const std::string& version,
                             const std::string& src_path, bool force)
{
    auto source = load_source_bundle(name, version, src_path);
    if (const auto* err = std::get_if<RegistryError>(&source))
    {
        return *err;
    }
    const std::filesystem::path dest =
        registry_bundle_path(root, name, version);
    if (const auto bad = ensure_dir(dest.parent_path(), "registry");
        !bad.message.empty())
    {
        return bad;
    }
    if (!force && std::filesystem::exists(dest))
    {
        return RegistryError{"bundle " + name + "@" + version +
                             " already published"};
    }
    return copy_bundle_file(src_path, dest, force, "publish");
}

RegistryError install_bundle(const std::string& root,
                             const std::string& name,
                             const std::string& version,
                             const std::string& dest_path)
{
    if (const auto bad = check_ref(name, version);
        !bad.message.empty())
    {
        return bad;
    }
    const std::filesystem::path src =
        registry_bundle_path(root, name, version);
    const std::string label = name + "@" + version;
    if (const auto bad = verify_registry_entry(src, label);
        !bad.message.empty())
    {
        return bad;
    }
    const std::filesystem::path dest(dest_path);
    if (dest.has_parent_path())
    {
        if (const auto bad = ensure_dir(dest.parent_path(), "output");
            !bad.message.empty())
        {
            return bad;
        }
    }
    return copy_bundle_file(src.string(), dest, true, "install");
}

} // namespace curlee::bundle
