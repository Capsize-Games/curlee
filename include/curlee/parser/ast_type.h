// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <curlee/source/span.h>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/**
 * @file ast_type.h
 * @brief Type-name representation shared by the AST families.
 */

namespace curlee::parser
{

/** @brief A (possibly qualified) type name with its source span. */
struct TypeName
{
    curlee::source::Span span;
    bool is_capability = false;
    std::string_view name;
    std::optional<std::string_view> type_arg;

    // For the fixed-size array form `[T; N]`, the compile-time length as a
    // decimal string. When set, `name` holds the element type name
    // (Int/U8/U16/U32/U64) and `type_arg` is unused. N is normally the source
    // literal lexeme, but with `--define` build constants (issue #296) it is
    // the CONSTANT-FOLDED decimal value of an expression over build constants
    // and literals (e.g. `[U32; ASSET_W * ASSET_H]` folds to `"16384"`), so a
    // plain owning string (not a source slice) is required. This is the MVP
    // array form (issue #278): freestanding-local `let` bindings and
    // module-level `static` arrays. Default-initialized so pre-existing
    // designated initializers that omit the new member do not trip
    // -Wmissing-field-initializers.
    std::optional<std::string> array_len = std::nullopt;

    // `&[T; N]`, `&[T]`, and their mutable forms (this ticket): `is_ref`
    // marks a borrowed array/slice parameter (only meaningful together
    // with `is_array()`; a reference to a scalar is out of scope), and
    // `is_mut` distinguishes `&mut` (writable) from `&` (read-only).
    // Never set outside a parameter type — a `let`/`static`/`const`
    // array's own `TypeName` is never a reference.
    bool is_ref = false;
    bool is_mut = false;

    // A length-symbolic slice parameter (`&[T]`), distinct from a
    // fixed-size array (with array_len) and from a non-array type.
    // Appended to preserve the meaning of existing positional aggregate
    // initializers. // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    bool is_slice = false;

    // `Box<[T]>` single-owner heap array (issue #351): `name` is "Box" and
    // `type_arg` holds the element type name. Appended to preserve the
    // meaning of existing positional aggregate initializers.
    bool is_box = false;

    // Typestate arguments (`File<Open>`, issue #263): the state names in
    // angle brackets after a nominal type. Mirrors `type_arg` (which keeps
    // the first argument for the Vec/Phys generic machinery); the type
    // checker consults this list only when the base name declares a `state`
    // machine, so `Vec<Int>` and `Phys<U32>` are unaffected. Empty for
    // every other type.
    std::vector<std::string_view> state_args;

    [[nodiscard]] bool is_array() const
    {
        return array_len.has_value() || is_slice;
    }

    // True when this names a value in a particular typestate (`File<Open>`).
    [[nodiscard]] bool has_state() const { return !state_args.empty(); }
};

} // namespace curlee::parser
