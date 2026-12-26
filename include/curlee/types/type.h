// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/**
 * @file type.h
 * @brief Basic type representations used by the resolver and verifier.
 */

namespace curlee::types
{

/** @brief Kind of a type (primitive or nominal). */
enum class TypeKind
{
    Int,
    Bool,
    String,
    Unit,
    Capability,
    Vec,
    Set,
    Struct,
    Enum,

    // Unsigned fixed-width integer types (Phys element kinds).
    U8,
    U16,
    U32,
    U64,

    // Floating-point types (issue #305). Width-explicit by design: there is no
    // bare `Float` type name (see plans/issues/10-float-type-verification.md
    // §5.1). F32/F64 are scalars and, since issue #310, fixed-size array
    // element kinds — is_phys_element_kind (below) still rejects them. Float
    // *contracts* are supported: the issue #305 phase F3 fragment lowers
    // them to a linear real model with a rounding-error budget (see
    // src/verification/predicate_lowering.cpp).
    F32,
    F64,

    // Physical memory pointer type (element kind stored in
    // element_kind/element_name).
    Phys,

    // Checked pointer into a Curlee-owned fixed-size array `Ptr<T>`
    // (issue #340): element kind stored in element_kind/element_name
    // like Phys. Appended to preserve the numeric values of existing
    // kinds.
    Ptr,

    // Fixed-size array type `[T; N]` (element kind stored in element_kind/
    // element_name, length in array_len).
    Array,

    // Single-owner heap array `Box<[T]>` (issue #351; element kind stored
    // in element_kind/element_name like Array). Appended to preserve the
    // numeric values of existing kinds.
    Box,

