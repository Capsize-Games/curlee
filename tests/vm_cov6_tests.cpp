// SPDX-License-Identifier: Apache-2.0
// Coverage round 6 for vm.cpp VM::run, citing /tmp/r4/targets.md
// (src/vm/vm.cpp: 460 gcovr-uncovered lines, VM::run L245-L2014).
// Round 3's vm_cov5 targeted the error arms, but its own gcda still
// misses the happy paths below (gcov on cov5's vm.cpp.gcda), and the
// full-suite gcovr list still names them (multi-line statements are
// attributed to their first line): Add/Sub/Mul/Div happy L365-421,
// Neg/Not type+push L431-449, Equal..GreaterEqual L460-531, Bit*
// L547-593, shifts L615-639, Mod div_error L655-659, Jump/JumpIfFalse
// taken L705-733, Call/CallLong/Ret L751-818, Print push L834, Rng
// L1130-1133, VecNew/Len/Push/Get/Set L1152-1255, ArrayNew L1423-1425,
// ArrayLen else L1489-1498, ArraySet L1551, SetNew/Has/Insert
// L1555-1595, MakeStruct/GetField/SetField success L1731-1805
// (incl. replace_struct_field L194-195), MakeEnum payload L1851-1854,
// EnumIs match L1899-1902, EnumUnwrap match L1940-1953, DivFloat '/'
// L1976, float-cmp cases L2001-2005, NegFloat F64 L1997, Int->float
// L2043-2044, truncated Constant L306, fits_unsigned_element default
// L86 via an Int ArraySet, Fs L916 (FIFO file_size error) and L1007
// (/dev/full write failure). L926 has no deterministic local trigger.
#include <cstdint>
#include <cstdlib>
#include <curlee/vm/bytecode.h>
#include <curlee/vm/vm.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <vector>

static void fail(const std::string& m)
{
    std::cerr << "FAIL: " << m << "\n";
    std::exit(1);
}
namespace vm = curlee::vm;
using vm::Chunk;
using vm::OpCode;
using vm::Value;
using Caps = vm::VM::Capabilities;

static vm::VmRunOptions python_opts()
{
    vm::VmRunOptions opts;
    opts.allow_python_call = true;
    return opts;
}
static vm::VmResult run_caps(const Chunk& c, Caps caps = {},
                             vm::VmRunOptions opts = {})
{
    vm::VM m;
    return m.run(c, 100000, caps, opts);
}
static void err(const Chunk& c, const char* want, const char* what,
                Caps caps = {}, vm::VmRunOptions opts = {})
{
    const auto r = run_caps(c, caps, opts);
    if (r.ok || r.error != want)
    {
        fail(std::string("err ") + what + ": '" + r.error + "'");
    }
}
static void ok_int(const Chunk& c, long long want, const char* what,
                   Caps caps = {}, vm::VmRunOptions opts = {})
{
    const auto r = run_caps(c, caps, opts);
    if (!r.ok || r.value.int_value != want)
    {
        fail(std::string("ok_int ") + what + ": " + r.error);
    }
}
static void ok_bool(const Chunk& c, bool want, const char* what)
{
    const auto r = run_caps(c);
    if (!r.ok || r.value.bool_value != want)
    {
        fail(std::string("ok_bool ") + what + ": " + r.error);
    }
}
static Chunk bin(Value a, Value b, OpCode op)
{
    Chunk c;
    c.emit_constant(a);
    c.emit_constant(b);
    c.emit(op);
    c.emit(OpCode::Return);
    return c;
}
static Chunk un(Value a, OpCode op)
{
    Chunk c;
    c.emit_constant(a);
    c.emit(op);
    c.emit(OpCode::Return);
    return c;
}

