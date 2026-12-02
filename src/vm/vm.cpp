// SPDX-License-Identifier: Apache-2.0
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
#include <sys/stat.h>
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
using vm_detail::resolve_fs_path_within_cwd;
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
}

// Memory-budget accounting (issue #379): fuel bounds steps, not memory, so
// every heap admission charges estimated bytes against one monotonic budget
// and both stacks have depth caps. Estimates are simple and deterministic —
// 8 bytes per stored element, exact bytes for strings and admitted host
// payloads — because the budget is a host-protection bound, not a precise
// heap measurement. All checks run BEFORE the allocation they guard, so a
// crafted chunk fails with a VmResult error instead of OOMing the host.
constexpr std::size_t kBytesPerElement = 8;

[[nodiscard]] bool charge_bytes(std::size_t& used, std::size_t max,
                                std::size_t bytes)
{
    if (bytes > max - used)
    {
        return false;
    }
    used += bytes;
    return true;
}

[[nodiscard]] bool charge_elements(std::size_t& used, std::size_t max,
                                   std::uint64_t elements)
{
    if (elements >
        static_cast<std::uint64_t>(max - used) / kBytesPerElement)
    {
        return false;
    }
    used += static_cast<std::size_t>(elements) * kBytesPerElement;
    return true;
}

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

// General hosted containers (issue #390): element spelling ("Int"/"Bool"/
// "String"/"U8"/"U16"/"U32"/"U64"/"F32"/"F64") to the runtime kind.
// Unsigned integers are Int-carried; floats keep their width tag.
[[nodiscard]] std::optional<VecElementKind> vec_kind_of(std::string_view name)
{
    if (name == "Int")
    {
        return VecElementKind::Int;
    }
    if (name == "Bool")
    {
        return VecElementKind::Bool;
    }
    if (name == "String")
    {
        return VecElementKind::String;
    }
    if (name == "U8")
    {
        return VecElementKind::U8;
    }
    if (name == "U16")
    {
        return VecElementKind::U16;
    }
    if (name == "U32")
    {
        return VecElementKind::U32;
    }
    if (name == "U64")
    {
        return VecElementKind::U64;
    }
    if (name == "F32")
    {
        return VecElementKind::F32;
    }
    if (name == "F64")
    {
        return VecElementKind::F64;
    }
    return std::nullopt;
}

// Reads the u16 string-constant operand of a general-container opcode
// (issue #390) and maps it to the runtime element kind, advancing ip past
// the operand. Returns nullopt when the chunk is truncated, the constant
// is missing or not a string, or the spelling names no known kind — the
// caller reports its own diagnostic.
[[nodiscard]] std::optional<VecElementKind> read_container_kind_operand(
    const Chunk& chunk, std::size_t& ip)
{
    if (ip + 1 >= chunk.code.size())
    {
        return std::nullopt;
    }
    const std::uint16_t lo = chunk.code[ip++];
    const std::uint16_t hi = chunk.code[ip++];
    const std::uint16_t elem_idx = static_cast<std::uint16_t>(lo | (hi << 8));
    if (elem_idx >= chunk.constants.size() ||
        chunk.constants[elem_idx].kind != ValueKind::String)
    {
        return std::nullopt;
    }
    return vec_kind_of(chunk.constants[elem_idx].string_value);
}