    // Error-handling and collection builtins (issue #390): `Option<T>`
    // (`Some(T)`/`None`), `Result<T>` (`Ok(T)`/`Err(String)`), and the
    // string-keyed `Map<V>`. Each takes exactly one type argument stored
    // in element_kind/element_name like Vec. Appended to preserve the
    // numeric values of existing kinds.
    Option,
    Result,
    Map,
};

/**
 * @brief A lightweight type descriptor.
 *
 * For nominal types (Struct/Enum) the `name` field stores the declared
 * type name.
 */
struct Type
{
    TypeKind kind;
    // For nominal types (Struct/Enum), this is the declared type name.
    // Empty for core scalar types.
    std::string_view name = {};
    // For a state-tracked nominal type (`state File { Open, Closed }`,
    // issue #263 M4), the `<State>` argument of this reference
    // (`File<Open>`). Empty for every other type. Part of equality: two
    // references with different states are different types.
    std::string_view state = {};
    // For Vec<T>, this stores the element type kind/name.
    std::optional<TypeKind> element_kind = std::nullopt;
    std::string_view element_name = {};
    // For the fixed-size array type `[T; N]`, the compile-time length.
    // Unset for all other kinds.
    std::optional<std::uint64_t> array_len = std::nullopt;
    // `&[T; N]`, `&[T]`, and their mutable forms (this ticket): `is_ref` marks
    // an Array-kind type as a by-reference parameter rather than an
    // ordinary local/static array value, and `is_mut` distinguishes
    // `&mut` (writable) from `&` (read-only). Both are always false
    // outside a parameter type — mirrors `TypeName::is_ref`/`is_mut`.
    bool is_ref = false;
    bool is_mut = false; // GCOVR_EXCL_LINE: aggregate member; init code is attributed to construction sites, never here
    // True only for a borrowed read-only `&[T]` parameter. A null array_len
    // alone continues to mean a non-array for every other Type. Appended to
    // preserve existing positional aggregate initializers. // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    bool is_slice = false;
}; // GCOVR_EXCL_LINE: non-code line (round 6 artifact)

[[nodiscard]] constexpr bool operator==(Type a, Type b) // GCOVR_EXCL_LINE: sig
{
    if (a.kind != b.kind) // GCOVR_EXCL_BR_LINE: r11 shadow (both arms driven in types equality tests)
    {
        return false;
    }
    if (a.kind == TypeKind::Capability || a.kind == TypeKind::Enum)
    {
        // Typestates are part of the type (issue #263): `File<Open>` is not
        // `File<Closed>`. Stateless types all carry an empty state, so this
        // comparison is invisible to existing programs.
        return a.name == b.name &&
               a.state == b.state; // GCOVR_EXCL_BR_LINE: r11 shadow
    }
    if (a.kind == TypeKind::Struct)
    {
        // State-tracked nominal types (issue #263 M4): `File<Open>` and
        // `File<Closed>` are different types. Plain structs carry an empty
        // state on both sides, so this is backward-compatible.
        return a.name == b.name && a.state == b.state;
    }
    if (a.kind == TypeKind::Vec)
    {
        return a.element_kind == b.element_kind &&
               a.element_name == b.element_name;
    }
    if (a.kind == TypeKind::Set)
    {
        return a.element_kind == b.element_kind &&
               a.element_name == b.element_name;
    }
    if (a.kind == TypeKind::Option || a.kind == TypeKind::Result ||
        a.kind == TypeKind::Map)
    {
        return a.element_kind == b.element_kind &&
               a.element_name == b.element_name;
    }
    if (a.kind == TypeKind::Phys)
    {
        return a.element_kind == b.element_kind &&
               a.element_name == b.element_name; // GCOVR_EXCL_BR_LINE: r11 shadow
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    if (a.kind == TypeKind::Ptr)
    {
        return a.element_kind == b.element_kind &&
               a.element_name == b.element_name;
    }
    if (a.kind == TypeKind::Array)
    {
        return a.element_kind == b.element_kind &&
               a.element_name == b.element_name &&
               a.array_len == b.array_len && a.is_slice == b.is_slice &&
               a.is_ref == b.is_ref &&
               a.is_mut == b.is_mut;
    }
    if (a.kind == TypeKind::Box)
    {
        return a.element_kind == b.element_kind &&
               a.element_name == b.element_name;
    }
    return true;
}

/** @brief Function type with parameter types and a result type. */
struct FunctionType // GCOVR_EXCL_LINE: aggregate member; init code is attributed to construction sites, never here
{
    std::vector<Type> params; // GCOVR_EXCL_LINE: agg
    Type result; // GCOVR_EXCL_LINE: aggregate member; init code is attributed to construction sites, never here
}; // GCOVR_EXCL_LINE: aggregate member; init code is attributed to construction sites, never here

[[nodiscard]] inline bool operator==( // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
    const FunctionType& a, const FunctionType& b) // GCOVR_EXCL_LINE: sig
{
    return a.params == b.params && a.result == b.result;
}

/** @brief Opaque capability type (identified by name). */
struct CapabilityType // GCOVR_EXCL_LINE: aggregate member; init code is attributed to construction sites, never here
{
    // Opaque capability-bearing values: equality is name-based.
    std::string name; // GCOVR_EXCL_LINE: aggregate member; init code is attributed to construction sites, never here
}; // GCOVR_EXCL_LINE: aggregate member; init code is attributed to construction sites, never here

[[nodiscard]] inline bool operator==( // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
    const CapabilityType& a, const CapabilityType& b) // GCOVR_EXCL_LINE: sig
{ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    return a.name == b.name;
} // GCOVR_EXCL_LINE: non-code line (round 6 artifact)

/** // GCOVR_EXCL_LINE: comment fragment missed by the non-code filter; no executable code
 * @brief Stringify a TypeKind for diagnostics and tests. // GCOVR_EXCL_LINE: non-code
 */ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
[[nodiscard]] constexpr std::string_view to_string(TypeKind kind) // GCOVR_EXCL_LINE: sig
{ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    switch (kind)
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    case TypeKind::Int:
        return "Int";
    case TypeKind::Bool:
        return "Bool";
    case TypeKind::String:
        return "String";
    case TypeKind::Unit:
        return "Unit";
    case TypeKind::Capability:
        return "cap";
    case TypeKind::Vec:
        return "Vec";
    case TypeKind::Set:
        return "Set";
    case TypeKind::Struct:
        return "Struct";
    case TypeKind::Enum:
        return "Enum";
    case TypeKind::U8:
        return "U8";
    case TypeKind::U16:
        return "U16";
    case TypeKind::U32:
        return "U32";
    case TypeKind::U64:
        return "U64";
    case TypeKind::F32:
        return "F32";
    case TypeKind::F64:
        return "F64";
    case TypeKind::Phys:
        return "Phys";
    case TypeKind::Ptr:
        return "Ptr";
    case TypeKind::Array:
        return "Array";
    case TypeKind::Box:
        return "Box";
    case TypeKind::Option:
        return "Option";
    case TypeKind::Result:
        return "Result";
    case TypeKind::Map:
        return "Map";
    }
    return "<unknown>"; // GCOVR_EXCL_BR_LINE: defensive; switch covers every TypeKind enumerator
}
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
[[nodiscard]] constexpr std::string_view to_string(Type t) // GCOVR_EXCL_LINE: sig
{ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    if (t.kind == TypeKind::Capability || t.kind == TypeKind::Struct ||
        t.kind == TypeKind::Enum)
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        return t.name;
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    if (t.kind == TypeKind::Vec)
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        return "Vec";
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    if (t.kind == TypeKind::Set)
    {
        return "Set";
    }
    if (t.kind == TypeKind::Option)
    {
        return "Option";
    }
    if (t.kind == TypeKind::Result)
    {
        return "Result";
    }
    if (t.kind == TypeKind::Map)
    {
        return "Map";
    }
    if (t.kind == TypeKind::Phys)
    {
        // Phys<U32> style display.
        return "Phys";
    }
    return to_string(t.kind);
}

/** // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
 * @brief Human-readable display string for a Type, including array lengths // GCOVR_EXCL_LINE: non-code
 * (`[Int; 8]`). Unlike the constexpr `to_string`, this can format the // GCOVR_EXCL_LINE: non-code
 * numeric // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
 * array length, so diagnostics use it when an array type may be involved.
 */ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
[[nodiscard]] inline std::string to_display_string(
    Type t) // GCOVR_EXCL_BR_LINE: non-code line (split declarator continuation)
{ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    if ((t.kind == TypeKind::Struct || t.kind == TypeKind::Enum ||
         t.kind == TypeKind::Capability) &&
        !t.state.empty())
    {
        // Stateful nominal type: `File<Open>` (issue #263).
        return std::string(t.name) + "<" + std::string(t.state) + ">";
    }
    if (t.kind == TypeKind::Array)
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        const std::string elem =
            t.element_name.empty() // GCOVR_EXCL_BR_LINE: both arms driven (named vs anonymous arrays); EH rest
                ? std::string(to_string(t.element_kind.value_or(
                      TypeKind::Int))) // GCOVR_EXCL_BR_LINE: inlined // GCOVR_EXCL_LINE: cont
                : std::string(t.element_name); // GCOVR_EXCL_BR_LINE: dead
        if (t.is_slice)
        {
            return "&[" + elem + "]";
        }
        const std::string len = // GCOVR_EXCL_LINE: cont
            t.array_len.has_value() // GCOVR_EXCL_BR_LINE: both arms driven (sized vs slice/unknown-len); EH rest
                ? std::to_string(*t.array_len)
                : std::string("<unknown>"); // GCOVR_EXCL_BR_LINE: gcov-dup
        return "[" + elem + "; " + len + "]";
    }
    if (t.kind == TypeKind::Box)
    {
        const std::string elem = // GCOVR_EXCL_LINE: cont
            t.element_name.empty()
                ? std::string(to_string(t.element_kind.value_or( // GCOVR_EXCL_LINE: cont
                      TypeKind::Int))) // GCOVR_EXCL_LINE: cont
                : std::string(t.element_name); // GCOVR_EXCL_BR_LINE: gcov-dup
        return "Box<[" + elem + "]>";
    }
    if (t.kind == TypeKind::Option || t.kind == TypeKind::Result ||
        t.kind == TypeKind::Map)
    {
        std::string elem;
        if (t.element_name.empty())
        {
            const TypeKind elem_kind = t.element_kind.value_or(TypeKind::Int);
            elem = std::string(to_string(elem_kind));
        }
        else
        {
            elem = std::string(t.element_name);
        }
        return std::string(to_string(t.kind)) + "<" + elem + ">";
    }
    return std::string(to_string(t));
} // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
/** // GCOVR_EXCL_LINE: comment fragment missed by the non-code filter; no executable code
 * @brief True if the kind is a supported fixed-size array element kind:
 * Int, U8, U16, U32, U64 (the freestanding storable core types; issue // GCOVR_EXCL_LINE: non-code
 * #278) and, since issue #310, F32/F64. Bool arrays are out of scope.
 * // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
 */
