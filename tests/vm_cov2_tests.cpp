// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Coverage for VM operand guards and value semantics: partial-stack
// array underflows, null-array backing stores, non-Int array indexes,
// integer-opcode right-hand-side guards, payload-free enum equality,
// float_text fallback spellings, empty array display, and F32/F64
// value equality.
#include <cstdint>
#include <curlee/base/float_format.h>
#include <curlee/types/type.h>
#include <curlee/vm/bytecode.h>
#include <curlee/vm/vm.h>
#include <iostream>
#include <optional>
#include <string>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

namespace vm = curlee::vm;

static void expect_run_error(const vm::Chunk& chunk, const char* want)
{
    vm::VM machine;
    const auto res = machine.run(chunk);
    if (res.ok || res.error != want)
    {
        fail(std::string("expected VM error '") + want + "', got '" +
             res.error + "'");
    }
}

static void check_array_underflow_extras()
{
    // ArrayGet with only the index present underflows.
    {
        vm::Chunk partial;
        partial.emit_constant(vm::Value::int_v(0));
        partial.emit(vm::OpCode::ArrayGet);
        partial.emit(vm::OpCode::Return);
        expect_run_error(partial, "stack underflow");
    }

    // ArraySet with only the value present underflows.
    {
        vm::Chunk partial;
        partial.emit_constant(vm::Value::int_v(1));
        partial.emit(vm::OpCode::ArraySet);
        partial.emit(vm::OpCode::Return);
        expect_run_error(partial, "stack underflow");
    }

    // ArraySet with value and index but no array underflows.
    {
        vm::Chunk partial;
        partial.emit_constant(vm::Value::int_v(1));
        partial.emit_constant(vm::Value::int_v(0));
        partial.emit(vm::OpCode::ArraySet);
        partial.emit(vm::OpCode::Return);
        expect_run_error(partial, "stack underflow");
    }
}

static void check_array_null_and_index_extras()
{
    // ArrayGet on a null Array backing store is rejected.
    {
        vm::Chunk chunk;
        vm::Value null_array;
        null_array.kind = vm::ValueKind::Array;
        chunk.emit_constant(null_array);
        chunk.emit_constant(vm::Value::int_v(0));
        chunk.emit(vm::OpCode::ArrayGet);
        chunk.emit(vm::OpCode::Return);
        expect_run_error(chunk, "array value must be Array");
    }

    // ArraySet on a null Array backing store is rejected.
    {
        vm::Chunk chunk;
        vm::Value null_array;
        null_array.kind = vm::ValueKind::Array;
        chunk.emit_constant(null_array);
        chunk.emit_constant(vm::Value::int_v(0));
        chunk.emit_constant(vm::Value::int_v(1));
        chunk.emit(vm::OpCode::ArraySet);
        chunk.emit(vm::OpCode::Return);
        expect_run_error(chunk, "array value must be Array");
    }

    // ArrayGet with a non-Int index is rejected.
    {
        vm::Chunk chunk;
        const auto elem = static_cast<std::uint16_t>(
            chunk.add_constant(vm::Value::string_v("U8")));
        chunk.emit_constant(vm::Value::int_v(0));
        chunk.emit_constant(vm::Value::int_v(2));
        chunk.emit(vm::OpCode::ArrayNew);
        chunk.emit_u16(elem);
        chunk.emit_constant(vm::Value::bool_v(true));
        chunk.emit(vm::OpCode::ArrayGet);
        chunk.emit(vm::OpCode::Return);
        expect_run_error(chunk, "array index out of bounds");
    }

    // ArraySet with a non-Int index is rejected.
    {
        vm::Chunk chunk;
        const auto elem = static_cast<std::uint16_t>(
            chunk.add_constant(vm::Value::string_v("U8")));
        chunk.emit_constant(vm::Value::int_v(0));
        chunk.emit_constant(vm::Value::int_v(2));
        chunk.emit(vm::OpCode::ArrayNew);
        chunk.emit_u16(elem);
        chunk.emit_constant(vm::Value::bool_v(true));
        chunk.emit_constant(vm::Value::int_v(1));
        chunk.emit(vm::OpCode::ArraySet);
        chunk.emit(vm::OpCode::Return);
        expect_run_error(chunk, "array index out of bounds");
    }
}

