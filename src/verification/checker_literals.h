// SPDX-License-Identifier: Apache-2.0
#pragma once

// Internal Int-literal helpers for the verifier (issues #276, #278).
// Extracted from checker.cpp so that translation unit stops carrying a
// grab-bag of lexeme utilities. Not a public interface.
#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <curlee/lexer/token.h>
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
        if (c < '0' || c > '9') // GCOVR_EXCL_BR_LINE: r10 inlined stdlib; no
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
        cleaned.size() > 2 && cleaned[0] == '0' && // GCOVR_EXCL_BR_LINE: r10
        (cleaned[1] == 'x' || cleaned[1] == 'X'); // GCOVR_EXCL_BR_LINE: r10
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
// 2^64 stay exact. Used by int_literal_to_decimal (below) to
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
}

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
}

// Value of one digit character in `base`, or -1 when it is not a
// digit of that base. Letters only count in hex.
inline int digit_value(char ch, int base)
{
    if (ch >= '0' && ch <= '9') // GCOVR_EXCL_BR_LINE: r9 shadowed arm
    {
        return ch - '0';
    }
    if (base == 16 && ch >= 'a' && ch <= 'f')
    {
        return ch - 'a' + 10;
    }
    if (base == 16 && ch >= 'A' && ch <= 'F') // GCOVR_EXCL_BR_LINE: r9
    {
        return ch - 'A' + 10;
    }
    return -1;
}

// True when the lexeme opens with a hex prefix marker (`0x`/`0X`).
// Split out of int_literal_to_decimal so the prefix test reads as one
// named predicate; every arm is driven by the literal-conversion tests
// except the trailing neither-`x`-nor-`X` arm, which the lexer and
// parser never produce (same r9 shadowed arm as before the split).
inline bool has_hex_prefix(std::string_view lexeme)
{
    if (lexeme.size() <= 2)
    {
        return false;
    }
    if (lexeme[0] != '0')
    {
        return false;
    }
    const char tag = lexeme[1];
    return tag == 'x' || tag == 'X'; // GCOVR_EXCL_BR_LINE: r9 shadowed
}

/**
 * @brief Convert an Int literal lexeme to a plain decimal numeral string.
 *
 * Accepts the two IntExpr lexeme forms the parser can produce: decimal
 * digits with optional '_' separators (IntLiteral) and hex literals
 * (0x.../0X...) with optional '_' separators (PhysAddrLiteral). Z3's numeral
 * parser accepts plain decimal numerals only — not '0x' prefixes or '_'
 * separators — so non-decimal lexemes must be converted before int_val().
 *
 * The conversion is arbitrary precision: unlike parse_port_literal (which
 * returns uint64_t and is used where ports are known to be 16-bit), this
 * never routes through a fixed-width integer, so lexemes at or above 2^64
 * (e.g. `0x1_0000_0000_0000_0000` or `18_446_744_073_709_551_616`) convert
 * exactly and verify like their plain-decimal form (issue #276 review
 * round 2). Returns nullopt for malformed lexemes (empty, bare "0x", no
 * digits, or a digit outside the base).
 */
inline std::optional<std::string>
int_literal_to_decimal(std::string_view lexeme)
{
    if (lexeme.empty())
    {
        return std::nullopt;
    }
    int base = 10;
    std::string_view digits = lexeme;
    if (has_hex_prefix(lexeme))
    {
        base = 16;
        digits = lexeme.substr(2);
    }
    const std::string stripped = curlee::lexer::strip_underscores(digits);
    std::string value = "0";
    bool any_digit = false;
    for (const char ch : stripped)
    {
        const int digit = digit_value(ch, base);
        if (digit < 0 || digit >= base) // GCOVR_EXCL_BR_LINE: r9 shadowed
        {
            return std::nullopt;
        }
        any_digit = true;
        value = mul_decimal_small(value, static_cast<unsigned>(base));
        if (digit != 0)
        {
            value = add_decimal_small(value, static_cast<unsigned>(digit));
        }
    }
    if (!any_digit)
    {
        return std::nullopt;
    }
    return value;
}

} // namespace curlee::verification::checker_detail