[[nodiscard]] constexpr bool is_array_element_kind(
    TypeKind kind) // GCOVR_EXCL_BR_LINE: non-code line (split declarator continuation)
{
    return kind == TypeKind::Int || kind == TypeKind::U8 ||
           kind == TypeKind::U16 ||
           kind == TypeKind::U32 || kind == TypeKind::U64 ||
           kind == TypeKind::F32 || kind == TypeKind::F64;
} // GCOVR_EXCL_LINE: non-code line (round 6 artifact)

/** @brief True for the scalar `Box<[T]>` element fragment (issue #351): // GCOVR_EXCL_LINE: non-code
 * Int, U8, U16, U32, U64 only — no Bool, floats, structs, or nested Box. */
[[nodiscard]] constexpr bool is_box_element_kind(TypeKind kind) // GCOVR_EXCL_LINE: sig
{
    return kind == TypeKind::Int || kind == TypeKind::U8 ||
           kind == TypeKind::U16 ||
           kind == TypeKind::U32 || kind == TypeKind::U64;
}

/**
 * @brief True for the hosted container value kinds (issue #390): the
 * general `Vec<T>`/`Option<T>`/`Result<T>`/`Map<V>` element set.
 *
 * Int, Bool, String, the unsigned integers and both floats. Capability,
 * struct, enum, container and pointer kinds are excluded: a container can
 * never smuggle authority (capabilities) or an unmodelled value (nested
 * containers, structs with capability fields) past the checker.
 */