// Integer-only opcodes reject a non-Int right-hand side even when the
// left-hand side is an Int, shifts reject negative amounts, field-name
// operands reject out-of-range indexes, and packed arrays reject an
// in-range non-string data constant.
static void check_int_operand_guards()
{
    struct Case
    {
        vm::OpCode op;
        const char* want;
    };
    const Case cases[] = {
        {vm::OpCode::BitAnd, "bitand expects Int"},
        {vm::OpCode::BitOr, "bitor expects Int"},
        {vm::OpCode::BitXor, "bitxor expects Int"},
        {vm::OpCode::ShiftLeft, "shl expects Int"},
        {vm::OpCode::ShiftRight, "shr expects Int"},
        {vm::OpCode::Mod, "mod expects Int"},
    };
    for (const auto& entry : cases)
    {
        vm::Chunk chunk;
        chunk.emit_constant(vm::Value::int_v(6));
        chunk.emit_constant(vm::Value::f32_v(1.0F));
        chunk.emit(entry.op);
        chunk.emit(vm::OpCode::Return);
        expect_run_error(chunk, entry.want);
    }

    {
        vm::Chunk chunk;
        chunk.emit_constant(vm::Value::int_v(1));
        chunk.emit_constant(vm::Value::int_v(-1));
        chunk.emit(vm::OpCode::ShiftRight);
        chunk.emit(vm::OpCode::Return);
        expect_run_error(chunk, "shift amount out of range");
    }

    {
        vm::Chunk chunk;
        chunk.emit(vm::OpCode::SetField);
        chunk.emit_u16(7);
        chunk.emit(vm::OpCode::Return);
        expect_run_error(chunk, "invalid struct field name");
    }

    {
        vm::Chunk chunk;
        (void)chunk.add_constant(vm::Value::string_v("U8"));
        (void)chunk.add_constant(vm::Value::int_v(5));
        chunk.emit(vm::OpCode::ArrayFromPacked);
        chunk.emit_u16(0);
        chunk.emit_u16(1);
        chunk.emit(vm::OpCode::Return);
        expect_run_error(chunk,
                         "packed array data index out of range");
    }
}

static void check_value_semantics_extras()
{
    using curlee::vm::Value;

    const Value e3 = Value::enum_v("Opt", "None");
    if (!(e3 == e3))
    {
        fail("expected payload-free Enum values to compare equal");
    }

    // Decimal float fallback: one digit cannot round-trip, so the
    // fallback spelling is used for both widths.
    {
        const std::string text =
            curlee::base::float_text(1.23456789, 1, false);
        if (text != "1.0")
        {
            fail("expected float_text fallback to spell 1.0");
        }
        const std::string text32 =
            curlee::base::float_text(1.23456789, 1, true);
        if (text32 != "1.0")
        {
            fail("expected float_text f32 fallback to spell 1.0");
        }
    }

    // Array display with an empty element name falls back to the
    // element kind, and a missing length renders as unknown.
    {
        const curlee::types::Type arr{
            .kind = curlee::types::TypeKind::Array,
            .element_kind = curlee::types::TypeKind::U8,
            .element_name = "",
            .array_len = std::nullopt};
        if (curlee::types::to_display_string(arr) !=
            "[U8; <unknown>]")
        {
            fail("expected empty array display fallback");
        }
    }

    // F32/F64 equality compares the shared float payload.
    {
        const Value f1 = Value::f32_v(1.5F);
        const Value f2 = Value::f32_v(1.5F);
        const Value f3 = Value::f32_v(2.5F);
        if (!(f1 == f2) || (f1 == f3))
        {
            fail("unexpected F32 value equality behavior");
        }
        const Value d1 = Value::f64_v(1.5);
        const Value d2 = Value::f64_v(1.5);
        const Value d3 = Value::f64_v(2.5);
        if (!(d1 == d2) || (d1 == d3))
        {
            fail("unexpected F64 value equality behavior");
        }
        if (f1 == d1)
        {
            fail("expected F32 and F64 values to compare unequal");
        }
    }
}

int main()
{
    check_array_underflow_extras();
    check_array_null_and_index_extras();
    check_int_operand_guards();
    check_value_semantics_extras();
    std::cout << "OK\n";
    return 0;
}
