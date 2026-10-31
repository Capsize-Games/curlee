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
        return std::nullopt;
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
    return run(chunk, std::numeric_limits<std::size_t>::max(), capabilities, options);
}

VmResult VM::run(const Chunk& chunk, std::size_t fuel, const Capabilities& capabilities,
                 const VmRunOptions& options)
{
    const std::size_t fuel_limit = fuel;
    stack_.clear();
    std::vector<Value> locals(chunk.max_locals, Value::unit_v());
    std::vector<std::size_t> call_stack;
    std::vector<std::string> command_stream;
    std::vector<std::string> tty_buffer;
    std::uint64_t rng_state = 0x9e3779b97f4a7c15ULL;

    if (options.use_window_graphics_backend)
    {
        if (!capabilities.contains("gfx.window"))
        {
            return err_result("missing capability gfx.window", std::nullopt);
        }
        command_stream.push_back("gfx.window:init");
        if (const auto* fail_init = std::getenv("CURLEE_GFX_WINDOW_INIT_FAIL");
            fail_init != nullptr && std::string_view(fail_init) == "1")
        {
            VmResult init_fail = err_result("graphics backend init failed", std::nullopt);
            init_fail.command_stream = std::move(command_stream);
            return init_fail;
        }
    }

    std::size_t ip = 0;
    while (ip < chunk.code.size())
    {
        if (fuel == 0)
        {
            return err_result("out of fuel", std::nullopt);
        }
        --fuel;

        const std::size_t op_index = ip;
        const auto op = static_cast<OpCode>(chunk.code[ip++]);
        const auto span = (op_index < chunk.spans.size())
                              ? std::optional<curlee::source::Span>(chunk.spans[op_index])
                              : std::nullopt;
        switch (op)
        {
        case OpCode::Constant:
        {
            if (ip + 1 >= chunk.code.size())
            {
                return err_result("truncated constant", span);
            }
            const std::uint16_t lo = chunk.code[ip++];
            const std::uint16_t hi = chunk.code[ip++];
            const std::uint16_t idx = static_cast<std::uint16_t>(lo | (hi << 8));
            if (idx >= chunk.constants.size())
            {
                return err_result("constant index out of range", span);
            }
            push(chunk.constants[idx]);
            break;
        }
        case OpCode::LoadLocal:
        {
            if (ip + 1 >= chunk.code.size())
            {
                return err_result("truncated local index", span);
            }
            const std::uint16_t lo = chunk.code[ip++];
            const std::uint16_t hi = chunk.code[ip++];
            const std::uint16_t idx = static_cast<std::uint16_t>(lo | (hi << 8));
            if (idx >= locals.size())
            {
                return err_result("local index out of range", span);
            }
            push(locals[idx]);
            break;
        }
        case OpCode::StoreLocal:
        {
            if (ip + 1 >= chunk.code.size())
            {
                return err_result("truncated local index", span);
            }
            const std::uint16_t lo = chunk.code[ip++];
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
                push(Value::int_v(lhs->int_value + rhs->int_value));
                break;
            }
            if (lhs->kind == ValueKind::String && rhs->kind == ValueKind::String)
            {
                push(Value::string_v(lhs->string_value + rhs->string_value));
                break;
            }
            return err_result("add expects Int or String", span);
        }
        case OpCode::Sub:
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
            break;
        }
        case OpCode::Mul:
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
            break;
        }
        case OpCode::Div:
        {
            auto rhs = pop();
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (lhs->kind != ValueKind::Int || rhs->kind != ValueKind::Int)
            {
                return err_result("div expects Int", span);
            }
            if (auto err = div_error(false, lhs->int_value, rhs->int_value))
            {
                return err_result(err, span);
            }
            push(Value::int_v(lhs->int_value / rhs->int_value));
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
        case OpCode::Equal:
        {
            auto rhs = pop();
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            {
                return err_result("stack underflow", span);
            }
            push(Value::bool_v(*lhs == *rhs));
            break;
        }
        case OpCode::NotEqual:
        {
            auto rhs = pop();
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            {
                return err_result("stack underflow", span);
            }
            push(Value::bool_v(!(*lhs == *rhs)));
            break;
        }
        case OpCode::Less:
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
            break;
        }
        case OpCode::LessEqual:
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
            break;
        }
        case OpCode::Greater:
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
            break;
        }
        case OpCode::GreaterEqual:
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
            break;
        }
        case OpCode::BitAnd:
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
            break;
        }
        case OpCode::BitXor:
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
                return err_result("bitxor expects Int", span);
            }
            push(Value::int_v(lhs->int_value ^ rhs->int_value));
            break;
        }
        case OpCode::BitNot:
        {
            auto value = pop();
            if (!value.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (value->kind != ValueKind::Int)
            {
                return err_result("bitnot expects Int", span);
            }
            push(Value::int_v(~value->int_value));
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
                                 lhs->int_value)
                                 << rhs->int_value)));
            break;
        }
        case OpCode::ShiftRight:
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
                return err_result("shr expects Int", span);
            }
            // neg-shift fires err
            if (invalid_shift_count(rhs->int_value)) // GCOVR_EXCL_BR_LINE
            {
                return err_result("shift amount out of range", span);
            }
            // Arithmetic right shift (documented Int semantics, issue #270).
            push(Value::int_v(lhs->int_value >> rhs->int_value));
            break;
        }
        case OpCode::Mod:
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
                return err_result("mod expects Int", span);
            }
            if (auto err = div_error(true, lhs->int_value, rhs->int_value))
            {
                return err_result(err, span);
            }
            push(Value::int_v(lhs->int_value % rhs->int_value));
            break;
        }
        case OpCode::Pop:
        {
            if (!pop().has_value())
            {
                return err_result("stack underflow", span);
            }
            break;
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
                if (const auto* fail_present = std::getenv("CURLEE_GFX_WINDOW_PRESENT_FAIL");
                    fail_present != nullptr && std::string_view(fail_present) == "1")
                {
                    VmResult present_fail =
                        err_result("graphics backend present failed", std::nullopt);
                    present_fail.command_stream = std::move(command_stream);
                    return present_fail;
                }
            }
            return profiled_success(*result, std::move(command_stream),
                                    fuel_limit, fuel);
        }
        case OpCode::Jump:
        {
            if (ip + 1 >= chunk.code.size())
            {
                return err_result("truncated jump target", span);
            }
            const std::uint16_t lo = chunk.code[ip++];
            const std::uint16_t hi = chunk.code[ip++];
            const std::uint16_t target = static_cast<std::uint16_t>(lo | (hi << 8));
            if (static_cast<std::size_t>(target) >= chunk.code.size())
            {
                return err_result("jump target out of range", span);
            }
            ip = static_cast<std::size_t>(target);
            break;
        }
        case OpCode::JumpIfFalse:
        {
            if (ip + 1 >= chunk.code.size())
            {
                return err_result("truncated jump target", span);
            }
            const std::uint16_t lo = chunk.code[ip++];
            const std::uint16_t hi = chunk.code[ip++];
            const std::uint16_t target = static_cast<std::uint16_t>(lo | (hi << 8));

            auto cond = pop();
            if (!cond.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (cond->kind != ValueKind::Bool)
            {
                return err_result("jump-if-false expects Bool", span);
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
        case OpCode::Call:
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
                return err_result("call target out of range", span);
            }

            call_stack.push_back(ip);
            ip = static_cast<std::size_t>(target);
            break;
        }
        case OpCode::JumpLong:
        case OpCode::JumpIfFalseLong:
        {
            if (ip + 3 >= chunk.code.size())
            {
                return err_result("truncated long jump target", span);
            }
            std::uint32_t target = 0;
            for (unsigned byte = 0; byte < sizeof(target); ++byte)
            {
                target |= static_cast<std::uint32_t>(chunk.code[ip++])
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
                    return err_result("jump-if-false expects Bool", span);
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
            call_stack.push_back(ip);
            ip = static_cast<std::size_t>(target);
            break;
        }
        case OpCode::Ret:
        {
            if (call_stack.empty())
            {
                return err_result("return with empty call stack", span);
            }
            ip = call_stack.back();
            call_stack.pop_back();
            break;
        }
        case OpCode::Print:
        {
            if (!capabilities.contains("io.stdout"))
            {
                return err_result("missing capability io.stdout", span);
            }
            auto value = pop();
            if (!value.has_value())
            {
                return err_result("stack underflow", span);
            }
            // MVP: stub effect. No ambient IO; host can later wire an output sink.
            push(Value::unit_v());
            break;
        }
        case OpCode::ReadLine:
        {
            if (!capabilities.contains("io.stdin"))
            {
                return err_result("missing capability io.stdin", span);
            }

            auto capability_token = pop();
            if (!capability_token.has_value())
            {
                return err_result("stack underflow", span);
            }

            std::string line;
            if (!std::getline(std::cin, line))
            {
                std::cin.clear();
                push(Value::string_v(""));
                break;
            }

            if (line.size() > 4096)
            {
                return err_result("stdin line too long", span);
            }

            push(Value::string_v(std::move(line)));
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

            auto path_value = pop();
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

            const std::filesystem::path path(path_value->string_value);
            std::error_code ec;
            const bool exists = std::filesystem::exists(path, ec);
            if (ec)
            {
                return err_result("fs read failed", span);
            }
            if (!exists)
            {
                return err_result("fs file not found", span);
            }
            if (std::filesystem::is_directory(path, ec))
            {
                return err_result("fs read failed", span);
            }
            if (!has_owner_read_permission(path))
            {
                return err_result("fs access denied", span);
            }

            const auto size = std::filesystem::file_size(path, ec);
            if (ec)
            {
                return err_result("fs read failed", span);
            }
            if (size > kMaxFsBytes)
            {
                return err_result("fs file too large", span);
            }

            std::ifstream in(path, std::ios::binary);
            if (!in.is_open())
            {
                return err_result("fs access denied", span);
            }

            std::string content;
            content.resize(static_cast<std::size_t>(size));
            if (size > 0)
            {
                in.read(content.data(), static_cast<std::streamsize>(size));
                // Platform-dependent low-level stream I/O failure path.
                // EOF short-reads are covered separately; this branch requires
                // non-EOF stream errors that are not deterministic across CI hosts.
                // GCOVR_EXCL_START
                if (!in.good() && !in.eof())
                {
                    return err_result("fs read failed", span);
                }
                // GCOVR_EXCL_STOP
            }

            push(Value::string_v(std::move(content)));
            break;
        }
        case OpCode::FsWriteText:
        {
            if (!capabilities.contains("fs.write"))
            {
                return err_result("missing capability fs.write", span);
            }

            auto capability_token = pop();
            if (!capability_token.has_value())
            {
                return err_result("stack underflow", span);
            }

            auto content_value = pop();
            if (!content_value.has_value())
            {
                return err_result("stack underflow", span);
            }
            auto path_value = pop();
            if (!path_value.has_value())
            {
                return err_result("stack underflow", span);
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
                return err_result("invalid fs path", span);
            }
            if (content_value->string_value.size() > kMaxFsBytes)
            {
                return err_result("fs content too large", span);
            }

            const std::filesystem::path path(path_value->string_value);
            const auto parent = path.parent_path();
            if (!parent.empty() && std::filesystem::exists(parent) &&
                !has_owner_write_permission(parent))
            {
                return err_result("fs access denied", span);
            }

            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            if (!out.is_open())
            {
                return err_result("fs access denied", span);
            }

            out.write(content_value->string_value.data(),
                      static_cast<std::streamsize>(content_value->string_value.size()));
            if (!out.good())
            {
                return err_result("fs write failed", span);
            }

            push(Value::unit_v());
            break;
        }
        case OpCode::TtyClear:
        {
            if (!capabilities.contains("io.tty"))
            {
                return err_result("missing capability io.tty", span);
            }

            auto capability_token = pop();
            if (!capability_token.has_value())
            {
                return err_result("stack underflow", span);
            }

            tty_buffer.push_back("[tty.clear]");
            push(Value::unit_v());
            break;
        }
        case OpCode::TtyWriteAt:
        {
            if (!capabilities.contains("io.tty"))
            {
                return err_result("missing capability io.tty", span);
            }

            auto capability_token = pop();
            if (!capability_token.has_value())
            {
                return err_result("stack underflow", span);
            }
            auto text = pop();
            if (!text.has_value())
            {
                return err_result("stack underflow", span);
            }
            auto col = pop();
            if (!col.has_value())
            {
                return err_result("stack underflow", span);
            }
            auto row = pop();
            if (!row.has_value())
            {
                return err_result("stack underflow", span);
            }

            if (row->kind != ValueKind::Int || col->kind != ValueKind::Int)
            {
                return err_result("tty coordinates must be Int", span);
            }
            if (text->kind != ValueKind::String)
            {
                return err_result("tty text must be String", span);
            }
            if (row->int_value < 0 || col->int_value < 0)
            {
                return err_result("tty coordinates must be >= 0", span);
            }
            if (row->int_value > 999 || col->int_value > 999)
            {
                return err_result("tty coordinates out of bounds (max 999)", span);
            }

            tty_buffer.push_back("[tty.write_at row=" + std::to_string(row->int_value) +
                                 " col=" + std::to_string(col->int_value) + " text=\"" +
                                 escape_tty_text(text->string_value) + "\"]");
            push(Value::unit_v());
            break;
        }
        case OpCode::TtyFlush:
        {
            if (!capabilities.contains("io.tty"))
            {
                return err_result("missing capability io.tty", span);
            }

            auto capability_token = pop();
            if (!capability_token.has_value())
            {
                return err_result("stack underflow", span);
            }

            for (const auto& line : tty_buffer)
            {
                std::cout << line << "\n";
            }
            std::cout.flush();
            tty_buffer.clear();

            push(Value::unit_v());
            break;
        }
        case OpCode::RngNextInt:
        {
            if (!capabilities.contains("rng.seeded"))
            {
                return err_result("missing capability rng.seeded", span);
            }

            auto capability_token = pop();
            if (!capability_token.has_value())
            {
                return err_result("stack underflow", span);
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
            const auto limit = static_cast<std::uint64_t>(bound->int_value);
            const auto out = static_cast<std::int64_t>(rng_state % limit);
            push(Value::int_v(out));
            break;
        }
        case OpCode::VecNew:
        {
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

            push(Value::vec_v(static_cast<std::size_t>(max_len->int_value), VecElementKind::Int));
            break;
        }
        case OpCode::VecLen:
        {
            auto vec = pop();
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

            push(Value::int_v(static_cast<std::int64_t>(vec->vec_value->items.size())));
            break;
        }
        case OpCode::VecPush:
        {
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
            if (vec->vec_value->element_kind != VecElementKind::Int)
            {
                return err_result("vec value must be Vec<Int>", span);
            }
            if (value->kind != ValueKind::Int)
            {
                return err_result("vec element must be Int", span);
            }

            if (vec->vec_value->items.size() >= vec->vec_value->max_len)
            {
                return err_result("vec capacity exceeded", span);
            }
            vec->vec_value->items.push_back(*value);
            push(Value::unit_v());
            break;
        }
        case OpCode::VecGet:
        {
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
            if (vec->vec_value->element_kind != VecElementKind::Int)
            {
                return err_result("vec value must be Vec<Int>", span);
            }
            if (index->kind != ValueKind::Int || index->int_value < 0 ||
                static_cast<std::size_t>(index->int_value) >= vec->vec_value->items.size())
            {
                return err_result("vec index out of bounds", span);
            }

            push(vec->vec_value->items[static_cast<std::size_t>(index->int_value)]);
            break;
        }
        case OpCode::VecSet:
        {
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
            if (vec->vec_value->element_kind != VecElementKind::Int)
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
            break;
        }
        case OpCode::VecNewBool:
        {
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
                              VecElementKind::Bool));
            break;
        }
        case OpCode::VecLenBool:
        {
            auto vec = pop();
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

            push(Value::int_v(static_cast<std::int64_t>(vec->vec_value->items.size())));
            break;
        }
        case OpCode::VecPushBool:
        {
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
            if (vec->vec_value->element_kind != VecElementKind::Bool)
            {
                return err_result("vec value must be Vec<Bool>", span);
            }
            if (value->kind != ValueKind::Bool)
            {
                return err_result("vec element must be Bool", span);
            }

            if (vec->vec_value->items.size() >= vec->vec_value->max_len)
            {
                return err_result("vec capacity exceeded", span);
            }
            vec->vec_value->items.push_back(*value);
            push(Value::unit_v());
            break;
        }
        case OpCode::VecGetBool:
        {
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
            if (vec->vec_value->element_kind != VecElementKind::Bool)
            {
                return err_result("vec value must be Vec<Bool>", span);
            }
            if (index->kind != ValueKind::Int || index->int_value < 0 ||
                static_cast<std::size_t>(index->int_value) >= vec->vec_value->items.size())
            {
                return err_result("vec index out of bounds", span);
            }

            push(vec->vec_value->items[static_cast<std::size_t>(index->int_value)]);
            break;
        }
        case OpCode::VecSetBool:
        {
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
                return err_result("vec index out of bounds", span);
            }

            vec->vec_value->items[static_cast<std::size_t>(index->int_value)] = *value;
            push(Value::unit_v());
            break;
        }
        case OpCode::ArrayNew:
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
            const std::uint16_t hi = chunk.code[ip++];
            const std::uint16_t elem_idx = static_cast<std::uint16_t>(lo | (hi << 8));
            if (elem_idx >= chunk.constants.size() ||
                chunk.constants[elem_idx].kind != ValueKind::String)
            {
                return err_result("array element type index out of range", span);
            }
            const std::string elem_name = chunk.constants[elem_idx].string_value;

            auto count = pop();
            auto repeat = pop();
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
            if (repeat->kind != ValueKind::Int &&
                repeat->kind != ValueKind::Struct)
            {
                return err_result("array element must be Int or Struct", span);
            }

            std::vector<Value> items;
            items.assign(static_cast<std::size_t>(count->int_value), *repeat);
            push(Value::array_v(elem_name, std::move(items)));
            break;
        }
        case OpCode::ArrayFromPacked:
        {
            if (ip + 3 >= chunk.code.size())
            {
                return err_result("truncated packed array operands", span);
            }
            const auto type_idx = static_cast<std::uint16_t>(
                chunk.code[ip] | (chunk.code[ip + 1] << 8));
            const auto data_idx = static_cast<std::uint16_t>(
                chunk.code[ip + 2] | (chunk.code[ip + 3] << 8));
            ip += 4;
            if (type_idx >= chunk.constants.size() ||
                chunk.constants[type_idx].kind != ValueKind::String)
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
            if (packed.size() % sizeof(std::int64_t) != 0)
            {
                return err_result("packed array data has invalid length", span);
            }
            std::vector<Value> items;
            items.reserve(packed.size() / sizeof(std::int64_t));
            for (std::size_t offset = 0; offset < packed.size();
                 offset += sizeof(std::int64_t))
            {
                std::uint64_t bits = 0;
                for (unsigned byte = 0; byte < sizeof(bits); ++byte)
                {
                    bits |= static_cast<std::uint64_t>(
                                static_cast<unsigned char>(packed[offset + byte]))
                            << (byte * 8);
                }
                std::int64_t value = 0;
                std::memcpy(&value, &bits, sizeof(value));
                items.push_back(Value::int_v(value));
            }
            push(Value::array_v(chunk.constants[type_idx].string_value,
                                std::move(items)));
            break;
        }
        case OpCode::ArrayLen:
        {
            auto array = pop();
            VmResult result;
            if (!array.has_value())
            {
                result = err_result("stack underflow", span);
            }
            else if (array->kind != ValueKind::Array ||
                     array->array_value == nullptr)
            {
                result = err_result("array value must be Array", span);
            }
            else
            {
                result = array_length_result_for_size(
                    array->array_value->items.size(), span);
            }
            if (!result.ok)
            {
                return result;
            }
            push(std::move(result.value));
            break;
        }
        case OpCode::ArrayGet:
        {
            auto index = pop();
            auto array = pop();
            if (!index.has_value() || !array.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (array->kind != ValueKind::Array || array->array_value == nullptr)
            {
                return err_result("array value must be Array", span);
            }
            if (index->kind != ValueKind::Int || index->int_value < 0 ||
                static_cast<std::size_t>(index->int_value) >= array->array_value->items.size())
            {
                return err_result("array index out of bounds", span);
            }

            push(array->array_value->items[static_cast<std::size_t>(index->int_value)]);
            break;
        }
        case OpCode::ArraySet:
        {
            auto value = pop();
            auto index = pop();
            auto array = pop();
            if (!value.has_value() || !index.has_value() || !array.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (array->kind != ValueKind::Array || array->array_value == nullptr)
            {
                return err_result("array value must be Array", span);
            }
            if (value->kind != ValueKind::Int &&
                value->kind != ValueKind::Struct)
            {
                return err_result("array element must be Int or Struct", span);
            }
            if (index->kind != ValueKind::Int || index->int_value < 0 ||
                static_cast<std::size_t>(index->int_value) >= array->array_value->items.size())
            {
                return err_result("array index out of bounds", span);
            }
            const auto elem_name = array->array_value->element_name;
            if (!fits_unsigned_element(value->int_value, elem_name))
            {
                return err_result("narrowing store out of range", span);
            }

            array->array_value->items[static_cast<std::size_t>(index->int_value)] = *value;
            push(Value::unit_v());
            break;
        }
        case OpCode::SetNewInt:
            push(Value::set_v());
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
                return err_result("set value must be Int", span);
            }

            push(Value::bool_v(set->set_value->items.contains(value->int_value)));
            break;
        }
        case OpCode::SetInsertInt:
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
                return err_result("set value must be Int", span);
            }

            set->set_value->items.insert(value->int_value);
            push(Value::unit_v());
            break;
        }
        case OpCode::PythonCall:
        {
            if (!capabilities.contains("python.ffi"))
            {
                return err_result("python capability required", span);
            }

            const std::string runner = find_python_runner_path();
            const std::string request =
                "{\"protocol_version\":1,\"id\":\"vm\",\"op\":\"handshake\"}\n";

            const bool use_sandbox = capabilities.contains("python.sandbox");
            ProcResult proc;
            if (use_sandbox)
            {
                const std::string bwrap = find_bwrap_path();

                std::vector<std::string> argv_storage;
                argv_storage.push_back(bwrap);
                argv_storage.push_back("--die-with-parent");
                argv_storage.push_back("--unshare-net");
                argv_storage.push_back("--ro-bind");
                argv_storage.push_back("/");
                argv_storage.push_back("/");
                argv_storage.push_back("--proc");
                argv_storage.push_back("/proc");
                argv_storage.push_back("--dev");
                argv_storage.push_back("/dev");
                argv_storage.push_back("--tmpfs");
                argv_storage.push_back("/tmp");
                argv_storage.push_back("--");
                argv_storage.push_back(runner);

                std::vector<const char*> argv;
                argv.reserve(argv_storage.size() + 1);
                for (const auto& s : argv_storage)
                {
                    argv.push_back(s.c_str());
                }
                argv.push_back(nullptr);

                proc = run_process_argv(argv, bwrap, request, kPythonRunnerTimeoutMs,
                                        kPythonRunnerMaxOutputBytes);
            }
            else
            {
                proc = run_process(runner, request, kPythonRunnerTimeoutMs,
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

            if (!response_ok_true(proc.out))
            {
                std::string msg = "python runner failed";
                if (auto m = extract_error_message(proc.out); m.has_value())
                {
                    msg = *m;
                }
                else if (proc.exit_code == 127)
                {
                    msg = use_sandbox ? "python sandbox exec failed" : "python runner exec failed";
                }
                else if (use_sandbox)
                {
                    msg = "python sandbox failed";
                }
                return err_result(msg, span);
            }

            push(Value::unit_v());
            break;
        }
        case OpCode::MakeStruct:
        {
            if (ip + 1 >= chunk.code.size())
            {
                return err_result("invalid struct constructor name", span);
            }
            const std::uint16_t struct_lo = chunk.code[ip++];
            const std::uint16_t struct_hi = chunk.code[ip++];
            const std::uint16_t struct_idx =
                static_cast<std::uint16_t>(struct_lo | (struct_hi << 8));
            if (struct_idx >= chunk.constants.size() ||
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
            const std::uint16_t field_count = static_cast<std::uint16_t>(count_lo | (count_hi << 8));

            std::vector<std::string> field_names;
            field_names.reserve(field_count);
            for (std::size_t i = 0; i < field_count; ++i)
            {
                if (ip + 1 >= chunk.code.size())
                {
                    return err_result("truncated struct constructor field names", span);
                }
                const std::uint16_t field_lo = chunk.code[ip++];
                const std::uint16_t field_hi = chunk.code[ip++];
                const std::uint16_t field_idx = static_cast<std::uint16_t>(field_lo | (field_hi << 8));
                if (field_idx >= chunk.constants.size() ||
                    chunk.constants[field_idx].kind != ValueKind::String)
                {
                    return err_result("invalid struct constructor field name", span);
                }
                field_names.push_back(chunk.constants[field_idx].string_value);
            }

            std::vector<std::pair<std::string, Value>> fields;
            fields.reserve(field_count);
            for (std::size_t i = 0; i < field_count; ++i)
            {
                auto field_value = pop();
                if (!field_value.has_value())
                {
                    return err_result("stack underflow", span);
                }
                const std::size_t field_index = static_cast<std::size_t>(field_count) - i - 1;
                fields.emplace_back(field_names[field_index], std::move(*field_value));
            }

            std::reverse(fields.begin(), fields.end());
            push(Value::struct_v(chunk.constants[struct_idx].string_value, std::move(fields)));
            break;
        }
        case OpCode::GetField:
        {
            if (ip + 1 >= chunk.code.size())
            {
                return err_result("invalid struct field name", span);
            }
            const std::uint16_t field_lo = chunk.code[ip++];
            const std::uint16_t field_hi = chunk.code[ip++];
            const std::uint16_t field_idx = static_cast<std::uint16_t>(field_lo | (field_hi << 8));
            if (field_idx >= chunk.constants.size() ||
                chunk.constants[field_idx].kind != ValueKind::String)
            {
                return err_result("invalid struct field name", span);
            }

            auto base = pop();
            if (!base.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (base->kind != ValueKind::Struct)
            {
                return err_result("member access expects Struct", span);
            }

            bool found = false;
            const std::string& field_name = chunk.constants[field_idx].string_value;
            for (const auto& [name, value] : base->struct_fields)
            {
                if (name != field_name)
                {
                    continue;
                }
                if (value == nullptr)
                {
                    return err_result("invalid struct field value", span);
                }
                push(*value);
                found = true;
                break;
            }

            if (!found)
            {
                return err_result("unknown struct field", span);
            }
            break;
        }
        case OpCode::SetField:
        {
            const std::string* field = read_field_name_operand(chunk, ip);
            if (field == nullptr)
            {
                return err_result("invalid struct field name", span);
            }
            auto new_value = pop();
            auto base = pop();
            if (!new_value.has_value() || !base.has_value())
            {
                return err_result("stack underflow", span);
            }
            if (const char* e =
                    replace_struct_field(*base, *field, std::move(*new_value)))
            {
                return err_result(e, span);
            }
            push(std::move(*base));
            break;
        }
        case OpCode::MakeEnum:
        {
            if (ip + 1 >= chunk.code.size())
            {
                return err_result("invalid enum constructor enum name", span);
            }
            const std::uint16_t enum_lo = chunk.code[ip++];
            const std::uint16_t enum_hi = chunk.code[ip++];
            const std::uint16_t enum_idx = static_cast<std::uint16_t>(enum_lo | (enum_hi << 8));
            if (enum_idx >= chunk.constants.size() ||
                chunk.constants[enum_idx].kind != ValueKind::String)
            {
                return err_result("invalid enum constructor enum name", span);
            }

            if (ip + 1 >= chunk.code.size())
            {
                return err_result("invalid enum constructor variant name", span);
            }
            const std::uint16_t variant_lo = chunk.code[ip++];
            const std::uint16_t variant_hi = chunk.code[ip++];
            const std::uint16_t variant_idx =
                static_cast<std::uint16_t>(variant_lo | (variant_hi << 8));
            if (variant_idx >= chunk.constants.size() ||
                chunk.constants[variant_idx].kind != ValueKind::String)
            {
                return err_result("invalid enum constructor variant name", span);
            }

            if (ip >= chunk.code.size())
            {
                return err_result("truncated enum constructor", span);
            }
            const bool has_payload = chunk.code[ip++] != 0;

            std::optional<Value> payload;
            if (has_payload)
            {
                auto payload_value = pop();
                if (!payload_value.has_value())
                {
                    return err_result("stack underflow", span);
                }
                payload = std::move(*payload_value);
            }

            push(Value::enum_v(chunk.constants[enum_idx].string_value,
                               chunk.constants[variant_idx].string_value, std::move(payload)));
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
                push(Value::bool_v(false));
                break;
            }

            const bool matches =
                value->enum_name == chunk.constants[enum_idx].string_value &&
                value->variant_name == chunk.constants[variant_idx].string_value;
            push(Value::bool_v(matches));
            break;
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
                return err_result("invalid enum-unwrap variant name", span);
            }
            const std::uint16_t variant_lo = chunk.code[ip++];
            const std::uint16_t variant_hi = chunk.code[ip++];
            const std::uint16_t variant_idx =
                static_cast<std::uint16_t>(variant_lo | (variant_hi << 8));
            if (variant_idx >= chunk.constants.size() ||
                chunk.constants[variant_idx].kind != ValueKind::String)
            {
                return err_result("invalid enum-unwrap variant name", span);
            }

            auto value = pop();
            if (!value.has_value())
            {
                return err_result("stack underflow", span);
            }

            const bool matches =
                value->kind == ValueKind::Enum &&
                value->enum_name == chunk.constants[enum_idx].string_value &&
                value->variant_name == chunk.constants[variant_idx].string_value;
            if (!matches)
            {
                return err_result("enum unwrap variant mismatch", span);
            }
            if (value->payload == nullptr)
            {
                return err_result("enum unwrap missing payload", span);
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
            auto lhs = pop();
            if (!rhs.has_value() || !lhs.has_value())
            {
                return err_result("stack underflow", span);
            }
            const auto lw = float_width_of(*lhs);
            const auto rw = float_width_of(*rhs);
            if (!lw.has_value() || !rw.has_value() || *lw != *rw)
            {
                return err_result("float arithmetic expects two same-width operands", span);
            }
            const char op_char = (op == OpCode::AddFloat)   ? '+'
                                 : (op == OpCode::SubFloat) ? '-'
                                 : (op == OpCode::MulFloat) ? '*'
                                                            : '/';
            push(float_result(float_apply(op_char, lhs->float_value, rhs->float_value, *lw), *lw));
            break;
        }
        case OpCode::NegFloat:
        {
            auto value = pop();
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
                push(Value::f32_v(-static_cast<float>(value->float_value)));
                break;
            }
            push(Value::f64_v(-value->float_value));
            break;
        }
        case OpCode::EqualFloat:
        case OpCode::NotEqualFloat:
        case OpCode::LessFloat:
        case OpCode::LessEqualFloat:
        case OpCode::GreaterFloat:
        case OpCode::GreaterEqualFloat:
        {
            auto rhs = pop();
            auto lhs = pop();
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
                                : (op == OpCode::LessEqualFloat) ? (a <= b)
                                : (op == OpCode::GreaterFloat)   ? (a > b)
                                                                 : (a >= b);
            push(Value::bool_v(result));
            break;
        }
        case OpCode::ToF32:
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
