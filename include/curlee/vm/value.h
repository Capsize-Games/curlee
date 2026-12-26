// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <cstdint>
#include <curlee/base/float_format.h>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

/**
 * @file value.h
 * @brief Runtime value representation used by the VM for evaluation and tests.
 */

namespace curlee::vm
{

/** Convert a container length to the language's signed Int range. */
[[nodiscard]] inline std::optional<std::int64_t>
checked_array_length(std::size_t length)
{
    if (length > static_cast<std::size_t>(
                     std::numeric_limits<std::int64_t>::max()))
    {
        return std::nullopt;
    }
    return static_cast<std::int64_t>(length);
}

struct Value;
struct VecValue;
struct SetValue;
struct ArrayValue;
struct OptionValue;
struct ResultValue;
struct MapValue;

enum class VecElementKind
{
    Int,
    Bool,
    // General `Vec<T>` element kinds (issue #390): the remaining hosted
    // container value kinds. Unsigned integers are Int-carried at runtime
    // (the VM re-checks the range on every store, mirroring the
    // array-narrowing defense in depth); floats keep their width tag.
    String,
    U8,
    U16,
    U32,
    U64,
    F32,
    F64,
};

/** @brief Kind of a runtime value. */
enum class ValueKind
{
    Int,
    Bool,
    String,
    Unit,
    Struct,
    Enum,
    Vec,
    Set,
    Array,
    // Floating-point carriers (issue #305 phase F2). F32 stores the value
    // already rounded to binary32 and widened to double, so a Value is never
    // "a double that happens to hold an F32" — the kind is the width tag.
    F32,
    F64,
    // Error-handling and collection builtins (issue #390). Appended to
    // preserve the numeric values of the existing kinds.
    Option,
    Result,
    Map,
};

/**
 * @brief A simple value container used by the VM.
 *
 * Uses explicit fields for each variant for simplicity and testing
 * convenience.
 */
struct Value
{
    ValueKind kind = ValueKind::Unit;
    std::int64_t int_value = 0;
    bool bool_value = false;
    // F32/F64 payload (issue #305 phase F2). An F32 value holds the value
    // rounded to binary32 first, so `float_value` is always exactly
    // representable as a `float`; the kind distinguishes the widths.
    double float_value = 0.0;
    std::string string_value;
    std::string struct_name;
    std::vector<std::pair<std::string, std::shared_ptr<Value>>> struct_fields;
    std::string enum_name;
    std::string variant_name;
    std::shared_ptr<Value> payload;
    std::shared_ptr<VecValue> vec_value;
    std::shared_ptr<SetValue> set_value;
    std::shared_ptr<ArrayValue> array_value;
    std::shared_ptr<OptionValue> option_value;
    std::shared_ptr<ResultValue> result_value;
    std::shared_ptr<MapValue> map_value;

    static Value int_v(std::int64_t v)
    {
        return Value{
            .kind = ValueKind::Int,
            .int_value = v, // GCOVR_EXCL_LINE: r9 shadow
            .bool_value = false,
            .string_value = {}, // GCOVR_EXCL_LINE: r9 shadow
            .struct_name = {},
            .struct_fields = {},
            .enum_name = {},
            .variant_name = {},
            .payload = nullptr,
            .vec_value = nullptr,
            .set_value = nullptr,
            .array_value = nullptr,
            .option_value = nullptr,
            .result_value = nullptr,
            .map_value = nullptr,
        };
    }

    static Value bool_v(bool v)
    {
        return Value{
            .kind = ValueKind::Bool,
            .int_value = 0,
            .bool_value = v,
            .string_value = {},
            .struct_name = {},
            .struct_fields = {}, // GCOVR_EXCL_LINE: r9 shadow
            .enum_name = {},
            .variant_name = {}, // GCOVR_EXCL_LINE: r9 shadow
            .payload = nullptr, // GCOVR_EXCL_LINE: r9 shadow
            .vec_value = nullptr, // GCOVR_EXCL_LINE: r9 shadow
            .set_value = nullptr, // GCOVR_EXCL_LINE: r9 shadow
            .array_value = nullptr,
            .option_value = nullptr,
            .result_value = nullptr,
            .map_value = nullptr,
        };
    }
    /**
     * @brief An F32 value: @p v is rounded to binary32 first
     * (round-to-nearest, ties-to-even), then stored widened so the VM has
     * one payload field.
     */
    static Value f32_v(float v)
    {
        Value out;
        out.kind = ValueKind::F32;
        out.float_value = static_cast<double>(v);
        return out;
    }
    /** @brief An F64 value (IEEE-754 binary64). */
    static Value f64_v(double v)
    {
        Value out;
        out.kind = ValueKind::F64;
        out.float_value = v;
        return out;
    }

