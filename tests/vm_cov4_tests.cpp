// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage round 4 for vm.cpp VM::run (460 uncovered): happy paths
// for arithmetic, locals, control flow, Vec/Set/Array/Struct/Enum,
// float ops and capability ops; sad/bad guards for the same.
#include <cstdint>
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
using vm::Chunk;
using vm::OpCode;
using vm::Value;

static vm::VmResult run(const Chunk& c)
{
    vm::VM m;
    return m.run(c);
}
static void ok_int(const Chunk& c, long long want, const char* what)
{
    const auto r = run(c);
    if (!r.ok || r.value.kind != vm::ValueKind::Int ||
        r.value.int_value != want)
    {
        fail(std::string("ok_int ") + what + ": " + r.error);
    }
}
static void ok_bool(const Chunk& c, bool want, const char* what)
{
    const auto r = run(c);
    if (!r.ok || r.value.kind != vm::ValueKind::Bool ||
        r.value.bool_value != want)
    {
        fail(std::string("ok_bool ") + what + ": " + r.error);
    }
}
static void ok_str(const Chunk& c, const char* want, const char* what)
{
    const auto r = run(c);
    if (!r.ok || r.value.string_value != want)
    {
        fail(std::string("ok_str ") + what + ": " + r.error);
    }
}
static void ok_f64(const Chunk& c, double want, const char* what)
{
    const auto r = run(c);
    if (!r.ok || r.value.float_value != want)
    {
        fail(std::string("ok_f64 ") + what + ": " + r.error);
    }
}
static void err(const Chunk& c, const char* want, const char* what)
{
    const auto r = run(c);
    if (r.ok || r.error != want)
    {
        fail(std::string("err ") + what + ": got '" + r.error + "'");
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

static void check_happy_arith()
{
    ok_int(bin(Value::int_v(7), Value::int_v(2), OpCode::Sub), 5, "sub");
    ok_int(bin(Value::int_v(6), Value::int_v(7), OpCode::Mul), 42, "mul");
    ok_int(bin(Value::int_v(84), Value::int_v(2), OpCode::Div), 42, "div");
    ok_int(bin(Value::int_v(85), Value::int_v(43), OpCode::Mod), 42, "mod");
    ok_int(un(Value::int_v(-42), OpCode::Neg), 42, "neg");
    ok_bool(un(Value::bool_v(false), OpCode::Not), true, "not");
    ok_int(bin(Value::int_v(12), Value::int_v(10), OpCode::BitAnd), 8, "and");
    ok_int(bin(Value::int_v(12), Value::int_v(10), OpCode::BitOr), 14, "or");
    ok_int(bin(Value::int_v(12), Value::int_v(10), OpCode::BitXor), 6, "xor");
    ok_int(un(Value::int_v(0), OpCode::BitNot), -1, "bitnot");
    ok_int(bin(Value::int_v(1), Value::int_v(5), OpCode::ShiftLeft), 32, "shl");
    ok_int(bin(Value::int_v(-32), Value::int_v(2), OpCode::ShiftRight), -8, "shr");
    ok_str(bin(Value::string_v("ab"), Value::string_v("c"), OpCode::Add),
           "abc", "string add");
    ok_bool(bin(Value::int_v(3), Value::int_v(3), OpCode::Equal), true, "eq");
    ok_bool(bin(Value::int_v(3), Value::int_v(4), OpCode::NotEqual), true, "ne");
    ok_bool(bin(Value::int_v(3), Value::int_v(4), OpCode::Less), true, "lt");
    ok_bool(bin(Value::int_v(4), Value::int_v(4), OpCode::LessEqual), true, "le");
    ok_bool(bin(Value::int_v(5), Value::int_v(4), OpCode::Greater), true, "gt");
    ok_bool(bin(Value::int_v(5), Value::int_v(5), OpCode::GreaterEqual), true, "ge");
}

static void check_happy_locals_flow()
{
    { // StoreLocal/LoadLocal + Pop
        Chunk c;
        c.emit_constant(Value::int_v(40));
        c.emit_local(OpCode::StoreLocal, 0);
        c.emit_constant(Value::int_v(99));
        c.emit(OpCode::Pop);
        c.emit_local(OpCode::LoadLocal, 0);
        c.emit_constant(Value::int_v(2));
        c.emit(OpCode::Add);
        c.emit(OpCode::Return);
        ok_int(c, 42, "locals+pop");
    }
    { // Jump skips the bad constant: [Jump][bad][Ret][good][Ret]
        Chunk c;
        c.emit(OpCode::Jump);
        c.emit_u16(7);
        c.emit_constant(Value::int_v(1));
        c.emit(OpCode::Return);
        c.emit_constant(Value::int_v(42));
        c.emit(OpCode::Return);
        ok_int(c, 42, "jump");
    }
    for (bool cond : {true, false})
    { // JumpIfFalse taken / not taken
        Chunk c;
        c.emit_constant(Value::bool_v(cond));
        c.emit(OpCode::JumpIfFalse);
        c.emit_u16(10);
        c.emit_constant(Value::int_v(42));
        c.emit(OpCode::Return);
        c.emit_constant(Value::int_v(7));
        c.emit(OpCode::Return);
        ok_int(c, cond ? 42 : 7, cond ? "jif-not-taken" : "jif-taken");
    }
    { // Call/Ret: [Call 4][Return][Constant 42][Ret]
        Chunk c;
        c.emit(OpCode::Call);
        c.emit_u16(4);
        c.emit(OpCode::Return);
        c.emit_constant(Value::int_v(42));
        c.emit(OpCode::Ret);
        ok_int(c, 42, "call/ret");
    }
    { // JumpLong + CallLong
        Chunk c;
        c.emit(OpCode::CallLong);
        c.emit_u32(8);
        c.emit(OpCode::Return);
        c.code.push_back(0); // pad so callee lands at 8? recompute below
        c.code.pop_back();
        // layout: CallLong(5) Return(5) Const(6..8) Ret(9) -> target 6
        Chunk d;
        d.emit(OpCode::CallLong);
        d.emit_u32(6);
        d.emit(OpCode::Return);
        d.emit_constant(Value::int_v(42));
        d.emit(OpCode::Ret);
        ok_int(d, 42, "call-long");
        Chunk j;
        j.emit(OpCode::JumpLong);
        j.emit_u32(8);
        j.emit_constant(Value::int_v(1));
        j.emit(OpCode::Return);
        // JumpLong(5) Const(5..7) Return(8) Const(9..) -> target 9
        Chunk j2;
        j2.emit(OpCode::JumpLong);
        j2.emit_u32(9);
        j2.emit_constant(Value::int_v(1));
        j2.emit(OpCode::Return);
        j2.emit_constant(Value::int_v(42));
        j2.emit(OpCode::Return);
        ok_int(j2, 42, "jump-long");
        (void)c;
        (void)j;
    }
    { // JumpIfFalseLong with false
        Chunk c;
        c.emit_constant(Value::bool_v(false));
        c.emit(OpCode::JumpIfFalseLong);
        c.emit_u32(11);
        c.emit_constant(Value::int_v(42));
        c.emit(OpCode::Return);
        c.emit_constant(Value::int_v(7));
        c.emit(OpCode::Return);
        // const(3) JIFL(3..7) const(8..10) ret(11) const(12) -> target 12
        Chunk d;
        d.emit_constant(Value::bool_v(false));
        d.emit(OpCode::JumpIfFalseLong);
        d.emit_u32(12);
        d.emit_constant(Value::int_v(42));
        d.emit(OpCode::Return);
        d.emit_constant(Value::int_v(7));
        d.emit(OpCode::Return);
        ok_int(d, 7, "jif-long");
        (void)c;
    }
}

static void check_happy_collections()
{
    { // Vec<Int>: new, push, len, get, set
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
        c.emit_constant(Value::int_v(0));
        c.emit(OpCode::VecGet);
        c.emit(OpCode::Return);
        ok_int(c, 42, "vec int");
        Chunk len;
        len.emit_constant(Value::int_v(3));
        len.emit(OpCode::VecNew);
        len.emit_local(OpCode::StoreLocal, 0);
        len.emit_local(OpCode::LoadLocal, 0);
        len.emit_constant(Value::int_v(7));
        len.emit(OpCode::VecPush);
        len.emit(OpCode::Pop);
        len.emit_local(OpCode::LoadLocal, 0);
        len.emit(OpCode::VecLen);
        len.emit(OpCode::Return);
        ok_int(len, 1, "vec len");
    }
    { // Vec<Bool>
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
        ok_bool(c, true, "vec bool");
    }
    { // Set insert + has
        Chunk c;
        c.emit(OpCode::SetNewInt);
        c.emit_local(OpCode::StoreLocal, 0);
        c.emit_local(OpCode::LoadLocal, 0);
        c.emit_constant(Value::int_v(5));
        c.emit(OpCode::SetInsertInt);
        c.emit(OpCode::Pop);
        c.emit_local(OpCode::LoadLocal, 0);
        c.emit_constant(Value::int_v(5));
        c.emit(OpCode::SetHasInt);
        c.emit(OpCode::Return);
        ok_bool(c, true, "set has");
    }
    { // Array new/get/set/len
        Chunk c;
        const auto elem = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("Int")));
        c.emit_constant(Value::int_v(9));
        c.emit_constant(Value::int_v(3));
        c.emit(OpCode::ArrayNew);
        c.emit_u16(elem);
        c.emit_local(OpCode::StoreLocal, 0);
        c.emit_local(OpCode::LoadLocal, 0);
        c.emit_constant(Value::int_v(1));
        c.emit_constant(Value::int_v(42));
        c.emit(OpCode::ArraySet);
        c.emit(OpCode::Pop);
        c.emit_local(OpCode::LoadLocal, 0);
        c.emit_constant(Value::int_v(1));
        c.emit(OpCode::ArrayGet);
        c.emit(OpCode::Return);
        ok_int(c, 42, "array get/set");
        Chunk len;
        const auto e2 = static_cast<std::uint16_t>(
            len.add_constant(Value::string_v("Int")));
        len.emit_constant(Value::int_v(0));
        len.emit_constant(Value::int_v(4));
        len.emit(OpCode::ArrayNew);
        len.emit_u16(e2);
        len.emit(OpCode::ArrayLen);
        len.emit(OpCode::Return);
        ok_int(len, 4, "array len");
    }
}

