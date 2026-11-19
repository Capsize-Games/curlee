// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

// Internal literal/type-widening helpers for the type checker, extracted
// from type_check.cpp to keep that translation unit focused. Not a public
// interface.
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <curlee/lexer/token.h>
#include <curlee/parser/ast.h>
#include <curlee/parser/ast_helpers.h>
#include <curlee/types/type.h>

namespace curlee::types::type_check_detail
{

using curlee::parser::ast_detail::collect_member_chain;
using curlee::parser::ast_detail::join_path;
using curlee::parser::Expr;
using curlee::parser::MemberExpr;
using curlee::parser::NameExpr;

// True for the unsigned fixed-width integer types that implicitly widen
// to Int in binary-operator contexts (issue #274): U8/U16/U32. U64 is
// excluded - widening a 64-bit unsigned value to Int is not
// value-preserving (out of scope for the MVP; see the issue).
inline bool is_widening_unsigned(TypeKind kind)
{
    return kind == TypeKind::U8 || kind == TypeKind::U16 ||
           kind == TypeKind::U32;
}

// True when a value of kind `from` may stand in for a `to`-typed position
// without an explicit conversion: `from` is U8/U16/U32 and `to` is Int.
// This is the SAME widening `is_widening_unsigned` already grants binary
// operators, extended to `let`, assignment, argument passing, return and
// array-index positions - every position a value can occupy without
// itself being an operator operand. U64 never widens
// (is_widening_unsigned already excludes it), so a `U64` value in any of
// these positions is still a hard type mismatch.
inline bool widens_to_int(TypeKind from, TypeKind to)
{
    return to == TypeKind::Int && is_widening_unsigned(from);
}

// True if an expression is a plain Int literal, unwrapping grouping
// parens (`32` or `(32)`). Used by the bitwise literal-adaptation rule: an
// Int literal operand adapts to the unsigned width of the other operand,
// mirroring how `port_outb(0x3F8, 0x48)` accepts an Int literal today
// (issue #274).
inline bool is_int_literal_expr(const Expr& e)
{
    if (std::get_if<curlee::parser::IntExpr>(&e.node) != nullptr)
    {
        return true;
    }
    if (const auto* group = std::get_if<curlee::parser::GroupExpr>(&e.node);
        group != nullptr && group->inner != nullptr)
    {
        return is_int_literal_expr(*group->inner);
    }
    return false;
}

// The underlying IntExpr of a plain Int literal, unwrapping grouping
// parens (`32` or `(32)`), or nullptr when the expression is not such a
// literal. Used by the U64 literal-adaptation rule (issue #277).
inline const curlee::parser::IntExpr* plain_int_literal(const Expr& e)
{
    const auto* lit = std::get_if<curlee::parser::IntExpr>(&e.node);
    if (lit != nullptr)
    {
        return lit;
    }
    if (const auto* group = std::get_if<curlee::parser::GroupExpr>(&e.node);
        group != nullptr && group->inner != nullptr)
    {
        return plain_int_literal(*group->inner);
    }
    return nullptr;
}

// True if the expression is a negated Int literal (`-32` or `-(32)`).
// Such an initializer has a compile-time-known NEGATIVE value, which is
// never value-preserving when widening Int -> U64 (issue #277).
inline bool is_negated_int_literal_expr(const Expr& e)
{
    const auto* un = std::get_if<curlee::parser::UnaryExpr>(&e.node);
    if (un == nullptr || un->op != curlee::lexer::TokenKind::Minus ||
        un->rhs == nullptr)
    {
        return false;
    }
    return plain_int_literal(*un->rhs) != nullptr;
}

// The underlying FloatExpr of a plain float literal, unwrapping grouping
// parens (`1.5` or `(1.5)`), or nullptr when the expression is not such a
// literal. Used for `const` float array elements (issue #310), mirroring
// plain_int_literal. Group/unary operands are always present by the
// parser invariant (the type checker dereferences them unchecked too).
inline const curlee::parser::FloatExpr* plain_float_literal(const Expr& e)
{
    if (const auto* lit = std::get_if<curlee::parser::FloatExpr>(&e.node);
        lit != nullptr)
    {
        return lit;
    }
    if (const auto* group = std::get_if<curlee::parser::GroupExpr>(&e.node);
        group != nullptr)
    {
        return plain_float_literal(*group->inner);
    }
    return nullptr;
}

// True if the expression is a negated float literal (`-1.5` or `-(1.5)`),
// mirroring is_negated_int_literal_expr for `const` float array elements.
inline bool is_negated_float_literal_expr(const Expr& e)
{
    const auto* un = std::get_if<curlee::parser::UnaryExpr>(&e.node);
    if (un == nullptr || un->op != curlee::lexer::TokenKind::Minus)
    {
        return false;
    }
    return plain_float_literal(*un->rhs) != nullptr;
}

// Issue #277: parse a plain Int literal lexeme (decimal or 0x-hex, with
// optional '_' separators) into its numeric magnitude. Returns
// std::nullopt when the lexeme is not a valid literal or overflows
// uint64_t.
inline std::optional<std::uint64_t>
parse_int_literal_value(std::string_view lexeme)
{
    std::string cleaned =
        curlee::lexer::strip_underscores(lexeme);
    std::uint64_t value = 0;
    const char* begin = cleaned.data();
    const char* end = cleaned.data() + cleaned.size();
    int base = 10;
    if (cleaned.size() > 2 && cleaned[0] == '0' &&
        (cleaned[1] == 'x' || cleaned[1] == 'X')) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
    {
        base = 16;
        begin += 2;
    }
    const auto res = std::from_chars(begin, end, value, base);
    if (res.ec != std::errc{} || res.ptr != end)
    {
        return std::nullopt;
    }
    return value;
}

// Result of the Int -> U64 widening gate (issue #277) for a binding
// position (`let` initializer or struct-literal field).
struct U64WidenCheck
{
    // Whether the Int -> U64 widening is accepted for this initializer.
    bool ok = false;
    // True when the initializer is a compile-time-known literal (plain or
    // negated) whose VALUE is what rejected the widening - distinguishes
    // the out-of-range diagnostic from a plain type mismatch.
    bool is_literal = false;
};

// Issue #277: can an Int-typed initializer construct a U64 value? Int ->
// U64 widening is allowed when the value is (or can be) value-preserving:
// a compile-time-known literal must satisfy 0 <= v < 2^32 - all joeos
// physical addresses are 32-bit, and the MVP models U64 as its Int value
// with no wraparound, so a larger literal is a hard error rather than a
// silent truncation. Non-literal Int initializers widen unconditionally
// (their value is not known at compile time; the program is responsible
// for staying in the supported range).
inline U64WidenCheck u64_widening_from_int(const Type& declared,
                                           const Type& init,
                                           const Expr& value)
{
    if (declared.kind != TypeKind::U64 || init.kind != TypeKind::Int)
    {
        return {};
    }
    constexpr std::uint64_t kMaxU64Widen = (std::uint64_t{1} << 32);
    if (const auto* lit = plain_int_literal(value); lit != nullptr)
    {
        const auto magnitude = parse_int_literal_value(lit->lexeme);
        return U64WidenCheck{
            .ok = magnitude.has_value() && *magnitude < kMaxU64Widen, // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            .is_literal = true};
    }
    if (is_negated_int_literal_expr(value))
    {
        return U64WidenCheck{.ok = false, .is_literal = true};
    }
    return U64WidenCheck{.ok = true};
}

// True if the expression is a fixed-size array repeat literal `[v; N]`
// whose repeat value is a plain Int literal (parentheses unwrapped), e.g.
// `[0; 8]`. Used by the Int-literal -> unsigned element adaptation for
// array lets (mirrors the port_outb/Phys.write unsigned-literal rule,
// issue #278).
inline bool is_array_repeat_int_literal(const Expr& e)
{
    const auto* arr =
        std::get_if<curlee::parser::ArrayLiteralExpr>(&e.node);
    if (arr == nullptr || arr->value == nullptr)
    {
        return false;
    }
    return plain_int_literal(*arr->value) != nullptr;
}

// The list-literal counterpart of is_array_repeat_int_literal: true if
// every element of `[e0, e1, ..., eN]` is a plain Int literal, e.g.
// `[0, 1, 2]`. Used by the same Int-literal -> unsigned element
// adaptation, extended to the list form.
inline bool is_array_list_int_literals(const Expr& e)
{
    const auto* arr =
        std::get_if<curlee::parser::ArrayLiteralExpr>(&e.node);
    if (arr == nullptr || !arr->is_list || arr->list_elements.empty())
    {
        return false;
    }
    for (const auto& el : arr->list_elements)
    {
        if (plain_int_literal(el) == nullptr)
        {
            return false;
        }
    }
    return true;
}

// True if a lexeme is a plain compile-time integer literal: decimal
// digits, hex (0x...) form, with optional underscore separators. Used for
// phys() addresses and port I/O ports (both must be constants).
inline bool is_constant_int_literal(std::string_view lexeme)
{
    if (lexeme.empty())
    {
        return false;
    }
    for (std::size_t i = 0; i < lexeme.size(); ++i)
    {
        const char c = lexeme[i];
        const bool is_digit = (c >= '0' && c <= '9'); // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
        const bool is_hex_digit =
            (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        const bool is_hex_marker =
            (c == 'x' || c == 'X') && i == 1 && lexeme[0] == '0'; // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
        if (!is_digit && c != '_' && !is_hex_digit && !is_hex_marker)
        {
            return false;
        }
    }
    return true;
}

struct Scope
{
    std::unordered_map<std::string_view, Type> vars;

    // Names in this scope that are not assignable: parameters and ghost
    // snapshot bindings. Parameters cannot be reassigned because
    // call-site ensures inheritance assumes a callee's parameters keep
    // their entry values (post_ctx binds callee param names to the
    // caller's argument expressions); ghost snapshots freeze a pre-state
    // value and must never be mutated. Assignment targets are therefore
    // limited to local `let` bindings (MVP semantics, documented in
    // docs/loop-contracts.md).
    std::unordered_set<std::string_view> read_only;
};

} // namespace curlee::types::type_check_detail
