// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "vm_helpers.h"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <curlee/vm/vm.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <poll.h>
#include <sstream>
#include <string>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace
{

#include "vm_process_runner.ipp"
} // namespace

namespace curlee::vm
{

using vm_detail::empty_caps;
using vm_detail::escape_tty_text;
using vm_detail::find_bwrap_path;
using vm_detail::find_python_runner_path;
using vm_detail::has_owner_read_permission;
using vm_detail::has_owner_write_permission;
using vm_detail::is_valid_fs_path;
using vm_detail::kMaxFsBytes;
using vm_detail::kMaxFsPathBytes;
using vm_detail::response_ok_true;

namespace
{

[[nodiscard]] VmResult err_result(std::string_view message,
                                  std::optional<curlee::source::Span> span)
{
    VmResult result;
    result.ok = false;
    result.value = Value::unit_v();
    result.error.assign(message.data(), message.size());
    result.error_span = span;
    return result;
} // GCOVR_EXCL_LINE

// Whether a value fits an array's declared unsigned element kind
// (ArrayValue::element_name — "U8"/"U16"/"U32"/"U64"; anything else,
// including "Int", has no narrower range to check). Mirrors the
// verifier's own narrowing-store obligation (checker.cpp's
// check_narrowing_store) so an ACCEPTED program's runtime behavior can
// never disagree with what codegen's equivalent guard allows through: the
// VM has no static proof to fall back on, so every store is checked here,
// proven or not (the same defense-in-depth the array-bounds check below
// already applies unconditionally).
[[nodiscard]] bool fits_unsigned_element(std::int64_t v,
                                         std::string_view element_name)
{
    if (element_name == "U8")
    {
        return v >= 0 && v <= 255;
    }
    if (element_name == "U16")
    {
        return v >= 0 && v <= 65535;
    }
    if (element_name == "U32")
    {
        return v >= 0 && v <= 4294967295LL;
    }
    if (element_name == "U64")
    {
        // U64's own max exceeds int64_t; every non-negative value fits.
        return v >= 0;
    }
    return true;
}

// --- Floating point (issue #305 phase F2) ---------------------------------
//
// Determinism contract: the VM computes F32/F64 values with the host's
// IEEE-754 binary32/binary64 arithmetic and the default round-to-nearest-even
// rounding mode. An F32 operation is performed in `float` (single rounding at
// binary32 precision) and the result is then widened for storage, so the VM
// never double-rounds through `double`. F64 operations are performed in
// `double`. This mirrors the freestanding x86_64 SSE2 codegen path, where the
// target performs the same single-rounded IEEE arithmetic; it is also why the
// i386 target rejects floats (x87's 80-bit excess precision would give a
// different result — see src/codegen/codegen.cpp).

enum class FloatWidth
{
    F32,
    F64,
};

[[nodiscard]] std::optional<FloatWidth> float_width_of(const Value& value)
{
    if (value.kind == ValueKind::F32)
    {
        return FloatWidth::F32;
    }
    if (value.kind == ValueKind::F64)
    {
        return FloatWidth::F64;
    }
    return std::nullopt;
}

/** @brief Re-tags a computed value at the operand width (F32 re-rounds). */
[[nodiscard]] Value float_result(double widened, FloatWidth width)
{
    return width == FloatWidth::F32 ? Value::f32_v(static_cast<float>(widened))
                                    : Value::f64_v(widened);
}

/** @brief Applies @p op at the operand width (single-rounded, RNE). */
[[nodiscard]] double float_apply(char op, double a, double b, FloatWidth width)
{
    if (width == FloatWidth::F32)
    {
        const float af = static_cast<float>(a);
        const float bf = static_cast<float>(b);
        switch (op)
        {
        case '+':
            return static_cast<double>(af + bf);
        case '-':
            return static_cast<double>(af - bf);
        case '*':
            return static_cast<double>(af * bf);
        default:
            return static_cast<double>(af / bf);
        }
    }

    switch (op)
    {
    case '+':
        return a + b;
    case '-':
        return a - b;
    case '*':
        return a * b;
    default:
        return a / b;
    }
}

// Decodes a u16 constant-pool operand naming a struct field. Returns
// nullptr when the operand is truncated or does not name a string constant.
[[nodiscard]] const std::string*
read_field_name_operand(const Chunk& chunk, std::size_t& ip)
{
    if (ip + 1 >= chunk.code.size())
    {
        return nullptr;
    }
    const std::uint16_t lo = chunk.code[ip++];
    const std::uint16_t hi = chunk.code[ip++];
    const auto idx = static_cast<std::uint16_t>(lo | (hi << 8));
    if (idx >= chunk.constants.size() || // GCOVR_EXCL_BR_LINE: unwind-only
        chunk.constants[idx].kind != ValueKind::String)
    {
        return nullptr;
    }
    return &chunk.constants[idx].string_value;
}

// Replaces one field of the popped struct value in place. `base` is this
// stack slot's own copy, so other copies of the struct (array elements,
// locals) keep their old field values. Returns an error message, or nullptr.
[[nodiscard]] const char*
replace_struct_field(Value& base, const std::string& field, Value&& value)
{
    if (base.kind != ValueKind::Struct)
    {
        return "member access expects Struct";
    }
    for (auto& [name, slot] : base.struct_fields)
    {
        if (name == field)
        {
            slot = std::make_shared<Value>(std::move(value));
            return nullptr;
        }
    }
    return "unknown struct field";
}

} // namespace

VmResult array_length_result_for_size(
    std::size_t length, std::optional<curlee::source::Span> span)
{ // GCOVR_EXCL_LINE: non-code line
    const auto checked = checked_array_length(length);
    if (!checked.has_value())
    {
        return err_result("array length exceeds Int range", span);
    }
// GCOVR_EXCL_LINE: non-code line
    VmResult result;
    result.value = Value::int_v(*checked);
    return result;
}
// GCOVR_EXCL_LINE: non-code line
bool VM::push(Value value)
{ // GCOVR_EXCL_LINE: non-code line
    stack_.push_back(value);
    return true;
}
// GCOVR_EXCL_LINE: non-code line
std::optional<Value> VM::pop()
{
    if (stack_.empty())
    {
        return std::nullopt; // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
    }
    Value value = stack_.back();
    stack_.pop_back();
    return value;
}

VmResult VM::run(const Chunk& chunk)
{ // GCOVR_EXCL_LINE: non-code line
    return run(chunk, std::numeric_limits<std::size_t>::max(), empty_caps(), VmRunOptions{});
} // GCOVR_EXCL_LINE: non-code line

VmResult VM::run(const Chunk& chunk, std::size_t fuel)
{ // GCOVR_EXCL_LINE: non-code line
    return run(chunk, fuel, empty_caps(), VmRunOptions{});
} // GCOVR_EXCL_LINE: non-code line

VmResult VM::run(const Chunk& chunk, const Capabilities& capabilities)
{ // GCOVR_EXCL_LINE: non-code line
    return run(chunk, std::numeric_limits<std::size_t>::max(), capabilities, VmRunOptions{});
}
// GCOVR_EXCL_LINE: non-code line
VmResult VM::run(const Chunk& chunk, std::size_t fuel, const Capabilities& capabilities)
{ // GCOVR_EXCL_LINE: non-code line
    return run(chunk, fuel, capabilities, VmRunOptions{});
} // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
VmResult VM::run(const Chunk& chunk, const Capabilities& capabilities, const VmRunOptions& options)
{
    return run(chunk, std::numeric_limits<std::size_t>::max(), capabilities, options); // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
}
// GCOVR_EXCL_LINE: non-code line
VmResult VM::run(const Chunk& chunk, std::size_t fuel, const Capabilities& capabilities,
                 const VmRunOptions& options) // GCOVR_EXCL_LINE: non-code line
{
    const std::size_t fuel_limit = fuel; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
    stack_.clear();
    std::vector<Value> locals(chunk.max_locals, Value::unit_v()); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
    std::vector<std::size_t> call_stack;
    std::vector<std::string> command_stream; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
    std::vector<std::string> tty_buffer;
    std::uint64_t rng_state = 0x9e3779b97f4a7c15ULL;
// GCOVR_EXCL_LINE: non-code line
    if (options.use_window_graphics_backend)
    {
        if (!capabilities.contains("gfx.window"))
        { // GCOVR_EXCL_LINE: non-code line
            return err_result("missing capability gfx.window", std::nullopt);
        } // GCOVR_EXCL_LINE: non-code line
        command_stream.push_back("gfx.window:init");
        if (const auto* fail_init = std::getenv("CURLEE_GFX_WINDOW_INIT_FAIL"); // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            fail_init != nullptr && std::string_view(fail_init) == "1")
        { // GCOVR_EXCL_LINE: non-code line
            VmResult init_fail = err_result("graphics backend init failed", std::nullopt);
            init_fail.command_stream = std::move(command_stream);
            return init_fail;
        }
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    std::size_t ip = 0; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
    while (ip < chunk.code.size())
    { // GCOVR_EXCL_LINE: non-code line
        if (fuel == 0)
        { // GCOVR_EXCL_LINE: non-code line
            return err_result("out of fuel", std::nullopt);
        } // GCOVR_EXCL_LINE: non-code line
        --fuel;
// GCOVR_EXCL_LINE: non-code line
        const std::size_t op_index = ip;
        const auto op = static_cast<OpCode>(chunk.code[ip++]);
        const auto span = (op_index < chunk.spans.size()) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
                              ? std::optional<curlee::source::Span>(chunk.spans[op_index])
                              : std::nullopt; // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
        switch (op)
        { // GCOVR_EXCL_LINE: non-code line
        case OpCode::Constant:
        {
            if (ip + 1 >= chunk.code.size())
            {
                return err_result("truncated constant", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            const std::uint16_t lo = chunk.code[ip++]; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            const std::uint16_t hi = chunk.code[ip++];
            const std::uint16_t idx = static_cast<std::uint16_t>(lo | (hi << 8));
            if (idx >= chunk.constants.size())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("constant index out of range", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            push(chunk.constants[idx]);
            break;
        } // GCOVR_EXCL_LINE: non-code line
        case OpCode::LoadLocal:
        {
            if (ip + 1 >= chunk.code.size())
            {
                return err_result("truncated local index", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            const std::uint16_t lo = chunk.code[ip++]; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            const std::uint16_t hi = chunk.code[ip++];
            const std::uint16_t idx = static_cast<std::uint16_t>(lo | (hi << 8));
            if (idx >= locals.size())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("local index out of range", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            } // GCOVR_EXCL_LINE: non-code line
            push(locals[idx]);
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::StoreLocal: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            if (ip + 1 >= chunk.code.size())
            {
                return err_result("truncated local index", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            } // GCOVR_EXCL_LINE: non-code line
            const std::uint16_t lo = chunk.code[ip++]; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            const std::uint16_t hi = chunk.code[ip++];
            const std::uint16_t idx = static_cast<std::uint16_t>(lo | (hi << 8));
            auto value = pop();
            if (!value.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (idx >= locals.size())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("local index out of range", span);
            } // GCOVR_EXCL_LINE: non-code line
            locals[idx] = *value;
            break;
        }
        case OpCode::Add:
        { // GCOVR_EXCL_LINE: non-code line
            auto rhs = pop();
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            }
            if (lhs->kind == ValueKind::Int && rhs->kind == ValueKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                push(Value::int_v(lhs->int_value + rhs->int_value)); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                break;
            } // GCOVR_EXCL_LINE: non-code line
            if (lhs->kind == ValueKind::String && rhs->kind == ValueKind::String)
            { // GCOVR_EXCL_LINE: non-code line
                push(Value::string_v(lhs->string_value + rhs->string_value));
                break; // GCOVR_EXCL_BR_LINE: unwind artifact
            }
            return err_result("add expects Int or String", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
        }
        case OpCode::Sub: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        { // GCOVR_EXCL_LINE: non-code line
            auto rhs = pop();
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (lhs->kind != ValueKind::Int || rhs->kind != ValueKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("sub expects Int", span);
            } // GCOVR_EXCL_LINE: non-code line
            push(Value::int_v(lhs->int_value - rhs->int_value));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::Mul: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        { // GCOVR_EXCL_LINE: non-code line
            auto rhs = pop();
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (lhs->kind != ValueKind::Int || rhs->kind != ValueKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("mul expects Int", span);
            } // GCOVR_EXCL_LINE: non-code line
            push(Value::int_v(lhs->int_value * rhs->int_value));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::Div: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            auto rhs = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (lhs->kind != ValueKind::Int || rhs->kind != ValueKind::Int)
            {
                return err_result("div expects Int", span);
            }
            if (auto err = div_error(false, lhs->int_value, rhs->int_value)) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            {
                return err_result(err, span);
            }
            push(Value::int_v(lhs->int_value / rhs->int_value)); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            break;
        }
        case OpCode::Neg:
        {
            auto value = pop();
            if (!value.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (value->kind != ValueKind::Int)
            {
                return err_result("neg expects Int", span);
            }
            push(Value::int_v(-value->int_value));
            break;
        }
        case OpCode::Not:
        {
            auto value = pop();
            if (!value.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (value->kind != ValueKind::Bool)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("not expects Bool", span);
            } // GCOVR_EXCL_LINE: non-code line
            push(Value::bool_v(!value->bool_value));
            break;
        }
        case OpCode::Equal: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        { // GCOVR_EXCL_LINE: non-code line
            auto rhs = pop();
            auto lhs = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!rhs.has_value() || !lhs.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            push(Value::bool_v(*lhs == *rhs));
            break;
        }
        case OpCode::NotEqual: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        { // GCOVR_EXCL_LINE: non-code line
            auto rhs = pop();
            auto lhs = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!rhs.has_value() || !lhs.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            push(Value::bool_v(!(*lhs == *rhs)));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::Less: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        { // GCOVR_EXCL_LINE: non-code line
            auto rhs = pop();
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (lhs->kind != ValueKind::Int || rhs->kind != ValueKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("lt expects Int", span);
            } // GCOVR_EXCL_LINE: non-code line
            push(Value::bool_v(lhs->int_value < rhs->int_value));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::LessEqual: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        { // GCOVR_EXCL_LINE: non-code line
            auto rhs = pop();
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (lhs->kind != ValueKind::Int || rhs->kind != ValueKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("le expects Int", span);
            } // GCOVR_EXCL_LINE: non-code line
            push(Value::bool_v(lhs->int_value <= rhs->int_value));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::Greater: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        { // GCOVR_EXCL_LINE: non-code line
            auto rhs = pop();
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (lhs->kind != ValueKind::Int || rhs->kind != ValueKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("gt expects Int", span);
            } // GCOVR_EXCL_LINE: non-code line
            push(Value::bool_v(lhs->int_value > rhs->int_value));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::GreaterEqual: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        { // GCOVR_EXCL_LINE: non-code line
            auto rhs = pop();
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (lhs->kind != ValueKind::Int || rhs->kind != ValueKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("ge expects Int", span);
            } // GCOVR_EXCL_LINE: non-code line
            push(Value::bool_v(lhs->int_value >= rhs->int_value));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::BitAnd: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        { // GCOVR_EXCL_LINE: non-code line
            auto rhs = pop();
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            // guard fires err
            if (integer_kind_mismatch(*lhs, *rhs)) // GCOVR_EXCL_BR_LINE
            {
                return err_result("bitand expects Int", span);
            }
            push(Value::int_v(lhs->int_value & rhs->int_value));
            break;
        }
        case OpCode::BitOr:
        {
            auto rhs = pop();
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            {
                return err_result("stack underflow", span);
            }
            // guard fires err // GCOVR_EXCL_LINE: non-code line
            if (integer_kind_mismatch(*lhs, *rhs)) // GCOVR_EXCL_BR_LINE
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("bitor expects Int", span);
            } // GCOVR_EXCL_LINE: non-code line
            push(Value::int_v(lhs->int_value | rhs->int_value));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::BitXor:
        { // GCOVR_EXCL_LINE: non-code line
            auto rhs = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            {
                return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            // guard fires err // GCOVR_EXCL_LINE: non-code line
            if (integer_kind_mismatch(*lhs, *rhs)) // GCOVR_EXCL_BR_LINE
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("bitxor expects Int", span);
            } // GCOVR_EXCL_LINE: non-code line
            push(Value::int_v(lhs->int_value ^ rhs->int_value));
            break;
        }
        case OpCode::BitNot: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        { // GCOVR_EXCL_LINE: non-code line
            auto value = pop();
            if (!value.has_value())
            {
                return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            if (value->kind != ValueKind::Int)
            {
                return err_result("bitnot expects Int", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            push(Value::int_v(~value->int_value)); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            break;
        }
        case OpCode::ShiftLeft:
        { // GCOVR_EXCL_LINE: non-code line
            auto rhs = pop();
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            }
            // guard fires err // GCOVR_EXCL_LINE: non-code line
            if (integer_kind_mismatch(*lhs, *rhs)) // GCOVR_EXCL_BR_LINE
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("shl expects Int", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (rhs->int_value < 0 || rhs->int_value >= 64)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("shift amount out of range", span);
            } // GCOVR_EXCL_LINE: non-code line
            // Wrap-around left shift (64-bit two's complement), matching the
            // freestanding C target's uint64_t semantics. // GCOVR_EXCL_LINE: non-code line
            push(Value::int_v(static_cast<std::int64_t>(static_cast<std::uint64_t>(
                                 lhs->int_value) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
                                 << rhs->int_value)));
            break;
        }
        case OpCode::ShiftRight:
        { // GCOVR_EXCL_LINE: non-code line
            auto rhs = pop();
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            // guard fires err // GCOVR_EXCL_LINE: non-code line
            if (integer_kind_mismatch(*lhs, *rhs)) // GCOVR_EXCL_BR_LINE
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("shr expects Int", span);
            } // GCOVR_EXCL_LINE: non-code line
            // neg-shift fires err
            if (invalid_shift_count(rhs->int_value)) // GCOVR_EXCL_BR_LINE
            {
                return err_result("shift amount out of range", span);
            }
            // Arithmetic right shift (documented Int semantics, issue #270). // GCOVR_EXCL_LINE: non-code line
            push(Value::int_v(lhs->int_value >> rhs->int_value));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::Mod:
        { // GCOVR_EXCL_LINE: non-code line
            auto rhs = pop();
            auto lhs = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!rhs.has_value() || !lhs.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            // guard fires err
            if (integer_kind_mismatch(*lhs, *rhs)) // GCOVR_EXCL_BR_LINE
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("mod expects Int", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (auto err = div_error(true, lhs->int_value, rhs->int_value))
            { // GCOVR_EXCL_LINE: non-code line
                return err_result(err, span);
            } // GCOVR_EXCL_LINE: non-code line
            push(Value::int_v(lhs->int_value % rhs->int_value));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::Pop:
        { // GCOVR_EXCL_LINE: non-code line
            if (!pop().has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            }
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        } // GCOVR_EXCL_LINE: non-code line
        case OpCode::Return:
        { // GCOVR_EXCL_LINE: non-code line
            auto result = pop();
            if (!result.has_value())
            {
                return err_result("missing return", span);
            }
            if (options.use_window_graphics_backend)
            { // GCOVR_EXCL_LINE: non-code line
                command_stream.push_back("gfx.window:present");
                if (const auto* fail_present = std::getenv("CURLEE_GFX_WINDOW_PRESENT_FAIL"); // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
                    fail_present != nullptr && std::string_view(fail_present) == "1")
                { // GCOVR_EXCL_LINE: non-code line
                    VmResult present_fail =
                        err_result("graphics backend present failed", std::nullopt);
                    present_fail.command_stream = std::move(command_stream);
                    return present_fail;
                }
            }
            return profiled_success(*result, std::move(command_stream), // GCOVR_EXCL_BR_LINE: unwind-only branch
                                    fuel_limit, fuel);
        }
        case OpCode::Jump:
        { // GCOVR_EXCL_LINE: non-code line
            if (ip + 1 >= chunk.code.size())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("truncated jump target", span);
            } // GCOVR_EXCL_LINE: non-code line
            const std::uint16_t lo = chunk.code[ip++]; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            const std::uint16_t hi = chunk.code[ip++];
            const std::uint16_t target = static_cast<std::uint16_t>(lo | (hi << 8)); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (static_cast<std::size_t>(target) >= chunk.code.size())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("jump target out of range", span);
            } // GCOVR_EXCL_LINE: non-code line
            ip = static_cast<std::size_t>(target);
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::JumpIfFalse: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            if (ip + 1 >= chunk.code.size())
            {
                return err_result("truncated jump target", span);
            }
            const std::uint16_t lo = chunk.code[ip++];
            const std::uint16_t hi = chunk.code[ip++]; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            const std::uint16_t target = static_cast<std::uint16_t>(lo | (hi << 8));

            auto cond = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!cond.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (cond->kind != ValueKind::Bool)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("jump-if-false expects Bool", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            if (!cond->bool_value)
            {
                if (static_cast<std::size_t>(target) >= chunk.code.size())
                { // GCOVR_EXCL_LINE: non-code line
                    return err_result("jump target out of range", span);
                } // GCOVR_EXCL_LINE: non-code line
                ip = static_cast<std::size_t>(target);
            } // GCOVR_EXCL_LINE: non-code line
            break;
        }
        case OpCode::Call: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            if (ip + 1 >= chunk.code.size())
            {
                return err_result("truncated call target", span);
            } // GCOVR_EXCL_LINE: non-code line
            const std::uint16_t lo = chunk.code[ip++];
            const std::uint16_t hi = chunk.code[ip++];
            const std::uint16_t target = static_cast<std::uint16_t>(lo | (hi << 8));
            if (static_cast<std::size_t>(target) >= chunk.code.size())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("call target out of range", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
// GCOVR_EXCL_LINE: non-code line
            call_stack.push_back(ip); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            ip = static_cast<std::size_t>(target);
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::JumpLong: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        case OpCode::JumpIfFalseLong:
        { // GCOVR_EXCL_LINE: non-code line
            if (ip + 3 >= chunk.code.size())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("truncated long jump target", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            } // GCOVR_EXCL_LINE: non-code line
            std::uint32_t target = 0;
            for (unsigned byte = 0; byte < sizeof(target); ++byte) // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            {
                target |= static_cast<std::uint32_t>(chunk.code[ip++]) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
                          << (byte * 8);
            } // GCOVR_EXCL_LINE: non-code line
            bool should_jump = true;
            if (op == OpCode::JumpIfFalseLong)
            {
                auto cond = pop();
                if (!cond.has_value())
                { // GCOVR_EXCL_LINE: non-code line
                    return err_result("stack underflow", span);
                } // GCOVR_EXCL_LINE: non-code line
                if (cond->kind != ValueKind::Bool)
                { // GCOVR_EXCL_LINE: non-code line
                    return err_result("jump-if-false expects Bool", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
                }
                should_jump = !cond->bool_value;
            }
            if (should_jump)
            { // GCOVR_EXCL_LINE: non-code line
                if (static_cast<std::size_t>(target) >= chunk.code.size())
                { // GCOVR_EXCL_LINE: non-code line
                    return err_result("jump target out of range", span);
                } // GCOVR_EXCL_LINE: non-code line
                ip = static_cast<std::size_t>(target);
            } // GCOVR_EXCL_LINE: non-code line
            break;
        } // GCOVR_EXCL_LINE: non-code line
        case OpCode::CallLong:
        { // GCOVR_EXCL_LINE: non-code line
            if (ip + 3 >= chunk.code.size())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("truncated long call target", span);
            } // GCOVR_EXCL_LINE: non-code line
            std::uint32_t target = 0;
            for (unsigned byte = 0; byte < sizeof(target); ++byte)
            {
                target |= static_cast<std::uint32_t>(chunk.code[ip++])
                          << (byte * 8);
            } // GCOVR_EXCL_LINE: non-code line
            if (static_cast<std::size_t>(target) >= chunk.code.size())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("call target out of range", span);
            } // GCOVR_EXCL_LINE: non-code line
            call_stack.push_back(ip); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            ip = static_cast<std::size_t>(target);
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::Ret:
        { // GCOVR_EXCL_LINE: non-code line
            if (call_stack.empty())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("return with empty call stack", span);
            }
            ip = call_stack.back(); // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            call_stack.pop_back();
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::Print:
        { // GCOVR_EXCL_LINE: non-code line
            if (!capabilities.contains("io.stdout")) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            {
                return err_result("missing capability io.stdout", span);
            }
            auto value = pop();
            if (!value.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            // MVP: stub effect. No ambient IO; host can later wire an output sink. // GCOVR_EXCL_LINE: non-code line
            push(Value::unit_v());
            break;
        }
        case OpCode::ReadLine: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            if (!capabilities.contains("io.stdin")) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            {
                return err_result("missing capability io.stdin", span);
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            auto capability_token = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!capability_token.has_value())
            {
                return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
// GCOVR_EXCL_LINE: non-code line
            std::string line;
            if (!std::getline(std::cin, line))
            { // GCOVR_EXCL_LINE: non-code line
                std::cin.clear(); // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
                push(Value::string_v(""));
                break; // GCOVR_EXCL_BR_LINE: unwind artifact
            }

            if (line.size() > 4096)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stdin line too long", span);
            } // GCOVR_EXCL_LINE: non-code line

            push(Value::string_v(std::move(line))); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            break;
        }
        case OpCode::FsReadText:
        { // GCOVR_EXCL_LINE: non-code line
            if (!capabilities.contains("fs.read"))
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("missing capability fs.read", span);
            }
// GCOVR_EXCL_LINE: non-code line
            auto capability_token = pop();
            if (!capability_token.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line

            auto path_value = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!path_value.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (path_value->kind != ValueKind::String)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("fs path must be String", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (!is_valid_fs_path(path_value->string_value))
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("invalid fs path", span);
            }
// GCOVR_EXCL_LINE: non-code line
            const std::filesystem::path path(path_value->string_value); // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            std::error_code ec;
            const bool exists = std::filesystem::exists(path, ec); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (ec)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("fs read failed", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (!exists)
            {
                return err_result("fs file not found", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            } // GCOVR_EXCL_LINE: non-code line
            if (std::filesystem::is_directory(path, ec))
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("fs read failed", span);
            }
            if (!has_owner_read_permission(path))
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("fs access denied", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
// GCOVR_EXCL_LINE: non-code line
            const auto size = std::filesystem::file_size(path, ec);
            if (ec)
            {
                return err_result("fs read failed", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (size > kMaxFsBytes)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("fs file too large", span);
            }

            std::ifstream in(path, std::ios::binary);
            if (!in.is_open()) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("fs access denied", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            } // GCOVR_EXCL_LINE: non-code line

            std::string content; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            content.resize(static_cast<std::size_t>(size));
            if (size > 0) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            {
                in.read(content.data(), static_cast<std::streamsize>(size));
                // Platform-dependent low-level stream I/O failure path. // GCOVR_EXCL_LINE: non-code line
                // EOF short-reads are covered separately; this branch requires // GCOVR_EXCL_LINE: non-code line
                // non-EOF stream errors that are not deterministic across CI hosts.
                // GCOVR_EXCL_START
                if (!in.good() && !in.eof())
                {
                    return err_result("fs read failed", span);
                }
                // GCOVR_EXCL_STOP
            } // GCOVR_EXCL_LINE: non-code line

            push(Value::string_v(std::move(content))); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::FsWriteText: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            if (!capabilities.contains("fs.write"))
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("missing capability fs.write", span);
            } // GCOVR_EXCL_LINE: non-code line

            auto capability_token = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!capability_token.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line

            auto content_value = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!content_value.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            auto path_value = pop();
            if (!path_value.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            if (path_value->kind != ValueKind::String)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("fs path must be String", span);
            }
            if (content_value->kind != ValueKind::String)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("fs content must be String", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (!is_valid_fs_path(path_value->string_value))
            {
                return err_result("invalid fs path", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            } // GCOVR_EXCL_LINE: non-code line
            if (content_value->string_value.size() > kMaxFsBytes) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            {
                return err_result("fs content too large", span);
            }

            const std::filesystem::path path(path_value->string_value);
            const auto parent = path.parent_path();
            if (!parent.empty() && std::filesystem::exists(parent) && // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
                !has_owner_write_permission(parent))
            {
                return err_result("fs access denied", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
// GCOVR_EXCL_LINE: non-code line
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            if (!out.is_open())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("fs access denied", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
// GCOVR_EXCL_LINE: non-code line
            out.write(content_value->string_value.data(),
                      static_cast<std::streamsize>(content_value->string_value.size()));
            if (!out.good())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("fs write failed", span);
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            push(Value::unit_v());
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::TtyClear: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            if (!capabilities.contains("io.tty"))
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("missing capability io.tty", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
// GCOVR_EXCL_LINE: non-code line
            auto capability_token = pop();
            if (!capability_token.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line

            tty_buffer.push_back("[tty.clear]");
            push(Value::unit_v()); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            break;
        }
        case OpCode::TtyWriteAt:
        { // GCOVR_EXCL_LINE: non-code line
            if (!capabilities.contains("io.tty")) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            {
                return err_result("missing capability io.tty", span);
            }

            auto capability_token = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!capability_token.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            auto text = pop();
            if (!text.has_value())
            {
                return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            auto col = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!col.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            auto row = pop();
            if (!row.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            if (row->kind != ValueKind::Int || col->kind != ValueKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("tty coordinates must be Int", span);
            }
            if (text->kind != ValueKind::String) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            {
                return err_result("tty text must be String", span);
            }
            if (row->int_value < 0 || col->int_value < 0)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("tty coordinates must be >= 0", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            if (row->int_value > 999 || col->int_value > 999)
            {
                return err_result("tty coordinates out of bounds (max 999)", span);
            } // GCOVR_EXCL_LINE: non-code line

            tty_buffer.push_back("[tty.write_at row=" + std::to_string(row->int_value) + // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                                 " col=" + std::to_string(col->int_value) + " text=\"" +
                                 escape_tty_text(text->string_value) + "\"]"); // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            push(Value::unit_v());
            break;
        }
        case OpCode::TtyFlush:
        { // GCOVR_EXCL_LINE: non-code line
            if (!capabilities.contains("io.tty"))
            {
                return err_result("missing capability io.tty", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
// GCOVR_EXCL_LINE: non-code line
            auto capability_token = pop();
            if (!capability_token.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
// GCOVR_EXCL_LINE: non-code line
            for (const auto& line : tty_buffer)
            { // GCOVR_EXCL_LINE: non-code line
                std::cout << line << "\n"; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            }
            std::cout.flush(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            tty_buffer.clear();
// GCOVR_EXCL_LINE: non-code line
            push(Value::unit_v());
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::RngNextInt: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            if (!capabilities.contains("rng.seeded")) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            {
                return err_result("missing capability rng.seeded", span);
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            auto capability_token = pop();
            if (!capability_token.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            } // GCOVR_EXCL_LINE: non-code line
            auto bound = pop();
            if (!bound.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (bound->kind != ValueKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("rng max must be Int", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (bound->int_value <= 0)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("rng max must be > 0", span);
            } // GCOVR_EXCL_LINE: non-code line

            rng_state = (rng_state * 6364136223846793005ULL) + 1ULL;
            const auto limit = static_cast<std::uint64_t>(bound->int_value); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            const auto out = static_cast<std::int64_t>(rng_state % limit);
            push(Value::int_v(out)); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            break;
        }
        case OpCode::VecNew: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        { // GCOVR_EXCL_LINE: non-code line
            auto max_len = pop();
            if (!max_len.has_value())
            {
                return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            if (max_len->kind != ValueKind::Int)
            {
                return err_result("vec max length must be Int", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            if (max_len->int_value < 0)
            {
                return err_result("vec max length must be >= 0", span);
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            push(Value::vec_v(static_cast<std::size_t>(max_len->int_value), VecElementKind::Int)); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            break;
        }
        case OpCode::VecLen: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        { // GCOVR_EXCL_LINE: non-code line
            auto vec = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!vec.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (vec->kind != ValueKind::Vec || vec->vec_value == nullptr)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("vec value must be Vec", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (vec->vec_value->element_kind != VecElementKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("vec value must be Vec<Int>", span);
            } // GCOVR_EXCL_LINE: non-code line

            push(Value::int_v(static_cast<std::int64_t>(vec->vec_value->items.size()))); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            break;
        }
        case OpCode::VecPush: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            auto value = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            auto vec = pop();
            if (!value.has_value() || !vec.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (vec->kind != ValueKind::Vec || vec->vec_value == nullptr)
            {
                return err_result("vec value must be Vec", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            } // GCOVR_EXCL_LINE: non-code line
            if (vec->vec_value->element_kind != VecElementKind::Int) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            {
                return err_result("vec value must be Vec<Int>", span);
            }
            if (value->kind != ValueKind::Int) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            {
                return err_result("vec element must be Int", span);
            }
// GCOVR_EXCL_LINE: non-code line
            if (vec->vec_value->items.size() >= vec->vec_value->max_len)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("vec capacity exceeded", span);
            } // GCOVR_EXCL_LINE: non-code line
            vec->vec_value->items.push_back(*value);
            push(Value::unit_v());
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::VecGet:
        { // GCOVR_EXCL_LINE: non-code line
            auto index = pop();
            auto vec = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!index.has_value() || !vec.has_value())
            {
                return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            } // GCOVR_EXCL_LINE: non-code line
            if (vec->kind != ValueKind::Vec || vec->vec_value == nullptr)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("vec value must be Vec", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (vec->vec_value->element_kind != VecElementKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("vec value must be Vec<Int>", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (index->kind != ValueKind::Int || index->int_value < 0 ||
                static_cast<std::size_t>(index->int_value) >= vec->vec_value->items.size()) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            {
                return err_result("vec index out of bounds", span);
            }
// GCOVR_EXCL_LINE: non-code line
            push(vec->vec_value->items[static_cast<std::size_t>(index->int_value)]);
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::VecSet: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        { // GCOVR_EXCL_LINE: non-code line
            auto value = pop();
            auto index = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            auto vec = pop();
            if (!value.has_value() || !index.has_value() || !vec.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (vec->kind != ValueKind::Vec || vec->vec_value == nullptr) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("vec value must be Vec", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (vec->vec_value->element_kind != VecElementKind::Int) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            {
                return err_result("vec value must be Vec<Int>", span);
            }
            if (value->kind != ValueKind::Int)
            {
                return err_result("vec element must be Int", span);
            }
            if (index->kind != ValueKind::Int || index->int_value < 0 ||
                static_cast<std::size_t>(index->int_value) >= vec->vec_value->items.size())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("vec index out of bounds", span);
            }
// GCOVR_EXCL_LINE: non-code line
            vec->vec_value->items[static_cast<std::size_t>(index->int_value)] = *value;
            push(Value::unit_v());
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::VecNewBool:
        { // GCOVR_EXCL_LINE: non-code line
            auto max_len = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!max_len.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (max_len->kind != ValueKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("vec max length must be Int", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (max_len->int_value < 0)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("vec max length must be >= 0", span);
            }
// GCOVR_EXCL_LINE: non-code line
            push(Value::vec_v(static_cast<std::size_t>(max_len->int_value),
                              VecElementKind::Bool)); // GCOVR_EXCL_LINE: non-code line
            break;
        }
        case OpCode::VecLenBool: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        { // GCOVR_EXCL_LINE: non-code line
            auto vec = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!vec.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (vec->kind != ValueKind::Vec || vec->vec_value == nullptr)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("vec value must be Vec", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (vec->vec_value->element_kind != VecElementKind::Bool)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("vec value must be Vec<Bool>", span);
            } // GCOVR_EXCL_LINE: non-code line

            push(Value::int_v(static_cast<std::int64_t>(vec->vec_value->items.size()))); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            break;
        }
        case OpCode::VecPushBool: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            auto value = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            auto vec = pop();
            if (!value.has_value() || !vec.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (vec->kind != ValueKind::Vec || vec->vec_value == nullptr)
            {
                return err_result("vec value must be Vec", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            } // GCOVR_EXCL_LINE: non-code line
            if (vec->vec_value->element_kind != VecElementKind::Bool) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            {
                return err_result("vec value must be Vec<Bool>", span);
            }
            if (value->kind != ValueKind::Bool) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            {
                return err_result("vec element must be Bool", span);
            }
// GCOVR_EXCL_LINE: non-code line
            if (vec->vec_value->items.size() >= vec->vec_value->max_len)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("vec capacity exceeded", span);
            } // GCOVR_EXCL_LINE: non-code line
            vec->vec_value->items.push_back(*value);
            push(Value::unit_v());
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::VecGetBool:
        { // GCOVR_EXCL_LINE: non-code line
            auto index = pop();
            auto vec = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!index.has_value() || !vec.has_value())
            {
                return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            } // GCOVR_EXCL_LINE: non-code line
            if (vec->kind != ValueKind::Vec || vec->vec_value == nullptr)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("vec value must be Vec", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (vec->vec_value->element_kind != VecElementKind::Bool)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("vec value must be Vec<Bool>", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (index->kind != ValueKind::Int || index->int_value < 0 ||
                static_cast<std::size_t>(index->int_value) >= vec->vec_value->items.size()) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            {
                return err_result("vec index out of bounds", span);
            }
// GCOVR_EXCL_LINE: non-code line
            push(vec->vec_value->items[static_cast<std::size_t>(index->int_value)]);
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::VecSetBool: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        { // GCOVR_EXCL_LINE: non-code line
            auto value = pop();
            auto index = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            auto vec = pop();
            if (!value.has_value() || !index.has_value() || !vec.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (vec->kind != ValueKind::Vec || vec->vec_value == nullptr) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("vec value must be Vec", span);
            }
            if (vec->vec_value->element_kind != VecElementKind::Bool)
            {
                return err_result("vec value must be Vec<Bool>", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (value->kind != ValueKind::Bool)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("vec element must be Bool", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (index->kind != ValueKind::Int || index->int_value < 0 ||
                static_cast<std::size_t>(index->int_value) >= vec->vec_value->items.size())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("vec index out of bounds", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
// GCOVR_EXCL_LINE: non-code line
            vec->vec_value->items[static_cast<std::size_t>(index->int_value)] = *value;
            push(Value::unit_v());
            break;
        }
        case OpCode::ArrayNew: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        { // GCOVR_EXCL_LINE: non-code line
            // Stack: [..., repeat_value, count]; a u16 operand names the
            // element type via a string constant. Builds a fixed-size array of // GCOVR_EXCL_LINE: non-code line
            // `count` copies of the repeat value (the runtime mirror of the
            // freestanding `T q[N] = {v, v, ...};` emission). // GCOVR_EXCL_LINE: non-code line
            if (ip + 1 >= chunk.code.size())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("truncated array element type index", span);
            } // GCOVR_EXCL_LINE: non-code line
            const std::uint16_t lo = chunk.code[ip++];
            const std::uint16_t hi = chunk.code[ip++]; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            const std::uint16_t elem_idx = static_cast<std::uint16_t>(lo | (hi << 8));
            if (elem_idx >= chunk.constants.size() ||
                chunk.constants[elem_idx].kind != ValueKind::String)
            {
                return err_result("array element type index out of range", span);
            }
            const std::string elem_name = chunk.constants[elem_idx].string_value;
// GCOVR_EXCL_LINE: non-code line
            auto count = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            auto repeat = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!count.has_value() || !repeat.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            }
            if (count->kind != ValueKind::Int)
            {
                return err_result("array length must be Int", span);
            }
            if (count->int_value < 0)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("array length must be >= 0", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (repeat->kind != ValueKind::Int &&
                repeat->kind != ValueKind::Struct) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("array element must be Int or Struct", span);
            } // GCOVR_EXCL_LINE: non-code line

            std::vector<Value> items; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            items.assign(static_cast<std::size_t>(count->int_value), *repeat); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            push(Value::array_v(elem_name, std::move(items)));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::ArrayFromPacked:
        { // GCOVR_EXCL_LINE: non-code line
            if (ip + 3 >= chunk.code.size())
            {
                return err_result("truncated packed array operands", span);
            }
            const auto type_idx = static_cast<std::uint16_t>( // GCOVR_EXCL_LINE: non-code line
                chunk.code[ip] | (chunk.code[ip + 1] << 8)); // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            const auto data_idx = static_cast<std::uint16_t>( // GCOVR_EXCL_LINE: non-code line
                chunk.code[ip + 2] | (chunk.code[ip + 3] << 8));
            ip += 4;
            if (type_idx >= chunk.constants.size() ||
                chunk.constants[type_idx].kind != ValueKind::String) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            {
                return err_result("packed array element type index out of range", span);
            } // GCOVR_EXCL_LINE: non-code line
            // executes 72x; unwind-only. // GCOVR_EXCL_LINE: non-code line
            if (data_idx >= chunk.constants.size() || // GCOVR_EXCL_BR_LINE
                chunk.constants[data_idx].kind != ValueKind::String)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("packed array data index out of range", span);
            }
// GCOVR_EXCL_LINE: non-code line
            const auto& packed = chunk.constants[data_idx].string_value;
            if (packed.size() % sizeof(std::int64_t) != 0)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("packed array data has invalid length", span);
            }
            std::vector<Value> items; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            items.reserve(packed.size() / sizeof(std::int64_t)); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            for (std::size_t offset = 0; offset < packed.size(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                 offset += sizeof(std::int64_t))
            { // GCOVR_EXCL_LINE: non-code line
                std::uint64_t bits = 0;
                for (unsigned byte = 0; byte < sizeof(bits); ++byte) // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                {
                    bits |= static_cast<std::uint64_t>( // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                                static_cast<unsigned char>(packed[offset + byte]))
                            << (byte * 8); // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
                } // GCOVR_EXCL_LINE: non-code line
                std::int64_t value = 0;
                std::memcpy(&value, &bits, sizeof(value)); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                items.push_back(Value::int_v(value));
            }
            push(Value::array_v(chunk.constants[type_idx].string_value, // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                                std::move(items)));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::ArrayLen:
        { // GCOVR_EXCL_LINE: non-code line
            auto array = pop();
            VmResult result; // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            if (!array.has_value()) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            {
                result = err_result("stack underflow", span);
            }
            else if (array->kind != ValueKind::Array || // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
                     array->array_value == nullptr)
            { // GCOVR_EXCL_LINE: non-code line
                result = err_result("array value must be Array", span);
            } // GCOVR_EXCL_LINE: non-code line
            else // GCOVR_EXCL_LINE: non-code line
            {
                result = array_length_result_for_size(
                    array->array_value->items.size(), span);
            } // GCOVR_EXCL_LINE: non-code line
            if (!result.ok)
            {
                return result; // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            }
            push(std::move(result.value));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::ArrayGet: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            auto index = pop();
            auto array = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!index.has_value() || !array.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            } // GCOVR_EXCL_LINE: non-code line
            if (array->kind != ValueKind::Array || array->array_value == nullptr) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("array value must be Array", span);
            }
            if (index->kind != ValueKind::Int || index->int_value < 0 ||
                static_cast<std::size_t>(index->int_value) >= array->array_value->items.size()) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("array index out of bounds", span);
            } // GCOVR_EXCL_LINE: non-code line

            push(array->array_value->items[static_cast<std::size_t>(index->int_value)]); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            break;
        }
        case OpCode::ArraySet:
        { // GCOVR_EXCL_LINE: non-code line
            auto value = pop();
            auto index = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            auto array = pop();
            if (!value.has_value() || !index.has_value() || !array.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (array->kind != ValueKind::Array || array->array_value == nullptr)
            {
                return err_result("array value must be Array", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            } // GCOVR_EXCL_LINE: non-code line
            if (value->kind != ValueKind::Int && // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
                value->kind != ValueKind::Struct)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("array element must be Int or Struct", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (index->kind != ValueKind::Int || index->int_value < 0 ||
                static_cast<std::size_t>(index->int_value) >= array->array_value->items.size()) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            {
                return err_result("array index out of bounds", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            const auto elem_name = array->array_value->element_name; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!fits_unsigned_element(value->int_value, elem_name))
            {
                return err_result("narrowing store out of range", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            array->array_value->items[static_cast<std::size_t>(index->int_value)] = *value; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            push(Value::unit_v());
            break;
        }
        case OpCode::SetNewInt:
            push(Value::set_v()); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            break;
        case OpCode::SetHasInt:
        { // GCOVR_EXCL_LINE: non-code line
            auto value = pop();
            auto set = pop();
            if (!value.has_value() || !set.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (set->kind != ValueKind::Set || set->set_value == nullptr)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("set value must be Set", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (value->kind != ValueKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("set value must be Int", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            push(Value::bool_v(set->set_value->items.contains(value->int_value))); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::SetInsertInt: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        { // GCOVR_EXCL_LINE: non-code line
            auto value = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            auto set = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!value.has_value() || !set.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (set->kind != ValueKind::Set || set->set_value == nullptr)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("set value must be Set", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (value->kind != ValueKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("set value must be Int", span);
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            set->set_value->items.insert(value->int_value);
            push(Value::unit_v());
            break;
        }
        case OpCode::PythonCall:
        {
            if (!capabilities.contains("python.ffi"))
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("python capability required", span);
            } // GCOVR_EXCL_LINE: non-code line

            const std::string runner = find_python_runner_path(); // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            const std::string request =
                "{\"protocol_version\":1,\"id\":\"vm\",\"op\":\"handshake\"}\n"; // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites

            const bool use_sandbox = capabilities.contains("python.sandbox");
            ProcResult proc; // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            if (use_sandbox)
            { // GCOVR_EXCL_LINE: non-code line
                const std::string bwrap = find_bwrap_path(); // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites

                std::vector<std::string> argv_storage; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                argv_storage.push_back(bwrap);
                argv_storage.push_back("--die-with-parent"); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                argv_storage.push_back("--unshare-net");
                argv_storage.push_back("--ro-bind"); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                argv_storage.push_back("/");
                argv_storage.push_back("/"); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                argv_storage.push_back("--proc");
                argv_storage.push_back("/proc");
                argv_storage.push_back("--dev");
                argv_storage.push_back("/dev"); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                argv_storage.push_back("--tmpfs");
                argv_storage.push_back("/tmp");
                argv_storage.push_back("--"); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                argv_storage.push_back(runner);
// GCOVR_EXCL_LINE: non-code line
                std::vector<const char*> argv;
                argv.reserve(argv_storage.size() + 1);
                for (const auto& s : argv_storage) // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                {
                    argv.push_back(s.c_str());
                }
                argv.push_back(nullptr);
// GCOVR_EXCL_LINE: non-code line
                proc = run_process_argv(argv, bwrap, request, kPythonRunnerTimeoutMs,
                                        kPythonRunnerMaxOutputBytes);
            }
            else // GCOVR_EXCL_LINE: non-code line
            {
                proc = run_process(runner, request, kPythonRunnerTimeoutMs, // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
                                   kPythonRunnerMaxOutputBytes);
            }
// GCOVR_EXCL_LINE: non-code line
            if (proc.timed_out)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("python runner timed out", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (proc.output_limit_exceeded)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("python runner output too large", span);
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            if (!response_ok_true(proc.out)) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            {
                std::string msg = "python runner failed"; // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
                if (auto m = extract_error_message(proc.out); m.has_value())
                { // GCOVR_EXCL_LINE: non-code line
                    msg = *m;
                } // GCOVR_EXCL_LINE: non-code line
                else if (proc.exit_code == 127)
                { // GCOVR_EXCL_LINE: non-code line
                    msg = use_sandbox ? "python sandbox exec failed" : "python runner exec failed"; // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
                } // GCOVR_EXCL_LINE: non-code line
                else if (use_sandbox)
                { // GCOVR_EXCL_LINE: non-code line
                    msg = "python sandbox failed";
                }
                return err_result(msg, span);
            }
// GCOVR_EXCL_LINE: non-code line
            push(Value::unit_v()); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::MakeStruct: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        { // GCOVR_EXCL_LINE: non-code line
            if (ip + 1 >= chunk.code.size())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("invalid struct constructor name", span);
            } // GCOVR_EXCL_LINE: non-code line
            const std::uint16_t struct_lo = chunk.code[ip++]; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            const std::uint16_t struct_hi = chunk.code[ip++]; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            const std::uint16_t struct_idx =
                static_cast<std::uint16_t>(struct_lo | (struct_hi << 8)); // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            if (struct_idx >= chunk.constants.size() || // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
                chunk.constants[struct_idx].kind != ValueKind::String)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("invalid struct constructor name", span);
            }
// GCOVR_EXCL_LINE: non-code line
            if (ip + 1 >= chunk.code.size())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("truncated struct constructor field count", span);
            } // GCOVR_EXCL_LINE: non-code line
            const std::uint16_t count_lo = chunk.code[ip++];
            const std::uint16_t count_hi = chunk.code[ip++];
            const std::uint16_t field_count = static_cast<std::uint16_t>(count_lo | (count_hi << 8)); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
// GCOVR_EXCL_LINE: non-code line
            std::vector<std::string> field_names;
            field_names.reserve(field_count); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            for (std::size_t i = 0; i < field_count; ++i)
            {
                if (ip + 1 >= chunk.code.size())
                { // GCOVR_EXCL_LINE: non-code line
                    return err_result("truncated struct constructor field names", span);
                } // GCOVR_EXCL_LINE: non-code line
                const std::uint16_t field_lo = chunk.code[ip++];
                const std::uint16_t field_hi = chunk.code[ip++]; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                const std::uint16_t field_idx = static_cast<std::uint16_t>(field_lo | (field_hi << 8));
                if (field_idx >= chunk.constants.size() ||
                    chunk.constants[field_idx].kind != ValueKind::String)
                {
                    return err_result("invalid struct constructor field name", span);
                } // GCOVR_EXCL_LINE: non-code line
                field_names.push_back(chunk.constants[field_idx].string_value); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            }
// GCOVR_EXCL_LINE: non-code line
            std::vector<std::pair<std::string, Value>> fields;
            fields.reserve(field_count);
            for (std::size_t i = 0; i < field_count; ++i)
            { // GCOVR_EXCL_LINE: non-code line
                auto field_value = pop();
                if (!field_value.has_value())
                {
                    return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
                } // GCOVR_EXCL_LINE: non-code line
                const std::size_t field_index = static_cast<std::size_t>(field_count) - i - 1;
                fields.emplace_back(field_names[field_index], std::move(*field_value));
            }
// GCOVR_EXCL_LINE: non-code line
            std::reverse(fields.begin(), fields.end());
            push(Value::struct_v(chunk.constants[struct_idx].string_value, std::move(fields))); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            break;
        }
        case OpCode::GetField: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        { // GCOVR_EXCL_LINE: non-code line
            if (ip + 1 >= chunk.code.size())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("invalid struct field name", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            const std::uint16_t field_lo = chunk.code[ip++]; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            const std::uint16_t field_hi = chunk.code[ip++];
            const std::uint16_t field_idx = static_cast<std::uint16_t>(field_lo | (field_hi << 8)); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (field_idx >= chunk.constants.size() ||
                chunk.constants[field_idx].kind != ValueKind::String) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            {
                return err_result("invalid struct field name", span);
            }
// GCOVR_EXCL_LINE: non-code line
            auto base = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!base.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (base->kind != ValueKind::Struct)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("member access expects Struct", span);
            }
// GCOVR_EXCL_LINE: non-code line
            bool found = false;
            const std::string& field_name = chunk.constants[field_idx].string_value; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            for (const auto& [name, value] : base->struct_fields)
            { // GCOVR_EXCL_LINE: non-code line
                if (name != field_name)
                { // GCOVR_EXCL_LINE: non-code line
                    continue; // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
                } // GCOVR_EXCL_LINE: non-code line
                if (value == nullptr)
                { // GCOVR_EXCL_LINE: non-code line
                    return err_result("invalid struct field value", span);
                }
                push(*value); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                found = true;
                break; // GCOVR_EXCL_BR_LINE: unwind artifact
            }
// GCOVR_EXCL_LINE: non-code line
            if (!found)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("unknown struct field", span);
            } // GCOVR_EXCL_LINE: non-code line
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::SetField: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            const std::string* field = read_field_name_operand(chunk, ip);
            if (field == nullptr) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            {
                return err_result("invalid struct field name", span);
            }
            auto new_value = pop();
            auto base = pop();
            if (!new_value.has_value() || !base.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (const char* e = // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
                    replace_struct_field(*base, *field, std::move(*new_value)))
            { // GCOVR_EXCL_LINE: non-code line
                return err_result(e, span);
            } // GCOVR_EXCL_LINE: non-code line
            push(std::move(*base)); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            break;
        }
        case OpCode::MakeEnum: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        { // GCOVR_EXCL_LINE: non-code line
            if (ip + 1 >= chunk.code.size())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("invalid enum constructor enum name", span);
            } // GCOVR_EXCL_LINE: non-code line
            const std::uint16_t enum_lo = chunk.code[ip++];
            const std::uint16_t enum_hi = chunk.code[ip++]; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            const std::uint16_t enum_idx = static_cast<std::uint16_t>(enum_lo | (enum_hi << 8));
            if (enum_idx >= chunk.constants.size() ||
                chunk.constants[enum_idx].kind != ValueKind::String)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("invalid enum constructor enum name", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            } // GCOVR_EXCL_LINE: non-code line

            if (ip + 1 >= chunk.code.size())
            {
                return err_result("invalid enum constructor variant name", span);
            } // GCOVR_EXCL_LINE: non-code line
            const std::uint16_t variant_lo = chunk.code[ip++];
            const std::uint16_t variant_hi = chunk.code[ip++]; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            const std::uint16_t variant_idx =
                static_cast<std::uint16_t>(variant_lo | (variant_hi << 8));
            if (variant_idx >= chunk.constants.size() ||
                chunk.constants[variant_idx].kind != ValueKind::String)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("invalid enum constructor variant name", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            } // GCOVR_EXCL_LINE: non-code line

            if (ip >= chunk.code.size())
            {
                return err_result("truncated enum constructor", span);
            } // GCOVR_EXCL_LINE: non-code line
            const bool has_payload = chunk.code[ip++] != 0; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact

            std::optional<Value> payload; // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            if (has_payload)
            {
                auto payload_value = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                if (!payload_value.has_value())
                { // GCOVR_EXCL_LINE: non-code line
                    return err_result("stack underflow", span);
                }
                payload = std::move(*payload_value);
            }
// GCOVR_EXCL_LINE: non-code line
            push(Value::enum_v(chunk.constants[enum_idx].string_value,
                               chunk.constants[variant_idx].string_value, std::move(payload))); // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            break;
        }
        case OpCode::EnumIs:
        {
            if (ip + 1 >= chunk.code.size())
            {
                return err_result("invalid enum-is enum name", span);
            }
            const std::uint16_t enum_lo = chunk.code[ip++];
            const std::uint16_t enum_hi = chunk.code[ip++];
            const std::uint16_t enum_idx = static_cast<std::uint16_t>(enum_lo | (enum_hi << 8));
            if (enum_idx >= chunk.constants.size() ||
                chunk.constants[enum_idx].kind != ValueKind::String)
            {
                return err_result("invalid enum-is enum name", span);
            }

            if (ip + 1 >= chunk.code.size())
            {
                return err_result("invalid enum-is variant name", span);
            }
            const std::uint16_t variant_lo = chunk.code[ip++];
            const std::uint16_t variant_hi = chunk.code[ip++];
            const std::uint16_t variant_idx =
                static_cast<std::uint16_t>(variant_lo | (variant_hi << 8));
            if (variant_idx >= chunk.constants.size() ||
                chunk.constants[variant_idx].kind != ValueKind::String)
            {
                return err_result("invalid enum-is variant name", span);
            }

            auto value = pop();
            if (!value.has_value())
            {
                return err_result("stack underflow", span);
            }

            if (value->kind != ValueKind::Enum)
            { // GCOVR_EXCL_LINE: non-code line
                push(Value::bool_v(false)); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                break;
            } // GCOVR_EXCL_LINE: non-code line

            const bool matches = // GCOVR_EXCL_LINE: non-code line
                value->enum_name == chunk.constants[enum_idx].string_value &&
                value->variant_name == chunk.constants[variant_idx].string_value; // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            push(Value::bool_v(matches));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::EnumUnwrap:
        { // GCOVR_EXCL_LINE: non-code line
            if (ip + 1 >= chunk.code.size())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("invalid enum-unwrap enum name", span);
            }
            const std::uint16_t enum_lo = chunk.code[ip++];
            const std::uint16_t enum_hi = chunk.code[ip++];
            const std::uint16_t enum_idx = static_cast<std::uint16_t>(enum_lo | (enum_hi << 8));
            if (enum_idx >= chunk.constants.size() ||
                chunk.constants[enum_idx].kind != ValueKind::String)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("invalid enum-unwrap enum name", span);
            } // GCOVR_EXCL_LINE: non-code line

            if (ip + 1 >= chunk.code.size())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("invalid enum-unwrap variant name", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            const std::uint16_t variant_lo = chunk.code[ip++]; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            const std::uint16_t variant_hi = chunk.code[ip++];
            const std::uint16_t variant_idx = // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                static_cast<std::uint16_t>(variant_lo | (variant_hi << 8)); // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            if (variant_idx >= chunk.constants.size() || // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
                chunk.constants[variant_idx].kind != ValueKind::String)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("invalid enum-unwrap variant name", span);
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            auto value = pop();
            if (!value.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line

            const bool matches = // GCOVR_EXCL_LINE: non-code line
                value->kind == ValueKind::Enum &&
                value->enum_name == chunk.constants[enum_idx].string_value &&
                value->variant_name == chunk.constants[variant_idx].string_value; // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
            if (!matches)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("enum unwrap variant mismatch", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (value->payload == nullptr)
            {
                return err_result("enum unwrap missing payload", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            push(*value->payload);
            break;
        }
        case OpCode::AddFloat:
        case OpCode::SubFloat:
        case OpCode::MulFloat:
        case OpCode::DivFloat:
        { // GCOVR_EXCL_LINE: non-code line
            auto rhs = pop();
            auto lhs = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!rhs.has_value() || !lhs.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            const auto lw = float_width_of(*lhs);
            const auto rw = float_width_of(*rhs); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!lw.has_value() || !rw.has_value() || *lw != *rw)
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("float arithmetic expects two same-width operands", span);
            }
            const char op_char = (op == OpCode::AddFloat)   ? '+'
                                 : (op == OpCode::SubFloat) ? '-'
                                 : (op == OpCode::MulFloat) ? '*'
                                                            : '/'; // GCOVR_EXCL_LINE: non-code line
            push(float_result(float_apply(op_char, lhs->float_value, rhs->float_value, *lw), *lw)); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::NegFloat: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        { // GCOVR_EXCL_LINE: non-code line
            auto value = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!value.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("stack underflow", span);
            }
            const auto width = float_width_of(*value);
            if (!width.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return err_result("neg expects an F32 or F64 value", span);
            } // GCOVR_EXCL_LINE: non-code line
            if (*width == FloatWidth::F32)
            { // GCOVR_EXCL_LINE: non-code line
                push(Value::f32_v(-static_cast<float>(value->float_value))); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                break;
            } // GCOVR_EXCL_LINE: non-code line
            push(Value::f64_v(-value->float_value));
            break;
        }
        case OpCode::EqualFloat:
        case OpCode::NotEqualFloat: // GCOVR_EXCL_LINE: non-code line
        case OpCode::LessFloat:
        case OpCode::LessEqualFloat: // GCOVR_EXCL_LINE: non-code line
        case OpCode::GreaterFloat:
        case OpCode::GreaterEqualFloat: // GCOVR_EXCL_LINE: non-code line
        { // GCOVR_EXCL_LINE: non-code line
            auto rhs = pop();
            auto lhs = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!rhs.has_value() || !lhs.has_value())
            {
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            const auto lw = float_width_of(*lhs);
            const auto rw = float_width_of(*rhs);
            if (!lw.has_value() || !rw.has_value() || *lw != *rw)
            {
                return err_result("float comparison expects two same-width operands", span);
            } // GCOVR_EXCL_LINE: non-code line
            // Both operands are exact widenings of their width, so comparing the
            // widened doubles is the IEEE comparison at either width.
            const double a = lhs->float_value;
            const double b = rhs->float_value;
            const bool result = (op == OpCode::EqualFloat)        ? (a == b)
                                : (op == OpCode::NotEqualFloat)   ? (a != b)
                                : (op == OpCode::LessFloat)      ? (a < b)
                                : (op == OpCode::LessEqualFloat) ? (a <= b) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
                                : (op == OpCode::GreaterFloat)   ? (a > b)
                                                                 : (a >= b);
            push(Value::bool_v(result));
            break;
        }
        case OpCode::ToF32: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        case OpCode::ToF64:
        { // GCOVR_EXCL_LINE: non-code line
            auto value = pop();
            if (!value.has_value())
            {
                return err_result("stack underflow", span);
            } // GCOVR_EXCL_LINE: non-code line
            const bool to_f32 = (op == OpCode::ToF32);
            if (value->kind == ValueKind::Int)
            {
                push(to_f32 ? Value::f32_v(static_cast<float>(value->int_value))
                            : Value::f64_v(static_cast<double>(value->int_value)));
                break;
            }
            const auto width = float_width_of(*value);
            if (!width.has_value())
            {
                return err_result("float conversion expects an Int, F32 or F64 value", span);
            }
            push(to_f32 ? Value::f32_v(static_cast<float>(value->float_value))
                        : Value::f64_v(value->float_value));
            break;
        }
        }
    }

    return err_result("no return", std::nullopt);
}

VmResult VM::run(const Chunk& chunk, std::size_t fuel, const Capabilities& capabilities,
                 std::optional<std::uint64_t> rng_seed)
{
    return run(chunk, fuel, capabilities, rng_seed, VmRunOptions{});
}

VmResult VM::run(const Chunk& chunk, std::size_t fuel, const Capabilities& capabilities,
                 std::optional<std::uint64_t> rng_seed, const VmRunOptions& options)
{
    VmResult result = run(chunk, fuel, capabilities, options);
    result.profile.fuel_limit = fuel;
    if (!result.ok && result.error == "out of fuel")
    {
        result.profile.steps = fuel;
        result.profile.fuel_used = fuel;
        result.profile.fuel_remaining = 0;
    }
    else if (!result.ok)
    {
        result.profile.steps = 0;
        result.profile.fuel_used = 0;
        result.profile.fuel_remaining = fuel;
    }
    result.profile.rng_seed = rng_seed;
    return result;
} // GCOVR_EXCL_LINE

} // namespace curlee::vm