static void check_arith_happy()
{
    ok_int(bin(Value::int_v(20), Value::int_v(22), OpCode::Add), 42,
           "add int L365");
    {
        const auto r = run_caps(bin(Value::string_v("ab"),
                                    Value::string_v("cd"), OpCode::Add));
        if (!r.ok || r.value.string_value != "abcd")
        {
            fail("add string L370");
        }
    }
    ok_int(bin(Value::int_v(50), Value::int_v(8), OpCode::Sub), 42,
           "sub L387");
    ok_int(bin(Value::int_v(6), Value::int_v(7), OpCode::Mul), 42,
           "mul L402");
    ok_int(bin(Value::int_v(84), Value::int_v(2), OpCode::Div), 42,
           "div L421");
    ok_int(bin(Value::int_v(85), Value::int_v(43), OpCode::Mod), 42,
           "mod L659");
    err(bin(Value::int_v(1), Value::int_v(0), OpCode::Mod),
        "modulo by zero", "mod zero L655", {});
    ok_int(un(Value::int_v(-42), OpCode::Neg), 42, "neg L435");
    err(un(Value::bool_v(true), OpCode::Neg), "neg expects Int",
        "neg type L433");
    ok_bool(un(Value::bool_v(false), OpCode::Not), true, "not L449");
    err(un(Value::int_v(1), OpCode::Not), "not expects Bool",
        "not type L447");
    ok_bool(bin(Value::int_v(42), Value::int_v(42), OpCode::Equal),
            true, "equal L460");
    ok_bool(bin(Value::int_v(42), Value::int_v(1), OpCode::NotEqual),
            true, "notequal L471");
    ok_bool(bin(Value::int_v(1), Value::int_v(2), OpCode::Less), true,
            "less L486");
    ok_bool(bin(Value::int_v(2), Value::int_v(2), OpCode::LessEqual),
            true, "lessequal L501");
    ok_bool(bin(Value::int_v(3), Value::int_v(2), OpCode::Greater),
            true, "greater L516");
    ok_bool(bin(Value::int_v(2), Value::int_v(2), OpCode::GreaterEqual),
            true, "greaterequal L531");
    ok_int(bin(Value::int_v(42), Value::int_v(15), OpCode::BitAnd), 10,
           "bitand L547");
    ok_int(bin(Value::int_v(40), Value::int_v(2), OpCode::BitOr), 42,
           "bitor L563");
    ok_int(bin(Value::int_v(43), Value::int_v(1), OpCode::BitXor), 42,
           "bitxor L579");
    ok_int(un(Value::int_v(-43), OpCode::BitNot), 42, "bitnot L593");
    ok_int(bin(Value::int_v(21), Value::int_v(1), OpCode::ShiftLeft),
           42, "shl L615");
    ok_int(bin(Value::int_v(84), Value::int_v(1), OpCode::ShiftRight),
           42, "shr L639");
    // Truncated Constant L306: opcode byte with no operand bytes.
    Chunk tc;
    tc.emit(OpCode::Constant);
    err(tc, "truncated constant", "const trunc L306");
}

static void check_control_happy()
{
    { // Jump forward over a Pop that would underflow (L705).
        Chunk c;
        c.emit(OpCode::Jump);
        c.emit_u16(4);
        c.emit(OpCode::Pop);
        c.emit_constant(Value::int_v(42));
        c.emit(OpCode::Return);
        ok_int(c, 42, "jump taken L705");
    }
    { // JumpIfFalse taken (L733) and not taken.
        Chunk c;
        c.emit_constant(Value::bool_v(false));
        c.emit(OpCode::JumpIfFalse);
        c.emit_u16(10);
        c.emit_constant(Value::int_v(1));
        c.emit(OpCode::Return);
        c.emit_constant(Value::int_v(42));
        c.emit(OpCode::Return);
        ok_int(c, 42, "jif taken L733");
        Chunk d;
        d.emit_constant(Value::bool_v(true));
        d.emit(OpCode::JumpIfFalse);
        d.emit_u16(99);
        d.emit_constant(Value::int_v(42));
        d.emit(OpCode::Return);
        ok_int(d, 42, "jif not taken");
    }
    { // Call/Ret (L751-752,818-819): call sub at 4, Return at 3.
        Chunk c;
        c.emit(OpCode::Call);
        c.emit_u16(4);
        c.emit(OpCode::Return);
        c.emit_constant(Value::int_v(42));
        c.emit(OpCode::Ret);
        ok_int(c, 42, "call/ret L751");
    }
    { // JumpLong taken, CallLong/Ret (L788,808-809).
        Chunk c;
        c.emit(OpCode::JumpLong);
        c.emit_u32(6);
        c.emit(OpCode::Pop);
        c.emit_constant(Value::int_v(42));
        c.emit(OpCode::Return);
        ok_int(c, 42, "jumplong L788");
        Chunk d;
        d.emit(OpCode::CallLong);
        d.emit_u32(6);
        d.emit(OpCode::Return);
        d.emit_constant(Value::int_v(42));
        d.emit(OpCode::Ret);
        ok_int(d, 42, "calllong L808");
        Chunk e;
        e.emit_constant(Value::bool_v(false));
        e.emit(OpCode::JumpIfFalseLong);
        e.emit_u32(12);
        e.emit_constant(Value::int_v(1));
        e.emit(OpCode::Return);
        e.emit_constant(Value::int_v(42));
        e.emit(OpCode::Return);
        ok_int(e, 42, "jiflong taken");
    }
    { // Print happy (L834) with io.stdout.
        Chunk c;
        c.emit_constant(Value::int_v(1));
        c.emit(OpCode::Print);
        c.emit_constant(Value::int_v(42));
        c.emit(OpCode::Return);
        ok_int(c, 42, "print L834", Caps{"io.stdout"});
    }
}

