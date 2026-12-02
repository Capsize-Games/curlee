// SPDX-License-Identifier: Apache-2.0
//
// Coverage round 7 for src/vm/vm.cpp VM::run tail: the BoxNew/BoxOk/
// BoxFree error matrix and heap/box_ok outcomes, SetNew/Has/Insert
// error arms, float-width ArraySet arms, MakeStruct/GetField/SetField
// truncation and type errors, MakeEnum/EnumIs/EnumUnwrap error arms,
// float arithmetic/comparison opcodes (incl. Mul/Div/GreaterFloat and
// width-mismatch errors), ToF32/ToF64 conversions, and the
// missing-capability PythonCall diagnostic.
#include <cstdint>
#include <cstdlib>
#include <curlee/vm/bytecode.h>
#include <curlee/vm/vm.h>
#include <iostream>
#include <string>
#include <vector>

namespace
{

[[noreturn]] void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

namespace vm = curlee::vm;
using vm::Chunk;
using vm::OpCode;
using vm::Value;
using vm::ValueKind;

vm::VmResult run(const Chunk& c)
{
    vm::VM m;
    return m.run(c, 100000, {});
}

void expect_err(const Chunk& c, const std::string& want, const char* what)
{
    const auto r = run(c);
    if (r.ok || r.error != want)
    {
        fail(std::string("err ") + what + ": got '" + r.error + "'");
    }
}

void expect_ok(const Chunk& c, const char* what)
{
    const auto r = run(c);
    if (!r.ok)
    {
        fail(std::string("expected ok for ") + what + ": " + r.error);
    }
}

void expect_bool(const Chunk& c, bool want, const char* what)
{
    const auto r = run(c);
    if (!r.ok || r.value.kind != ValueKind::Bool ||
        r.value.bool_value != want)
    {
        fail(std::string("expected bool for ") + what + ": " + r.error);
    }
}

// BoxNew with a u16 element-type operand; stack holds [length, initial]
// with `initial` on top when both are pushed.
Chunk box_new_chunk(const std::string& elem, Value length, Value initial,
                    bool with_length = true, bool with_initial = true)
{
    Chunk c;
    const auto idx = static_cast<std::uint16_t>(
        c.add_constant(Value::string_v(elem)));
    if (with_length)
    {
        c.emit_constant(std::move(length));
    }
    if (with_initial)
    {
        c.emit_constant(std::move(initial));
    }
    c.emit(OpCode::BoxNew);
    c.emit_u16(idx);
    c.emit(OpCode::Return);
    return c;
}

void check_box_new_errors()
{
    // Truncated element-type index (no operand bytes at all).
    {
        Chunk c;
        c.emit(OpCode::BoxNew);
        c.emit(OpCode::Return);
        expect_err(c, "truncated box element type index",
                   "boxnew truncated idx");
    }
    // Index past the constant table.
    {
        Chunk c;
        c.emit(OpCode::BoxNew);
        c.emit_u16(7);
        c.emit(OpCode::Return);
        expect_err(c, "box element type index out of range",
                   "boxnew oob idx");
    }
    // Index naming a non-string constant.
    {
        Chunk c;
        const auto idx = static_cast<std::uint16_t>(
            c.add_constant(Value::int_v(0)));
        c.emit(OpCode::BoxNew);
        c.emit_u16(idx);
        c.emit(OpCode::Return);
        expect_err(c, "box element type index out of range",
                   "boxnew non-string idx");
    }
    // Unsupported element type.
    {
        Chunk c = box_new_chunk("Bool", Value::int_v(1), Value::int_v(0));
        expect_err(c, "unsupported box element type 'Bool'",
                   "boxnew bad elem");
    }
    // Stack underflow variants.
    {
        Chunk c = box_new_chunk("Int", Value::int_v(1), Value::int_v(0),
                                true, false);
        expect_err(c, "stack underflow", "boxnew missing initial");
    }
    {
        Chunk c;
        const auto idx = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("Int")));
        c.emit(OpCode::BoxNew);
        c.emit_u16(idx);
        c.emit(OpCode::Return);
        expect_err(c, "stack underflow", "boxnew empty stack");
    }
    // Non-Int length / initial.
    {
        Chunk c = box_new_chunk("Int", Value::int_v(1),
                                Value::string_v("x"));
        expect_err(c, "box length and initial value must be Int",
                   "boxnew non-int initial");
    }
    // Non-Int length with an Int initial: the length arm reports first.
    {
        Chunk c = box_new_chunk("Int", Value::string_v("x"),
                                Value::int_v(0));
        expect_err(c, "box length and initial value must be Int",
                   "boxnew non-int length");
    }
    // Narrowing failure for sub-word elements.
    {
        Chunk c = box_new_chunk("U8", Value::int_v(1), Value::int_v(256));
        expect_err(c, "narrowing store out of range", "boxnew narrowing");
    }
}