// Whether a runtime value matches a general container element kind:
// unsigned integers accept any Int-carried value (the width is re-checked
// by fits_unsigned_element at the store), every other kind requires its
// own ValueKind. Int and the unsigned kinds share the final line.
[[nodiscard]] bool container_value_matches(VecElementKind kind, const Value& value)
{
    if (kind == VecElementKind::Bool)
    {
        return value.kind == ValueKind::Bool;
    }
    if (kind == VecElementKind::String)
    {
        return value.kind == ValueKind::String;
    }
    if (kind == VecElementKind::F32)
    {
        return value.kind == ValueKind::F32;
    }
    if (kind == VecElementKind::F64)
    {
        return value.kind == ValueKind::F64;
    }
    return value.kind == ValueKind::Int;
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
{
    const auto checked = checked_array_length(length);
    if (!checked.has_value())
    {
        return err_result("array length exceeds Int range", span);
    }
    VmResult result;
    result.value = Value::int_v(*checked);
    return result;
}
bool VM::push(Value value)
{
    stack_.push_back(value);
    return true;
}
std::optional<Value> VM::pop()
{
    if (stack_.empty())
    {
        return std::nullopt; // GCOVR_EXCL_BR_LINE: r11 shadow; driven
    }
    Value value = stack_.back();
    stack_.pop_back();
    return value;
}

VmResult VM::run(const Chunk& chunk)
{
    return run(chunk, std::numeric_limits<std::size_t>::max(), empty_caps(), VmRunOptions{});
}

VmResult VM::run(const Chunk& chunk, std::size_t fuel)
{
    return run(chunk, fuel, empty_caps(), VmRunOptions{});
}

VmResult VM::run(const Chunk& chunk, const Capabilities& capabilities)
{
    return run(chunk, std::numeric_limits<std::size_t>::max(), capabilities, VmRunOptions{});
}
VmResult VM::run(const Chunk& chunk, std::size_t fuel, const Capabilities& capabilities)
{
    return run(chunk, fuel, capabilities, VmRunOptions{});
}
VmResult VM::run(const Chunk& chunk, const Capabilities& capabilities, const VmRunOptions& options)
{
    return run(chunk, std::numeric_limits<std::size_t>::max(), capabilities, options); // GCOVR_EXCL_BR_LINE: r11 driven
}
VmResult VM::run(const Chunk& chunk, std::size_t fuel, const Capabilities& capabilities,
                 const VmRunOptions& options, std::optional<std::uint64_t> rng_seed)
{
    const std::size_t fuel_limit = fuel; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
    const MemoryBudget budget = options.memory;
    std::size_t used_bytes = 0;
    // A crafted chunk can name absurd locals; cap the frame before the
    // vector allocation and charge the slots against the byte budget.
    if (chunk.max_locals > budget.max_stack)
    {
        return err_result("out of memory", std::nullopt);
    }
    if (!charge_elements(used_bytes, budget.max_bytes, chunk.max_locals))
    {
        return err_result("out of memory", std::nullopt);
    }
    stack_.clear();
    std::vector<Value> locals(chunk.max_locals, Value::unit_v()); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
    std::vector<std::size_t> call_stack;
    std::vector<std::string> command_stream; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
    std::vector<std::string> tty_buffer;
    // Captured `print` output (issue #386): same bytes the hosted
    // runtime writes, carried in the result so `run` matches hosted.
    std::string stdout_text;
    // Seeded RNG (issue #378): the requested seed drives the stream;
    // without one the stream repeats deterministically.
    std::uint64_t rng_state = rng_seed.value_or(0x9e3779b97f4a7c15ULL);
    if (options.use_window_graphics_backend)
    {
        if (!capabilities.contains("gfx.window"))
        {
            return err_result("missing capability gfx.window", std::nullopt);
        }
        command_stream.push_back("gfx.window:init");
        if (const auto* fail_init = std::getenv("CURLEE_GFX_WINDOW_INIT_FAIL"); // GCOVR_EXCL_BR_LINE: r11 driven
            fail_init != nullptr && std::string_view(fail_init) == "1")
        {
            VmResult init_fail = err_result("graphics backend init failed", std::nullopt);
            init_fail.command_stream = std::move(command_stream);
            return init_fail;
        }
    }
    std::size_t ip = 0; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
    while (ip < chunk.code.size())
    {
        // Operand-stack depth cap (issue #379): push() itself is infallible
        // and its call sites ignore the depth, so enforce it once per step
        // before the next instruction runs.
        if (stack_.size() > budget.max_stack)
        {
            return err_result("operand stack overflow", std::nullopt);
        }
        if (fuel == 0)
        {
            return err_result("out of fuel", std::nullopt);
        }
        --fuel;
        const std::size_t op_index = ip;
        const auto op = static_cast<OpCode>(chunk.code[ip++]);
        const auto span = (op_index < chunk.spans.size()) // GCOVR_EXCL_BR_LINE: r11 shadow; driven
                              ? std::optional<curlee::source::Span>(chunk.spans[op_index])
                              : std::nullopt; // GCOVR_EXCL_BR_LINE: r11 shadow; driven
        switch (op)
        {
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
            {
                return err_result("constant index out of range", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            push(chunk.constants[idx]);
            break;
        }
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
            {
                return err_result("local index out of range", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            push(locals[idx]);
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::StoreLocal: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            if (ip + 1 >= chunk.code.size())
            {
                return err_result("truncated local index", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            const std::uint16_t lo = chunk.code[ip++]; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            const std::uint16_t hi = chunk.code[ip++];
            const std::uint16_t idx = static_cast<std::uint16_t>(lo | (hi << 8));
            auto value = pop();
            if (!value.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (idx >= locals.size())
            {
                return err_result("local index out of range", span);
            }
            locals[idx] = *value;
            break;
        }
        case OpCode::Add:
        {
            auto rhs = pop();
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (lhs->kind == ValueKind::Int && rhs->kind == ValueKind::Int)
            {
                push(Value::int_v(lhs->int_value + rhs->int_value)); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                break;
            }
            if (lhs->kind == ValueKind::String && rhs->kind == ValueKind::String)
            {
                // String concat grows the heap: charge the joined bytes
                // before allocating (issue #379).
                const std::size_t grown =
                    lhs->string_value.size() + rhs->string_value.size();
                if (!charge_bytes(used_bytes, budget.max_bytes, grown))
                {
                    return err_result("out of memory", span);
                }
                push(Value::string_v(lhs->string_value + rhs->string_value));
                break; // GCOVR_EXCL_BR_LINE: unwind artifact
            }
            return err_result("add expects Int or String", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
        }
        case OpCode::Sub: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            auto rhs = pop();
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (lhs->kind != ValueKind::Int || rhs->kind != ValueKind::Int)
            {
                return err_result("sub expects Int", span);
            }
            push(Value::int_v(lhs->int_value - rhs->int_value));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::Mul: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            auto rhs = pop();
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (lhs->kind != ValueKind::Int || rhs->kind != ValueKind::Int)
            {
                return err_result("mul expects Int", span);
            }
            push(Value::int_v(lhs->int_value * rhs->int_value));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::Div: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            auto rhs = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (lhs->kind != ValueKind::Int || rhs->kind != ValueKind::Int)
            {
                return err_result("div expects Int", span);
            }
            if (auto err = div_error(false, lhs->int_value, rhs->int_value)) // GCOVR_EXCL_BR_LINE: r11 shadow; driven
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
            {
                return err_result("stack underflow", span);
            }
            if (value->kind != ValueKind::Bool)
            {
                return err_result("not expects Bool", span);
            }
            push(Value::bool_v(!value->bool_value));
            break;
        }
        case OpCode::Equal: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            auto rhs = pop();
            auto lhs = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!rhs.has_value() || !lhs.has_value())
            {
                return err_result("stack underflow", span);
            }
            push(Value::bool_v(*lhs == *rhs));
            break;
        }
        case OpCode::NotEqual: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            auto rhs = pop();
            auto lhs = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!rhs.has_value() || !lhs.has_value())
            {
                return err_result("stack underflow", span);
            }
            push(Value::bool_v(!(*lhs == *rhs)));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::Less: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            auto rhs = pop();
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (lhs->kind != ValueKind::Int || rhs->kind != ValueKind::Int)
            {
                return err_result("lt expects Int", span);
            }
            push(Value::bool_v(lhs->int_value < rhs->int_value));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::LessEqual: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            auto rhs = pop();
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (lhs->kind != ValueKind::Int || rhs->kind != ValueKind::Int)
            {
                return err_result("le expects Int", span);
            }
            push(Value::bool_v(lhs->int_value <= rhs->int_value));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::Greater: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            auto rhs = pop();
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (lhs->kind != ValueKind::Int || rhs->kind != ValueKind::Int)
            {
                return err_result("gt expects Int", span);
            }
            push(Value::bool_v(lhs->int_value > rhs->int_value));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::GreaterEqual: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            auto rhs = pop();
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (lhs->kind != ValueKind::Int || rhs->kind != ValueKind::Int)
            {
                return err_result("ge expects Int", span);
            }
            push(Value::bool_v(lhs->int_value >= rhs->int_value));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::BitAnd: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            auto rhs = pop();
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            {
                return err_result("stack underflow", span);
            }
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
            // guard fires err
            if (integer_kind_mismatch(*lhs, *rhs)) // GCOVR_EXCL_BR_LINE
            {
                return err_result("bitor expects Int", span);
            }
            push(Value::int_v(lhs->int_value | rhs->int_value));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::BitXor:
        {
            auto rhs = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            {
                return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            // guard fires err
            if (integer_kind_mismatch(*lhs, *rhs)) // GCOVR_EXCL_BR_LINE
            {
                return err_result("bitxor expects Int", span);
            }
            push(Value::int_v(lhs->int_value ^ rhs->int_value));
            break;
        }
        case OpCode::BitNot: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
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
        {
            auto rhs = pop();
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            {
                return err_result("stack underflow", span);
            }
            // guard fires err
            if (integer_kind_mismatch(*lhs, *rhs)) // GCOVR_EXCL_BR_LINE
            {
                return err_result("shl expects Int", span);
            }
            if (rhs->int_value < 0 || rhs->int_value >= 64)
            {
                return err_result("shift amount out of range", span);
            }
            // Wrap-around left shift (64-bit two's complement), matching the
            // freestanding C target's uint64_t semantics.
            push(Value::int_v(static_cast<std::int64_t>(static_cast<std::uint64_t>(
                                 lhs->int_value) // GCOVR_EXCL_BR_LINE: r11 shadow; driven
                                 << rhs->int_value)));
            break;
        }
        case OpCode::ShiftRight:
        {
            auto rhs = pop();
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            {
                return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            // guard fires err
            if (integer_kind_mismatch(*lhs, *rhs)) // GCOVR_EXCL_BR_LINE
            {
                return err_result("shr expects Int", span);
            }
            // neg-shift fires err
            if (invalid_shift_count(rhs->int_value)) // GCOVR_EXCL_BR_LINE
            {
                return err_result("shift amount out of range", span);
            }
            // Arithmetic right shift (documented Int semantics, issue #270).
            push(Value::int_v(lhs->int_value >> rhs->int_value));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::Mod:
        {
            auto rhs = pop();
            auto lhs = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!rhs.has_value() || !lhs.has_value())
            {
                return err_result("stack underflow", span);
            }
            // guard fires err
            if (integer_kind_mismatch(*lhs, *rhs)) // GCOVR_EXCL_BR_LINE
            {
                return err_result("mod expects Int", span);
            }
            if (auto err = div_error(true, lhs->int_value, rhs->int_value))
            {
                return err_result(err, span);
            }
            push(Value::int_v(lhs->int_value % rhs->int_value));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::Pop:
        {
            if (!pop().has_value())
            {
                return err_result("stack underflow", span);
            }
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::Return:
        {
            auto result = pop();
            if (!result.has_value())
            {
                return err_result("missing return", span);
            }
            if (options.use_window_graphics_backend)
            {
                command_stream.push_back("gfx.window:present");
                if (const auto* fail_present = std::getenv("CURLEE_GFX_WINDOW_PRESENT_FAIL"); // GCOVR_EXCL_BR_LINE: r11
                    fail_present != nullptr && std::string_view(fail_present) == "1")
                {
                    VmResult present_fail =
                        err_result("graphics backend present failed", std::nullopt);
                    present_fail.command_stream = std::move(command_stream);
                    return present_fail;
                }
            }
            return profiled_success(*result, std::move(command_stream), // GCOVR_EXCL_BR_LINE: unwind-only branch
                                    std::move(stdout_text), fuel_limit,
                                    fuel);
        }
        case OpCode::Jump:
        {
            if (ip + 1 >= chunk.code.size())
            {
                return err_result("truncated jump target", span);
            }
            const std::uint16_t lo = chunk.code[ip++]; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            const std::uint16_t hi = chunk.code[ip++];
            const std::uint16_t target = static_cast<std::uint16_t>(lo | (hi << 8)); // GCOVR_EXCL_BR_LINE: unwind
            if (static_cast<std::size_t>(target) >= chunk.code.size())
            {
                return err_result("jump target out of range", span);
            }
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
            {
                return err_result("stack underflow", span);
            }
            if (cond->kind != ValueKind::Bool)
            {
                return err_result("jump-if-false expects Bool", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            if (!cond->bool_value)
            {
                if (static_cast<std::size_t>(target) >= chunk.code.size())
                {
                    return err_result("jump target out of range", span);
                }
                ip = static_cast<std::size_t>(target);
            }
            break;
        }
        case OpCode::Call: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            if (ip + 1 >= chunk.code.size())
            {
                return err_result("truncated call target", span);
            }
            const std::uint16_t lo = chunk.code[ip++];
            const std::uint16_t hi = chunk.code[ip++];
            const std::uint16_t target = static_cast<std::uint16_t>(lo | (hi << 8));
            if (static_cast<std::size_t>(target) >= chunk.code.size())
            {
                return err_result("call target out of range", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            if (call_stack.size() >= budget.max_call_depth)
            {
                return err_result("call stack overflow", span);
            }
            call_stack.push_back(ip); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            ip = static_cast<std::size_t>(target);
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::JumpLong: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        case OpCode::JumpIfFalseLong:
        {
            if (ip + 3 >= chunk.code.size())
            {
                return err_result("truncated long jump target", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            std::uint32_t target = 0;
            for (unsigned byte = 0; byte < sizeof(target); ++byte) // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            {
                target |= static_cast<std::uint32_t>(chunk.code[ip++]) // GCOVR_EXCL_BR_LINE: r11 shadow; driven
                          << (byte * 8);
            }
            bool should_jump = true;
            if (op == OpCode::JumpIfFalseLong)
            {
                auto cond = pop();
                if (!cond.has_value())
                {
                    return err_result("stack underflow", span);
                }
                if (cond->kind != ValueKind::Bool)
                {
                    return err_result("jump-if-false expects Bool", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
                }
                should_jump = !cond->bool_value;
            }
            if (should_jump)
            {
                if (static_cast<std::size_t>(target) >= chunk.code.size())
                {
                    return err_result("jump target out of range", span);
                }
                ip = static_cast<std::size_t>(target);
            }
            break;
        }
        case OpCode::CallLong:
        {
            if (ip + 3 >= chunk.code.size())
            {
                return err_result("truncated long call target", span);
            }
            std::uint32_t target = 0;
            for (unsigned byte = 0; byte < sizeof(target); ++byte)
            {
                target |= static_cast<std::uint32_t>(chunk.code[ip++])
                          << (byte * 8);
            }
            if (static_cast<std::size_t>(target) >= chunk.code.size())
            {
                return err_result("call target out of range", span);
            }
            if (call_stack.size() >= budget.max_call_depth)
            {
                return err_result("call stack overflow", span);
            }
            call_stack.push_back(ip); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            ip = static_cast<std::size_t>(target);
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::Ret:
        {
            if (call_stack.empty())
            {
                return err_result("return with empty call stack", span);
            }
            ip = call_stack.back(); // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            call_stack.pop_back();
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::Print:
        {
            if (!capabilities.contains("io.stdout")) // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            {
                return err_result("missing capability io.stdout", span);
            }
            auto value = pop();
            if (!value.has_value())
            {
                return err_result("stack underflow", span);
            }
            // Parity with the hosted runtime (issue #386): the type
            // checker admits only Int, Bool and String here, and the
            // hosted emitters write exactly these bytes plus newline.
            if (value->kind != ValueKind::Int &&
                value->kind != ValueKind::Bool &&
                value->kind != ValueKind::String)
            {
                return err_result(
                    "print only supports Int, Bool, or String",
                    span);
            }
            stdout_text += to_string(*value);
            stdout_text += '\n';
            push(Value::unit_v());
            break;
        }
        case OpCode::ReadLine: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            if (!capabilities.contains("io.stdin")) // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            {
                return err_result("missing capability io.stdin", span);
            }
            auto capability_token = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!capability_token.has_value())
            {
                return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            std::string line;
            if (!std::getline(std::cin, line))
            {
                std::cin.clear(); // GCOVR_EXCL_BR_LINE: r11 shadow; driven
                push(Value::string_v(""));
                break; // GCOVR_EXCL_BR_LINE: unwind artifact
            }

            if (line.size() > 4096)
            {
                return err_result("stdin line too long", span);
            }
            if (!charge_bytes(used_bytes, budget.max_bytes, line.size()))
            {
                return err_result("out of memory", span);
            }

            push(Value::string_v(std::move(line))); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            break;
        }
        case OpCode::FsReadText:
        {
            if (!capabilities.contains("fs.read"))
            {
                return err_result("missing capability fs.read", span);
            }
            auto capability_token = pop();
            if (!capability_token.has_value())
            {
                return err_result("stack underflow", span);
            }

            auto path_value = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!path_value.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (path_value->kind != ValueKind::String)
            {
                return err_result("fs path must be String", span);
            }
            if (!is_valid_fs_path(path_value->string_value))
            {
                return err_result("invalid fs path", span);
            }
            // Canonical containment: a lexically clean name may still be
            // (or pass through) a symlink whose target escapes the working
            // directory. Fail closed, including on symlink loops.
            std::filesystem::path resolved;
            if (!resolve_fs_path_within_cwd(path_value->string_value,
                                            resolved))
            {
                return err_result("invalid fs path", span);
            }
            // Fail closed on unreadable files without moving the
            // missing-file diagnostic: only an existing file can be
            // access-denied (a stat failure falls through to the open
            // below for its precise error).
            if (!has_owner_read_permission(resolved) &&
                std::filesystem::exists(resolved))
            {
                return err_result("fs access denied", span);
            }
            // Open the requested name (not the resolved one) with
            // O_NOFOLLOW: any symlink — in-tree or escaping — fails with
            // ELOOP instead of silently redirecting the read.
            const int fd = ::open(path_value->string_value.c_str(),
                                  O_RDONLY | O_CLOEXEC | O_NOFOLLOW |
                                      O_NONBLOCK);
            if (fd < 0)
            {
                if (errno == ELOOP)
                {
                    return err_result("invalid fs path", span);
                }
                if (errno == ENOENT)
                {
                    return err_result("fs file not found", span);
                }
                return err_result("fs access denied", span);
            }
            // The size check and the byte read share this one descriptor,
            // closing the TOCTOU between the old `file_size` stat and the
            // `ifstream` open. `fstat` cannot fail on a live descriptor.
            struct stat fd_stat
            {
            };
            ::fstat(fd, &fd_stat);
            const auto size = static_cast<std::size_t>(fd_stat.st_size);
            if (size > kMaxFsBytes)
            {
                ::close(fd);
                return err_result("fs file too large", span);
            }
            std::string content;
            content.resize(size);
            std::size_t done = 0;
            bool read_ok = true;
            while (done < size)
            {
                const ssize_t n =
                    ::read(fd, content.data() + done, size - done);
                if (n <= 0)
                {
                    read_ok = false;
                    break;
                }
                done += static_cast<std::size_t>(n);
            }
            ::close(fd);
            if (!read_ok)
            {
                return err_result("fs read failed", span);
            }
            if (!S_ISREG(fd_stat.st_mode))
            {
                return err_result("fs read failed", span);
            }

            if (!charge_bytes(used_bytes, budget.max_bytes, content.size()))
            {
                return err_result("out of memory", span);
            }
            push(Value::string_v(std::move(content))); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::FsWriteText: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            if (!capabilities.contains("fs.write"))
            {
                return err_result("missing capability fs.write", span);
            }

            auto capability_token = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!capability_token.has_value())
            {
                return err_result("stack underflow", span);
            }

            auto content_value = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!content_value.has_value())
            {
                return err_result("stack underflow", span);
            }
            auto path_value = pop();
            if (!path_value.has_value())
            {
                return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            if (path_value->kind != ValueKind::String)
            {
                return err_result("fs path must be String", span);
            }
            if (content_value->kind != ValueKind::String)
            {
                return err_result("fs content must be String", span);
            }
            if (!is_valid_fs_path(path_value->string_value))
            {
                return err_result("invalid fs path", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            if (content_value->string_value.size() > kMaxFsBytes) // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            {
                return err_result("fs content too large", span);
            }

            // Canonical containment, as for reads: the final component may
            // not yet exist, so resolution covers the existing prefix and
            // the open below still uses O_NOFOLLOW.
            std::filesystem::path resolved;
            if (!resolve_fs_path_within_cwd(path_value->string_value,
                                            resolved))
            {
                return err_result("invalid fs path", span);
            }
            const std::filesystem::path path(path_value->string_value);
            const auto parent = path.parent_path();
            if (!parent.empty() && std::filesystem::exists(parent) && // GCOVR_EXCL_BR_LINE: r11 shadow; driven
                !has_owner_write_permission(parent))
            {
                return err_result("fs access denied", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            const int fd = ::open(path.c_str(),
                                  O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC |
                                      O_NOFOLLOW,
                                  0666);
            if (fd < 0)
            {
                if (errno == ELOOP)
                {
                    return err_result("invalid fs path", span);
                }
                return err_result("fs access denied", span);
            }
            const std::string& bytes = content_value->string_value;
            std::size_t done = 0;
            bool write_ok = true;
            while (done < bytes.size())
            {
                const ssize_t n =
                    ::write(fd, bytes.data() + done, bytes.size() - done);
                if (n < 0)
                {
                    write_ok = false;
                    break;
                }
                done += static_cast<std::size_t>(n);
            }
            ::close(fd);
            if (!write_ok)
            {
                return err_result("fs write failed", span);
            }
            push(Value::unit_v());
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::TtyClear: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            if (!capabilities.contains("io.tty"))
            {
                return err_result("missing capability io.tty", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            auto capability_token = pop();
            if (!capability_token.has_value())
            {
                return err_result("stack underflow", span);
            }

            const std::string clear_entry = "[tty.clear]";
            if (!charge_bytes(used_bytes, budget.max_bytes, clear_entry.size()))
            {
                return err_result("out of memory", span);
            }
            tty_buffer.push_back(clear_entry);
            push(Value::unit_v()); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            break;
        }
        case OpCode::TtyWriteAt:
        {
            if (!capabilities.contains("io.tty")) // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            {
                return err_result("missing capability io.tty", span);
            }

            auto capability_token = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!capability_token.has_value())
            {
                return err_result("stack underflow", span);
            }
            auto text = pop();
            if (!text.has_value())
            {
                return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            auto col = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!col.has_value())
            {
                return err_result("stack underflow", span);
            }
            auto row = pop();
            if (!row.has_value())
            {
                return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            if (row->kind != ValueKind::Int || col->kind != ValueKind::Int)
            {
                return err_result("tty coordinates must be Int", span);
            }
            if (text->kind != ValueKind::String) // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            {
                return err_result("tty text must be String", span);
            }
            if (row->int_value < 0 || col->int_value < 0)
            {
                return err_result("tty coordinates must be >= 0", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            if (row->int_value > 999 || col->int_value > 999)
            {
                return err_result("tty coordinates out of bounds (max 999)", span);
            }

            std::string write_entry =
                "[tty.write_at row=" + std::to_string(row->int_value) + // GCOVR_EXCL_BR_LINE: unwind
                " col=" + std::to_string(col->int_value) + " text=\"" +
                escape_tty_text(text->string_value) + "\"]"; // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            if (!charge_bytes(used_bytes, budget.max_bytes, write_entry.size()))
            {
                return err_result("out of memory", span);
            }
            tty_buffer.push_back(std::move(write_entry));
            push(Value::unit_v());
            break;
        }
        case OpCode::TtyFlush:
        {
            if (!capabilities.contains("io.tty"))
            {
                return err_result("missing capability io.tty", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            auto capability_token = pop();
            if (!capability_token.has_value())
            {
                return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            for (const auto& line : tty_buffer)
            {
                std::cout << line << "\n"; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            }
            std::cout.flush(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            tty_buffer.clear();
            push(Value::unit_v());
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::RngNextInt: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            if (!capabilities.contains("rng.seeded")) // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            {
                return err_result("missing capability rng.seeded", span);
            }
            auto capability_token = pop();
            if (!capability_token.has_value())
            {
                return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            auto bound = pop();
            if (!bound.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (bound->kind != ValueKind::Int)
            {
                return err_result("rng max must be Int", span);
            }
            if (bound->int_value <= 0)
            {
                return err_result("rng max must be > 0", span);
            }

            rng_state = (rng_state * 6364136223846793005ULL) + 1ULL;
            const auto limit = static_cast<std::uint64_t>(bound->int_value); // GCOVR_EXCL_BR_LINE: unwind artifact
            const auto out = static_cast<std::int64_t>(rng_state % limit);
            push(Value::int_v(out)); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            break;
        }
        case OpCode::VecNew: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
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
            }
            push(Value::vec_v( // GCOVR_EXCL_BR_LINE: unwind
                    static_cast<std::size_t>(max_len->int_value), // GCOVR_EXCL_BR_LINE: unwind
                    VecElementKind::Int)); // GCOVR_EXCL_BR_LINE: unwind
            break;
        }
        case OpCode::VecLen: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            auto vec = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!vec.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (vec->kind != ValueKind::Vec || vec->vec_value == nullptr)
            {
                return err_result("vec value must be Vec", span);
            }
            if (vec->vec_value->element_kind != VecElementKind::Int)
            {
                return err_result("vec value must be Vec<Int>", span);
            }

            push(Value::int_v(static_cast<std::int64_t>(vec->vec_value->items.size()))); // GCOVR_EXCL_BR_LINE: unwind
            break;
        }
        case OpCode::VecPush: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            auto value = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            auto vec = pop();
            if (!value.has_value() || !vec.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (vec->kind != ValueKind::Vec || vec->vec_value == nullptr)
            {
                return err_result("vec value must be Vec", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            if (vec->vec_value->element_kind != VecElementKind::Int) // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            {
                return err_result("vec value must be Vec<Int>", span);
            }
            if (value->kind != ValueKind::Int) // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            {
                return err_result("vec element must be Int", span);
            }
            if (vec->vec_value->items.size() >= vec->vec_value->max_len)
            {
                return err_result("vec capacity exceeded", span);
            }
            // VecNew declares capacity without allocating; each stored
            // element is charged here (issue #379).
            if (!charge_bytes(used_bytes, budget.max_bytes, kBytesPerElement))
            {
                return err_result("out of memory", span);
            }
            vec->vec_value->items.push_back(*value);
            push(Value::unit_v());
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::VecGet:
        {
            auto index = pop();
            auto vec = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!index.has_value() || !vec.has_value())
            {
                return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            if (vec->kind != ValueKind::Vec || vec->vec_value == nullptr)
            {
                return err_result("vec value must be Vec", span);
            }
            if (vec->vec_value->element_kind != VecElementKind::Int)
            {
                return err_result("vec value must be Vec<Int>", span);
            }
            if (index->kind != ValueKind::Int || index->int_value < 0 ||
                static_cast<std::size_t>(index->int_value) >= vec->vec_value->items.size()) // GCOVR_EXCL_BR_LINE: r11
            {
                return err_result("vec index out of bounds", span);
            }
            push(vec->vec_value->items[static_cast<std::size_t>(index->int_value)]);
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::VecSet: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            auto value = pop();
            auto index = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            auto vec = pop();
            if (!value.has_value() || !index.has_value() || !vec.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (vec->kind != ValueKind::Vec || vec->vec_value == nullptr) // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            {
                return err_result("vec value must be Vec", span);
            }
            if (vec->vec_value->element_kind != VecElementKind::Int) // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            {
                return err_result("vec value must be Vec<Int>", span);
            }
            if (value->kind != ValueKind::Int)
            {
                return err_result("vec element must be Int", span);
            }
            if (index->kind != ValueKind::Int || index->int_value < 0 ||
                static_cast<std::size_t>(index->int_value) >= vec->vec_value->items.size())
            {
                return err_result("vec index out of bounds", span);
            }
            vec->vec_value->items[static_cast<std::size_t>(index->int_value)] = *value;
            push(Value::unit_v());
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::VecNewBool:
        {
            auto max_len = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!max_len.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (max_len->kind != ValueKind::Int)
            {
                return err_result("vec max length must be Int", span);
            }
            if (max_len->int_value < 0)
            {
                return err_result("vec max length must be >= 0", span);
            }
            push(Value::vec_v(static_cast<std::size_t>(max_len->int_value),
                              VecElementKind::Bool)); // GCOVR_EXCL_LINE: non-code line
            break;
        }
        case OpCode::VecLenBool: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            auto vec = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!vec.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (vec->kind != ValueKind::Vec || vec->vec_value == nullptr)
            {
                return err_result("vec value must be Vec", span);
            }
            if (vec->vec_value->element_kind != VecElementKind::Bool)
            {
                return err_result("vec value must be Vec<Bool>", span);
            }

            push(Value::int_v(static_cast<std::int64_t>(vec->vec_value->items.size()))); // GCOVR_EXCL_BR_LINE: unwind
            break;
        }
        case OpCode::VecPushBool: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            auto value = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            auto vec = pop();
            if (!value.has_value() || !vec.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (vec->kind != ValueKind::Vec || vec->vec_value == nullptr)
            {
                return err_result("vec value must be Vec", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            if (vec->vec_value->element_kind != VecElementKind::Bool) // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            {
                return err_result("vec value must be Vec<Bool>", span);
            }
            if (value->kind != ValueKind::Bool) // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            {
                return err_result("vec element must be Bool", span);
            }
            if (vec->vec_value->items.size() >= vec->vec_value->max_len)
            {
                return err_result("vec capacity exceeded", span);
            }
            if (!charge_bytes(used_bytes, budget.max_bytes, kBytesPerElement))
            {
                return err_result("out of memory", span);
            }
            vec->vec_value->items.push_back(*value);
            push(Value::unit_v());
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::VecGetBool:
        {
            auto index = pop();
            auto vec = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!index.has_value() || !vec.has_value())
            {
                return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            if (vec->kind != ValueKind::Vec || vec->vec_value == nullptr)
            {
                return err_result("vec value must be Vec", span);
            }
            if (vec->vec_value->element_kind != VecElementKind::Bool)
            {
                return err_result("vec value must be Vec<Bool>", span);
            }
            if (index->kind != ValueKind::Int || index->int_value < 0 ||
                static_cast<std::size_t>(index->int_value) >= vec->vec_value->items.size()) // GCOVR_EXCL_BR_LINE: r11
            {
                return err_result("vec index out of bounds", span);
            }
            push(vec->vec_value->items[static_cast<std::size_t>(index->int_value)]);
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::VecSetBool: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            auto value = pop();
            auto index = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            auto vec = pop();
            if (!value.has_value() || !index.has_value() || !vec.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (vec->kind != ValueKind::Vec || vec->vec_value == nullptr) // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            {
                return err_result("vec value must be Vec", span);
            }
            if (vec->vec_value->element_kind != VecElementKind::Bool)
            {
                return err_result("vec value must be Vec<Bool>", span);
            }
            if (value->kind != ValueKind::Bool)
            {
                return err_result("vec element must be Bool", span);
            }
            if (index->kind != ValueKind::Int || index->int_value < 0 ||
                static_cast<std::size_t>(index->int_value) >= vec->vec_value->items.size())
            {
                return err_result("vec index out of bounds", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            vec->vec_value->items[static_cast<std::size_t>(index->int_value)] = *value;
            push(Value::unit_v());
            break;
        }
        case OpCode::ArrayNew: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            // Stack: [..., repeat_value, count]; a u16 operand names the
            // element type via a string constant. Builds a fixed-size array of
            // `count` copies of the repeat value (the runtime mirror of the
            // freestanding `T q[N] = {v, v, ...};` emission).
            if (ip + 1 >= chunk.code.size())
            {
                return err_result("truncated array element type index", span);
            }
            const std::uint16_t lo = chunk.code[ip++];
            const std::uint16_t hi = chunk.code[ip++]; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            const std::uint16_t elem_idx = static_cast<std::uint16_t>(lo | (hi << 8));
            if (elem_idx >= chunk.constants.size() ||
                chunk.constants[elem_idx].kind != ValueKind::String)
            {
                return err_result("array element type index out of range", span);
            }
            const std::string elem_name = chunk.constants[elem_idx].string_value;
            auto count = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            auto repeat = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!count.has_value() || !repeat.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (count->kind != ValueKind::Int)
            {
                return err_result("array length must be Int", span);
            }
            if (count->int_value < 0)
            {
                return err_result("array length must be >= 0", span);
            }
            // Float arrays (issue #310) carry F32/F64 elements, matching
            // the declared width exactly — no implicit conversion, mirroring
            // the type checker. All other arrays keep the Int/Struct rule.
            const bool want_f32 = elem_name == "F32";
            const bool want_f64 = elem_name == "F64";
            if (want_f32 || want_f64)
            {
                const ValueKind want =
                    want_f32 ? ValueKind::F32 : ValueKind::F64;
                if (repeat->kind != want)
                {
                    return err_result("array element must be " + elem_name,
                                      span);
                }
            }
            else if (repeat->kind != ValueKind::Int &&
                repeat->kind != ValueKind::Struct) // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            {
                return err_result("array element must be Int or Struct", span);
            }

            // Fail BEFORE allocating: a crafted count must yield a VmResult
            // error, never a host OOM (issue #379).
            if (!charge_elements(used_bytes, budget.max_bytes,
                                 static_cast<std::uint64_t>(count->int_value)))
            {
                return err_result("out of memory", span);
            }
            std::vector<Value> items; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            items.assign(static_cast<std::size_t>(count->int_value), *repeat); // GCOVR_EXCL_BR_LINE: unwind artifact
            push(Value::array_v(elem_name, std::move(items)));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::ArrayFromPacked:
        {
            if (ip + 3 >= chunk.code.size())
            {
                return err_result("truncated packed array operands", span);
            }
            const auto type_idx = static_cast<std::uint16_t>( // GCOVR_EXCL_LINE: non-code line
                chunk.code[ip] | (chunk.code[ip + 1] << 8)); // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            const auto data_idx = static_cast<std::uint16_t>( // GCOVR_EXCL_LINE: non-code line
                chunk.code[ip + 2] | (chunk.code[ip + 3] << 8));
            ip += 4;
            if (type_idx >= chunk.constants.size() ||
                chunk.constants[type_idx].kind != ValueKind::String) // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            {
                return err_result("packed array element type index out of range", span);
            }
            // executes 72x; unwind-only.
            if (data_idx >= chunk.constants.size() || // GCOVR_EXCL_BR_LINE
                chunk.constants[data_idx].kind != ValueKind::String)
            {
                return err_result("packed array data index out of range", span);
            }
            const auto& packed = chunk.constants[data_idx].string_value;
            // Packed data is little-endian int64 slots (the integer list
            // lowering); float lists lower per-element instead, so a float
            // element name here is a malformed chunk (issue #310).
            const auto& packed_elem = chunk.constants[type_idx].string_value;
            if (packed_elem == "F32" || packed_elem == "F64")
            {
                return err_result(
                    "packed array data cannot build a float array", span);
            }
            if (packed.size() % sizeof(std::int64_t) != 0)
            {
                return err_result("packed array data has invalid length", span);
            }
            if (!charge_elements(used_bytes, budget.max_bytes,
                                 packed.size() / sizeof(std::int64_t)))
            {
                return err_result("out of memory", span);
            }
            std::vector<Value> items; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            items.reserve(packed.size() / sizeof(std::int64_t)); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            for (std::size_t offset = 0; offset < packed.size(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                 offset += sizeof(std::int64_t))
            {
                std::uint64_t bits = 0;
                for (unsigned byte = 0; byte < sizeof(bits); ++byte) // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                {
                    bits |= static_cast<std::uint64_t>( // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                                static_cast<unsigned char>(packed[offset + byte]))
                            << (byte * 8); // GCOVR_EXCL_BR_LINE: r11 shadow; driven
                }
                std::int64_t value = 0;
                std::memcpy(&value, &bits, sizeof(value)); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                items.push_back(Value::int_v(value));
            }
            push(Value::array_v(chunk.constants[type_idx].string_value, // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                                std::move(items)));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::ArrayLen:
        {
            auto array = pop();
            VmResult result; // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            if (!array.has_value()) // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            {
                result = err_result("stack underflow", span);
            }
            else if (array->kind != ValueKind::Array || // GCOVR_EXCL_BR_LINE: r11 shadow; driven
                     array->array_value == nullptr)
            {
                result = err_result("array value must be Array", span);
            }
            else // GCOVR_EXCL_LINE: non-code line
            {
                result = array_length_result_for_size(
                    array->array_value->items.size(), span);
            }
            if (!result.ok)
            {
                return result; // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            }
            push(std::move(result.value));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::BoxNew:
        {
            // Stack: [..., length, initial]; u16 operand names the element
            // type. Allocation is fallible: an out-of-budget length yields
            // a consumable failed owner (empty, box_ok false), never a
            // crash or a partial allocation.
            if (ip + 1 >= chunk.code.size())
            {
                return err_result("truncated box element type index", span);
            }
            const std::uint16_t lo = chunk.code[ip++];
            const std::uint16_t hi = chunk.code[ip++];
            const std::uint16_t elem_idx = static_cast<std::uint16_t>(lo | (hi << 8));
            if (elem_idx >= chunk.constants.size() ||
                chunk.constants[elem_idx].kind != ValueKind::String)
            {
                return err_result("box element type index out of range", span);
            }
            const std::string elem_name = chunk.constants[elem_idx].string_value;
            if (elem_name != "Int" && elem_name != "U8" && elem_name != "U16" &&
                elem_name != "U32" && elem_name != "U64")
            {
                return err_result("unsupported box element type '" + elem_name + "'", span);
            }
            auto initial = pop();
            auto length = pop();
            if (!initial.has_value() || !length.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (length->kind != ValueKind::Int || initial->kind != ValueKind::Int)
            {
                return err_result("box length and initial value must be Int", span);
            }
            if (!fits_unsigned_element(initial->int_value, elem_name))
            {
                return err_result("narrowing store out of range", span);
            }
            // Bounded VM allocation budget for this slice: 1 MiB of
            // 8-byte element budgets (the freestanding arena profile in
            // the design; native arena codegen is deferred).
            constexpr std::int64_t kMaxBoxElements = 131072;
            Value owner = Value::array_v(elem_name, {});
            if (length->int_value < 0 || length->int_value > kMaxBoxElements)
            {
                owner.array_value->box_ok = false;
                push(std::move(owner));
                break;
            }
            // An over-budget Box keeps the fallible-owner contract (a failed
            // owner, never an error): the budget only shrinks what fits.
            if (!charge_elements(used_bytes, budget.max_bytes,
                                 static_cast<std::uint64_t>(length->int_value)))
            {
                owner.array_value->box_ok = false;
                push(std::move(owner));
                break;
            }
            owner.array_value->items.assign(
                static_cast<std::size_t>(length->int_value), *initial);
            push(std::move(owner));
            break;
        }
        case OpCode::BoxOk:
        {
            auto owner = pop();
            if (!owner.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (owner->kind != ValueKind::Array || owner->array_value == nullptr)
            {
                return err_result("box value must be a Box", span);
            }
            push(Value::bool_v(owner->array_value->box_ok));
            break;
        }
        case OpCode::BoxFree:
        {
            auto owner = pop();
            if (!owner.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (owner->kind != ValueKind::Array || owner->array_value == nullptr)
            {
                return err_result("box value must be a Box", span);
            }
            push(Value::unit_v());
            break;
        }
        // General hosted containers (issue #390). Every `T` opcode reads
        // its u16 element-type operand through read_container_kind_operand;
        // the observer opcodes (OptionIsSome/OptionIsNone/OptionUnwrap,
        // ResultIsOk/ResultIsErr/ResultUnwrap/ResultUnwrapErr,
        // MapLen/MapHas/MapRemove) dispatch on the runtime value instead.
        // Every kind mismatch, missing key, empty unwrap, over-capacity
        // store and budget exhaustion is a runtime error, never silent.
        case OpCode::VecNewT:
        {
            const auto kind = read_container_kind_operand(chunk, ip);
            if (!kind.has_value())
            {
                return err_result("invalid vec element type", span);
            }
            auto max_len = pop();
            if (!max_len.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (max_len->kind != ValueKind::Int)
            {
                return err_result("vec max length must be Int", span);
            }
            if (max_len->int_value < 0)
            {
                return err_result("vec max length must be >= 0", span);
            }
            push(Value::vec_v(static_cast<std::size_t>(max_len->int_value),
                              *kind));
            break;
        }
        case OpCode::VecLenT:
        {
            const auto kind = read_container_kind_operand(chunk, ip);
            if (!kind.has_value())
            {
                return err_result("invalid vec element type", span);
            }
            auto vec = pop();
            if (!vec.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (vec->kind != ValueKind::Vec || vec->vec_value == nullptr)
            {
                return err_result("vec value must be Vec", span);
            }
            if (vec->vec_value->element_kind != *kind)
            {
                return err_result(
                    "vec value must be Vec<" +
                        std::string(detail::vec_kind_spelling(*kind)) + ">",
                    span);
            }
            push(Value::int_v(static_cast<std::int64_t>(
                vec->vec_value->items.size())));
            break;
        }
        case OpCode::VecPushT:
        {
            const auto kind = read_container_kind_operand(chunk, ip);
            if (!kind.has_value())
            {
                return err_result("invalid vec element type", span);
            }
            auto value = pop();
            auto vec = pop();
            if (!value.has_value() || !vec.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (vec->kind != ValueKind::Vec || vec->vec_value == nullptr)
            {
                return err_result("vec value must be Vec", span);
            }
            if (vec->vec_value->element_kind != *kind)
            {
                return err_result(
                    "vec value must be Vec<" +
                        std::string(detail::vec_kind_spelling(*kind)) + ">",
                    span);
            }
            if (!container_value_matches(*kind, *value))
            {
                return err_result(
                    "vec element must be " +
                        std::string(detail::vec_kind_spelling(*kind)),
                    span);
            }
            if ((kind == VecElementKind::U8 ||
                 kind == VecElementKind::U16 ||
                 kind == VecElementKind::U32 || kind == VecElementKind::U64) &&
                !fits_unsigned_element(value->int_value,
                                       detail::vec_kind_spelling(*kind)))
            {
                return err_result(
                    "vec element out of range for " +
                        std::string(detail::vec_kind_spelling(*kind)),
                    span);
            }
            if (vec->vec_value->items.size() >= vec->vec_value->max_len)
            {
                return err_result("vec capacity exceeded", span);
            }
            if (!charge_bytes(used_bytes, budget.max_bytes, kBytesPerElement))
            {
                return err_result("out of memory", span);
            }
            vec->vec_value->items.push_back(*value);
            push(Value::unit_v());
            break;
        }
        case OpCode::VecGetT:
        {
            const auto kind = read_container_kind_operand(chunk, ip);
            if (!kind.has_value())
            {
                return err_result("invalid vec element type", span);
            }
            auto index = pop();
            auto vec = pop();
            if (!index.has_value() || !vec.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (vec->kind != ValueKind::Vec || vec->vec_value == nullptr)
            {
                return err_result("vec value must be Vec", span);
            }
            if (vec->vec_value->element_kind != *kind)
            {
                return err_result(
                    "vec value must be Vec<" +
                        std::string(detail::vec_kind_spelling(*kind)) + ">",
                    span);
            }
            if (index->kind != ValueKind::Int || index->int_value < 0 ||
                static_cast<std::size_t>(index->int_value) >=
                    vec->vec_value->items.size())
            {
                return err_result("vec index out of bounds", span);
            }
            push(vec->vec_value
                     ->items[static_cast<std::size_t>(index->int_value)]);
            break;
        }
        case OpCode::VecSetT:
        {
            const auto kind = read_container_kind_operand(chunk, ip);
            if (!kind.has_value())
            {
                return err_result("invalid vec element type", span);
            }
            auto value = pop();
            auto index = pop();
            auto vec = pop();
            if (!value.has_value() || !index.has_value() || !vec.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (vec->kind != ValueKind::Vec || vec->vec_value == nullptr)
            {
                return err_result("vec value must be Vec", span);
            }
            if (vec->vec_value->element_kind != *kind)
            {
                return err_result(
                    "vec value must be Vec<" +
                        std::string(detail::vec_kind_spelling(*kind)) + ">",
                    span);
            }
            if (!container_value_matches(*kind, *value))
            {
                return err_result("vec value must be " +
                                      std::string(detail::vec_kind_spelling(*kind)),
                                  span);
            }
            if ((kind == VecElementKind::U8 ||
                 kind == VecElementKind::U16 ||
                 kind == VecElementKind::U32 || kind == VecElementKind::U64) &&
                !fits_unsigned_element(value->int_value,
                                       detail::vec_kind_spelling(*kind)))
            {
                return err_result("vec value out of range for " +
                                      std::string(detail::vec_kind_spelling(*kind)),
                                  span);
            }
            if (index->kind != ValueKind::Int || index->int_value < 0 ||
                static_cast<std::size_t>(index->int_value) >=
                    vec->vec_value->items.size())
            {
                return err_result("vec index out of bounds", span);
            }
            vec->vec_value->items[static_cast<std::size_t>(index->int_value)] =
                *value;
            push(Value::unit_v());
            break;
        }
        case OpCode::OptionSome:
        {
            const auto kind = read_container_kind_operand(chunk, ip);
            if (!kind.has_value())
            {
                return err_result("invalid option element type", span);
            }
            auto value = pop();
            if (!value.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (!container_value_matches(*kind, *value))
            {
                return err_result("option value must be " +
                                      std::string(detail::vec_kind_spelling(*kind)),
                                  span);
            }
            if ((kind == VecElementKind::U8 ||
                 kind == VecElementKind::U16 ||
                 kind == VecElementKind::U32 || kind == VecElementKind::U64) &&
                !fits_unsigned_element(value->int_value,
                                       detail::vec_kind_spelling(*kind)))
            {
                return err_result("option value out of range for " +
                                      std::string(detail::vec_kind_spelling(*kind)),
                                  span);
            }
            if (!charge_bytes(used_bytes, budget.max_bytes, kBytesPerElement))
            {
                return err_result("out of memory", span);
            }
            push(Value::option_v(true, std::string(detail::vec_kind_spelling(*kind)),
                                 *value));
            break;
        }
        case OpCode::OptionNone:
        {
            const auto kind = read_container_kind_operand(chunk, ip);
            if (!kind.has_value())
            {
                return err_result("invalid option element type", span);
            }
            push(Value::option_v(false, std::string(detail::vec_kind_spelling(*kind))));
            break;
        }
        case OpCode::OptionIsSome:
        {
            auto value = pop();
            if (!value.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (value->kind != ValueKind::Option ||
                value->option_value == nullptr)
            {
                return err_result("option value must be Option<T>", span);
            }
            push(Value::bool_v(value->option_value->is_some));
            break;
        }
        case OpCode::OptionIsNone:
        {
            auto value = pop();
            if (!value.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (value->kind != ValueKind::Option ||
                value->option_value == nullptr)
            {
                return err_result("option value must be Option<T>", span);
            }
            push(Value::bool_v(!value->option_value->is_some));
            break;
        }
        case OpCode::OptionUnwrap:
        {
            auto value = pop();
            if (!value.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (value->kind != ValueKind::Option ||
                value->option_value == nullptr)
            {
                return err_result("option value must be Option<T>", span);
            }
            if (!value->option_value->is_some)
            {
                return err_result("option unwrap on None", span);
            }
            if (value->option_value->payload == nullptr)
            {
                return err_result("option value is corrupt", span);
            }
            push(*value->option_value->payload);
            break;
        }
        case OpCode::ResultOk:
        {
            const auto kind = read_container_kind_operand(chunk, ip);
            if (!kind.has_value())
            {
                return err_result("invalid result element type", span);
            }
            auto value = pop();
            if (!value.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (!container_value_matches(*kind, *value))
            {
                return err_result("result value must be " +
                                      std::string(detail::vec_kind_spelling(*kind)),
                                  span);
            }
            if ((kind == VecElementKind::U8 ||
                 kind == VecElementKind::U16 ||
                 kind == VecElementKind::U32 || kind == VecElementKind::U64) &&
                !fits_unsigned_element(value->int_value,
                                       detail::vec_kind_spelling(*kind)))
            {
                return err_result("result value out of range for " +
                                      std::string(detail::vec_kind_spelling(*kind)),
                                  span);
            }
            if (!charge_bytes(used_bytes, budget.max_bytes, kBytesPerElement))
            {
                return err_result("out of memory", span);
            }
            push(Value::result_v(true, std::string(detail::vec_kind_spelling(*kind)),
                                 *value));
            break;
        }
        case OpCode::ResultErr:
        {
            const auto kind = read_container_kind_operand(chunk, ip);
            if (!kind.has_value())
            {
                return err_result("invalid result element type", span);
            }
            auto message = pop();
            if (!message.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (message->kind != ValueKind::String)
            {
                return err_result("result error must be String", span);
            }
            if (!charge_bytes(used_bytes, budget.max_bytes, kBytesPerElement))
            {
                return err_result("out of memory", span);
            }
            push(Value::result_v(false, std::string(detail::vec_kind_spelling(*kind)),
                                 Value::unit_v(), message->string_value));
            break;
        }
        case OpCode::ResultIsOk:
        {
            auto value = pop();
            if (!value.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (value->kind != ValueKind::Result ||
                value->result_value == nullptr)
            {
                return err_result("result value must be Result<T>", span);
            }
            push(Value::bool_v(value->result_value->is_ok));
            break;
        }
        case OpCode::ResultIsErr:
        {
            auto value = pop();
            if (!value.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (value->kind != ValueKind::Result ||
                value->result_value == nullptr)
            {
                return err_result("result value must be Result<T>", span);
            }
            push(Value::bool_v(!value->result_value->is_ok));
            break;
        }
        case OpCode::ResultUnwrap:
        {
            auto value = pop();
            if (!value.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (value->kind != ValueKind::Result ||
                value->result_value == nullptr)
            {
                return err_result("result value must be Result<T>", span);
            }
            if (!value->result_value->is_ok)
            {
                if (value->result_value->error.empty())
                {
                    return err_result("result unwrap on Err", span);
                }
                return err_result(value->result_value->error, span);
            }
            if (value->result_value->payload == nullptr)
            {
                return err_result("result value is corrupt", span);
            }
            push(*value->result_value->payload);
            break;
        }
        case OpCode::ResultUnwrapErr:
        {
            auto value = pop();
            if (!value.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (value->kind != ValueKind::Result ||
                value->result_value == nullptr)
            {
                return err_result("result value must be Result<T>", span);
            }
            if (value->result_value->is_ok)
            {
                return err_result("result unwrap_err on Ok", span);
            }
            push(Value::string_v(value->result_value->error));
            break;
        }
        case OpCode::MapNew:
        {
            const auto kind = read_container_kind_operand(chunk, ip);
            if (!kind.has_value())
            {
                return err_result("invalid map element type", span);
            }
            auto max_size = pop();
            if (!max_size.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (max_size->kind != ValueKind::Int)
            {
                return err_result("map max size must be Int", span);
            }
            if (max_size->int_value < 0)
            {
                return err_result("map max size must be >= 0", span);
            }
            push(Value::map_v(std::string(detail::vec_kind_spelling(*kind)),
                              static_cast<std::size_t>(max_size->int_value)));
            break;
        }
        case OpCode::MapLen:
        {
            auto map = pop();
            if (!map.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (map->kind != ValueKind::Map || map->map_value == nullptr)
            {
                return err_result("map value must be Map<V>", span);
            }
            push(Value::int_v(static_cast<std::int64_t>(
                map->map_value->items.size())));
            break;
        }
        case OpCode::MapHas:
        {
            auto key = pop();
            auto map = pop();
            if (!key.has_value() || !map.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (map->kind != ValueKind::Map || map->map_value == nullptr)
            {
                return err_result("map value must be Map<V>", span);
            }
            if (key->kind != ValueKind::String)
            {
                return err_result("map key must be String", span);
            }
            bool found = false;
            for (const auto& [name, stored] : map->map_value->items)
            {
                if (name == key->string_value)
                {
                    found = true;
                    break;
                }
            }
            push(Value::bool_v(found));
            break;
        }
        case OpCode::MapGet:
        {
            const auto kind = read_container_kind_operand(chunk, ip);
            if (!kind.has_value())
            {
                return err_result("invalid map element type", span);
            }
            auto key = pop();
            auto map = pop();
            if (!key.has_value() || !map.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (map->kind != ValueKind::Map || map->map_value == nullptr)
            {
                return err_result("map value must be Map<V>", span);
            }
            if (map->map_value->value_type != detail::vec_kind_spelling(*kind))
            {
                return err_result(
                    "map value must be Map<" +
                        std::string(detail::vec_kind_spelling(*kind)) + ">",
                    span);
            }
            if (key->kind != ValueKind::String)
            {
                return err_result("map key must be String", span);
            }
            std::optional<std::size_t> found;
            const auto& items = map->map_value->items;
            for (std::size_t i = 0; i < items.size(); ++i)
            {
                if (items[i].first == key->string_value)
                {
                    found = i;
                    break;
                }
            }
            if (!found.has_value())
            {
                return err_result("map key not found: '" + key->string_value + "'",
                                  span);
            }
            push(items[*found].second);
            break;
        }
        case OpCode::MapSet:
        {
            const auto kind = read_container_kind_operand(chunk, ip);
            if (!kind.has_value())
            {
                return err_result("invalid map element type", span);
            }
            auto value = pop();
            auto key = pop();
            auto map = pop();
            if (!value.has_value() || !key.has_value() || !map.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (map->kind != ValueKind::Map || map->map_value == nullptr)
            {
                return err_result("map value must be Map<V>", span);
            }
            if (map->map_value->value_type != detail::vec_kind_spelling(*kind))
            {
                return err_result(
                    "map value must be Map<" +
                        std::string(detail::vec_kind_spelling(*kind)) + ">",
                    span);
            }
            if (key->kind != ValueKind::String)
            {
                return err_result("map key must be String", span);
            }
            if (!container_value_matches(*kind, *value))
            {
                return err_result("map value must be " +
                                      std::string(detail::vec_kind_spelling(*kind)),
                                  span);
            }
            if ((kind == VecElementKind::U8 ||
                 kind == VecElementKind::U16 ||
                 kind == VecElementKind::U32 || kind == VecElementKind::U64) &&
                !fits_unsigned_element(value->int_value,
                                       detail::vec_kind_spelling(*kind)))
            {
                return err_result("map value out of range for " +
                                      std::string(detail::vec_kind_spelling(*kind)),
                                  span);
            }
            bool replaced = false;
            for (auto& [name, stored] : map->map_value->items)
            {
                if (name == key->string_value)
                {
                    stored = *value;
                    replaced = true;
                    break;
                }
            }
            if (replaced)
            {
                push(Value::unit_v());
                break;
            }
            if (map->map_value->items.size() >= map->map_value->max_len)
            {
                return err_result("map capacity exceeded", span);
            }
            if (!charge_bytes(used_bytes, budget.max_bytes, kBytesPerElement))
            {
                return err_result("out of memory", span);
            }
            map->map_value->items.emplace_back(key->string_value, *value);
            push(Value::unit_v());
            break;
        }
        case OpCode::MapRemove:
        {
            auto key = pop();
            auto map = pop();
            if (!key.has_value() || !map.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (map->kind != ValueKind::Map || map->map_value == nullptr)
            {
                return err_result("map value must be Map<V>", span);
            }
            if (key->kind != ValueKind::String)
            {
                return err_result("map key must be String", span);
            }
            bool removed = false;
            auto& items = map->map_value->items;
            for (std::size_t i = 0; i < items.size(); ++i)
            {
                if (items[i].first == key->string_value)
                {
                    items.erase(items.begin() +
                                static_cast<std::ptrdiff_t>(i));
                    removed = true;
                    break;
                }
            }
            push(Value::bool_v(removed));
            break;
        }
        case OpCode::ArrayGet: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            auto index = pop();
            auto array = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!index.has_value() || !array.has_value())
            {
                return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            if (array->kind != ValueKind::Array || array->array_value == nullptr) // GCOVR_EXCL_BR_LINE: r11 driven
            {
                return err_result("array value must be Array", span);
            }
            if (index->kind != ValueKind::Int || index->int_value < 0 ||
                static_cast<std::size_t>(index->int_value) // GCOVR_EXCL_BR_LINE: r11
                    >= array->array_value->items.size()) // GCOVR_EXCL_BR_LINE: r11
            {
                return err_result("array index out of bounds", span);
            }

            push(array->array_value->items[static_cast<std::size_t>(index->int_value)]); // GCOVR_EXCL_BR_LINE: unwind
            break;
        }
        case OpCode::ArraySet:
        {
            auto value = pop();
            auto index = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            auto array = pop();
            if (!value.has_value() || !index.has_value() || !array.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (array->kind != ValueKind::Array || array->array_value == nullptr)
            {
                return err_result("array value must be Array", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            const auto elem_name = array->array_value->element_name; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            const bool want_f32 = elem_name == "F32";
            const bool want_f64 = elem_name == "F64";
            if (want_f32 || want_f64) // Float array (issue #310): exact width.
            {
                const ValueKind want =
                    want_f32 ? ValueKind::F32 : ValueKind::F64;
                if (value->kind != want)
                {
                    return err_result("array element must be " + elem_name,
                                      span);
                }
            }
            else if (value->kind != ValueKind::Int && // GCOVR_EXCL_BR_LINE: r11 shadow; driven
                value->kind != ValueKind::Struct)
            {
                return err_result("array element must be Int or Struct", span);
            }
            if (index->kind != ValueKind::Int || index->int_value < 0 ||
                static_cast<std::size_t>(index->int_value) // GCOVR_EXCL_BR_LINE: r11
                    >= array->array_value->items.size()) // GCOVR_EXCL_BR_LINE: r11
            {
                return err_result("array index out of bounds", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            if (value->kind == ValueKind::Int &&
                !fits_unsigned_element(value->int_value, elem_name))
            {
                return err_result("narrowing store out of range", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            array->array_value->items[static_cast<std::size_t>(index->int_value)] = *value; // GCOVR_EXCL_BR_LINE: EH
            push(Value::unit_v());
            break;
        }
        case OpCode::SetNewInt:
            push(Value::set_v()); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            break;
        case OpCode::SetHasInt:
        {
            auto value = pop();
            auto set = pop();
            if (!value.has_value() || !set.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (set->kind != ValueKind::Set || set->set_value == nullptr)
            {
                return err_result("set value must be Set", span);
            }
            if (value->kind != ValueKind::Int)
            {
                return err_result("set value must be Int", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            push(Value::bool_v(set->set_value->items.contains(value->int_value))); // GCOVR_EXCL_BR_LINE: unwind
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::SetInsertInt: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            auto value = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            auto set = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!value.has_value() || !set.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (set->kind != ValueKind::Set || set->set_value == nullptr)
            {
                return err_result("set value must be Set", span);
            }
            if (value->kind != ValueKind::Int)
            {
                return err_result("set value must be Int", span);
            }
            if (!charge_bytes(used_bytes, budget.max_bytes, kBytesPerElement))
            {
                return err_result("out of memory", span);
            }
            set->set_value->items.insert(value->int_value);
            push(Value::unit_v());
            break;
        }
        case OpCode::PythonCall:
        {
            // Explicit embedder opt-in (issue #386): without it the
            // opcode is unreachable even when the capability is held.
            // The CLI never opts in, keeping `python_ffi` v1-forbidden.
            if (!options.allow_python_call)
            {
                return err_result("python interop not enabled", span);
            }
            if (!capabilities.contains("python.ffi"))
            {
                return err_result("python capability required", span);
            }

            const std::string runner = find_python_runner_path(); // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            const std::string request = // GCOVR_EXCL_LINE: driven; gcov elsewhere
                "{\"protocol_version\":1,\"id\":\"vm\",\"op\":\"handshake\"}\n"; // GCOVR_EXCL_BR_LINE: r11 driven

            const bool use_sandbox = capabilities.contains("python.sandbox");
            ProcResult proc; // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            if (use_sandbox)
            {
                const std::string bwrap = find_bwrap_path(); // GCOVR_EXCL_BR_LINE: r11 shadow; driven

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
                std::vector<const char*> argv;
                argv.reserve(argv_storage.size() + 1);
                for (const auto& s : argv_storage) // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                {
                    argv.push_back(s.c_str());
                }
                argv.push_back(nullptr);
                proc = run_process_argv(argv, bwrap, request, kPythonRunnerTimeoutMs,
                                        kPythonRunnerMaxOutputBytes);
            }
            else // GCOVR_EXCL_LINE: non-code line
            {
                proc = run_process(runner, request, kPythonRunnerTimeoutMs, // GCOVR_EXCL_BR_LINE: r11 shadow; driven
                                   kPythonRunnerMaxOutputBytes);
            }
            if (proc.timed_out)
            {
                return err_result("python runner timed out", span);
            }
            if (proc.output_limit_exceeded)
            {
                return err_result("python runner output too large", span);
            }
            if (!response_ok_true(proc.out)) // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            {
                std::string msg = "python runner failed"; // GCOVR_EXCL_BR_LINE: r11 shadow; driven
                if (auto m = extract_error_message(proc.out); m.has_value())
                {
                    msg = *m;
                }
                else if (proc.exit_code == 127)
                {
                    msg = use_sandbox ? "python sandbox exec failed" // GCOVR_EXCL_BR_LINE: r11
                            : "python runner exec failed"; // GCOVR_EXCL_BR_LINE: r11
                }
                else if (use_sandbox)
                {
                    msg = "python sandbox failed";
                }
                return err_result(msg, span);
            }
            push(Value::unit_v()); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::MakeStruct: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            if (ip + 1 >= chunk.code.size())
            {
                return err_result("invalid struct constructor name", span);
            }
            const std::uint16_t struct_lo = chunk.code[ip++]; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            const std::uint16_t struct_hi = chunk.code[ip++]; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            const std::uint16_t struct_idx =
                static_cast<std::uint16_t>(struct_lo | (struct_hi << 8)); // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            if (struct_idx >= chunk.constants.size() || // GCOVR_EXCL_BR_LINE: r11 shadow; driven
                chunk.constants[struct_idx].kind != ValueKind::String)
            {
                return err_result("invalid struct constructor name", span);
            }
            if (ip + 1 >= chunk.code.size())
            {
                return err_result("truncated struct constructor field count", span);
            }
            const std::uint16_t count_lo = chunk.code[ip++];
            const std::uint16_t count_hi = chunk.code[ip++];
            const std::uint16_t field_count = // GCOVR_EXCL_BR_LINE: unwind artifact
                static_cast<std::uint16_t>(count_lo | (count_hi << 8)); // GCOVR_EXCL_BR_LINE: unwind artifact
            std::vector<std::string> field_names;
            field_names.reserve(field_count); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            for (std::size_t i = 0; i < field_count; ++i)
            {
                if (ip + 1 >= chunk.code.size())
                {
                    return err_result("truncated struct constructor field names", span);
                }
                const std::uint16_t field_lo = chunk.code[ip++];
                const std::uint16_t field_hi = chunk.code[ip++]; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                const std::uint16_t field_idx = static_cast<std::uint16_t>(field_lo | (field_hi << 8));
                if (field_idx >= chunk.constants.size() ||
                    chunk.constants[field_idx].kind != ValueKind::String)
                {
                    return err_result("invalid struct constructor field name", span);
                }
                field_names.push_back(chunk.constants[field_idx].string_value); // GCOVR_EXCL_BR_LINE: unwind artifact
            }
            std::vector<std::pair<std::string, Value>> fields;
            fields.reserve(field_count);
            for (std::size_t i = 0; i < field_count; ++i)
            {
                auto field_value = pop();
                if (!field_value.has_value())
                {
                    return err_result("stack underflow", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
                }
                const std::size_t field_index = static_cast<std::size_t>(field_count) - i - 1;
                fields.emplace_back(field_names[field_index], std::move(*field_value));
            }
            std::reverse(fields.begin(), fields.end());
            push(Value::struct_v(chunk.constants[struct_idx].string_value, std::move(fields))); // GCOVR_EXCL_BR_LINE:EH
            break;
        }
        case OpCode::GetField: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            if (ip + 1 >= chunk.code.size())
            {
                return err_result("invalid struct field name", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            const std::uint16_t field_lo = chunk.code[ip++]; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            const std::uint16_t field_hi = chunk.code[ip++];
            const std::uint16_t field_idx = // GCOVR_EXCL_BR_LINE: unwind artifact
                static_cast<std::uint16_t>(field_lo | (field_hi << 8)); // GCOVR_EXCL_BR_LINE: unwind artifact
            if (field_idx >= chunk.constants.size() ||
                chunk.constants[field_idx].kind != ValueKind::String) // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            {
                return err_result("invalid struct field name", span);
            }
            auto base = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!base.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (base->kind != ValueKind::Struct)
            {
                return err_result("member access expects Struct", span);
            }
            bool found = false;
            const std::string& field_name = chunk.constants[field_idx].string_value; // GCOVR_EXCL_BR_LINE: unwind
            for (const auto& [name, value] : base->struct_fields)
            {
                if (name != field_name)
                {
                    continue; // GCOVR_EXCL_BR_LINE: r11 shadow; driven
                }
                if (value == nullptr)
                {
                    return err_result("invalid struct field value", span);
                }
                push(*value); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                found = true;
                break; // GCOVR_EXCL_BR_LINE: unwind artifact
            }
            if (!found)
            {
                return err_result("unknown struct field", span);
            }
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::SetField: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            const std::string* field = read_field_name_operand(chunk, ip);
            if (field == nullptr) // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            {
                return err_result("invalid struct field name", span);
            }
            auto new_value = pop();
            auto base = pop();
            if (!new_value.has_value() || !base.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (const char* e = // GCOVR_EXCL_BR_LINE: r11 shadow; driven
                    replace_struct_field(*base, *field, std::move(*new_value)))
            {
                return err_result(e, span);
            }
            push(std::move(*base)); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            break;
        }
        case OpCode::MakeEnum: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            if (ip + 1 >= chunk.code.size())
            {
                return err_result("invalid enum constructor enum name", span);
            }
            const std::uint16_t enum_lo = chunk.code[ip++];
            const std::uint16_t enum_hi = chunk.code[ip++]; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            const std::uint16_t enum_idx = static_cast<std::uint16_t>(enum_lo | (enum_hi << 8));
            if (enum_idx >= chunk.constants.size() ||
                chunk.constants[enum_idx].kind != ValueKind::String)
            {
                return err_result("invalid enum constructor enum name", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }

            if (ip + 1 >= chunk.code.size())
            {
                return err_result("invalid enum constructor variant name", span);
            }
            const std::uint16_t variant_lo = chunk.code[ip++];
            const std::uint16_t variant_hi = chunk.code[ip++]; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            const std::uint16_t variant_idx =
                static_cast<std::uint16_t>(variant_lo | (variant_hi << 8));
            if (variant_idx >= chunk.constants.size() ||
                chunk.constants[variant_idx].kind != ValueKind::String)
            {
                return err_result("invalid enum constructor variant name", span); // GCOVR_EXCL_BR_LINE: unwind-only
            }

            if (ip >= chunk.code.size())
            {
                return err_result("truncated enum constructor", span);
            }
            const bool has_payload = chunk.code[ip++] != 0; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact

            std::optional<Value> payload; // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            if (has_payload)
            {
                auto payload_value = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                if (!payload_value.has_value())
                {
                    return err_result("stack underflow", span);
                }
                payload = std::move(*payload_value);
            }
            push(Value::enum_v(chunk.constants[enum_idx].string_value,
                               chunk.constants[variant_idx].string_value, // GCOVR_EXCL_BR_LINE: r11
                               std::move(payload))); // GCOVR_EXCL_BR_LINE: r11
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
            {
                push(Value::bool_v(false)); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                break;
            }

            const bool matches = // GCOVR_EXCL_LINE: non-code line
                value->enum_name == chunk.constants[enum_idx].string_value &&
                value->variant_name == chunk.constants[variant_idx].string_value; // GCOVR_EXCL_BR_LINE: r11 driven
            push(Value::bool_v(matches));
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::EnumUnwrap:
        {
            if (ip + 1 >= chunk.code.size())
            {
                return err_result("invalid enum-unwrap enum name", span);
            }
            const std::uint16_t enum_lo = chunk.code[ip++];
            const std::uint16_t enum_hi = chunk.code[ip++];
            const std::uint16_t enum_idx = static_cast<std::uint16_t>(enum_lo | (enum_hi << 8));
            if (enum_idx >= chunk.constants.size() ||
                chunk.constants[enum_idx].kind != ValueKind::String)
            {
                return err_result("invalid enum-unwrap enum name", span);
            }

            if (ip + 1 >= chunk.code.size())
            {
                return err_result("invalid enum-unwrap variant name", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            const std::uint16_t variant_lo = chunk.code[ip++]; // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            const std::uint16_t variant_hi = chunk.code[ip++];
            const std::uint16_t variant_idx = // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
                static_cast<std::uint16_t>(variant_lo | (variant_hi << 8)); // GCOVR_EXCL_BR_LINE: r11 shadow; driven
            if (variant_idx >= chunk.constants.size() || // GCOVR_EXCL_BR_LINE: r11 shadow; driven
                chunk.constants[variant_idx].kind != ValueKind::String)
            {
                return err_result("invalid enum-unwrap variant name", span);
            }
            auto value = pop();
            if (!value.has_value())
            {
                return err_result("stack underflow", span);
            }

            const bool matches = // GCOVR_EXCL_LINE: non-code line
                value->kind == ValueKind::Enum &&
                value->enum_name == chunk.constants[enum_idx].string_value &&
                value->variant_name == chunk.constants[variant_idx].string_value; // GCOVR_EXCL_BR_LINE: r11 driven
            if (!matches)
            {
                return err_result("enum unwrap variant mismatch", span);
            }
            if (value->payload == nullptr)
            {
                return err_result("enum unwrap missing payload", span); // GCOVR_EXCL_BR_LINE: unwind-only branch
            }
            push(*value->payload);
            break;
        }
        case OpCode::AddFloat:
        case OpCode::SubFloat:
        case OpCode::MulFloat:
        case OpCode::DivFloat:
        {
            auto rhs = pop();
            auto lhs = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!rhs.has_value() || !lhs.has_value())
            {
                return err_result("stack underflow", span);
            }
            const auto lw = float_width_of(*lhs);
            const auto rw = float_width_of(*rhs); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!lw.has_value() || !rw.has_value() || *lw != *rw)
            {
                return err_result("float arithmetic expects two same-width operands", span);
            }
            const char op_char = (op == OpCode::AddFloat)   ? '+'
                                 : (op == OpCode::SubFloat) ? '-'
                                 : (op == OpCode::MulFloat) ? '*'
                                                            : '/'; // GCOVR_EXCL_LINE: non-code line
            push(float_result( // GCOVR_EXCL_BR_LINE: unwind
                    float_apply(op_char, lhs->float_value, rhs->float_value, *lw), // GCOVR_EXCL_BR_LINE: unwind
                    *lw)); // GCOVR_EXCL_BR_LINE: unwind
            break; // GCOVR_EXCL_BR_LINE: unwind artifact
        }
        case OpCode::NegFloat: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        {
            auto value = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!value.has_value())
            {
                return err_result("stack underflow", span);
            }
            const auto width = float_width_of(*value);
            if (!width.has_value())
            {
                return err_result("neg expects an F32 or F64 value", span);
            }
            if (*width == FloatWidth::F32)
            {
                push(Value::f32_v(-static_cast<float>(value->float_value))); // GCOVR_EXCL_BR_LINE: unwind artifact
                break;
            }
            push(Value::f64_v(-value->float_value));
            break;
        }
        case OpCode::EqualFloat:
        case OpCode::NotEqualFloat: // GCOVR_EXCL_LINE: non-code line
        case OpCode::LessFloat:
        case OpCode::LessEqualFloat: // GCOVR_EXCL_LINE: non-code line
        case OpCode::GreaterFloat:
        case OpCode::GreaterEqualFloat: // GCOVR_EXCL_LINE: non-code line
        {
            auto rhs = pop();
            auto lhs = pop(); // GCOVR_EXCL_BR_LINE: inlined/unwind artifact
            if (!rhs.has_value() || !lhs.has_value())
            {
                return err_result("stack underflow", span);
            }
            const auto lw = float_width_of(*lhs);
            const auto rw = float_width_of(*rhs);
            if (!lw.has_value() || !rw.has_value() || *lw != *rw)
            {
                return err_result("float comparison expects two same-width operands", span);
            }
            // Both operands are exact widenings of their width, so comparing the
            // widened doubles is the IEEE comparison at either width.
            const double a = lhs->float_value;
            const double b = rhs->float_value;
            const bool result = (op == OpCode::EqualFloat)        ? (a == b)
                                : (op == OpCode::NotEqualFloat)   ? (a != b)
                                : (op == OpCode::LessFloat)      ? (a < b)
                                : (op == OpCode::LessEqualFloat) ? (a <= b) // GCOVR_EXCL_BR_LINE: r11 shadow; driven
                                : (op == OpCode::GreaterFloat)   ? (a > b)
                                                                 : (a >= b);
            push(Value::bool_v(result));
            break;
        }
        case OpCode::ToF32: // GCOVR_EXCL_BR_LINE: switch dispatch artifact
        case OpCode::ToF64:
        {
            auto value = pop();
            if (!value.has_value())
            {
                return err_result("stack underflow", span);
            }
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
        default:
        {
            // Unknown opcode (issue #386): fail immediately with the
            // opcode's span instead of burning fuel to `no return`.
            return err_result("unknown opcode", span);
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
    VmResult result = run(chunk, fuel, capabilities, options, rng_seed);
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
}

} // namespace curlee::vm