static void check_collections_happy()
{
    { // Vec Int lifecycle via locals (L1152-1255).
        Chunk c;
        c.emit_constant(Value::int_v(3));
        c.emit(OpCode::VecNew);
        c.emit_local(OpCode::StoreLocal, 0);
        c.emit_local(OpCode::LoadLocal, 0);
        c.emit_constant(Value::int_v(7));
        c.emit(OpCode::VecPush);
        c.emit(OpCode::Pop);
        c.emit_local(OpCode::LoadLocal, 0);
        c.emit_constant(Value::int_v(0));
        c.emit_constant(Value::int_v(42));
        c.emit(OpCode::VecSet);
        c.emit(OpCode::Pop);
        c.emit_local(OpCode::LoadLocal, 0);
        c.emit(OpCode::VecLen);
        c.emit_local(OpCode::StoreLocal, 1);
        c.emit_local(OpCode::LoadLocal, 0);
        c.emit_constant(Value::int_v(0));
        c.emit(OpCode::VecGet);
        c.emit(OpCode::Return);
        ok_int(c, 42, "vec int lifecycle L1152-1255");
    }
    { // Vec Bool lifecycle (L1276 VecNewBool + Bool ops).
        Chunk c;
        c.emit_constant(Value::int_v(2));
        c.emit(OpCode::VecNewBool);
        c.emit_local(OpCode::StoreLocal, 0);
        c.emit_local(OpCode::LoadLocal, 0);
        c.emit_constant(Value::bool_v(true));
        c.emit(OpCode::VecPushBool);
        c.emit(OpCode::Pop);
        c.emit_local(OpCode::LoadLocal, 0);
        c.emit_constant(Value::int_v(0));
        c.emit(OpCode::VecGetBool);
        c.emit(OpCode::Return);
        ok_bool(c, true, "vec bool lifecycle L1276");
    }
    { // ArrayNew/Len/Get/Set (L1423-1551, L86 Int element).
        auto arrnew = [] {
            Chunk c;
            const auto e = static_cast<std::uint16_t>(
                c.add_constant(Value::string_v("Int")));
            c.emit_constant(Value::int_v(5));
            c.emit_constant(Value::int_v(3));
            c.emit(OpCode::ArrayNew);
            c.emit_u16(e);
            return c;
        };
        Chunk len = arrnew();
        len.emit(OpCode::ArrayLen);
        len.emit(OpCode::Return);
        ok_int(len, 3, "arraynew+len L1423-1498");
        Chunk get = arrnew();
        get.emit_constant(Value::int_v(1));
        get.emit(OpCode::ArrayGet);
        get.emit(OpCode::Return);
        ok_int(get, 5, "array get");
        Chunk set = arrnew();
        set.emit_local(OpCode::StoreLocal, 0);
        set.emit_local(OpCode::LoadLocal, 0);
        set.emit_constant(Value::int_v(0));
        set.emit_constant(Value::int_v(42));
        set.emit(OpCode::ArraySet);
        set.emit(OpCode::Pop);
        set.emit_local(OpCode::LoadLocal, 0);
        set.emit_constant(Value::int_v(0));
        set.emit(OpCode::ArrayGet);
        set.emit(OpCode::Return);
        ok_int(set, 42, "array set L1551");
    }
    { // SetNew/Insert/Has (L1555-1595).
        Chunk c;
        c.emit(OpCode::SetNewInt);
        c.emit_local(OpCode::StoreLocal, 0);
        c.emit_local(OpCode::LoadLocal, 0);
        c.emit_constant(Value::int_v(42));
        c.emit(OpCode::SetInsertInt);
        c.emit(OpCode::Pop);
        c.emit_local(OpCode::LoadLocal, 0);
        c.emit_constant(Value::int_v(42));
        c.emit(OpCode::SetHasInt);
        c.emit(OpCode::Return);
        ok_bool(c, true, "set lifecycle L1555-1595");
    }
    { // Rng happy (L1130-1133).
        Chunk c;
        c.emit_constant(Value::int_v(10));
        c.emit_constant(Value::unit_v());
        c.emit(OpCode::RngNextInt);
        c.emit(OpCode::Return);
        const auto r = run_caps(c, Caps{"rng.seeded"});
        if (!r.ok || r.value.int_value < 0 || r.value.int_value >= 10)
        {
            fail("rng happy L1130");
        }
    }
}

