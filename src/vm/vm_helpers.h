// SPDX-License-Identifier: Apache-2.0
#pragma once

// Internal VM helpers extracted from vm.cpp to keep that translation unit
// focused. Not a public interface.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <sys/types.h>
#include <system_error>
#include <unistd.h>

#include <curlee/vm/vm.h>

namespace curlee::vm
{

// Integer-division guards (issue #326): `INT64_MIN / -1` (and `%`) is
// undefined behavior in C++ and traps as SIGFPE on x86, and a zero
// divisor traps the freestanding target the same way. Both backends
// reject them as runtime errors instead. Returns the diagnostic for a
// bad divisor, or nullptr when `lhs / rhs` (`lhs % rhs`) is safe.
inline const char* div_error(bool is_mod, std::int64_t lhs,
                             std::int64_t rhs)
{
    if (rhs == 0)
    {
        return is_mod ? "modulo by zero" : "divide by zero";
    }
    if (lhs == std::numeric_limits<std::int64_t>::min() && rhs == -1)
    {
        return is_mod ? "integer modulo overflow"
                      : "integer division overflow";
    }
    return nullptr;
}

// Both values have already passed stack-presence validation.
inline bool integer_kind_mismatch(const Value& lhs, const Value& rhs)
{
    return lhs.kind != ValueKind::Int || rhs.kind != ValueKind::Int;
}
inline bool invalid_shift_count(std::int64_t count)
{
    return count < 0 || count >= 64;
}
inline void record_success_fuel_profile(VmResult& result,
                                        std::size_t fuel_limit,
                                        std::size_t fuel_remaining)
{
    result.profile.steps = fuel_limit - fuel_remaining;
    result.profile.fuel_limit = fuel_limit;
    result.profile.fuel_used = // GCOVR_EXCL_BR_LINE: r11 shadow
        result.profile.steps;
    result.profile.fuel_remaining = fuel_remaining;
}
inline VmResult profiled_success(Value value,
                                 std::vector<std::string> command_stream,
                                 std::string stdout_text,
                                 std::size_t fuel_limit,
                                 std::size_t fuel_remaining)
{
    VmResult result;
    result.ok = true;
    result.value = value;
    result.command_stream = std::move(command_stream);
    result.stdout_text = std::move(stdout_text);
    record_success_fuel_profile(result, fuel_limit, fuel_remaining);
    return result;
}
namespace vm_detail // GCOVR_EXCL_LINE: non-code
{
inline const VM::Capabilities kEmptyCaps{};
inline constexpr std::size_t kMaxFsBytes = 1 * 1024 * 1024;
inline constexpr std::size_t kMaxFsPathBytes = 512;
inline std::string find_bwrap_path()
{
    if (const char* env = // GCOVR_EXCL_BR_LINE: r11 shadow
            std::getenv("CURLEE_BWRAP");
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
        return std::string(env); // GCOVR_EXCL_BR_LINE: r11 shadow
    }
    char buf[4096];
    const ssize_t n = // GCOVR_EXCL_BR_LINE: r11 shadow
        readlink("/proc/self/exe", buf, sizeof(buf) - 1);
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
    return json.find("\"ok\":true") != // GCOVR_EXCL_BR_LINE: r11 shadow
           std::string_view::npos;
}
inline bool is_valid_fs_path(std::string_view path)
{
    namespace fs = std::filesystem; // GCOVR_EXCL_LINE: non-code
    if (path.empty() || path.size() > kMaxFsPathBytes)
    {
        return false;
    }
    if (path.find('\0') != std::string_view::npos)
    {
        return false;
    }

    const fs::path p(path);
    if (p.is_absolute()) // GCOVR_EXCL_BR_LINE: r11 shadow
    {
        return false; // GCOVR_EXCL_BR_LINE: r11 shadow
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
            return false; // GCOVR_EXCL_BR_LINE: r11 shadow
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
        return false;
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
        return false;
    }
    return (st.permissions() & std::filesystem::perms::owner_write) !=
           std::filesystem::perms::none; // GCOVR_EXCL_BR_LINE: r11 shadow
}

// True when canonical path `child` is `root` or lies beneath it, comparing
// components (so `/a/bc` is not treated as inside `/a/b`). Both paths must
// already be canonical/absolute.
inline bool path_within(const std::filesystem::path& child,
                         const std::filesystem::path& root)
{
    auto c = child.begin();
    auto p = root.begin();
    for (; p != root.end(); ++p)
    {
        if (c == child.end())
        {
            return false;
        }
        if (*c != *p)
        {
            return false;
        }
        ++c;
    }
    return true;
}

// Filesystem half of the fs sandbox rule (issue #380): canonicalise the
// CWD-joined path — resolving every symlink, including intermediate
// directories — and require it to stay inside the canonical working
// directory. The lexical `is_valid_fs_path` check is not enough: a
// lexically clean `data.txt` may be a symlink whose target escapes the
// sandbox. Writes to not-yet-existing files resolve the existing prefix
// and check that; the final component is still opened with `O_NOFOLLOW`
// so a symlink swap at open time fails closed. Returns false (fail
// closed) when any resolution step errors, including symlink loops.
inline bool resolve_fs_path_within_cwd(const std::string& rel,
                                       std::filesystem::path& resolved)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path cwd = fs::current_path(ec);
    const fs::path root = fs::weakly_canonical(cwd, ec);
    const fs::path full = fs::weakly_canonical(cwd / fs::path(rel), ec);
    if (ec)
    {
        return false;
    }
    if (!path_within(full, root))
    {
        return false;
    }
    resolved = full;
    return true;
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
}

inline const VM::Capabilities& empty_caps()
{
    return kEmptyCaps;
}

} // namespace vm_detail

} // namespace curlee::vm