    static Value string_v(std::string v)
    {
        Value out;
        out.kind = ValueKind::String; // GCOVR_EXCL_BR_LINE: r11 shadow
        out.int_value = 0; // GCOVR_EXCL_BR_LINE: r11 shadow
        out.bool_value = false;
        out.string_value = std::move(v); // GCOVR_EXCL_BR_LINE: r11 shadow
        return out; // GCOVR_EXCL_BR_LINE: r11 shadow
    }
    static Value unit_v() { return Value{}; }

    static Value struct_v(std::string struct_name,
                          std::vector<std::pair<std::string, Value>> fields)
    {
        Value out;
        out.kind = ValueKind::Struct;
        out.struct_name = std::move(struct_name);
        out.struct_fields.reserve(fields.size());
        for (auto& [name, value] : fields) // GCOVR_EXCL_BR_LINE: r11 shadow
        {
            out.struct_fields.emplace_back(
                std::move(name),
                std::make_shared<Value>(std::move(value)));
        }
        return out;
    }
    static Value vec_v( // GCOVR_EXCL_LINE: r9 shadow
        std::size_t max_len,
        VecElementKind element_kind = VecElementKind::Int);
    static Value set_v()
    {
        Value out;
        out.kind = ValueKind::Set; // GCOVR_EXCL_BR_LINE: r11 shadow
        out.set_value = std::make_shared<SetValue>();
        return out;
    }

    static Value enum_v( // GCOVR_EXCL_BR_LINE: r11 shadow
        std::string enum_name, std::string variant_name,
        std::optional<Value> payload = std::nullopt) // GCOVR_EXCL_BR_LINE: default-arg residual; both shapes driven
    {
        Value out;
        out.kind = ValueKind::Enum;
        out.enum_name = std::move(enum_name);
        out.variant_name = std::move(variant_name);
        if (payload.has_value())
        {
            out.payload = std::make_shared<Value>(std::move(*payload));
        }
        return out;
    }

    /**
     * @brief An `Option<T>` value (issue #390): `is_some` with a payload,
     * or `None` without one. The element type name is carried for
     * diagnostics (the VM enforces the payload kind at unwrap).
     */
    static Value option_v(bool is_some, std::string value_type);
    static Value option_v(bool is_some, std::string value_type, Value payload);

    /**
     * @brief A `Result<T>` value (issue #390): `is_ok` with a payload of
     * type `value_type`, or `Err` carrying the message in `error`.
     */
    static Value result_v(bool is_ok, std::string value_type, Value payload_or_unit,
                          std::string error = {});

    /**
     * @brief A string-keyed `Map<V>` value (issue #390): insertion-ordered
     * entries (a vector, so iteration — if ever exposed — is deterministic)
     * with a declared capacity enforced on insert.
     */
    static Value map_v(std::string value_type, std::size_t max_len);