static void check_struct_enum_happy()
{
    auto make_struct = [] {
        Chunk c;
        const auto sn = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("S")));
        const auto fx = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("x")));
        const auto fy = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("y")));
        c.emit_constant(Value::int_v(10));
        c.emit_constant(Value::int_v(20));
        c.emit(OpCode::MakeStruct);
        c.emit_u16(sn);
        c.emit_u16(2);
        c.emit_u16(fx);
        c.emit_u16(fy);
        return c;
    };
    { // MakeStruct + GetField (L1731-1776).
        Chunk c = make_struct();
        const auto fx = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("y")));
        c.emit(OpCode::GetField);
        c.emit_u16(fx);
        c.emit(OpCode::Return);
        ok_int(c, 20, "makestruct/getfield L1731-1776");
    }
    { // SetField success: replace_struct_field L194-195, push L1805.
        Chunk c;
        const auto fx = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("x")));
        c.emit_constant(Value::struct_v("S", {{"x", Value::int_v(1)}}));
        c.emit_constant(Value::int_v(42));
        c.emit(OpCode::SetField);
        c.emit_u16(fx);
        c.emit(OpCode::GetField);
        c.emit_u16(fx);
        c.emit(OpCode::Return);
        ok_int(c, 42, "setfield happy L1805");
    }
    auto enum_op = [](Value v, OpCode op) {
        Chunk c;
        const auto en = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("E")));
        const auto vn = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("A")));
        if (v.kind != vm::ValueKind::Unit)
        {
            c.emit_constant(v);
        }
        c.emit(op);
        c.emit_u16(en);
        c.emit_u16(vn);
        c.emit(OpCode::Return);
        return c;
    };
    { // MakeEnum with payload (L1851-1854) + EnumUnwrap (L1940-1953).
        Chunk c;
        const auto en = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("E")));
        const auto vn = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("A")));
        c.emit_constant(Value::int_v(42));
        c.emit(OpCode::MakeEnum);
        c.emit_u16(en);
        c.emit_u16(vn);
        c.code.push_back(1);
        c.spans.emplace_back();
        c.emit(OpCode::EnumUnwrap);
        c.emit_u16(en);
        c.emit_u16(vn);
        c.emit(OpCode::Return);
        ok_int(c, 42, "makeenum/unwrap L1851-1953");
    }
    ok_bool(enum_op(Value::enum_v("E", "A", Value::int_v(1)),
                    OpCode::EnumIs),
            true, "enumis match L1899");
    ok_bool(enum_op(Value::enum_v("E", "B", Value::int_v(1)),
                    OpCode::EnumIs),
            false, "enumis mismatch");
    { // MakeEnum without payload.
        Chunk c;
        const auto en = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("E")));
        const auto vn = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("A")));
        c.emit(OpCode::MakeEnum);
        c.emit_u16(en);
        c.emit_u16(vn);
        c.code.push_back(0);
        c.spans.emplace_back();
        c.emit(OpCode::EnumIs);
        c.emit_u16(en);
        c.emit_u16(vn);
        c.emit(OpCode::Return);
        ok_bool(c, true, "makeenum no payload");
    }
}