void check_box_ok_free()
{
    // Over-budget allocation yields a failed (box_ok == false) owner.
    {
        Chunk c = box_new_chunk("Int", Value::int_v(200000),
                                Value::int_v(0));
        c.code.pop_back();
        c.spans.pop_back();
        c.emit(OpCode::BoxOk);
        c.emit(OpCode::Return);
        expect_bool(c, false, "over-budget box_ok is false");
    }
    // Happy paths for every element width.
    for (const char* elem : {"Int", "U8", "U16", "U32", "U64"})
    {
        Chunk c = box_new_chunk(elem, Value::int_v(2), Value::int_v(7));
        c.code.pop_back();
        c.spans.pop_back();
        c.emit(OpCode::BoxOk);
        c.emit(OpCode::Return);
        expect_bool(c, true, elem);
    }
    // BoxFree pushes Unit.
    {
        Chunk c = box_new_chunk("U16", Value::int_v(1), Value::int_v(9));
        c.code.pop_back();
        c.spans.pop_back();
        c.emit(OpCode::BoxFree);
        c.emit(OpCode::Return);
        expect_ok(c, "boxfree ok");
    }
    // Underflows.
    {
        Chunk c;
        c.emit(OpCode::BoxOk);
        c.emit(OpCode::Return);
        expect_err(c, "stack underflow", "boxok underflow");
    }
    {
        Chunk c;
        c.emit(OpCode::BoxFree);
        c.emit(OpCode::Return);
        expect_err(c, "stack underflow", "boxfree underflow");
    }
    // Non-Box operands.
    {
        Chunk c;
        c.emit_constant(Value::int_v(1));
        c.emit(OpCode::BoxOk);
        c.emit(OpCode::Return);
        expect_err(c, "box value must be a Box", "boxok non-box");
    }
    {
        Chunk c;
        c.emit_constant(Value::string_v("x"));
        c.emit(OpCode::BoxFree);
        c.emit(OpCode::Return);
        expect_err(c, "box value must be a Box", "boxfree non-box");
    }
    // Array-typed values with null storage fail the ownership guard:
    // the kind matches but there is no allocation behind it.
    {
        Chunk c;
        Value bad;
        bad.kind = ValueKind::Array;
        bad.array_value = nullptr;
        c.emit_constant(bad);
        c.emit(OpCode::BoxOk);
        c.emit(OpCode::Return);
        expect_err(c, "box value must be a Box", "boxok null array");
    }
    {
        Chunk c;
        Value bad;
        bad.kind = ValueKind::Array;
        bad.array_value = nullptr;
        c.emit_constant(bad);
        c.emit(OpCode::BoxFree);
        c.emit(OpCode::Return);
        expect_err(c, "box value must be a Box", "boxfree null array");
    }
}

