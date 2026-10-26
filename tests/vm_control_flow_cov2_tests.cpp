// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Coverage for integer-bitwise, array, field, and narrowing-store
// operand errors in the VM: empty-stack underflows, kind checks,
// truncated operands, out-of-range indexes, and unsigned narrowing
// ranges.
#include <cstdint>
#include <curlee/vm/bytecode.h>
#include <curlee/vm/vm.h>
#include <cstdlib>
#include <iostream>
#include <string>
#include <utility>

namespace
{

[[noreturn]] void fail(const std::string& message)
{
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
}

void expect_error(const curlee::vm::Chunk& chunk, const char* message)
{
    const auto result = curlee::vm::VM{}.run(chunk, 32);
    if (result.ok || result.error != message ||
        !result.error_span.has_value() ||
        result.error_span->start != 23 || result.error_span->end != 27)
    {
        fail(std::string("expected '") + message +
             "' at opcode span 23..27");
    }
}

void test_int_bitwise_operand_errors()
{
    using namespace curlee::vm;
    const curlee::source::Span span{23, 27};
    struct Case
    {
        OpCode op;
        const char* type_error;
    };
    const Case cases[] = {
        {OpCode::BitAnd, "bitand expects Int"},
        {OpCode::BitOr, "bitor expects Int"},
        {OpCode::BitXor, "bitxor expects Int"},
        {OpCode::BitNot, "bitnot expects Int"},
        {OpCode::ShiftLeft, "shl expects Int"},
        {OpCode::ShiftRight, "shr expects Int"},
        {OpCode::Mod, "mod expects Int"},
    };
    for (const auto& test : cases)
    {
        // Empty stack: the first pop itself misses.
        Chunk empty;
        empty.emit(test.op, span);
        expect_error(empty, "stack underflow");

        // Non-Int operands fail the kind check.
        Chunk wrong;
        if (test.op != OpCode::BitNot)
        {
            wrong.emit_constant(Value::bool_v(true), span);
        }
        wrong.emit_constant(Value::bool_v(false), span);
        wrong.emit(test.op, span);
        expect_error(wrong, test.type_error);

        if (test.op == OpCode::BitNot)
        {
            continue;
        }
        // One element: the rhs pop succeeds, the lhs pop misses.
        Chunk one;
        one.emit_constant(Value::int_v(1), span);
        one.emit(test.op, span);
        expect_error(one, "stack underflow");
    }
    // Negative shift amounts are out of range.
    for (const auto op : {OpCode::ShiftLeft, OpCode::ShiftRight})
    {
        Chunk neg;
        neg.emit_constant(Value::int_v(1), span);
        neg.emit_constant(Value::int_v(-1), span);
        neg.emit(op, span);
        expect_error(neg, "shift amount out of range");
    }
}

void test_array_operand_errors()
{
    using namespace curlee::vm;
    const curlee::source::Span span{23, 27};

    // ArrayNew with no operand bytes: truncated element-type index.
    Chunk truncated;
    truncated.emit(OpCode::ArrayNew, span);
    expect_error(truncated, "truncated array element type index");

    // ArrayNew naming a missing constant.
    Chunk bad_index;
    bad_index.emit(OpCode::ArrayNew, span);
    bad_index.emit_u16(7, span);
    expect_error(bad_index, "array element type index out of range");

    // ArrayNew naming a non-string constant.
    Chunk non_string;
    non_string.emit_constant(Value::int_v(0), span);
    non_string.emit(OpCode::ArrayNew, span);
    non_string.emit_u16(0, span);
    expect_error(non_string, "array element type index out of range");

    // ArrayNew with an empty stack misses the count pop.
    Chunk no_stack;
    no_stack.add_constant(Value::string_v("U8"));
    no_stack.emit(OpCode::ArrayNew, span);
    no_stack.emit_u16(0, span);
    expect_error(no_stack, "stack underflow");

    // ArrayNew with only the repeat value misses the count pop.
    Chunk one_elem;
    one_elem.add_constant(Value::string_v("U8"));
    one_elem.emit_constant(Value::int_v(0), span);
    one_elem.emit(OpCode::ArrayNew, span);
    one_elem.emit_u16(0, span);
    expect_error(one_elem, "stack underflow");

    // ArrayNew with a non-Int count, a negative count, and a
    // non-storable repeat element.
    struct ArrayCase
    {
        Value repeat;
        Value count;
        const char* error;
    };
    const ArrayCase array_cases[] = {
        {Value::int_v(0), Value::bool_v(true),
         "array length must be Int"},
        {Value::int_v(0), Value::int_v(-1),
         "array length must be >= 0"},
        {Value::bool_v(true), Value::int_v(1),
         "array element must be Int or Struct"},
    };
    for (const auto& test : array_cases)
    {
        Chunk bad;
        bad.add_constant(Value::string_v("U8"));
        bad.emit_constant(test.repeat, span);
        bad.emit_constant(test.count, span);
        bad.emit(OpCode::ArrayNew, span);
        bad.emit_u16(0, span);
        expect_error(bad, test.error);
    }

}

void test_array_packed_operand_errors()
{
    using namespace curlee::vm;
    const curlee::source::Span span{23, 27};

    // ArrayFromPacked with no operand bytes: truncated operands.
    Chunk packed_truncated;
    packed_truncated.emit(OpCode::ArrayFromPacked, span);
    expect_error(packed_truncated, "truncated packed array operands");

    // ArrayFromPacked naming a non-string element-type constant.
    Chunk packed_bad_type;
    packed_bad_type.add_constant(Value::int_v(0));
    packed_bad_type.emit(OpCode::ArrayFromPacked, span);
    packed_bad_type.emit_u16(0, span);
    packed_bad_type.emit_u16(0, span);
    expect_error(packed_bad_type,
                 "packed array element type index out of range");
}

void test_field_operand_errors()
{
    using namespace curlee::vm;
    const curlee::source::Span span{23, 27};

    // SetField with no operand bytes: truncated field name.
    Chunk truncated;
    truncated.emit(OpCode::SetField, span);
    expect_error(truncated, "invalid struct field name");

    // SetField with a valid name but an empty stack underflows.
    Chunk no_stack;
    no_stack.add_constant(Value::string_v("x"));
    no_stack.emit(OpCode::SetField, span);
    no_stack.emit_u16(0, span);
    expect_error(no_stack, "stack underflow");
}

void test_narrowing_store_range()
{
    using namespace curlee::vm;
    const curlee::source::Span span{23, 27};

    // Build a two-element unsigned array, then store `stored` at index 0.
    // Returns the VM outcome of the store.
    const auto run_store = [&](std::string elem, std::int64_t stored)
    {
        Chunk chunk;
        chunk.add_constant(Value::string_v(std::move(elem)));
        chunk.emit_constant(Value::int_v(0), span);
        chunk.emit_constant(Value::int_v(2), span);
        chunk.emit(OpCode::ArrayNew, span);
        chunk.emit_u16(0, span);
        chunk.emit_constant(Value::int_v(0), span);
        chunk.emit_constant(Value::int_v(stored), span);
        chunk.emit(OpCode::ArraySet, span);
        chunk.emit(OpCode::Return, span);
        VM machine;
        return machine.run(chunk);
    };

    struct RangeCase
    {
        const char* elem;
        std::int64_t stored;
        bool ok;
    };
    const RangeCase cases[] = {
        {"U8", 255, true},
        {"U8", 256, false},
        {"U8", -1, false},
        {"U16", 65535, true},
        {"U16", 65536, false},
        {"U16", -1, false},
        {"U32", 4294967295LL, true},
        {"U32", 4294967296LL, false},
        {"U32", -1, false},
        {"U64", 9223372036854775807LL, true},
        {"U64", -1, false},
        // A non-unsigned element name is never narrowed: any Int fits.
        {"I8", 999999, true},
    };
    for (const auto& test : cases)
    {
        const auto res = run_store(test.elem, test.stored);
        if (test.ok && !res.ok)
        {
            fail(std::string("expected in-range store to succeed for ") +
                test.elem);
        }
        if (!test.ok &&
            (res.ok || res.error != "narrowing store out of range"))
        {
            fail(std::string("expected narrowing failure for ") +
                 test.elem);
        }
    }
}

} // namespace

int main()
{
    test_int_bitwise_operand_errors();
    test_array_operand_errors();
    test_array_packed_operand_errors();
    test_field_operand_errors();
    test_narrowing_store_range();
    std::cout << "OK\n";
    return 0;
}
