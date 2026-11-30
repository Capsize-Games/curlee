// SPDX-License-Identifier: Apache-2.0
#pragma once

// Private CLI argument parsing and entry-path normalization.
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace curlee::cli::cli_detail
{
enum class DiagOutputFormat
{
    Text,
    Json,
};

enum class ProfileOutputFormat
{
    Text,
    Json,
};

inline std::optional<DiagOutputFormat> parse_diag_output_format(
    std::string_view raw
)
{
    if (raw == "text")
    {
        return DiagOutputFormat::Text;
    }
    if (raw == "json")
    {
        return DiagOutputFormat::Json;
    }
    return std::nullopt;
}

inline std::optional<ProfileOutputFormat> parse_profile_output_format(
    std::string_view raw
)
{
    if (raw == "text")
    {
        return ProfileOutputFormat::Text;
    }
    if (raw == "json")
    {
        return ProfileOutputFormat::Json;
    }
    return std::nullopt;
}

inline std::optional<std::size_t> parse_size(std::string_view s)
{
    std::size_t out = 0;
    const char* begin = s.data();
    const char* end = s.data() + s.size();
    const auto res = std::from_chars(begin, end, out);
    if (res.ec != std::errc{} || res.ptr != end)
    {
        return std::nullopt;
    }
    return out;
}

inline std::optional<std::uint64_t> parse_u64(std::string_view s)
{
    std::uint64_t out = 0;
    const char* begin = s.data();
    const char* end = s.data() + s.size();
    const auto res = std::from_chars(begin, end, out);
    if (res.ec != std::errc{} || res.ptr != end)
    {
        return std::nullopt;
    }
    return out;
}

// Freestanding --link optimization level (issue #291): the GCC -O flag
// suffix. The default ("2") is applied by the caller when the flag is
// absent; this only validates an explicit value.
inline bool is_valid_opt_level(std::string_view level)
{
    return level == "0" || level == "1" || level == "2" ||
           level == "3" || level == "s" || level == "z";
}

inline std::string rooted_entry_path(
    const std::optional<std::filesystem::path>& root,
    std::string entry_path
)
{
    if (root.has_value() && // GCOVR_EXCL_BR_LINE
        !std::filesystem::path(entry_path) // GCOVR_EXCL_BR_LINE: path-temporary construction residual (root-absent, relative, and absolute combos all driven); the path-ctor internal edge has no source-level arm
             .is_absolute()) // GCOVR_EXCL_BR_LINE: unwind-only
    {
        entry_path = (*root / entry_path).string();
    }
    return entry_path;
}

} // namespace curlee::cli::cli_detail
