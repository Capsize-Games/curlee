// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage round 7 (branch file 2): src/vm/vm.cpp both-arm cases.
// Reachable arms not in the full-suite union (/tmp/r7/branches.md):
// div/mod overflow (L417), Vec* wrong-kind/nullptr operands
// (L1186/1190/1237/1310/1314/1361), ArrayLen/ArraySet operand arms
// (L1480/1484/1535), ArrayNew/FromPacked bad operands (L1418/1440),
// Fs parent/content arms (L984/991/994/1000), Tty text arm (L1062),
// MakeStruct/GetField/SetField/MakeEnum/EnumUnwrap bad-operand arms
// (L1689/1749/1790/1820/1928), float-compare chain (L2026), gfx env
// arms (L277/680), long-jump/call bad targets (L748/760/778).
// Artifact lines (switch case labels, unwind-only second branches
// on pop/push/return/break) are excluded in vm.cpp, not tested here.
#include <cstdint>
#include <cstdlib>
#include <curlee/vm/bytecode.h>
#include <curlee/vm/vm.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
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
static vm::VmResult run_caps(const Chunk& c, Caps caps = {})
{
    vm::VM m;
    return m.run(c, 100000, caps);
}
static void err(const Chunk& c, const char* want, const char* what,
                Caps caps = {})
{
    const auto r = run_caps(c, caps);
    if (r.ok || r.error != want)
    {
        fail(std::string("err ") + what + ": '" + r.error + "'");
    }
}
static void ok_int(const Chunk& c, long long want, const char* what,
                   Caps caps = {})
{
    const auto r = run_caps(c, caps);
    if (!r.ok || r.value.int_value != want)
    {
        fail(std::string("ok_int ") + what + ": " + r.error);
    }
}
static void ok_bool(const Chunk& c, bool want, const char* what,
                    Caps caps = {})
{
    const auto r = run_caps(c, caps);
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
static Chunk stack_op(std::vector<Value> vals, OpCode op, Caps caps = {})
{
    Chunk c;
    for (auto& v : vals)
    {
        c.emit_constant(v);
    }
    c.emit(op);
    c.emit(OpCode::Return);
    (void)caps;
    return c;
}
static Value null_vec()
{
    Value v;
    v.kind = vm::ValueKind::Vec;
    return v;
}
static Value null_array()
{
    Value v;
    v.kind = vm::ValueKind::Array;
    return v;
}
static Value null_set()
{
    Value v;
    v.kind = vm::ValueKind::Set;
    return v;
}
static Chunk operand_op(std::vector<Value> vals, OpCode op,
                        std::uint16_t a, std::uint16_t b)
{
    Chunk c;
    for (auto& v : vals)
    {
        c.emit_constant(v);
    }
    c.emit(op);
    c.emit_u16(a);
    c.emit_u16(b);
    c.emit(OpCode::Return);
    return c;
}

static void check_div_and_vec()
{
    const auto mn = std::numeric_limits<std::int64_t>::min();
    err(bin(Value::int_v(mn), Value::int_v(-1), OpCode::Div),
        "integer division overflow", "div overflow L417");
    err(bin(Value::int_v(mn), Value::int_v(-1), OpCode::Mod),
        "integer modulo overflow", "mod overflow L417");
    err(bin(Value::int_v(1), Value::int_v(0), OpCode::Div),
        "divide by zero", "div zero L417");
    auto bv = Value::vec_v(2, vm::VecElementKind::Bool);
    auto iv = Value::vec_v(2);
    err(stack_op({bv, Value::int_v(1)}, OpCode::VecPush),
        "vec value must be Vec<Int>", "vecpush boolvec L1186");
    err(stack_op({iv, Value::bool_v(true)}, OpCode::VecPush),
        "vec element must be Int", "vecpush boolval L1190");
    err(stack_op({null_vec(), Value::int_v(1)}, OpCode::VecPush),
        "vec value must be Vec", "vecpush nullptr L1186");
    err(stack_op({Value::int_v(1), Value::int_v(1)}, OpCode::VecPush),
        "vec value must be Vec", "vecpush nonvec");
    err(stack_op({bv}, OpCode::VecLen),
        "vec value must be Vec<Int>", "veclen boolvec");
    err(stack_op({iv, Value::bool_v(true)}, OpCode::VecPushBool),
        "vec value must be Vec<Bool>", "vecpushbool intvec L1310");
    err(stack_op({bv, Value::int_v(1)}, OpCode::VecPushBool),
        "vec element must be Bool", "vecpushbool intval L1314");
    err(stack_op({bv, Value::int_v(0), Value::bool_v(true)},
                 OpCode::VecSet),
        "vec value must be Vec<Int>", "vecset boolvec L1241");
    err(stack_op({null_vec(), Value::int_v(0), Value::int_v(1)},
                 OpCode::VecSet),
        "vec value must be Vec", "vecset nullptr L1237");
    err(stack_op({iv, Value::int_v(0), Value::bool_v(true)},
                 OpCode::VecSetBool),
        "vec value must be Vec<Bool>", "vecsetbool intvec L1361");
    err(stack_op({bv, Value::int_v(0), Value::int_v(1)},
                 OpCode::VecSetBool),
        "vec element must be Bool", "vecsetbool intval");
    err(stack_op({bv, Value::int_v(0)}, OpCode::VecGet),
        "vec value must be Vec<Int>", "vecget boolvec");
    err(stack_op({iv, Value::int_v(0)}, OpCode::VecGetBool),
        "vec value must be Vec<Bool>", "vecgetbool intvec");
    err(stack_op({}, OpCode::VecLen), "stack underflow", "veclen empty");
    err(un(Value::bool_v(true), OpCode::VecNew), "vec max length must be Int",
        "vecnew bool L1145");
    err(un(Value::int_v(-1), OpCode::VecNew), "vec max length must be >= 0",
        "vecnew neg");
}

static void check_arrays()
{
    err(stack_op({}, OpCode::ArrayLen), "stack underflow", "arrlen empty L1480");
    err(un(Value::int_v(1), OpCode::ArrayLen), "array value must be Array",
        "arrlen int L1484");
    err(un(null_array(), OpCode::ArrayLen), "array value must be Array",
        "arrlen nullptr L1484");
    ok_int(un(Value::array_v("Int", {Value::int_v(1), Value::int_v(2)}),
              OpCode::ArrayLen),
           2, "arrlen ok");
    auto arr = Value::array_v("U8", {Value::int_v(1)});
    err(stack_op({arr, Value::int_v(0), Value::bool_v(true)},
                 OpCode::ArraySet),
        "array element must be Int or Struct", "arrset bool L1535");
    err(stack_op({arr, Value::int_v(0), Value::int_v(300)},
                 OpCode::ArraySet),
        "narrowing store out of range", "arrset u8 range L1548");
    err(stack_op({null_array(), Value::int_v(0), Value::int_v(1)},
                 OpCode::ArraySet),
        "array value must be Array", "arrset nullptr");
    err(stack_op({Value::int_v(1), Value::int_v(0), Value::int_v(1)},
                 OpCode::ArraySet),
        "array value must be Array", "arrset nonarray");
    { // ArraySet Struct value (other operand of L1535) + U8 in-range.
        Chunk c;
        c.emit_constant(Value::array_v("Int", {Value::int_v(0)}));
        c.emit_constant(Value::int_v(0));
        c.emit_constant(Value::struct_v("S", {{"x", Value::int_v(1)}}));
        c.emit(OpCode::ArraySet);
        c.emit(OpCode::Return);
        const auto r = run_caps(c);
        if (!r.ok)
        {
            fail("arrset struct L1535");
        }
    }
    err(operand_op({Value::bool_v(true), Value::int_v(1)}, OpCode::ArrayNew, 99, 0),
        "array element type index out of range", "arrnew bad elem");
    { // elem constant is Int, not String (second operand of elem check)
        Chunk c;
        const auto e = static_cast<std::uint16_t>(
            c.add_constant(Value::int_v(1)));
        c.emit_constant(Value::int_v(1));
        c.emit_constant(Value::int_v(1));
        c.emit(OpCode::ArrayNew);
        c.emit_u16(e);
        err(c, "array element type index out of range", "arrnew int elem");
    }
    { // count Bool with valid String elem -> length kind arm
        Chunk c;
        const auto e = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("Int")));
        c.emit_constant(Value::int_v(1));
        c.emit_constant(Value::bool_v(true));
        c.emit(OpCode::ArrayNew);
        c.emit_u16(e);
        err(c, "array length must be Int", "arrnew boolcount");
    }
    { // repeat Bool -> "array element must be Int or Struct" (L1418)
        Chunk c;
        const auto e = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("Int")));
        c.emit_constant(Value::bool_v(true));
        c.emit_constant(Value::int_v(2));
        c.emit(OpCode::ArrayNew);
        c.emit_u16(e);
        err(c, "array element must be Int or Struct", "arrnew bool repeat L1418");
    }
    auto packed_op = [](Value type_c, Value data_c, const char* want,
                        const char* what) {
        Chunk c;
        const auto t = static_cast<std::uint16_t>(c.add_constant(type_c));
        const auto d = static_cast<std::uint16_t>(c.add_constant(data_c));
        c.emit(OpCode::ArrayFromPacked);
        c.emit_u16(t);
        c.emit_u16(d);
        c.emit(OpCode::Return);
        err(c, want, what);
    };
    packed_op(Value::int_v(1), Value::string_v("12345678"),
              "packed array element type index out of range", "packed type int L1440");
    packed_op(Value::string_v("Int"), Value::int_v(1),
              "packed array data index out of range", "packed data int");
    packed_op(Value::string_v("Int"), Value::string_v("abc"),
              "packed array data has invalid length", "packed odd len");
    { // empty packed: loop zero trips (L1458 exit arm)
        Chunk c;
        const auto t = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("Int")));
        const auto d = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("")));
        c.emit(OpCode::ArrayFromPacked);
        c.emit_u16(t);
        c.emit_u16(d);
        c.emit(OpCode::ArrayLen);
        c.emit(OpCode::Return);
        ok_int(c, 0, "packed empty");
    }
    err(stack_op({null_set(), Value::int_v(1)}, OpCode::SetHasInt),
        "set value must be Set", "sethas nullptr");
    err(stack_op({Value::set_v(), Value::bool_v(true)}, OpCode::SetHasInt),
        "set value must be Int", "sethas bool L1572");
    err(stack_op({Value::set_v(), Value::bool_v(true)}, OpCode::SetInsertInt),
        "set value must be Int", "setinsert bool");
}

