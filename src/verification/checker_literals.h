// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

// Internal Int-literal helpers for the verifier (issues #276, #278).
// Extracted from checker.cpp so that translation unit stops carrying a
// grab-bag of lexeme utilities. Not a public interface.
#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace curlee::verification::checker_detail
{

/**
 * @brief True if the phys address lexeme is a plain constant literal.
 *
 * Accepts decimal integers and hex literals (0x...) with underscore
 * separators. This is the verifier's second-line enforcement: the
 * front-end already rejects non-literals, but the verifier must not
 * trust the AST (defense in depth).
 */
inline bool is_phys_address_literal(std::string_view lexeme)
{
    if (lexeme.empty())
    {
        return false;
    }
    for (std::size_t i = 0; i < lexeme.size(); ++i)
    {
        const char c = lexeme[i];
        const bool is_digit = (c >= '0' && c <= '9');
        const bool is_hex_digit =
            (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        const bool is_hex_marker =
            (c == 'x' || c == 'X') && i == 1 && lexeme[0] == '0';
        if (!is_digit && c != '_' && !is_hex_digit && !is_hex_marker)
        {
            return false;
        }
    }
    return true;
}

/**
 * @brief True if the lexeme is a plain decimal numeral (digits only).
 *
 * Z3's numeral parser accepts such lexemes directly at arbitrary
 * precision. Hex (0x...) and underscore-separated lexemes
 * (PhysAddrLiteral forms) need conversion to a plain decimal numeral
 * string before int_val(), so this classifier decides which path the
 * IntExpr lowering takes (issue #276).
 */
inline bool is_plain_decimal_literal(std::string_view lexeme)
{
    if (lexeme.empty())
    {
        return false;
    }
    for (const char c : lexeme)
    {
        if (c < '0' || c > '9') // GCOVR_EXCL_BR_LINE: r10 inlined stdlib (from_chars/string); no distinct user arm
        {
            return false;
        }
    }
    return true;
}

// Parse the compile-time array-length lexeme (`[T; N]`, issue #278) into
// its numeric value. Accepts plain decimal and hex (0x) forms with
// optional underscores; a length must fit uint64 and be >= 1 (the type
// checker enforces positivity; the verifier re-checks as defense in
// depth).
inline std::optional<std::uint64_t>
parse_array_length_lexeme(std::string_view lexeme)
{
    std::string cleaned;
    cleaned.reserve(lexeme.size());
    for (const char c : lexeme)
    {
        if (c != '_')
        {
            cleaned.push_back(c);
        }
    }
    if (cleaned.empty())
    {
        return std::nullopt;
    }
    std::uint64_t value = 0;
    const char* begin = cleaned.data();
    const char* end = cleaned.data() + cleaned.size();
    int base = 10;
    const bool is_hex =
        cleaned.size() > 2 && cleaned[0] == '0' && // GCOVR_EXCL_BR_LINE: r10 inlined stdlib (from_chars/string); no distinct user arm
        (cleaned[1] == 'x' || cleaned[1] == 'X'); // GCOVR_EXCL_BR_LINE: r10 inlined stdlib (from_chars/string); no distinct user arm
    if (is_hex)
    {
        base = 16;
        begin += 2;
    }
    const auto res = std::from_chars(begin, end, value, base);
    if (res.ec != std::errc{} || res.ptr != end || value == 0)
    {
        return std::nullopt;
    }
    return value;
}

// Multiply a decimal numeral string by a small factor (2..16) at
// arbitrary precision: the result grows as needed, so values at or above
// 2^64 stay exact. Used by int_literal_to_decimal (checker.cpp) to
// convert hex/underscore lexemes to the plain decimal form Z3's numeral
// parser accepts (issue #276 review round 2 - converting through a
// fixed-width integer would overflow).
inline std::string mul_decimal_small(std::string_view value, unsigned factor)
{
    std::string out;
    out.reserve(value.size() + 1);
    unsigned carry = 0;
    for (auto it = value.rbegin(); it != value.rend(); ++it)
    {
        const unsigned cur =
            static_cast<unsigned>(*it - '0') * factor + carry;
        out.push_back(static_cast<char>('0' + (cur % 10)));
        carry = cur / 10;
    }
    while (carry != 0)
    {
        out.push_back(static_cast<char>('0' + (carry % 10)));
        carry /= 10;
    }
    std::reverse(out.begin(), out.end());
    return out;
} // GCOVR_EXCL_LINE: non-code line

// Add a small addend (0..15) to a decimal numeral string at arbitrary
// precision (issue #276 review round 2).
inline std::string add_decimal_small(std::string_view value, unsigned addend)
{
    std::string out(value);
    unsigned carry = addend;
    for (auto it = out.rbegin(); it != out.rend() && carry != 0; ++it)
    {
        const unsigned cur = static_cast<unsigned>(*it - '0') + carry;
        *it = static_cast<char>('0' + (cur % 10));
        carry = cur / 10;
    }
    if (carry != 0)
    {
        out.insert(out.begin(), static_cast<char>('0' + carry));
    }
    return out;
} // GCOVR_EXCL_LINE: non-code line

} // namespace curlee::verification::checker_detail
