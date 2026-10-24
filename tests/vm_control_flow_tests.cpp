// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include <curlee/vm/bytecode.h>
#include <curlee/vm/vm.h>
#include <cstdlib>
#include <iostream>
#include <string>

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
        fail(std::string("expected '") + message + "' at opcode span 23..27");
    }
}

void test_long_control_flow_errors()
{
    using namespace curlee::vm;
    const curlee::source::Span span{23, 27};
    for (const auto op : {OpCode::JumpLong, OpCode::JumpIfFalseLong,
                          OpCode::CallLong})
    {
        Chunk chunk;
        chunk.emit(op, span);
        chunk.emit_u16(0, span);
        const auto message = op == OpCode::CallLong
                                 ? "truncated long call target"
                                 : "truncated long jump target";
        expect_error(chunk, message);
    }
    Chunk underflow;
    underflow.emit(OpCode::JumpIfFalseLong, span);
    underflow.emit_u32(0, span);
    expect_error(underflow, "stack underflow");
    Chunk non_bool;
    non_bool.emit_constant(Value::int_v(1), span);
    non_bool.emit(OpCode::JumpIfFalseLong, span);
    non_bool.emit_u32(0, span);
    expect_error(non_bool, "jump-if-false expects Bool");
    Chunk bad_jump;
    bad_jump.emit(OpCode::JumpLong, span);
    bad_jump.emit_u32(99, span);
    expect_error(bad_jump, "jump target out of range");
    Chunk bad_branch;
    bad_branch.emit_constant(Value::bool_v(false), span);
    bad_branch.emit(OpCode::JumpIfFalseLong, span);
    bad_branch.emit_u32(99, span);
    expect_error(bad_branch, "jump target out of range");
    Chunk bad_call;
    bad_call.emit(OpCode::CallLong, span);
    bad_call.emit_u32(99, span);
    expect_error(bad_call, "call target out of range");
}

} // namespace

int main()
{
    test_long_control_flow_errors();
    return 0;
}
