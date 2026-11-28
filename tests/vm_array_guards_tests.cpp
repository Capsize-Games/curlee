// SPDX-License-Identifier: Apache-2.0
#include <cstdlib>
#include <curlee/vm/bytecode.h>
#include <curlee/vm/vm.h>
#include <iostream>
#include <limits>

namespace vm = curlee::vm;

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static void expect_run_error(const vm::Chunk& chunk, const char* want)
{
    vm::VM machine;
    const auto result = machine.run(chunk);
    if (result.ok || result.error != want)
    {
        fail(std::string("expected VM error '") + want + "', got '" +
             result.error + "'");
    }
}

static void check_checked_array_length()
{
    const auto maximum = static_cast<std::size_t>(
        std::numeric_limits<std::int64_t>::max());
    const auto accepted = vm::checked_array_length(maximum);
    if (!accepted.has_value() ||
        *accepted != std::numeric_limits<std::int64_t>::max())
    {
        fail("checked_array_length rejected INT64_MAX");
    }

    if (std::numeric_limits<std::size_t>::max() > maximum)
    {
        const auto rejected = vm::checked_array_length(maximum + 1);
        if (rejected.has_value())
        {
            fail("checked_array_length accepted a value above INT64_MAX");
        }

        const auto result = vm::array_length_result_for_size(maximum + 1,
                                                              std::nullopt);
        if (result.ok || result.error != "array length exceeds Int range")
        {
            fail("array length result did not preserve overflow diagnostic");
        }
    }

    const auto valid_result =
        vm::array_length_result_for_size(maximum, std::nullopt);
    if (!valid_result.ok || valid_result.value.kind != vm::ValueKind::Int ||
        valid_result.value.int_value != std::numeric_limits<std::int64_t>::max())
    {
        fail("array length result rejected the maximum language Int");
    }
}

static void check_array_new_guards()
{
    // ArrayNew with an empty stack underflows.
    {
        vm::Chunk chunk;
        const auto elem = static_cast<std::uint16_t>(
            chunk.add_constant(vm::Value::string_v("U8")));
        chunk.emit(vm::OpCode::ArrayNew);
        chunk.emit_u16(elem);
        chunk.emit(vm::OpCode::Return);
        expect_run_error(chunk, "stack underflow");
    }
    // ArrayNew with a non-Int count is rejected.
    {
        vm::Chunk chunk;
        const auto elem = static_cast<std::uint16_t>(
            chunk.add_constant(vm::Value::string_v("U8")));
        chunk.emit_constant(vm::Value::int_v(0));
        chunk.emit_constant(vm::Value::string_v("two"));
        chunk.emit(vm::OpCode::ArrayNew);
        chunk.emit_u16(elem);
        chunk.emit(vm::OpCode::Return);
        expect_run_error(chunk, "array length must be Int");
    }
}

static void check_array_len_opcode_results()
{
    {
        vm::Chunk underflow;
        underflow.emit(vm::OpCode::ArrayLen);
        underflow.emit(vm::OpCode::Return);
        expect_run_error(underflow, "stack underflow");
    }
    {
        vm::Chunk wrong_kind;
        wrong_kind.emit_constant(vm::Value::int_v(4));
        wrong_kind.emit(vm::OpCode::ArrayLen);
        wrong_kind.emit(vm::OpCode::Return);
        expect_run_error(wrong_kind, "array value must be Array");
    }
    {
        vm::Value missing_storage;
        missing_storage.kind = vm::ValueKind::Array;
        vm::Chunk missing_payload;
        missing_payload.emit_constant(std::move(missing_storage));
        missing_payload.emit(vm::OpCode::ArrayLen);
        missing_payload.emit(vm::OpCode::Return);
        expect_run_error(missing_payload, "array value must be Array");
    }
    {
        vm::Chunk valid;
        valid.emit_constant(vm::Value::array_v("Int", {}));
        valid.emit(vm::OpCode::ArrayLen);
        valid.emit(vm::OpCode::Return);
        vm::VM machine;
        const auto result = machine.run(valid);
        if (!result.ok || result.value.kind != vm::ValueKind::Int ||
            result.value.int_value != 0)
        {
            fail("ArrayLen did not return zero for an empty array");
        }
    }
}

static void check_packed_array_guards()
{
    // ArrayFromPacked with truncated operands is rejected.
    {
        vm::Chunk truncated;
        truncated.emit(vm::OpCode::ArrayFromPacked);
        truncated.emit(vm::OpCode::Return);
        expect_run_error(truncated, "truncated packed array operands");
    }
    // Out-of-range type and data indexes are rejected.
    {
        vm::Chunk bad_type;
        bad_type.emit(vm::OpCode::ArrayFromPacked);
        bad_type.emit_u16(5);
        bad_type.emit_u16(0);
        bad_type.emit(vm::OpCode::Return);
        expect_run_error(
            bad_type, "packed array element type index out of range");
    }
    {
        vm::Chunk bad_data;
        const auto elem = static_cast<std::uint16_t>(
            bad_data.add_constant(vm::Value::string_v("U8")));
        (void)elem;
        bad_data.emit(vm::OpCode::ArrayFromPacked);
        bad_data.emit_u16(0);
        bad_data.emit_u16(7);
        bad_data.emit(vm::OpCode::Return);
        expect_run_error(bad_data, "packed array data index out of range");
    }
    // A data blob whose length is not a multiple of eight is rejected.
    {
        vm::Chunk bad_len;
        (void)bad_len.add_constant(vm::Value::string_v("U8"));
        (void)bad_len.add_constant(vm::Value::string_v("abc"));
        bad_len.emit(vm::OpCode::ArrayFromPacked);
        bad_len.emit_u16(0);
        bad_len.emit_u16(1);
        bad_len.emit(vm::OpCode::Return);
        expect_run_error(bad_len, "packed array data has invalid length");
    }
}