static void check_happy_struct_enum_float()
{
    { // MakeStruct + GetField + SetField
        Chunk c;
        const auto sn = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("P")));
        const auto fx = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("x")));
        c.emit_constant(Value::int_v(1));
        c.emit(OpCode::MakeStruct);
        c.emit_u16(sn);
        c.emit_u16(1);
        c.emit_u16(fx);
        c.emit_local(OpCode::StoreLocal, 0);
        c.emit_local(OpCode::LoadLocal, 0);
        c.emit_constant(Value::int_v(42));
        c.emit(OpCode::SetField);
        c.emit_u16(fx);
        c.emit(OpCode::GetField);
        c.emit_u16(fx);
        c.emit(OpCode::Return);
        ok_int(c, 42, "struct field");
    }
    { // MakeEnum (payload) + EnumIs + EnumUnwrap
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
        ok_int(c, 42, "enum unwrap");
        Chunk is;
        const auto e2 = static_cast<std::uint16_t>(
            is.add_constant(Value::string_v("E")));
        const auto v2 = static_cast<std::uint16_t>(
            is.add_constant(Value::string_v("A")));
        is.emit(OpCode::MakeEnum);
        is.emit_u16(e2);
        is.emit_u16(v2);
        is.code.push_back(0);
        is.spans.emplace_back();
        is.emit(OpCode::EnumIs);
        is.emit_u16(e2);
        is.emit_u16(v2);
        is.emit(OpCode::Return);
        ok_bool(is, true, "enum is");
    }
    ok_f64(bin(Value::f64_v(1.5), Value::f64_v(2.5), OpCode::AddFloat),
           4.0, "addfloat");
    ok_f64(bin(Value::f64_v(5.0), Value::f64_v(2.0), OpCode::SubFloat),
           3.0, "subfloat");
    ok_f64(bin(Value::f32_v(2.0F), Value::f32_v(3.0F), OpCode::MulFloat),
           6.0, "mulfloat f32");
    ok_bool(bin(Value::f64_v(1.0), Value::f64_v(2.0), OpCode::LessFloat),
            true, "lessfloat");
    ok_f64(un(Value::int_v(3), OpCode::ToF64), 3.0, "to f64");
    ok_f64(un(Value::f64_v(2.5), OpCode::NegFloat), -2.5, "negfloat");
    { // Print with capability returns Unit; Rng in range
        Chunk p;
        p.emit_constant(Value::int_v(1));
        p.emit(OpCode::Print);
        p.emit(OpCode::Return);
        // Return pops the Unit pushed by Print
        vm::VM m;
        const auto r = m.run(p, 100, vm::VM::Capabilities{"io.stdout"});
        if (!r.ok)
        {
            fail(std::string("print cap: ") + r.error);
        }
        Chunk rng;
        rng.emit_constant(Value::int_v(10));
        rng.emit_constant(Value::unit_v());
        rng.emit(OpCode::RngNextInt);
        rng.emit(OpCode::Return);
        vm::VM m2;
        const auto rr = m2.run(rng, 100,
                               vm::VM::Capabilities{"rng.seeded"});
        if (!rr.ok || rr.value.int_value < 0 || rr.value.int_value >= 10)
        {
            fail(std::string("rng: ") + rr.error);
        }
    }
}

