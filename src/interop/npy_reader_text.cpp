// SPDX-License-Identifier: Apache-2.0
#include <bit>
#include <cstddef>
#include <cstdint>
#include <curlee/interop/npy_reader.h>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

namespace curlee::interop::npy_detail
{

[[nodiscard]] std::optional<std::uint64_t> parse_digits(std::string_view text)
{
    if (text.empty() || text.size() > 20)
    {
        return std::nullopt;
    }
    std::uint64_t value = 0;
    for (const char c : text)
    {
        if (c < '0' || c > '9') // GCOVR_EXCL_LINE: dead: see DictParser 237-41
        {
            return std::nullopt; // GCOVR_EXCL_LINE: dead: see above
        }
        const std::uint64_t digit = static_cast<std::uint64_t>(c - '0');
        if (value > (std::numeric_limits<std::uint64_t>::max() - digit) / 10)
        {
            return std::nullopt;
        }
        value = value * 10 + digit;
    }
    return value;
}

// Render an untrusted header field for a diagnostic. Printable ASCII is
// echoed verbatim except backslash and single-quote (which would break out
// of the quoting); every other byte becomes its `\xNN` escape, and the
// result is capped. A crafted descriptor therefore cannot smuggle terminal
// control sequences or an unbounded blob into the message (issue #311 I-A
// review).
[[nodiscard]] std::string sanitize_for_diagnostic(std::string_view raw)
{
    constexpr std::size_t kMaxBytes = 48;
    const std::size_t shown = raw.size() < kMaxBytes ? raw.size() : kMaxBytes;
    std::string out;
    out.reserve(shown);
    static constexpr char kHex[] = "0123456789abcdef";
    for (std::size_t i = 0; i < shown; ++i)
    {
        const unsigned char b = static_cast<unsigned char>(raw[i]);
        if (b >= 0x20 && b < 0x7F && // GCOVR_EXCL_BR_LINE: pre-filtered
            b != '\\' && b != '\'') // GCOVR_EXCL_BR_LINE: unreachable: quote never reaches here; others driven
        {
            out.push_back(static_cast<char>(b));
            continue;
        }
        out.push_back('\\');
        out.push_back('x');
        out.push_back(kHex[(b >> 4) & 0xF]);
        out.push_back(kHex[b & 0xF]);
    }
    if (raw.size() > shown)
    {
        out += "...";
    }
    return out;
}

[[nodiscard]] std::optional<std::string>
check_npy_float_finite(NpyKind kind, std::uint64_t value, std::size_t index)
{
    if (kind == NpyKind::F32 && (value & 0x7F800000ULL) == 0x7F800000ULL)
    {
        return "ingest: non-finite element " + std::to_string(index) +
               " in '<f4' payload (" +
               ((value & 0x7FFFFFULL) != 0 ? "NaN" : "Inf") +
               " is not allowed in ingested float data)";
    }
    if (kind == NpyKind::F64 &&
        (value & 0x7FF0000000000000ULL) == 0x7FF0000000000000ULL)
    {
        return "ingest: non-finite element " + std::to_string(index) +
               " in '<f8' payload (" +
               ((value & 0x000FFFFFFFFFFFFFULL) != 0 ? "NaN" : "Inf") +
               " is not allowed in ingested float data)";
    }
    return std::nullopt;
}

} // namespace curlee::interop::npy_detail

namespace curlee::interop
{

double npy_float_element_value(std::uint64_t raw_bits, NpyKind kind)
{
    if (kind == NpyKind::F32)
    {
        return static_cast<double>(
            std::bit_cast<float>(static_cast<std::uint32_t>(raw_bits)));
    }
    if (kind == NpyKind::F64)
    {
        return std::bit_cast<double>(raw_bits);
    }
    return 0.0;
}

} // namespace curlee::interop