static void check_array_access_guards()
{
    // ArraySet with an out-of-range U8 value is rejected.
    {
        vm::Chunk store;
        const auto elem = static_cast<std::uint16_t>(
            store.add_constant(vm::Value::string_v("U8")));
        store.emit_constant(vm::Value::int_v(0));
        store.emit_constant(vm::Value::int_v(2));
        store.emit(vm::OpCode::ArrayNew);
        store.emit_u16(elem);
        store.emit_constant(vm::Value::int_v(0));
        store.emit_constant(vm::Value::int_v(300));
        store.emit(vm::OpCode::ArraySet);
        store.emit(vm::OpCode::Return);
        expect_run_error(store, "narrowing store out of range");
    }
    // ArrayGet with an empty stack underflows.
    {
        vm::Chunk get;
        get.emit(vm::OpCode::ArrayGet);
        get.emit(vm::OpCode::Return);
        expect_run_error(get, "stack underflow");
    }
    // ArraySet with an empty stack underflows.
    {
        vm::Chunk set;
        set.emit(vm::OpCode::ArraySet);
        set.emit(vm::OpCode::Return);
        expect_run_error(set, "stack underflow");
    }
}

static void check_box_opcodes()
{
    // A successful Box allocation: BoxOk is true and elements read back.
    {
        vm::Chunk chunk;
        const auto elem = static_cast<std::uint16_t>(
            chunk.add_constant(vm::Value::string_v("Int")));
        chunk.emit_constant(vm::Value::int_v(2));
        chunk.emit_constant(vm::Value::int_v(7));
        chunk.emit(vm::OpCode::BoxNew);
        chunk.emit_u16(elem);
        chunk.emit_local(vm::OpCode::StoreLocal, 0);
        chunk.emit_local(vm::OpCode::LoadLocal, 0);
        chunk.emit(vm::OpCode::BoxOk);
        chunk.emit(vm::OpCode::Return);
        vm::VM machine;
        const auto result = machine.run(chunk);
        if (!result.ok || result.value.kind != vm::ValueKind::Bool ||
            !result.value.bool_value)
        {
            fail("BoxOk did not report a successful allocation");
        }
    }
    // A negative length fails closed as a consumable failed owner:
    // BoxOk is false, the length is zero, and BoxFree accepts it.
    {
        vm::Chunk chunk;
        const auto elem = static_cast<std::uint16_t>(
            chunk.add_constant(vm::Value::string_v("Int")));
        chunk.emit_constant(vm::Value::int_v(-1));
        chunk.emit_constant(vm::Value::int_v(7));
        chunk.emit(vm::OpCode::BoxNew);
        chunk.emit_u16(elem);
        chunk.emit_local(vm::OpCode::StoreLocal, 0);
        chunk.emit_local(vm::OpCode::LoadLocal, 0);
        chunk.emit(vm::OpCode::BoxOk);
        chunk.emit(vm::OpCode::Return);
        vm::VM machine;
        const auto result = machine.run(chunk);
        if (!result.ok || result.value.kind != vm::ValueKind::Bool ||
            result.value.bool_value)
        {
            fail("BoxOk did not report a failed allocation");
        }
    }
    // BoxNew rejects an unsupported element type instead of allocating.
    {
        vm::Chunk chunk;
        const auto elem = static_cast<std::uint16_t>(
            chunk.add_constant(vm::Value::string_v("Bool")));
        chunk.emit_constant(vm::Value::int_v(1));
        chunk.emit_constant(vm::Value::int_v(7));
        chunk.emit(vm::OpCode::BoxNew);
        chunk.emit_u16(elem);
        chunk.emit(vm::OpCode::Return);
        expect_run_error(chunk, "unsupported box element type 'Bool'");
    }
    // BoxOk on a non-Box value is a runtime error, not a crash.
    {
        vm::Chunk chunk;
        chunk.emit_constant(vm::Value::int_v(1));
        chunk.emit(vm::OpCode::BoxOk);
        chunk.emit(vm::OpCode::Return);
        expect_run_error(chunk, "box value must be a Box");
    }
}

void check_array_guards()
{
    check_checked_array_length();
    check_array_len_opcode_results();
    check_array_new_guards();
    check_packed_array_guards();
    check_array_access_guards();
    check_box_opcodes();
}