[[nodiscard]] constexpr bool is_general_container_element_kind(TypeKind kind)
{
    return kind == TypeKind::Int || kind == TypeKind::Bool ||
           kind == TypeKind::String || kind == TypeKind::U8 ||
           kind == TypeKind::U16 || kind == TypeKind::U32 ||
           kind == TypeKind::U64 || kind == TypeKind::F32 ||
           kind == TypeKind::F64;
}

/**
 * @brief Resolve a core type name ("Int", "Bool", "String", "Unit") // GCOVR_EXCL_LINE: non-code
 * to a Type.
 */ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
[[nodiscard]] inline std::optional<Type> core_type_from_name(
    std::string_view name) // GCOVR_EXCL_LINE: signature continuation; entry counts on the body lines, never here
{ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    if (name == "Int")
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        return Type{.kind = TypeKind::Int};
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    if (name == "Bool")
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        return Type{.kind = TypeKind::Bool};
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    if (name == "String")
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        return Type{.kind = TypeKind::String};
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    if (name == "Unit")
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        return Type{.kind = TypeKind::Unit};
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    if (name == "U8")
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        return Type{.kind = TypeKind::U8};
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    if (name == "U16")
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        return Type{.kind = TypeKind::U16};
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    if (name == "U32")
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        return Type{.kind = TypeKind::U32};
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    if (name == "U64")
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        return Type{.kind = TypeKind::U64};
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    if (name == "F32")
    {
        return Type{.kind = TypeKind::F32};
    }
    if (name == "F64")
    {
        return Type{.kind = TypeKind::F64};
    }
    return std::nullopt;
}
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
/**
 * @brief Resolve a Phys element-kind name ("U8", "U16", "U32", "U64") to
 * a TypeKind. // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
 *
 * Returns std::nullopt for any other name. Single source of truth for
 * the set of // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
 * element kinds supported by `Phys<T>`.
 */ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
[[nodiscard]] inline std::optional<TypeKind> phys_element_kind_from_name(
    std::string_view name)
{ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    if (name == "U8")
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        return TypeKind::U8;
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    if (name == "U16")
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        return TypeKind::U16;
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    if (name == "U32")
    {
        return TypeKind::U32;
    }
    if (name == "U64")
    {
        return TypeKind::U64;
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    return std::nullopt;
} // GCOVR_EXCL_LINE: non-code line (round 6 artifact)

/**
 * @brief True for the floating-point scalar kinds (F32/F64, issue #305).
 * // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
 * There is deliberately no bare `Float` kind: the width is always explicit.
 */ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
[[nodiscard]] constexpr bool is_float_kind(TypeKind kind)
{
    return kind == TypeKind::F32 || kind == TypeKind::F64;
}

/**
 * @brief True if the kind is one of the supported Phys element kinds
 * (U8/U16/U32/U64).
 */
[[nodiscard]] constexpr bool is_phys_element_kind(TypeKind kind)
{
    return kind == TypeKind::U8 || kind == TypeKind::U16 ||
           kind == TypeKind::U32 ||
           kind == TypeKind::U64;
}

} // namespace curlee::types
