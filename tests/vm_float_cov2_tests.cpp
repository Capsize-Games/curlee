// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Coverage for float opcode operand guards: mixed-width operands on
// both sides of arithmetic and comparison opcodes, and binary float
// opcodes run on an empty stack.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <curlee/source/span.h>
#include <curlee/vm/bytecode.h>
#include <curlee/vm/value.h>
#include <curlee/vm/vm.h>
#include <iostream>
#include <limits>
#include <string>

namespace
{

void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

void expect(bool cond, const std::string& what)
{
    if (!cond)
    {
        fail(what);
    }
}

using curlee::vm::Chunk;
using curlee::vm::OpCode;
using curlee::vm::Value;
using curlee::vm::VM;
using curlee::vm::VmResult;

VmResult run_binary(const Value& a, const Value& b, OpCode op)
{
    Chunk chunk;
    chunk.emit_constant(a);
    chunk.emit_constant(b);
    chunk.emit(op);
    chunk.emit(OpCode::Return);
    VM vm;
    return vm.run(chunk);
}

void expect_error(const VmResult& r, const std::string& expected,
                  const std::string& what)
{
    expect(!r.ok, what + ": expected a VM error");
    if (r.error != expected)
    {
        fail(what + ": error '" + r.error + "' != '" + expected + "'");
    }
}

void check_mixed_width_operand_errors()
{
    // A non-float operand has no width at all, on either side.
    expect_error(run_binary(Value::int_v(1), Value::f32_v(1.0F),
                            OpCode::AddFloat),
                 "float arithmetic expects two same-width operands",
                 "int+f32");
    expect_error(run_binary(Value::f32_v(1.0F), Value::int_v(1),
                            OpCode::AddFloat),
                 "float arithmetic expects two same-width operands",
                 "f32+int");
    expect_error(run_binary(Value::int_v(1), Value::f32_v(1.0F),
                            OpCode::EqualFloat),
                 "float comparison expects two same-width operands",
                 "int cmp f32");
    expect_error(run_binary(Value::f32_v(1.0F), Value::int_v(1),
                            OpCode::EqualFloat),
                 "float comparison expects two same-width operands",
                 "f32 cmp int");

    // Binary float ops on an empty stack miss the rhs pop itself.
    for (const OpCode op : {OpCode::AddFloat, OpCode::EqualFloat})
    {
        Chunk none;
        none.emit(op);
        none.emit(OpCode::Return);
        VM machine;
        const auto res = machine.run(none);
        expect(!res.ok && res.error == "stack underflow",
               "float binary op on empty stack");
    }
}

} // namespace

int main()
{
    check_mixed_width_operand_errors();
    std::cout << "OK\n";
    return 0;
}
