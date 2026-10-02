// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

// Internal VM helpers extracted from vm.cpp to keep that translation unit
// focused. Not a public interface.
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <system_error>
#include <unistd.h>

#include <curlee/vm/vm.h>

namespace curlee::vm::vm_detail
{

inline const VM::Capabilities kEmptyCaps{};

inline constexpr std::size_t kMaxFsBytes = 1 * 1024 * 1024;
inline constexpr std::size_t kMaxFsPathBytes = 512;

inline std::string find_bwrap_path()
{
    if (const char* env = std::getenv("CURLEE_BWRAP");
        env != nullptr && *env != '\0')
    {
        return std::string(env);
    }
    return "bwrap";
}

inline std::string find_python_runner_path()
{
    if (const char* env = std::getenv("CURLEE_PYTHON_RUNNER");
        env != nullptr && *env != '\0')
    {
        return std::string(env);
    }

    char buf[4096];
    const ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) // GCOVR_EXCL_LINE
    {
        buf[n] = '\0';
        std::error_code ec;
        const std::filesystem::path self(buf);
        const auto candidate = self.parent_path() / "curlee_python_runner";
        if (std::filesystem::exists(candidate, ec))
        {
            return candidate.string();
        }
    }

    return "curlee_python_runner";
}

inline bool response_ok_true(std::string_view json)
{
    return json.find("\"ok\":true") != std::string_view::npos;
}

inline bool is_valid_fs_path(std::string_view path)
{
    namespace fs = std::filesystem;

    if (path.empty() || path.size() > kMaxFsPathBytes)
    {
        return false;
    }
    if (path.find('\0') != std::string_view::npos)
    {
        return false;
    }

    const fs::path p(path);
    if (p.is_absolute())
    {
        return false;
    }

    const std::string generic = p.generic_string();
    if (generic == "." || generic == "..")
    {
        return false;
    }

    for (const auto& part : p)
    {
        const std::string s = part.string();
        if (s == "." || s == "..")
        {
            return false;
        }
    }

    return true;
}

inline bool has_owner_read_permission(const std::filesystem::path& p)
{
    std::error_code ec;
    const auto st = std::filesystem::status(p, ec);
    if (ec)
    {
        return true;
    }
    return (st.permissions() & std::filesystem::perms::owner_read) !=
           std::filesystem::perms::none;
}

inline bool has_owner_write_permission(const std::filesystem::path& p)
{
    std::error_code ec;
    const auto st = std::filesystem::status(p, ec);
    if (ec)
    {
        return true;
    }
    return (st.permissions() & std::filesystem::perms::owner_write) !=
           std::filesystem::perms::none;
}

inline std::string escape_tty_text(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (const char ch : text)
    {
        if (ch == '\\' || ch == '"')
        {
            out.push_back('\\');
        }
        out.push_back(ch);
    }
    return out;
} // GCOVR_EXCL_LINE

inline const VM::Capabilities& empty_caps()
{
    return kEmptyCaps;
}

} // namespace curlee::vm::vm_detail