void check_set_errors()
{
    // SetHasInt underflow (empty, then only the set).
    {
        Chunk c;
        c.emit(OpCode::SetHasInt);
        c.emit(OpCode::Return);
        expect_err(c, "stack underflow", "sethas empty");
    }
    {
        Chunk c;
        c.emit(OpCode::SetNewInt);
        c.emit(OpCode::SetHasInt);
        c.emit(OpCode::Return);
        expect_err(c, "stack underflow", "sethas missing value");
    }
    // Non-Set / non-Int operands.
    {
        Chunk c;
        c.emit_constant(Value::int_v(1));
        c.emit_constant(Value::int_v(2));
        c.emit(OpCode::SetHasInt);
        c.emit(OpCode::Return);
        expect_err(c, "set value must be Set", "sethas non-set");
    }
    {
        Chunk c;
        c.emit(OpCode::SetNewInt);
        c.emit_constant(Value::string_v("x"));
        c.emit(OpCode::SetHasInt);
        c.emit(OpCode::Return);
        expect_err(c, "set value must be Int", "sethas non-int");
    }
    // SetInsertInt underflow and type errors.
    {
        Chunk c;
        c.emit(OpCode::SetInsertInt);
        c.emit(OpCode::Return);
        expect_err(c, "stack underflow", "setinsert empty");
    }
    {
        Chunk c;
        c.emit_constant(Value::int_v(1));
        c.emit_constant(Value::int_v(2));
        c.emit(OpCode::SetInsertInt);
        c.emit(OpCode::Return);
        expect_err(c, "set value must be Set", "setinsert non-set");
    }
    {
        Chunk c;
        c.emit(OpCode::SetNewInt);
        c.emit_constant(Value::string_v("x"));
        c.emit(OpCode::SetInsertInt);
        c.emit(OpCode::Return);
        expect_err(c, "set value must be Int", "setinsert non-int");
    }
}

void check_float_array_set()
{
    // F32 array accepts F32 and rejects Int/F64.
    {
        Chunk c;
        c.emit_constant(Value::array_v("F32", {Value::f32_v(1.0F)}));
        c.emit_constant(Value::int_v(0));
        c.emit_constant(Value::f32_v(2.0F));
        c.emit(OpCode::ArraySet);
        c.emit(OpCode::Return);
        expect_ok(c, "f32 array set f32");
    }
    {
        Chunk c;
        c.emit_constant(Value::array_v("F32", {Value::f32_v(1.0F)}));
        c.emit_constant(Value::int_v(0));
        c.emit_constant(Value::int_v(2));
        c.emit(OpCode::ArraySet);
        c.emit(OpCode::Return);
        expect_err(c, "array element must be F32", "f32 array set int");
    }
    {
        Chunk c;
        c.emit_constant(Value::array_v("F32", {Value::f32_v(1.0F)}));
        c.emit_constant(Value::int_v(0));
        c.emit_constant(Value::f64_v(2.0));
        c.emit(OpCode::ArraySet);
        c.emit(OpCode::Return);
        expect_err(c, "array element must be F32", "f32 array set f64");
    }
    // F64 array accepts F64.
    {
        Chunk c;
        c.emit_constant(Value::array_v("F64", {Value::f64_v(1.0)}));
        c.emit_constant(Value::int_v(0));
        c.emit_constant(Value::f64_v(2.0));
        c.emit(OpCode::ArraySet);
        c.emit(OpCode::Return);
        expect_ok(c, "f64 array set f64");
    }
    // Struct arrays still accept structs.
    {
        Chunk c;
        c.emit_constant(Value::array_v(
            "Pair", {Value::struct_v("Pair", {})}));
        c.emit_constant(Value::int_v(0));
        c.emit_constant(Value::struct_v("Pair", {}));
        c.emit(OpCode::ArraySet);
        c.emit(OpCode::Return);
        expect_ok(c, "struct array set struct");
    }
}

void check_struct_errors()
{
    // Truncated constructor name.
    {
        Chunk c;
        c.emit(OpCode::MakeStruct);
        c.emit(OpCode::Return);
        expect_err(c, "invalid struct constructor name",
                   "makestruct truncated");
    }
    // Name index out of range.
    {
        Chunk c;
        c.emit(OpCode::MakeStruct);
        c.emit_u16(3);
        c.emit(OpCode::Return);
        expect_err(c, "invalid struct constructor name",
                   "makestruct bad name idx");
    }
    // Truncated field count, then bad field index.
    {
        Chunk c;
        const auto idx = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("Pair")));
        c.emit(OpCode::MakeStruct);
        c.emit_u16(idx);
        c.emit(OpCode::Return);
        expect_err(c, "truncated struct constructor field count",
                   "makestruct truncated count");
    }
    {
        Chunk c;
        const auto idx = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("Pair")));
        c.emit(OpCode::MakeStruct);
        c.emit_u16(idx);
        c.emit_u16(1);
        c.emit_u16(9);
        c.emit(OpCode::Return);
        expect_err(c, "invalid struct constructor field name",
                   "makestruct bad field idx");
    }
    // GetField on a non-struct.
    {
        Chunk c;
        const auto idx = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("x")));
        c.emit_constant(Value::int_v(1));
        c.emit(OpCode::GetField);
        c.emit_u16(idx);
        c.emit(OpCode::Return);
        expect_err(c, "member access expects Struct", "getfield non-struct");
    }
    // GetField unknown field.
    {
        Chunk c;
        const auto idx = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("zz")));
        c.emit_constant(Value::struct_v("Pair", {}));
        c.emit(OpCode::GetField);
        c.emit_u16(idx);
        c.emit(OpCode::Return);
        expect_err(c, "unknown struct field", "getfield unknown");
    }
    // SetField on a non-struct reports the replace error.
    {
        Chunk c;
        const auto idx = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("x")));
        c.emit_constant(Value::int_v(1));
        c.emit_constant(Value::int_v(2));
        c.emit(OpCode::SetField);
        c.emit_u16(idx);
        c.emit(OpCode::Return);
        const auto r = run(c);
        if (r.ok)
        {
            fail("expected setfield on non-struct to fail");
        }
    }
}

