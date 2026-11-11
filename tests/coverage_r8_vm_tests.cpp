// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage round 8: src/vm/vm.cpp + src/vm/vm_helpers.h both-arm cases.
// Reachable arms left uncovered in the round-8 gcovr union (/tmp/r8.json):
// fits_unsigned_element U16/U32 arms (L75/L79), ArrayNew second-operand
// underflow (L1405), ArrayGet partial-stack/null/index arms
// (L1505/L1509/L1513), ArraySet partial-stack/index arms (L1527/L1540),
// float binary/compare second-operand underflow (L1963/L2009).
// vm_helpers.h already shows 0 uncovered branches; the direct-helper
// checks below keep its both-arm coverage pinned in this binary.
#include <cstdint>
#include <cstdlib>
#include <curlee/vm/bytecode.h>
#include <curlee/vm/vm.h>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "../src/vm/vm_helpers.h"

static void fail(const std::string& m)
{
    std::cerr << "FAIL: " << m << "\n";
    std::exit(1);
}
namespace vm = curlee::vm;
using vm::Chunk;
using vm::OpCode;
using vm::Value;
static vm::VmResult run(const Chunk& c)
{
    vm::VM m;
    return m.run(c, 100000);
}
static void err(const Chunk& c, const char* want, const char* what)
{
    const auto r = run(c);
    if (r.ok || r.error != want)
        fail(std::string("err ") + what + ": '" + r.error + "'");
}
static void ok_unit(const Chunk& c, const char* what)
{
    const auto r = run(c);
    if (!r.ok)
        fail(std::string("ok_unit ") + what + ": " + r.error);
}
static Chunk stack_op(std::vector<Value> vals, OpCode op)
{
    Chunk c;
    for (auto& v : vals)
        c.emit_constant(v);
    c.emit(op);
    c.emit(OpCode::Return);
    return c;
}
static Value null_array()
{
    Value v;
    v.kind = vm::ValueKind::Array;
    return v;
}
static void check_narrowing()
{
    auto set = [](const char* name, std::int64_t v) {
        Chunk c;
        c.emit_constant(Value::array_v(name, {Value::int_v(1)}));
        c.emit_constant(Value::int_v(0));
        c.emit_constant(Value::int_v(v));
        c.emit(OpCode::ArraySet);
        c.emit(OpCode::Return);
        return c;
    };
    // U16 (L75): negative / in-range / over-range.
    err(set("U16", -1), "narrowing store out of range", "u16 neg L75");
    ok_unit(set("U16", 100), "u16 in-range L75");
    err(set("U16", 70000), "narrowing store out of range", "u16 over L75");
    // U32 (L79): in-range / over-range / negative.
    ok_unit(set("U32", 5), "u32 in-range L79");
    err(set("U32", 5000000000LL), "narrowing store out of range",
        "u32 over L79");
    err(set("U32", -1), "narrowing store out of range", "u32 neg L79");
    // U8/U64 neighbours stay pinned.
    ok_unit(set("U8", 255), "u8 max");
    err(set("U64", -1), "narrowing store out of range", "u64 neg");
}

static void check_partial_stacks()
{
    // ArrayNew (L1405): count present, repeat missing (2nd operand arm).
    {
        Chunk c;
        const auto e = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("Int")));
        c.emit_constant(Value::int_v(2));
        c.emit(OpCode::ArrayNew);
        c.emit_u16(e);
        c.emit(OpCode::Return);
        err(c, "stack underflow", "arraynew 1-value L1405");
    }
    // ArrayGet (L1505): index present, array missing.
    err(stack_op({Value::int_v(0)}, OpCode::ArrayGet), "stack underflow",
        "arrayget 1-value L1505");
    // ArrayGet (L1509): null backing store.
    err(stack_op({null_array(), Value::int_v(0)}, OpCode::ArrayGet),
        "array value must be Array", "arrayget null L1509");
    // ArrayGet (L1513): Bool index kind arm.
    err(stack_op({Value::array_v("Int", {Value::int_v(1)}),
                  Value::bool_v(true)},
                 OpCode::ArrayGet),
        "array index out of bounds", "arrayget bool index L1513");
    // ArraySet (L1527): value+index without array; value alone.
    err(stack_op({Value::int_v(0), Value::int_v(1)}, OpCode::ArraySet),
        "stack underflow", "arrayset 2-value L1527");
    err(stack_op({Value::int_v(1)}, OpCode::ArraySet), "stack underflow",
        "arrayset 1-value L1527");
    // ArraySet (L1540): Bool index kind arm.
    err(stack_op({Value::array_v("Int", {Value::int_v(1)}),
                  Value::bool_v(true), Value::int_v(1)},
                 OpCode::ArraySet),
        "array index out of bounds", "arrayset bool index L1540");
    // Float arith/compare (L1963/L2009): rhs present, lhs missing.
    err(stack_op({Value::f64_v(1.0)}, OpCode::AddFloat), "stack underflow",
        "addfloat 1-value L1963");
    err(stack_op({Value::f64_v(1.0)}, OpCode::EqualFloat),
        "stack underflow", "equalfloat 1-value L2009");
}

static void check_helpers()
{
    if (vm::div_error(false, 1, 0) == nullptr)
        fail("div zero");
    if (vm::div_error(true, 1, 0) == nullptr)
        fail("mod zero");
    const auto mn = std::numeric_limits<std::int64_t>::min();
    if (vm::div_error(false, mn, -1) == nullptr)
        fail("div overflow");
    if (vm::div_error(false, 10, 3) != nullptr)
        fail("div ok");
    if (!vm::integer_kind_mismatch(Value::int_v(1), Value::bool_v(true)))
        fail("kind mismatch");
    if (vm::integer_kind_mismatch(Value::int_v(1), Value::int_v(2)))
        fail("kind match");
    if (!vm::invalid_shift_count(-1) || !vm::invalid_shift_count(64))
        fail("shift invalid");
    if (vm::invalid_shift_count(0) || vm::invalid_shift_count(63))
        fail("shift valid");
}

int main()
{
    check_narrowing();
    check_partial_stacks();
    check_helpers();
    std::cout << "coverage_r8_vm_tests: all passed\n";
    return 0;
}