static void check_sad()
{
    err(bin(Value::int_v(1), Value::int_v(0), OpCode::Div),
        "divide by zero", "div zero");
    err(bin(Value::int_v(1), Value::int_v(0), OpCode::Mod),
        "modulo by zero", "mod zero");
    err(bin(Value::int_v(1), Value::bool_v(true), OpCode::Sub),
        "sub expects Int", "sub bool");
    err(un(Value::bool_v(true), OpCode::Neg), "neg expects Int", "neg bool");
    err(un(Value::int_v(1), OpCode::Not), "not expects Bool", "not int");
    { // fuel exhaustion on a long chunk
        Chunk c;
        c.emit_constant(Value::int_v(1));
        c.emit(OpCode::Return);
        vm::VM m;
        const auto r = m.run(c, 1);
        if (r.ok || r.error != "out of fuel")
        {
            fail("expected out of fuel");
        }
    }
    { // no return at end
        Chunk c;
        c.emit_constant(Value::int_v(1));
        err(c, "no return", "no return");
    }
    err(bin(Value::int_v(1), Value::int_v(64), OpCode::ShiftLeft),
        "shift amount out of range", "shl 64");
}

static void check_bad()
{
    { // truncated constant operand
        Chunk c;
        c.emit(OpCode::Constant);
        err(c, "truncated constant", "trunc const");
    }
    { // constant index out of range
        Chunk c;
        c.emit(OpCode::Constant);
        c.emit_u16(9);
        c.emit(OpCode::Return);
        err(c, "constant index out of range", "const oor");
    }
    { // Ret with empty call stack; Pop on empty; jump OOR
        Chunk r;
        r.emit(OpCode::Ret);
        err(r, "return with empty call stack", "ret empty");
        Chunk p;
        p.emit(OpCode::Pop);
        err(p, "stack underflow", "pop empty");
        Chunk j;
        j.emit(OpCode::Jump);
        j.emit_u16(99);
        err(j, "jump target out of range", "jump oor");
        Chunk t;
        t.emit(OpCode::Jump);
        err(t, "truncated jump target", "trunc jump");
    }
    { // missing capabilities
        Chunk p;
        p.emit_constant(Value::int_v(1));
        p.emit(OpCode::Print);
        p.emit(OpCode::Return);
        err(p, "missing capability io.stdout", "print no cap");
        Chunk rng;
        rng.emit_constant(Value::int_v(10));
        rng.emit_constant(Value::unit_v());
        rng.emit(OpCode::RngNextInt);
        rng.emit(OpCode::Return);
        err(rng, "missing capability rng.seeded", "rng no cap");
    }
    { // local index out of range
        Chunk c;
        c.emit_local(OpCode::LoadLocal, 3);
        c.emit(OpCode::Return);
        err(c, "local index out of range", "local oor");
    }
    ok_bool(bin(Value::f64_v(1.0), Value::f64_v(1.0), OpCode::EqualFloat),
            true, "eqfloat sanity");
}

int main()
{
    check_happy_arith();
    check_happy_locals_flow();
    check_happy_collections();
    check_happy_struct_enum_float();
    check_sad();
    check_bad();
    std::cout << "vm_cov4_tests: all passed\n";
    return 0;
}