void check_enum_errors()
{
    auto two_strings = [](const char* a, const char* b)
    {
        Chunk c;
        c.add_constant(Value::string_v(a));
        c.add_constant(Value::string_v(b));
        return c;
    };
    // EnumUnwrap variant mismatch.
    {
        Chunk c = two_strings("E", "A");
        c.emit_constant(Value::enum_v("E", "B", Value::int_v(1)));
        c.emit(OpCode::EnumUnwrap);
        c.emit_u16(0);
        c.emit_u16(1);
        c.emit(OpCode::Return);
        expect_err(c, "enum unwrap variant mismatch", "unwrap mismatch");
    }
    // EnumUnwrap missing payload.
    {
        Chunk c = two_strings("E", "A");
        c.emit_constant(Value::enum_v("E", "A"));
        c.emit(OpCode::EnumUnwrap);
        c.emit_u16(0);
        c.emit_u16(1);
        c.emit(OpCode::Return);
        expect_err(c, "enum unwrap missing payload", "unwrap no payload");
    }
    // EnumUnwrap underflow.
    {
        Chunk c = two_strings("E", "A");
        c.emit(OpCode::EnumUnwrap);
        c.emit_u16(0);
        c.emit_u16(1);
        c.emit(OpCode::Return);
        expect_err(c, "stack underflow", "unwrap underflow");
    }
    // EnumIs on a non-enum pushes false.
    {
        Chunk c = two_strings("E", "A");
        c.emit_constant(Value::int_v(3));
        c.emit(OpCode::EnumIs);
        c.emit_u16(0);
        c.emit_u16(1);
        c.emit(OpCode::Return);
        expect_bool(c, false, "enumis non-enum");
    }
    // EnumIs mismatch pushes false.
    {
        Chunk c = two_strings("E", "A");
        c.emit_constant(Value::enum_v("E", "B", Value::int_v(1)));
        c.emit(OpCode::EnumIs);
        c.emit_u16(0);
        c.emit_u16(1);
        c.emit(OpCode::Return);
        expect_bool(c, false, "enumis mismatch");
    }
    // MakeEnum payload underflow (payload flag set, empty stack).
    {
        Chunk c = two_strings("E", "A");
        c.emit(OpCode::MakeEnum);
        c.emit_u16(0);
        c.emit_u16(1);
        c.code.push_back(1);
        c.spans.push_back({});
        c.emit(OpCode::Return);
        expect_err(c, "stack underflow", "makeenum payload underflow");
    }
}