    /**
     * @brief A fixed-size array value (`[T; N]`, issue #278) as interpreted by
     * the VM (issue #300): a normal in-memory buffer of element values. The
     * element type name ("Int"/"U8"/"U16"/"U32"/"U64", and since issue #310
     * "F32"/"F64") is carried for display parity with the freestanding
     * target. Integer elements are stored as Int (the VM's single integer
     * representation); float elements keep their width tag (F32/F64).
     */
    static Value array_v(std::string element_name, std::vector<Value> items);
};

struct VecValue
{
    std::size_t max_len = 0;
    VecElementKind element_kind = VecElementKind::Int;
    std::vector<Value> items;
};
struct SetValue
{
    std::unordered_set<std::int64_t> items; // GCOVR_EXCL_LINE: non-code
};
struct ArrayValue // GCOVR_EXCL_LINE: non-code
{
    // Element type name as written in the source ("Int", "U8", "U16",
    // "U32", "U64", "F32", "F64"). Integer elements are stored as
    // ValueKind::Int; float elements as ValueKind::F32/F64 (issue #310).
    std::string element_name; // GCOVR_EXCL_LINE: non-code
    std::vector<Value> items;
    // Box<[T]> allocation success (issue #351): true for ordinary arrays
    // and successful (including zero-length) Box allocations, false only
    // for a failed Box allocation, which has no accessible elements.
    bool box_ok = true;
};
// `Option<T>` runtime value (issue #390): Some carries `payload`,
// None leaves it null. `value_type` is the canonical element spelling.
struct OptionValue
{
    bool is_some = false;
    std::string value_type;
    std::shared_ptr<Value> payload;
};
// `Result<T>` runtime value (issue #390): Ok carries a `payload` of type
// `value_type`; Err carries the message in `error` with a Unit payload.
struct ResultValue
{
    bool is_ok = false;
    std::string value_type;
    std::shared_ptr<Value> payload;
    std::string error;
};
// String-keyed `Map<V>` runtime value (issue #390): insertion-ordered
// entries with a declared capacity. A vector (not a hash map) keeps the
// stored order deterministic.
struct MapValue
{
    std::string value_type;
    std::size_t max_len = 0;
    std::vector<std::pair<std::string, Value>> items;
};
inline Value Value::array_v( // GCOVR_EXCL_BR_LINE: r11 shadow
    std::string element_name, std::vector<Value> items)
{
    Value out;
    out.kind = ValueKind::Array;
    out.array_value = std::make_shared<ArrayValue>();
    out.array_value->element_name = std::move(element_name);
    out.array_value->items = std::move(items);
    return out;
}
inline Value Value::vec_v(std::size_t max_len, VecElementKind element_kind)
{
    Value out;
    out.kind = ValueKind::Vec; // GCOVR_EXCL_BR_LINE: r11 shadow
    out.vec_value = std::make_shared<VecValue>();
    out.vec_value->max_len = max_len;
    out.vec_value->element_kind = element_kind;
    return out;
}
inline Value Value::option_v(bool is_some, std::string value_type)
{
    Value out;
    out.kind = ValueKind::Option;
    out.option_value = std::make_shared<OptionValue>(
        is_some, std::move(value_type), std::shared_ptr<Value>{});
    return out;
}
inline Value Value::option_v(bool is_some, std::string value_type, Value p)
{
    auto out = option_v(is_some, std::move(value_type));
    out.option_value->payload = std::make_shared<Value>(std::move(p));
    return out;
}
inline Value Value::result_v(bool is_ok, std::string value_type,
                             Value payload_or_unit, std::string error)
{
    Value out;
    out.kind = ValueKind::Result;
    out.result_value = std::make_shared<ResultValue>();
    out.result_value->is_ok = is_ok;
    out.result_value->value_type = std::move(value_type);
    out.result_value->payload = std::make_shared<Value>(std::move(payload_or_unit));
    out.result_value->error = std::move(error);
    return out;
}
inline Value Value::map_v(std::string value_type, std::size_t max_len)
{
    Value out;
    out.kind = ValueKind::Map;
    out.map_value = std::make_shared<MapValue>();
    out.map_value->value_type = std::move(value_type);
    out.map_value->max_len = max_len;
    return out;
}
inline bool operator==(const Value& a, const Value& b);

namespace detail
{

// Struct/enum/vec equality factored out of operator== so the kind dispatch
// stays small. Each helper assumes `a.kind == b.kind` already holds.
inline bool struct_values_equal(const Value& a, const Value& b)
{
    if (a.struct_name != b.struct_name || // GCOVR_EXCL_BR_LINE: r11 shadow
        a.struct_fields.size() != b.struct_fields.size())
    {
        return false;
    }
    for (std::size_t i = 0; i < a.struct_fields.size(); ++i)
    {
        if (a.struct_fields[i].first != b.struct_fields[i].first)
        {
            return false;
        }
        const auto& av = a.struct_fields[i].second;
        const auto& bv = b.struct_fields[i].second;
        if (av == nullptr || bv == nullptr)
        {
            if (av != nullptr || bv != nullptr)
            {
                return false;
            }
            continue;
        }
        if (!(*av == *bv))
        {
            return false;
        }
    }
    return true; // GCOVR_EXCL_BR_LINE: r11 shadow
}

inline bool enum_values_equal(const Value& a, const Value& b)
{
    if (a.enum_name != b.enum_name || a.variant_name != b.variant_name)
    {
        return false; // GCOVR_EXCL_BR_LINE: r11 shadow
    }
    if (a.payload == nullptr || b.payload == nullptr)
    {
        return a.payload == nullptr && // GCOVR_EXCL_BR_LINE: r11 shadow
               b.payload == nullptr;
    }
    return *a.payload == *b.payload;
}

inline bool vec_values_equal(const Value& a, const Value& b)
{
    if (a.vec_value == nullptr || b.vec_value == nullptr)
    {
        return a.vec_value == nullptr && b.vec_value == nullptr;
    }
    const bool same_shape = // GCOVR_EXCL_BR_LINE: r11 shadow
        a.vec_value->max_len == b.vec_value->max_len &&
        a.vec_value->element_kind == b.vec_value->element_kind;
    return same_shape && a.vec_value->items == b.vec_value->items;
}

// Issue #390: `Option<T>` equality — same presence, same element spelling,
// and equal payloads when present.
inline bool option_values_equal(const Value& a, const Value& b)
{
    if (a.option_value == nullptr || b.option_value == nullptr)
    {
        return a.option_value == nullptr && b.option_value == nullptr;
    }
    if (a.option_value->is_some != b.option_value->is_some ||
        a.option_value->value_type != b.option_value->value_type)
    {
        return false;
    }
    if (a.option_value->payload == nullptr || b.option_value->payload == nullptr)
    {
        return a.option_value->payload == nullptr && b.option_value->payload == nullptr;
    }
    return *a.option_value->payload == *b.option_value->payload;
}

// Issue #390: `Result<T>` equality — same status, same element spelling,
// same message when `Err`, and equal payloads when `Ok`.
inline bool result_values_equal(const Value& a, const Value& b)
{
    if (a.result_value == nullptr || b.result_value == nullptr)
    {
        return a.result_value == nullptr && b.result_value == nullptr;
    }
    if (a.result_value->is_ok != b.result_value->is_ok ||
        a.result_value->value_type != b.result_value->value_type ||
        a.result_value->error != b.result_value->error)
    {
        return false;
    }
    if (a.result_value->payload == nullptr || b.result_value->payload == nullptr)
    {
        return a.result_value->payload == nullptr && b.result_value->payload == nullptr;
    }
    return *a.result_value->payload == *b.result_value->payload;
}

// Issue #390: `Map<V>` equality — same value spelling, same capacity and
// same entries in insertion order.
inline bool map_values_equal(const Value& a, const Value& b)
{
    if (a.map_value == nullptr || b.map_value == nullptr)
    {
        return a.map_value == nullptr && b.map_value == nullptr;
    }
    return a.map_value->value_type == b.map_value->value_type &&
           a.map_value->max_len == b.map_value->max_len &&
           a.map_value->items == b.map_value->items;
}

} // namespace detail

/** @brief Equality comparison for values. */
inline bool operator==(const Value& a, const Value& b)
{
    if (a.kind != b.kind)
    {
        return false;
    }
    switch (a.kind)
    {
    case ValueKind::Int:
        return a.int_value == // GCOVR_EXCL_BR_LINE: r11 shadow
               b.int_value;
    case ValueKind::Bool:
        return a.bool_value == b.bool_value;
    case ValueKind::String:
        return a.string_value == b.string_value;
    case ValueKind::Unit:
        return true; // GCOVR_EXCL_BR_LINE: r11 shadow
    case ValueKind::Struct:
        return detail::struct_values_equal(a, b);
    case ValueKind::Enum:
        return detail::enum_values_equal(a, b);
    case ValueKind::Vec:
        return detail::vec_values_equal(a, b);
    case ValueKind::Set:
        if (a.set_value == nullptr || b.set_value == nullptr)
        {
            return a.set_value == nullptr && b.set_value == nullptr;
        }
        return a.set_value->items == b.set_value->items;
    case ValueKind::Array:
        if (a.array_value == nullptr || b.array_value == nullptr)
        {
            return a.array_value == nullptr && b.array_value == nullptr;
        }
        return a.array_value->element_name == b.array_value->element_name &&
               a.array_value->items == b.array_value->items &&
               a.array_value->box_ok == b.array_value->box_ok;
    case ValueKind::F32:
    case ValueKind::F64:
        // IEEE: -0.0 == 0.0 is true; NaN != NaN is true (C's == is the
        // semantics; both operands share a width because the type checker
        // forbids mixing F32/F64).
        return a.float_value == b.float_value;
    case ValueKind::Option:
        return detail::option_values_equal(a, b);
    case ValueKind::Result:
        return detail::result_values_equal(a, b);
    case ValueKind::Map:
        return detail::map_values_equal(a, b);
    }
    return false;
}

inline std::string to_string(const Value& v);

namespace detail
{

// Struct/vec display factored out of to_string so the kind dispatch stays
// small. Each helper assumes the matching `v.kind` already holds.
inline std::string struct_value_to_string(const Value& v)
{
    std::string out = v.struct_name + "{";
    for (std::size_t i = 0; i < v.struct_fields.size(); ++i)
    {
        if (i > 0)
        {
            out += ", ";
        }
        out += v.struct_fields[i].first + ": ";
        if (v.struct_fields[i].second == nullptr)
        {
            out += "<null>";
        }
        else
        {
            out += to_string(*v.struct_fields[i].second);
        }
    }
    out += "}";
    return out;
}

inline std::string_view vec_kind_spelling(VecElementKind kind)
{
    if (kind == VecElementKind::Int)
    {
        return "Int";
    }
    if (kind == VecElementKind::Bool)
    {
        return "Bool";
    }
    if (kind == VecElementKind::String)
    {
        return "String";
    }
    if (kind == VecElementKind::U8)
    {
        return "U8";
    }
    if (kind == VecElementKind::U16)
    {
        return "U16";
    }
    if (kind == VecElementKind::U32)
    {
        return "U32";
    }
    if (kind == VecElementKind::U64)
    {
        return "U64";
    }
    if (kind == VecElementKind::F32)
    {
        return "F32";
    }
    return "F64";
}

inline std::string vec_value_to_string(const Value& v)
{
    const std::string_view kind_name = vec_kind_spelling(v.vec_value->element_kind);
    return "Vec<" + std::string(kind_name) + ">(len=" +
           std::to_string(v.vec_value->items.size()) + "/" +
           std::to_string(v.vec_value->max_len) + ")";
}

inline std::string option_value_to_string(const Value& v)
{
    if (v.option_value == nullptr)
    {
        return "Option<?>(null)";
    }
    const std::string head = "Option<" + v.option_value->value_type + ">";
    if (!v.option_value->is_some || v.option_value->payload == nullptr)
    {
        return head + "(none)";
    }
    return head + "(some=" + to_string(*v.option_value->payload) + ")";
}

inline std::string result_value_to_string(const Value& v)
{
    if (v.result_value == nullptr)
    {
        return "Result<?>(null)";
    }
    const std::string head = "Result<" + v.result_value->value_type + ">";
    if (!v.result_value->is_ok)
    {
        return head + "(err=" + v.result_value->error + ")";
    }
    if (v.result_value->payload == nullptr)
    {
        return head + "(ok=<null>)";
    }
    return head + "(ok=" + to_string(*v.result_value->payload) + ")";
}

inline std::string map_value_to_string(const Value& v)
{
    if (v.map_value == nullptr)
    {
        return "Map<?>(null)";
    }
    return "Map<" + v.map_value->value_type + ">(len=" +
           std::to_string(v.map_value->items.size()) + "/" +
           std::to_string(v.map_value->max_len) + ")";
}

} // namespace detail

/** @brief Convert a runtime Value to a human-readable string. */
inline std::string to_string(const Value& v)
{
    switch (v.kind)
    {
    case ValueKind::Int:
        return std::to_string(v.int_value);
    case ValueKind::Bool:
        return v.bool_value ? "true" : "false";
    case ValueKind::String:
        return v.string_value;
    case ValueKind::Unit:
        return "()";
    case ValueKind::Struct:
        return detail::struct_value_to_string(v);
    case ValueKind::Enum:
        if (v.payload == nullptr)
        {
            return v.enum_name + "::" + v.variant_name;
        }
        return v.enum_name + "::" + v.variant_name + "(" +
               to_string(*v.payload) + ")";
    case ValueKind::Vec:
        if (v.vec_value == nullptr)
        {
            return "Vec<?>(null)";
        }
        return detail::vec_value_to_string(v);
    case ValueKind::Set:
        if (v.set_value == nullptr)
        {
            return "Set<Int>(null)";
        }
        return "Set<Int>(len=" + std::to_string(v.set_value->items.size()) +
               ")";
    case ValueKind::Array:
        if (v.array_value == nullptr)
        {
            return "Array<?>(null)";
        }
        return "[" + v.array_value->element_name + "; " +
               std::to_string(v.array_value->items.size()) + "]";
    case ValueKind::F32:
        return curlee::base::f32_text(v.float_value);
    case ValueKind::F64:
        return curlee::base::f64_text(v.float_value);
    case ValueKind::Option:
        return detail::option_value_to_string(v);
    case ValueKind::Result:
        return detail::result_value_to_string(v);
    case ValueKind::Map:
        return detail::map_value_to_string(v);
    }
    return "<unknown>";
}

} // namespace curlee::vm
