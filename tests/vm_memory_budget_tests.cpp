// SPDX-License-Identifier: Apache-2.0
// Memory-budget tests (issue #379): fuel bounds steps, not memory, so one
// MemoryBudget caps allocation bytes plus both stack depths. Happy: trivial
// programs pass under the default budget. Sad: exact budget boundaries.
// Bad: crafted chunks fail with a VmResult error and the host survives.
#include <curlee/vm/bytecode.h>
#include <curlee/vm/vm.h>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <unistd.h>

namespace vm = curlee::vm;

namespace
{

constexpr std::size_t kTestFuel = 100000;

void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

vm::VmRunOptions options_with_bytes(std::size_t max_bytes)
{
    vm::VmRunOptions options;
    options.memory.max_bytes = max_bytes;
    return options;
}

void expect_error(const vm::Chunk& chunk, const vm::VmRunOptions& options,
                  const char* want, const char* what,
                  const vm::VM::Capabilities& caps = {})
{
    vm::VM machine;
    const auto res = machine.run(chunk, kTestFuel, caps, options);
    if (res.ok || res.error != want)
    {
        fail(std::string("expected '") + want + "' for " + what +
             ", got '" + res.error + "'");
    }
}

vm::Chunk array_new_chunk(std::int64_t repeat, std::int64_t count)
{
    vm::Chunk chunk;
    const auto elem = static_cast<std::uint16_t>(
        chunk.add_constant(vm::Value::string_v("Int")));
    chunk.emit_constant(vm::Value::int_v(repeat));
    chunk.emit_constant(vm::Value::int_v(count));
    chunk.emit(vm::OpCode::ArrayNew);
    chunk.emit_u16(elem);
    chunk.emit(vm::OpCode::Return);
    return chunk;
}

// A trivial program passes under the default (bounded) library budget.
void check_happy_small_program_under_default_budget()
{
    vm::Chunk chunk;
    chunk.emit_constant(vm::Value::int_v(1));
    chunk.emit_constant(vm::Value::int_v(2));
    chunk.emit(vm::OpCode::Add);
    chunk.emit(vm::OpCode::Return);
    vm::VM machine;
    const auto res = machine.run(chunk);
    if (!res.ok || !(res.value == vm::Value::int_v(3)))
    {
        fail("default budget rejected a trivial program: " + res.error);
    }
}

// A crafted count (~1T elements) must fail BEFORE allocating: the host
// survives with a VmResult error instead of an OOM.
void check_bad_array_new_huge_count()
{
    vm::VM machine;
    const auto res = machine.run(array_new_chunk(0, (1LL << 40)));
    if (res.ok || res.error != "out of memory")
    {
        fail("huge ArrayNew did not fail with out of memory: '" +
             res.error + "'");
    }
}

// 10 elements at 8 bytes each exactly fill an 80-byte budget.
void check_sad_array_new_exact_boundary()
{
    {
        vm::VM machine;
        const auto res = machine.run(array_new_chunk(7, 10), kTestFuel,
                                     vm::VM::Capabilities{},
                                     options_with_bytes(80));
        if (!res.ok || res.value.kind != vm::ValueKind::Array ||
            res.value.array_value->items.size() != 10)
        {
            fail("80-byte budget rejected an exact-fit array: " +
                 res.error);
        }
    }
    // 11 elements need 88 bytes.
    expect_error(array_new_chunk(7, 11), options_with_bytes(80),
                 "out of memory", "an 11-element array on 80 bytes");
    // 10 elements need 80 bytes; 79 is one byte short.
    expect_error(array_new_chunk(7, 10), options_with_bytes(79),
                 "out of memory", "a 10-element array on 79 bytes");
}

void check_bad_operand_stack_overflow()
{
    vm::Chunk chunk;
    for (int i = 0; i < 6; ++i)
    {
        chunk.emit_constant(vm::Value::int_v(i));
    }
    chunk.emit(vm::OpCode::Return);
    vm::VmRunOptions options;
    options.memory.max_stack = 4;
    expect_error(chunk, options, "operand stack overflow",
                 "a 6-deep stack on max_stack=4");
    // The same chunk returns the top constant under the default budget.
    vm::VM machine;
    const auto res = machine.run(chunk);
    if (!res.ok || !(res.value == vm::Value::int_v(5)))
    {
        fail("default budget rejected a 6-deep stack: " + res.error);
    }
}

vm::Chunk self_call_chunk(bool use_long)
{
    vm::Chunk chunk;
    if (use_long)
    {
        chunk.emit(vm::OpCode::CallLong);
        chunk.emit_u32(0);
    }
    else
    {
        chunk.emit(vm::OpCode::Call);
        chunk.emit_u16(0);
    }
    chunk.emit(vm::OpCode::Return);
    return chunk;
}

void check_bad_call_stack_overflow()
{
    vm::VmRunOptions options;
    options.memory.max_call_depth = 8;
    expect_error(self_call_chunk(false), options, "call stack overflow",
                 "a self-Call on max_call_depth=8");
    expect_error(self_call_chunk(true), options, "call stack overflow",
                 "a self-CallLong on max_call_depth=8");
}

// A balanced Call/Ret pair nests exactly one frame: allowed at depth 1,
// rejected at depth 0.
vm::Chunk balanced_call_chunk(bool use_long, std::uint32_t ret_target)
{
    vm::Chunk chunk;
    chunk.emit_constant(vm::Value::int_v(41));
    if (use_long)
    {
        chunk.emit(vm::OpCode::CallLong);
        chunk.emit_u32(ret_target);
    }
    else
    {
        chunk.emit(vm::OpCode::Call);
        chunk.emit_u16(static_cast<std::uint16_t>(ret_target));
    }
    chunk.emit(vm::OpCode::Return);
    chunk.emit(vm::OpCode::Ret);
    return chunk;
}

void check_sad_call_depth_exact_boundary()
{
    // Layout: Constant(0-2) Call(3-5) Return(6) Ret(7).
    vm::VmRunOptions allow_one;
    allow_one.memory.max_call_depth = 1;
    vm::VM machine;
    const auto ok_res = machine.run(balanced_call_chunk(false, 7),
                                    kTestFuel, vm::VM::Capabilities{},
                                    allow_one);
    if (!ok_res.ok || !(ok_res.value == vm::Value::int_v(41)))
    {
        fail("max_call_depth=1 rejected one balanced call: " +
             ok_res.error);
    }
    vm::VmRunOptions allow_none;
    allow_none.memory.max_call_depth = 0;
    expect_error(balanced_call_chunk(false, 7), allow_none,
                 "call stack overflow", "one call on max_call_depth=0");
    // Same boundary through the long-call encoding (Ret sits at 9).
    vm::VM long_machine;
    const auto long_ok = long_machine.run(balanced_call_chunk(true, 9),
                                          kTestFuel,
                                          vm::VM::Capabilities{}, allow_one);
    if (!long_ok.ok || !(long_ok.value == vm::Value::int_v(41)))
    {
        fail("max_call_depth=1 rejected one balanced long call: " +
             long_ok.error);
    }
}

void check_bad_huge_locals_frame()
{
    vm::Chunk chunk;
    chunk.max_locals = 100;
    chunk.emit_constant(vm::Value::int_v(1));
    chunk.emit(vm::OpCode::Return);
    vm::VmRunOptions options;
    options.memory.max_stack = 8;
    expect_error(chunk, options, "out of memory",
                 "a 100-local frame on max_stack=8");
    // Byte side: 4 locals charge 32 bytes, over a 16-byte budget.
    vm::Chunk small;
    small.max_locals = 4;
    small.emit_constant(vm::Value::int_v(1));
    small.emit(vm::OpCode::Return);
    vm::VmRunOptions byte_options;
    byte_options.memory.max_bytes = 16;
    byte_options.memory.max_stack = 64;
    expect_error(small, byte_options, "out of memory",
                 "a 4-local frame on 16 bytes");
    vm::VM machine;
    const auto res = machine.run(small);
    if (!res.ok || !(res.value == vm::Value::int_v(1)))
    {
        fail("default budget rejected a 4-local frame: " + res.error);
    }
}

vm::Chunk vec_push_chunk(std::int64_t capacity, int pushes, bool want_bool)
{
    vm::Chunk chunk;
    chunk.max_locals = 1;
    chunk.emit_constant(vm::Value::int_v(capacity));
    chunk.emit(want_bool ? vm::OpCode::VecNewBool : vm::OpCode::VecNew);
    chunk.emit_local(vm::OpCode::StoreLocal, 0);
    for (int i = 0; i < pushes; ++i)
    {
        chunk.emit_local(vm::OpCode::LoadLocal, 0);
        if (want_bool)
        {
            chunk.emit_constant(vm::Value::bool_v(i % 2 == 0));
            chunk.emit(vm::OpCode::VecPushBool);
        }
        else
        {
            chunk.emit_constant(vm::Value::int_v(i));
            chunk.emit(vm::OpCode::VecPush);
        }
    }
    chunk.emit(vm::OpCode::Return);
    return chunk;
}

void check_vec_push_charges_budget()
{
    // One local (8 bytes) plus one element (8 bytes) exactly fill 16.
    vm::VM machine;
    const auto ok_res =
        machine.run(vec_push_chunk(10, 1, false), kTestFuel,
                    vm::VM::Capabilities{}, options_with_bytes(16));
    if (!ok_res.ok)
    {
        fail("16-byte budget rejected one vec push: " + ok_res.error);
    }
    // A second push needs 8 more bytes.
    expect_error(vec_push_chunk(10, 2, false), options_with_bytes(16),
                 "out of memory", "a second vec push on 16 bytes");
    // Same accounting for the Bool vec encoding.
    vm::VM bool_machine;
    const auto bool_ok = bool_machine.run(vec_push_chunk(10, 1, true),
                                          kTestFuel,
                                          vm::VM::Capabilities{},
                                          options_with_bytes(16));
    if (!bool_ok.ok)
    {
        fail("16-byte budget rejected one bool vec push: " +
             bool_ok.error);
    }
    expect_error(vec_push_chunk(10, 2, true), options_with_bytes(16),
                 "out of memory", "a second bool vec push on 16 bytes");
}

vm::Chunk set_insert_chunk(int inserts)
{
    vm::Chunk chunk;
    chunk.max_locals = 1;
    chunk.emit(vm::OpCode::SetNewInt);
    chunk.emit_local(vm::OpCode::StoreLocal, 0);
    for (int i = 0; i < inserts; ++i)
    {
        chunk.emit_local(vm::OpCode::LoadLocal, 0);
        chunk.emit_constant(vm::Value::int_v(i));
        chunk.emit(vm::OpCode::SetInsertInt);
    }
    chunk.emit(vm::OpCode::Return);
    return chunk;
}

void check_set_insert_charges_budget()
{
    vm::VM machine;
    const auto ok_res =
        machine.run(set_insert_chunk(1), kTestFuel,
                    vm::VM::Capabilities{}, options_with_bytes(16));
    if (!ok_res.ok)
    {
        fail("16-byte budget rejected one set insert: " + ok_res.error);
    }
    expect_error(set_insert_chunk(2), options_with_bytes(16),
                 "out of memory", "a second set insert on 16 bytes");
}

void check_sad_string_concat_exact_boundary()
{
    vm::Chunk chunk;
    chunk.emit_constant(vm::Value::string_v("abcd"));
    chunk.emit_constant(vm::Value::string_v("efgh"));
    chunk.emit(vm::OpCode::Add);
    chunk.emit(vm::OpCode::Return);
    vm::VM machine;
    const auto ok_res =
        machine.run(chunk, kTestFuel, vm::VM::Capabilities{},
                    options_with_bytes(8));
    if (!ok_res.ok || !(ok_res.value == vm::Value::string_v("abcdefgh")))
    {
        fail("8-byte budget rejected an exact-fit concat: " +
             ok_res.error);
    }
    expect_error(chunk, options_with_bytes(7), "out of memory",
                 "an 8-byte concat on 7 bytes");
}

void check_bad_packed_array_over_budget()
{
    const std::string packed(16 * sizeof(std::int64_t), '\0');
    vm::Chunk chunk;
    const auto data = static_cast<std::uint16_t>(
        chunk.add_constant(vm::Value::string_v(packed)));
    const auto type = static_cast<std::uint16_t>(
        chunk.add_constant(vm::Value::string_v("Int")));
    chunk.emit(vm::OpCode::ArrayFromPacked);
    chunk.emit_u16(type);
    chunk.emit_u16(data);
    chunk.emit(vm::OpCode::Return);
    // 16 elements need 128 bytes.
    expect_error(chunk, options_with_bytes(64), "out of memory",
                 "a 16-element packed array on 64 bytes");
    vm::VM machine;
    const auto res = machine.run(chunk);
    if (!res.ok || res.value.kind != vm::ValueKind::Array ||
        res.value.array_value->items.size() != 16)
    {
        fail("default budget rejected a 16-element packed array: " +
             res.error);
    }
}

vm::Chunk box_new_chunk(std::int64_t length)
{
    vm::Chunk chunk;
    const auto elem = static_cast<std::uint16_t>(
        chunk.add_constant(vm::Value::string_v("Int")));
    chunk.emit_constant(vm::Value::int_v(length));
    chunk.emit_constant(vm::Value::int_v(0));
    chunk.emit(vm::OpCode::BoxNew);
    chunk.emit_u16(elem);
    chunk.emit(vm::OpCode::BoxOk);
    chunk.emit(vm::OpCode::Return);
    return chunk;
}

void check_sad_box_over_budget_keeps_fallible_owner()
{
    // 2 elements (16 bytes) fit; 3 need 24. An over-budget Box is a failed
    // owner (false), never an error: the fallible-owner contract holds.
    vm::VM fit_machine;
    const auto fit_res =
        fit_machine.run(box_new_chunk(2), kTestFuel,
                        vm::VM::Capabilities{}, options_with_bytes(16));
    if (!fit_res.ok || !(fit_res.value == vm::Value::bool_v(true)))
    {
        fail("16-byte budget rejected a fitting Box: " + fit_res.error);
    }
    vm::VM machine;
    const auto res = machine.run(box_new_chunk(10), kTestFuel,
                                 vm::VM::Capabilities{},
                                 options_with_bytes(16));
    if (!res.ok || !(res.value == vm::Value::bool_v(false)))
    {
        fail("over-budget Box was not a failed owner: " + res.error);
    }
}

void check_bad_tty_write_at_over_budget()
{
    vm::Chunk chunk;
    chunk.emit_constant(vm::Value::int_v(0));
    chunk.emit_constant(vm::Value::int_v(0));
    chunk.emit_constant(vm::Value::string_v("hi"));
    chunk.emit_constant(vm::Value::int_v(0));
    chunk.emit(vm::OpCode::TtyWriteAt);
    chunk.emit(vm::OpCode::Return);
    vm::VM::Capabilities caps;
    caps.insert("io.tty");
    vm::VM machine;
    const auto res = machine.run(chunk, kTestFuel, caps,
                                 options_with_bytes(8));
    if (res.ok || res.error != "out of memory")
    {
        fail("tiny budget did not stop tty growth: '" + res.error + "'");
    }
    vm::VM default_machine;
    const auto default_res =
        default_machine.run(chunk, kTestFuel, caps, vm::VmRunOptions{});
    if (!default_res.ok)
    {
        fail("default budget rejected tty write: " + default_res.error);
    }
}

void check_bad_tty_clear_over_budget()
{
    vm::Chunk chunk;
    chunk.emit_constant(vm::Value::int_v(0));
    chunk.emit(vm::OpCode::TtyClear);
    chunk.emit(vm::OpCode::Return);
    vm::VM::Capabilities caps;
    caps.insert("io.tty");
    expect_error(chunk, options_with_bytes(0), "out of memory",
                 "tty clear on a zero-byte budget", caps);
    vm::VM default_machine;
    const auto default_res = default_machine.run(
        chunk, kTestFuel, caps, vm::VmRunOptions{});
    if (!default_res.ok)
    {
        fail("default budget rejected tty clear: " + default_res.error);
    }
}

void check_bad_read_line_over_budget()
{
    vm::Chunk chunk;
    chunk.emit_constant(vm::Value::int_v(0));
    chunk.emit(vm::OpCode::ReadLine);
    chunk.emit(vm::OpCode::Return);
    std::istringstream input("hello\n");
    auto* old_buf = std::cin.rdbuf(input.rdbuf());
    std::cin.clear();
    vm::VM::Capabilities caps;
    caps.insert("io.stdin");
    vm::VM machine;
    const auto res = machine.run(chunk, kTestFuel, caps,
                                 options_with_bytes(4));
    std::cin.rdbuf(old_buf);
    std::cin.clear();
    if (res.ok || res.error != "out of memory")
    {
        fail("tiny budget did not stop stdin growth: '" + res.error +
             "'");
    }
    std::istringstream again("hello\n");
    old_buf = std::cin.rdbuf(again.rdbuf());
    std::cin.clear();
    vm::VM default_machine;
    const auto default_res = default_machine.run(chunk, kTestFuel, caps,
                                                 vm::VmRunOptions{});
    std::cin.rdbuf(old_buf);
    std::cin.clear();
    if (!default_res.ok ||
        !(default_res.value == vm::Value::string_v("hello")))
    {
        fail("default budget rejected stdin read: " + default_res.error);
    }
}

void check_bad_fs_read_over_budget()
{
    namespace fs = std::filesystem;
    const fs::path dir =
        fs::temp_directory_path() /
        ("curlee_vm_mem_budget_" + std::to_string(::getpid()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    if (!fs::create_directories(dir, ec) || ec)
    {
        fail("failed to create temp directory for fs budget test");
    }
    const fs::path old_cwd = fs::current_path(ec);
    if (ec)
    {
        fail("failed to read current working directory");
    }
    fs::current_path(dir, ec);
    if (ec)
    {
        fail("failed to set working directory for fs budget test");
    }
    {
        std::ofstream out("ten.txt", std::ios::binary | std::ios::trunc);
        out << "0123456789";
    }
    vm::Chunk chunk;
    chunk.emit_constant(vm::Value::string_v("ten.txt"));
    chunk.emit_constant(vm::Value::int_v(0));
    chunk.emit(vm::OpCode::FsReadText);
    chunk.emit(vm::OpCode::Return);
    vm::VM::Capabilities caps;
    caps.insert("fs.read");
    vm::VM machine;
    const auto res =
        machine.run(chunk, kTestFuel, caps, options_with_bytes(8));
    fs::current_path(old_cwd, ec);
    fs::remove_all(dir, ec);
    if (res.ok || res.error != "out of memory")
    {
        fail("tiny budget did not stop fs growth: '" + res.error + "'");
    }
}

} // namespace

int main()
{
    check_happy_small_program_under_default_budget();
    check_bad_array_new_huge_count();
    check_sad_array_new_exact_boundary();
    check_bad_operand_stack_overflow();
    check_bad_call_stack_overflow();
    check_sad_call_depth_exact_boundary();
    check_bad_huge_locals_frame();
    check_vec_push_charges_budget();
    check_set_insert_charges_budget();
    check_sad_string_concat_exact_boundary();
    check_bad_packed_array_over_budget();
    check_sad_box_over_budget_keeps_fallible_owner();
    check_bad_tty_write_at_over_budget();
    check_bad_tty_clear_over_budget();
    check_bad_read_line_over_budget();
    check_bad_fs_read_over_budget();
    std::cout << "OK\n";
    return 0;
}