void check_float_ops()
{
    auto binf = [](Value a, Value b, OpCode op)
    {
        Chunk c;
        c.emit_constant(std::move(a));
        c.emit_constant(std::move(b));
        c.emit(op);
        c.emit(OpCode::Return);
        return c;
    };
    // Mul / Div / Greater (the previously unexercised opcodes).
    {
        const auto r = run(
            binf(Value::f32_v(3.0F), Value::f32_v(2.0F), OpCode::MulFloat));
        if (!r.ok || r.value.float_value != 6.0)
        {
            fail("f32 mul");
        }
    }
    {
        const auto r = run(
            binf(Value::f64_v(7.0), Value::f64_v(2.0), OpCode::DivFloat));
        if (!r.ok || r.value.float_value != 3.5)
        {
            fail("f64 div");
        }
    }
    expect_bool(
        binf(Value::f64_v(3.0), Value::f64_v(2.0), OpCode::GreaterFloat),
        true, "f64 greater");
    expect_bool(
        binf(Value::f32_v(2.0F), Value::f32_v(3.0F),
             OpCode::GreaterEqualFloat),
        false, "f32 greater-equal");
    expect_bool(binf(Value::f32_v(1.0F), Value::f32_v(1.0F),
                      OpCode::NotEqualFloat),
                false, "f32 not-equal");
    expect_bool(
        binf(Value::f64_v(1.0), Value::f64_v(2.0), OpCode::LessEqualFloat),
        true, "f64 less-equal");
    // Width mismatch.
    expect_err(binf(Value::f32_v(1.0F), Value::f64_v(1.0),
                      OpCode::AddFloat),
               "float arithmetic expects two same-width operands",
               "float width mismatch");
    expect_err(
        binf(Value::f32_v(1.0F), Value::int_v(1), OpCode::EqualFloat),
        "float comparison expects two same-width operands",
        "float cmp mismatch");
    // Underflow.
    {
        Chunk c;
        c.emit(OpCode::AddFloat);
        c.emit(OpCode::Return);
        expect_err(c, "stack underflow", "float add underflow");
    }
    // NegFloat both widths.
    {
        Chunk c;
        c.emit_constant(Value::f32_v(2.5F));
        c.emit(OpCode::NegFloat);
        c.emit(OpCode::Return);
        const auto r = run(c);
        if (!r.ok || r.value.float_value != -2.5)
        {
            fail("neg f32");
        }
    }
    {
        Chunk c;
        c.emit_constant(Value::f64_v(2.5));
        c.emit(OpCode::NegFloat);
        c.emit(OpCode::Return);
        const auto r = run(c);
        if (!r.ok || r.value.float_value != -2.5)
        {
            fail("neg f64");
        }
    }
    {
        Chunk c;
        c.emit_constant(Value::int_v(1));
        c.emit(OpCode::NegFloat);
        c.emit(OpCode::Return);
        expect_err(c, "neg expects an F32 or F64 value", "neg non-float");
    }
    // Conversions.
    {
        Chunk c;
        c.emit_constant(Value::int_v(3));
        c.emit(OpCode::ToF32);
        c.emit(OpCode::Return);
        const auto r = run(c);
        if (!r.ok || r.value.kind != ValueKind::F32 ||
            r.value.float_value != 3.0)
        {
            fail("to f32");
        }
    }
    {
        Chunk c;
        c.emit_constant(Value::f32_v(1.5F));
        c.emit(OpCode::ToF64);
        c.emit(OpCode::Return);
        const auto r = run(c);
        if (!r.ok || r.value.kind != ValueKind::F64)
        {
            fail("to f64");
        }
    }
    {
        Chunk c;
        c.emit_constant(Value::bool_v(true));
        c.emit(OpCode::ToF32);
        c.emit(OpCode::Return);
        expect_err(c, "float conversion expects an Int, F32 or F64 value",
                   "to float from bool");
    }
}

void check_python_capability()
{
    // Without the embedder opt-in the opcode is unreachable even
    // with the capability held (issue #386).
    Chunk c;
    c.emit(OpCode::PythonCall);
    c.emit(OpCode::Return);
    expect_err(c, "python interop not enabled", "python needs opt-in");
    vm::VM m;
    vm::VmRunOptions opts;
    opts.allow_python_call = true;
    const auto r = m.run(c, 100000, {}, opts);
    if (r.ok || r.error != "python capability required")
    {
        fail(std::string("python needs capability: got '") + r.error +
             "'");
    }
    // The capability alone does not unlock the opcode.
    const auto held =
        m.run(c, 100000, vm::VM::Capabilities{"python.ffi"});
    if (held.ok || held.error != "python interop not enabled")
    {
        fail(std::string("python cap without opt-in: got '") +
             held.error + "'");
    }
}

} // namespace

int main()
{
    check_box_new_errors();
    check_box_ok_free();
    check_set_errors();
    check_float_array_set();
    check_struct_errors();
    check_enum_errors();
    check_float_ops();
    check_python_capability();
    std::cout << "vm_cov7_tests: all passed\n";
    return 0;
}