static void check_float_happy()
{
    const OpCode arith[] = {OpCode::AddFloat, OpCode::SubFloat,
                            OpCode::MulFloat, OpCode::DivFloat};
    for (OpCode op : arith) // incl. DivFloat '/' L1976, both widths.
    {
        const auto r32 = run_caps(bin(Value::f32_v(6.0F),
                                      Value::f32_v(2.0F), op));
        const auto r64 = run_caps(bin(Value::f64_v(6.0),
                                      Value::f64_v(2.0), op));
        if (!r32.ok || !r64.ok)
        {
            fail("float arith happy");
        }
    }
    const OpCode cmp[] = {OpCode::EqualFloat, OpCode::NotEqualFloat,
                          OpCode::LessFloat, OpCode::LessEqualFloat,
                          OpCode::GreaterFloat, OpCode::GreaterEqualFloat};
    for (OpCode op : cmp) // case labels L2001-2005.
    {
        const auto r = run_caps(bin(Value::f64_v(2.0),
                                    Value::f64_v(2.0), op));
        if (!r.ok)
        {
            fail("float cmp happy");
        }
    }
    { // NegFloat F64 (L1997) and Int conversions (L2043-2044).
        const auto n = run_caps(un(Value::f64_v(42.0), OpCode::NegFloat));
        if (!n.ok || n.value.float_value != -42.0)
        {
            fail("negfloat f64 L1997");
        }
        const auto t32 = run_caps(un(Value::int_v(42), OpCode::ToF32));
        const auto t64 = run_caps(un(Value::int_v(42), OpCode::ToF64));
        if (!t32.ok || t32.value.kind != vm::ValueKind::F32 || !t64.ok ||
            t64.value.kind != vm::ValueKind::F64)
        {
            fail("int to float L2043");
        }
    }
    { // Python non-sandbox else (L1643) with a fake runner.
        namespace fs = std::filesystem;
        const auto dir = fs::temp_directory_path() / "vm_cov6_py";
        fs::create_directories(dir);
        const auto script = dir / "runner.sh";
        {
            std::ofstream(script) << "#!/bin/sh\ncat >/dev/null\n"
                                  << "echo '{\"ok\":true}'\n";
        }
        fs::permissions(script, fs::perms::owner_all);
        (void)setenv("CURLEE_PYTHON_RUNNER", script.c_str(), 1);
        Chunk c;
        c.emit(OpCode::PythonCall);
        c.emit_constant(Value::int_v(42));
        c.emit(OpCode::Return);
        ok_int(c, 42, "python happy L1643", Caps{"python.ffi"},
               python_opts());
        (void)unsetenv("CURLEE_PYTHON_RUNNER");
        fs::remove_all(dir);
    }
}

static void check_fs_retry_lines()
{
    // Retry lines from the scoped gcovr union: L916 (file_size error
    // on a FIFO, which exists and is not a directory but has no size)
    // and L1007 (write failure via a symlink to /dev/full). L926
    // (ifstream open failure after size succeeds) has no deterministic
    // local trigger and remains uncovered.
    namespace fs = std::filesystem;
    const auto tmp = fs::temp_directory_path() / "vm_cov6_fs";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    const auto old_cwd = fs::current_path();
    fs::current_path(tmp);
    if (::mkfifo("pipe", 0600) != 0)
    {
        fail("mkfifo for L916");
    }
    Chunk rd;
    rd.emit_constant(Value::string_v("pipe"));
    rd.emit_constant(Value::unit_v());
    rd.emit(OpCode::FsReadText);
    rd.emit(OpCode::Return);
    err(rd, "fs read failed", "fs fifo size L916", Caps{"fs.read"});
    fs::create_symlink("/dev/full", "full_link");
    Chunk wr;
    wr.emit_constant(Value::string_v("full_link"));
    wr.emit_constant(Value::string_v(std::string(100000, 'x')));
    wr.emit_constant(Value::unit_v());
    wr.emit(OpCode::FsWriteText);
    wr.emit(OpCode::Return);
    err(wr, "fs write failed", "fs devfull write L1007",
        Caps{"fs.write"});
    fs::current_path(old_cwd);
    fs::remove_all(tmp);
}

static void check_wrappers()
{
    Chunk good;
    good.emit_constant(Value::int_v(42));
    good.emit(OpCode::Return);
    vm::VM m;
    if (!m.run(good).ok || !m.run(good, 100).ok ||
        !m.run(good, Caps{}).ok || !m.run(good, Caps{}, {}).ok ||
        !m.run(good, 100, Caps{}).ok ||
        !m.run(good, 100, Caps{}, vm::VmRunOptions{}).ok ||
        !m.run(good, 100, Caps{}, std::uint64_t{3}).ok ||
        !m.run(good, 100, Caps{}, std::uint64_t{3}, {}).ok)
    {
        fail("wrapper overloads L235-2065");
    }
    Chunk empty;
    err(empty, "no return", "no return L2059");
}

int main()
{
    check_wrappers();
    check_arith_happy();
    check_control_happy();
    check_collections_happy();
    check_struct_enum_happy();
    check_float_happy();
    check_fs_retry_lines();
    std::cout << "vm_cov6_tests: all passed\n";
    return 0;
}