static void check_struct_enum_float()
{
    // MakeStruct bad struct operand: OOR and Int constant (L1689 arms)
    err(operand_op({}, OpCode::MakeStruct, 99, 0),
        "invalid struct constructor name", "makestruct oor L1689");
    {
        Chunk c;
        const auto bad = static_cast<std::uint16_t>(
            c.add_constant(Value::int_v(1)));
        c.emit(OpCode::MakeStruct);
        c.emit_u16(bad);
        err(c, "invalid struct constructor name", "makestruct int L1689");
    }
    { // truncated field count / field name / underflow value
        Chunk c;
        const auto sn = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("S")));
        c.emit(OpCode::MakeStruct);
        c.emit_u16(sn);
        err(c, "truncated struct constructor field count", "makestruct trunc count");
        Chunk d;
        const auto sn2 = static_cast<std::uint16_t>(
            d.add_constant(Value::string_v("S")));
        d.emit(OpCode::MakeStruct);
        d.emit_u16(sn2);
        d.emit_u16(1);
        err(d, "truncated struct constructor field names", "makestruct trunc field");
        Chunk e;
        const auto sn3 = static_cast<std::uint16_t>(
            e.add_constant(Value::string_v("S")));
        const auto fx = static_cast<std::uint16_t>(
            e.add_constant(Value::string_v("x")));
        e.emit(OpCode::MakeStruct);
        e.emit_u16(sn3);
        e.emit_u16(1);
        e.emit_u16(fx);
        err(e, "stack underflow", "makestruct underflow L1729");
    }
    // GetField bad operand arms
    err(operand_op({Value::struct_v("S", {{"x", Value::int_v(1)}})},
                   OpCode::GetField, 99, 0),
        "invalid struct field name", "getfield oor L1749");
    {
        Chunk c;
        const auto bad = static_cast<std::uint16_t>(
            c.add_constant(Value::int_v(1)));
        c.emit_constant(Value::struct_v("S", {{"x", Value::int_v(1)}}));
        c.emit(OpCode::GetField);
        c.emit_u16(bad);
        err(c, "invalid struct field name", "getfield int L1749");
    }
    err(operand_op({Value::int_v(1)}, OpCode::GetField, 0, 0),
        "invalid struct field name", "getfield int operand first");
    {
        Chunk c;
        const auto fx = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("x")));
        c.emit_constant(Value::int_v(1));
        c.emit(OpCode::GetField);
        c.emit_u16(fx);
        err(c, "member access expects Struct", "getfield nonstruct");
        Chunk d;
        const auto fy = static_cast<std::uint16_t>(
            d.add_constant(Value::string_v("y")));
        // note: fx index reused value in new chunk differs; add own
        (void)fy;
        d.emit_constant(Value::struct_v("S", {{"x", Value::int_v(1)}}));
        const auto fy2 = static_cast<std::uint16_t>(
            d.add_constant(Value::string_v("y")));
        d.emit(OpCode::GetField);
        d.emit_u16(fy2);
        err(d, "unknown struct field", "getfield unknown");
    }
    { // nullptr field value
        Value s = Value::struct_v("S", {{"x", Value::int_v(1)}});
        s.struct_fields[0].second = nullptr;
        Chunk c;
        const auto fx = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("x")));
        c.emit_constant(s);
        c.emit(OpCode::GetField);
        c.emit_u16(fx);
        err(c, "invalid struct field value", "getfield nullptr value");
    }
    // SetField: truncated operand, non-struct base, unknown field
    {
        Chunk c;
        c.emit(OpCode::SetField);
        err(c, "invalid struct field name", "setfield trunc L1790");
        Chunk d;
        const auto fx = static_cast<std::uint16_t>(
            d.add_constant(Value::string_v("x")));
        d.emit_constant(Value::int_v(1));
        d.emit_constant(Value::int_v(2));
        d.emit(OpCode::SetField);
        d.emit_u16(fx);
        err(d, "member access expects Struct", "setfield nonstruct");
        Chunk e;
        const auto fy = static_cast<std::uint16_t>(
            e.add_constant(Value::string_v("y")));
        e.emit_constant(Value::struct_v("S", {{"x", Value::int_v(1)}}));
        e.emit_constant(Value::int_v(2));
        e.emit(OpCode::SetField);
        e.emit_u16(fy);
        err(e, "unknown struct field", "setfield unknown");
    }
    // MakeEnum bad operands
    err(operand_op({}, OpCode::MakeEnum, 99, 0),
        "invalid enum constructor enum name", "makeenum oor L1820");
    {
        Chunk c;
        const auto bad = static_cast<std::uint16_t>(
            c.add_constant(Value::int_v(1)));
        const auto vn = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("A")));
        c.emit(OpCode::MakeEnum);
        c.emit_u16(bad);
        c.emit_u16(vn);
        err(c, "invalid enum constructor enum name", "makeenum int L1820");
        Chunk d;
        const auto en = static_cast<std::uint16_t>(
            d.add_constant(Value::string_v("E")));
        const auto badv = static_cast<std::uint16_t>(
            d.add_constant(Value::int_v(1)));
        d.emit(OpCode::MakeEnum);
        d.emit_u16(en);
        d.emit_u16(badv);
        err(d, "invalid enum constructor variant name", "makeenum variant int L1834");
        Chunk e; // truncated has_payload byte
        const auto en2 = static_cast<std::uint16_t>(
            e.add_constant(Value::string_v("E")));
        const auto vn2 = static_cast<std::uint16_t>(
            e.add_constant(Value::string_v("A")));
        e.emit(OpCode::MakeEnum);
        e.emit_u16(en2);
        e.emit_u16(vn2);
        err(e, "truncated enum constructor", "makeenum trunc payload");
        Chunk f; // has_payload=1 but empty stack
        const auto en3 = static_cast<std::uint16_t>(
            f.add_constant(Value::string_v("E")));
        const auto vn3 = static_cast<std::uint16_t>(
            f.add_constant(Value::string_v("A")));
        f.emit(OpCode::MakeEnum);
        f.emit_u16(en3);
        f.emit_u16(vn3);
        f.code.push_back(1);
        f.spans.emplace_back();
        err(f, "stack underflow", "makeenum payload underflow L1846");
    }
    // EnumIs non-enum (L1895 false) and EnumUnwrap arms
    {
        Chunk c;
        const auto en = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("E")));
        const auto vn = static_cast<std::uint16_t>(
            c.add_constant(Value::string_v("A")));
        c.emit_constant(Value::int_v(1));
        c.emit(OpCode::EnumIs);
        c.emit_u16(en);
        c.emit_u16(vn);
        c.emit(OpCode::Return);
        ok_bool(c, false, "enumis nonenum named");
        Chunk d;
        const auto en2 = static_cast<std::uint16_t>(
            d.add_constant(Value::string_v("E")));
        const auto bad = static_cast<std::uint16_t>(
            d.add_constant(Value::int_v(1)));
        d.emit_constant(Value::enum_v("E", "A"));
        d.emit(OpCode::EnumUnwrap);
        d.emit_u16(en2);
        d.emit_u16(bad);
        err(d, "invalid enum-unwrap variant name", "unwrap variant int L1922");
        Chunk e;
        const auto en3 = static_cast<std::uint16_t>(
            e.add_constant(Value::string_v("E")));
        const auto vn3 = static_cast<std::uint16_t>(
            e.add_constant(Value::string_v("A")));
        e.emit_constant(Value::enum_v("E", "A"));
        e.emit(OpCode::EnumUnwrap);
        e.emit_u16(en3);
        e.emit_u16(vn3);
        err(e, "enum unwrap missing payload", "unwrap no payload L1950");
        Chunk f;
        const auto en4 = static_cast<std::uint16_t>(
            f.add_constant(Value::string_v("E")));
        const auto vn4 = static_cast<std::uint16_t>(
            f.add_constant(Value::string_v("A")));
        f.emit_constant(Value::int_v(1));
        f.emit(OpCode::EnumUnwrap);
        f.emit_u16(en4);
        f.emit_u16(vn4);
        err(f, "enum unwrap variant mismatch", "unwrap nonenum");
    }
    // Float: mismatched widths, non-float, compare chain all outcomes
    err(bin(Value::f32_v(1.0F), Value::f64_v(1.0), OpCode::AddFloat),
        "float arithmetic expects two same-width operands", "float width mix");
    err(bin(Value::int_v(1), Value::int_v(2), OpCode::AddFloat),
        "float arithmetic expects two same-width operands", "float int ops");
    err(un(Value::int_v(1), OpCode::NegFloat),
        "neg expects an F32 or F64 value", "negfloat int");
    {
        const auto r = run_caps(un(Value::f32_v(1.5F), OpCode::NegFloat));
        if (!r.ok || r.value.kind != vm::ValueKind::F32 || r.value.float_value != -1.5)
        {
            fail("negfloat f32 L1994");
        }
        const auto t = run_caps(un(Value::f64_v(2.5), OpCode::ToF32));
        const auto t2 = run_caps(un(Value::f32_v(2.5F), OpCode::ToF64));
        if (!t.ok || t.value.kind != vm::ValueKind::F32 || !t2.ok ||
            t2.value.kind != vm::ValueKind::F64)
        {
            fail("float convert widths");
        }
    }
    err(un(Value::bool_v(true), OpCode::ToF32),
        "float conversion expects an Int, F32 or F64 value", "tofloat bool");
    const OpCode cmps[] = {OpCode::EqualFloat, OpCode::NotEqualFloat,
                           OpCode::LessFloat, OpCode::LessEqualFloat,
                           OpCode::GreaterFloat, OpCode::GreaterEqualFloat};
    for (OpCode op : cmps)
    {
        ok_bool(bin(Value::f64_v(1.0), Value::f64_v(2.0), op),
                op == OpCode::NotEqualFloat || op == OpCode::LessFloat ||
                    op == OpCode::LessEqualFloat,
                "float cmp lt L2026");
        ok_bool(bin(Value::f64_v(2.0), Value::f64_v(1.0), op),
                op == OpCode::NotEqualFloat || op == OpCode::GreaterFloat ||
                    op == OpCode::GreaterEqualFloat,
                "float cmp gt L2026");
        ok_bool(bin(Value::f64_v(2.0), Value::f64_v(2.0), op),
                op == OpCode::EqualFloat || op == OpCode::LessEqualFloat ||
                    op == OpCode::GreaterEqualFloat,
                "float cmp eq L2026");
    }
}

