// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage for vm.cpp uncovered clusters (stale-rank 3):
// stack discipline, jumps and return handling.
#include <cstdlib>
#include <curlee/vm/bytecode.h>
#include <curlee/vm/vm.h>
#include <iostream>
#include <string>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

namespace vm = curlee::vm;

static void expect_error(const vm::Chunk& chunk, const char* what)
{
    vm::VM machine;
    const auto res = machine.run(chunk);
    if (res.ok || res.error.empty())
    {
        fail(std::string("expected VM error for ") + what);
    }
}

static void expect_ok_int(const vm::Chunk& chunk, long long want,
                          const char* what)
{
    vm::VM machine;
    const auto res = machine.run(chunk);
    if (!res.ok)
    {
        fail(std::string("expected VM ok for ") + what + ": " + res.error);
    }
    if (res.value.int_value != want)
    {
        fail(std::string("wrong VM value for ") + what);
    }
}

static void check_happy()
{
    vm::Chunk chunk;
    chunk.emit_constant(vm::Value::int_v(40));
    chunk.emit_constant(vm::Value::int_v(2));
    chunk.emit(vm::OpCode::Add);
    chunk.emit(vm::OpCode::Return);
    expect_ok_int(chunk, 42, "int add");
}

static void check_sad()
{
    // Binary op with a single operand underflows (copied guard shape).
    vm::Chunk partial;
    partial.emit_constant(vm::Value::int_v(1));
    partial.emit(vm::OpCode::Add);
    partial.emit(vm::OpCode::Return);
    expect_error(partial, "add underflow");
    // Return on an empty stack is an error, not a crash.
    vm::Chunk empty;
    empty.emit(vm::OpCode::Return);
    expect_error(empty, "bare return");
}

static void check_bad()
{
    // Empty chunk has no return instruction to execute.
    const vm::Chunk empty;
    expect_error(empty, "empty chunk");
}

int main()
{
    check_happy();
    check_sad();
    check_bad();
    std::cout << "vm_cov3_tests: all passed\n";
    return 0;
}
