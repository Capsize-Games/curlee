// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Worker C rank 15: include/curlee/vm/bytecode.h Chunk builders.
#include <cstdint>
#include <cstdlib>
#include <curlee/vm/bytecode.h>
#include <iostream>
#include <string>

namespace vm = curlee::vm;
static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}
static void expect(bool cond, const char* what)
{
    if (!cond) fail(what);
}

static void check_add_constant_and_emit()
{
    vm::Chunk chunk;
    auto i0 = chunk.add_constant(vm::Value::int_v(42));
    auto i1 = chunk.add_constant(vm::Value::bool_v(true));
    expect(i0 == 0 && i1 == 1, "constant indices");
    expect(chunk.constants.size() == 2, "constant count");
    expect(chunk.constants[0].int_value == 42, "constant value");
    chunk.emit(vm::OpCode::Return, curlee::source::Span{1, 2});
    expect(chunk.code.size() == 1, "emit code size");
    expect(chunk.code[0] == static_cast<std::uint8_t>(vm::OpCode::Return),
           "emit opcode");
    expect(chunk.spans.size() == 1 && chunk.spans[0].start == 1,
           "emit span");
    vm::Chunk plain;
    plain.emit(vm::OpCode::Pop);
    expect(plain.spans.size() == 1, "emit default span");
}

static void check_emit_ints()
{
    vm::Chunk chunk;
    chunk.emit_u16(0xABCD, curlee::source::Span{5, 6});
    expect(chunk.code.size() == 2, "u16 size");
    expect(chunk.code[0] == 0xCD && chunk.code[1] == 0xAB, "u16 LE");
    expect(chunk.spans.size() == 2, "u16 spans");
    chunk.emit_u32(0x01020304);
    expect(chunk.code.size() == 6, "u32 size");
    expect(chunk.code[2] == 0x04 && chunk.code[3] == 0x03 &&
               chunk.code[4] == 0x02 && chunk.code[5] == 0x01,
           "u32 LE");
    expect(chunk.spans.size() == 6, "u32 spans");
    vm::Chunk zero;
    zero.emit_u16(0);
    zero.emit_u32(0);
    expect(zero.code.size() == 6, "zero ints size");
    for (auto b : zero.code) expect(b == 0, "zero ints bytes");
}

static void check_emit_constant()
{
    vm::Chunk chunk;
    chunk.emit_constant(vm::Value::int_v(9), curlee::source::Span{2, 3});
    expect(chunk.constants.size() == 1, "emit_constant count");
    expect(chunk.code.size() == 3, "emit_constant code");
    expect(chunk.code[0] ==
               static_cast<std::uint8_t>(vm::OpCode::Constant),
           "emit_constant opcode");
    expect(chunk.code[1] == 0 && chunk.code[2] == 0, "emit_constant idx");
    chunk.emit_constant(vm::Value::int_v(10));
    expect(chunk.code.size() == 6 && chunk.code[4] == 1,
           "emit_constant second idx");
}

static void check_emit_local_max()
{
    vm::Chunk chunk;
    expect(chunk.max_locals == 0, "max_locals init");
    chunk.emit_local(vm::OpCode::LoadLocal, 5);
    expect(chunk.max_locals == 0, "load does not grow max_locals");
    chunk.emit_local(vm::OpCode::StoreLocal, 2);
    expect(chunk.max_locals == 3, "store grows to slot+1");
    chunk.emit_local(vm::OpCode::StoreLocal, 1);
    expect(chunk.max_locals == 3, "smaller store keeps max");
    chunk.emit_local(vm::OpCode::StoreLocal, 7);
    expect(chunk.max_locals == 8, "larger store grows");
    chunk.emit_local(vm::OpCode::LoadLocal, 100);
    expect(chunk.max_locals == 8, "load large keeps max");
    expect(chunk.code.size() == 15, "emit_local code size");
}

int main()
{
    check_add_constant_and_emit();
    check_emit_ints();
    check_emit_constant();
    check_emit_local_max();
    std::cout << "OK\n";
    return 0;
}