static void check_io_gfx_control()
{
    namespace fs = std::filesystem;
    const auto tmp = fs::temp_directory_path() / "vm_r7_branch2";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    const auto old = fs::current_path();
    fs::current_path(tmp);
    { std::ofstream("empty.txt"); }
    { std::ofstream("hi.txt") << "hi"; }
    fs::create_directory("adir");
    fs::create_directory("rodir");
    fs::permissions("rodir", fs::perms::owner_read | fs::perms::owner_exec);
    auto fsr = [](const std::string& path) {
        Chunk c;
        c.emit_constant(Value::string_v(path));
        c.emit_constant(Value::unit_v());
        c.emit(OpCode::FsReadText);
        c.emit(OpCode::Return);
        return c;
    };
    auto fsw = [](const std::string& path, const std::string& content) {
        Chunk c;
        c.emit_constant(Value::string_v(path));
        c.emit_constant(Value::string_v(content));
        c.emit_constant(Value::unit_v());
        c.emit(OpCode::FsWriteText);
        c.emit(OpCode::Return);
        return c;
    };
    err(fsr("adir"), "fs read failed", "fsread dir", Caps{"fs.read"});
    err(fsr("missing.txt"), "fs file not found", "fsread missing L902",
        Caps{"fs.read"});
    {
        const auto r = run_caps(fsr("empty.txt"), Caps{"fs.read"});
        if (!r.ok || !r.value.string_value.empty())
        {
            fail("fsread empty size0 L931");
        }
        const auto r2 = run_caps(fsr("hi.txt"), Caps{"fs.read"});
        if (!r2.ok || r2.value.string_value != "hi")
        {
            fail("fsread nonempty L931");
        }
    }
    err(fsw("rodir/f.txt", "x"), "fs access denied", "fswrite ro parent L991",
        Caps{"fs.write"});
    err(fsw("nope/f.txt", "x"), "fs access denied", "fswrite missing parent L1000",
        Caps{"fs.write"});
    err(fsw("big.txt", std::string(1024 * 1024 + 1, 'x')),
        "fs content too large", "fswrite too large L984", Caps{"fs.write"});
    {
        const auto r = run_caps(fsw("out.txt", "ok"), Caps{"fs.write"});
        if (!r.ok)
        {
            fail("fswrite no-parent success L991");
        }
    }
    // tty arms run with io.tty cap below
    {
        Chunk c;
        c.emit_constant(Value::int_v(0));
        c.emit_constant(Value::int_v(0));
        c.emit_constant(Value::int_v(3));
        c.emit_constant(Value::unit_v());
        c.emit(OpCode::TtyWriteAt);
        err(c, "tty text must be String", "tty text int cap", Caps{"io.tty"});
        Chunk d;
        d.emit_constant(Value::int_v(-1));
        d.emit_constant(Value::int_v(0));
        d.emit_constant(Value::string_v("x"));
        d.emit_constant(Value::unit_v());
        d.emit(OpCode::TtyWriteAt);
        err(d, "tty coordinates must be >= 0", "tty neg L1068", Caps{"io.tty"});
        Chunk e;
        e.emit_constant(Value::int_v(1000));
        e.emit_constant(Value::int_v(0));
        e.emit_constant(Value::string_v("x"));
        e.emit_constant(Value::unit_v());
        e.emit(OpCode::TtyWriteAt);
        err(e, "tty coordinates out of bounds (max 999)", "tty big", Caps{"io.tty"});
    }
    err(un(Value::bool_v(true), OpCode::RngNextInt), "stack underflow",
        "rng underflow alt", Caps{"rng.seeded"});
    {
        Chunk c;
        c.emit_constant(Value::bool_v(true));
        c.emit_constant(Value::unit_v());
        c.emit(OpCode::RngNextInt);
        err(c, "rng max must be Int", "rng bool bound", Caps{"rng.seeded"});
        Chunk d;
        d.emit_constant(Value::int_v(0));
        d.emit_constant(Value::unit_v());
        d.emit(OpCode::RngNextInt);
        err(d, "rng max must be > 0", "rng zero bound", Caps{"rng.seeded"});
        Chunk e;
        e.emit(OpCode::RngNextInt);
        err(e, "missing capability rng.seeded", "rng nocap L1106");
    }
    // Gfx env arms L277/L680 + missing cap
    {
        Chunk good;
        good.emit_constant(Value::int_v(42));
        good.emit(OpCode::Return);
        vm::VM m;
        const auto miss = m.run(good, 100, Caps{}, vm::VmRunOptions{true});
        if (miss.ok || miss.error != "missing capability gfx.window")
        {
            fail("gfx missing cap");
        }
        (void)setenv("CURLEE_GFX_WINDOW_INIT_FAIL", "1", 1);
        vm::VM m2;
        const auto init = m2.run(good, 100, Caps{"gfx.window"},
                                 vm::VmRunOptions{true});
        if (init.ok || init.error != "graphics backend init failed")
        {
            fail("gfx init fail L277");
        }
        (void)unsetenv("CURLEE_GFX_WINDOW_INIT_FAIL");
        (void)setenv("CURLEE_GFX_WINDOW_PRESENT_FAIL", "1", 1);
        vm::VM m3;
        const auto pres = m3.run(good, 100, Caps{"gfx.window"},
                                 vm::VmRunOptions{true});
        if (pres.ok || pres.error != "graphics backend present failed")
        {
            fail("gfx present fail L680");
        }
        (void)unsetenv("CURLEE_GFX_WINDOW_PRESENT_FAIL");
        vm::VM m4;
        if (!m4.run(good, 100, Caps{"gfx.window"}, vm::VmRunOptions{true}).ok)
        {
            fail("gfx success");
        }
    }
    // Long/call bad arms
    {
        Chunk c;
        c.emit(OpCode::Call);
        c.emit_u16(99);
        err(c, "call target out of range", "call oor L748");
        Chunk d;
        d.emit(OpCode::JumpLong);
        err(d, "truncated long jump target", "jumplong trunc L760");
        Chunk e;
        e.emit_constant(Value::int_v(1));
        e.emit(OpCode::JumpIfFalseLong);
        e.emit_u32(99);
        err(e, "jump-if-false expects Bool", "jiflong int L778");
        Chunk f;
        f.emit_constant(Value::bool_v(true));
        f.emit(OpCode::JumpIfFalseLong);
        f.emit_u32(99);
        f.emit_constant(Value::int_v(42));
        f.emit(OpCode::Return);
        ok_int(f, 42, "jiflong not taken oor ignored");
    }
    { // raw chunk without spans: span ternary nullopt arm L297
        Chunk c;
        c.code.push_back(static_cast<std::uint8_t>(OpCode::Constant));
        err(c, "truncated constant", "raw no spans L297");
    }
    fs::current_path(old);
    fs::permissions(tmp / "rodir", fs::perms::owner_all);
    fs::remove_all(tmp);
}

int main()
{
    check_div_and_vec();
    check_arrays();
    check_struct_enum_float();
    check_io_gfx_control();
    std::cout << "coverage_r7_branch_2_tests: all passed\n";
    return 0;
}
