// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Round 11 (parser/lexer/vm/types scope): reachable branches left in
// type.h/value.h/bytecode.h/type_check_helpers.h/vm_helpers.h/vm.cpp.
// Parser/lexer files are already 100% in /tmp/r11/remaining.md.
#include <cstdint>
#include <cstdlib>
#include <curlee/types/type.h>
#include <curlee/vm/bytecode.h>
#include <curlee/vm/value.h>
#include <curlee/vm/vm.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include "../src/types/type_check_helpers.h"
#include "../src/vm/vm_helpers.h"

static void expect(bool ok, const char* what)
{
    if (!ok) { std::cerr << "FAIL: " << what << "\n"; std::exit(1); }
}
namespace ty = curlee::types;
namespace vm = curlee::vm;
using vm::Chunk;
using vm::OpCode;
using vm::Value;

static void check_headers()
{
    using ty::TypeKind;
    expect(ty::to_string(static_cast<TypeKind>(99)) == "<unknown>", "kind unk");
    ty::Type a{TypeKind::Array};
    a.element_kind = TypeKind::Int; a.array_len = 3;
    ty::Type b = a; b.is_ref = true;
    expect(!(a == b), "array ref ne");
    b = a; b.element_name = "X";
    expect(!(a == b), "array elemname ne");
    ty::Type s{TypeKind::Array};
    s.element_name = "U8"; s.is_slice = true;
    expect(ty::to_display_string(s) == "&[U8]", "slice disp");
    ty::Type n{TypeKind::Array};
    expect(ty::to_display_string(n) == "[Int; <unknown>]", "unk len disp");
    expect(!ty::core_type_from_name("Vec").has_value(), "core miss");
    expect(ty::phys_element_kind_from_name("U8") == TypeKind::U8, "phys U8");
    expect(!vm::checked_array_length(
                std::numeric_limits<std::size_t>::max()).has_value(),
           "checked len over");
    Value bare; bare.kind = vm::ValueKind::Struct;
    Value named = Value::struct_v("P", {});
    expect(!(bare == named), "struct name ne via empty");
    Value nv; nv.kind = vm::ValueKind::Vec;
    expect(nv == nv, "vec both null eq");
    expect(vm::to_string(nv) == "Vec<?>(null)", "vec null str");
    Value ns; ns.kind = vm::ValueKind::Set;
    expect(vm::to_string(ns) == "Set<Int>(null)", "set null str");
    Value na; na.kind = vm::ValueKind::Array;
    expect(vm::to_string(na) == "Array<?>(null)", "array null str");
    Chunk c;
    c.emit_local(OpCode::StoreLocal, 4);
    expect(c.max_locals == 5, "emit_local max");
    c.emit_local(OpCode::LoadLocal, 9);
    expect(c.max_locals == 5, "load no max");
    c.emit_u32(0x01020304u);
    expect(c.code.size() >= 4, "emit_u32");
    namespace d = ty::type_check_detail;
    expect(d::parse_int_literal_value("0x") == std::nullopt, "bare hex");
    expect(d::parse_int_literal_value("0XAB") == std::uint64_t{171}, "hex up");
    expect(!d::is_constant_int_literal("0y"), "hex marker bad");
    expect(d::is_constant_int_literal("0x1F"), "hex ok");
    expect(!d::is_constant_int_literal("g"), "const bad");
    namespace vd = vm::vm_detail;
    expect(!vd::is_valid_fs_path("/abs"), "fs abs");
    expect(vd::is_valid_fs_path("a/b"), "fs ok");
    expect(vd::response_ok_true("{\"ok\":true}"), "resp ok");
    expect(!vd::response_ok_true("{}"), "resp miss");
}

static vm::VmResult run(const Chunk& c, vm::VM::Capabilities caps = {})
{
    vm::VM m;
    return m.run(c, 100000, caps);
}
static Chunk one(Value v, OpCode op)
{
    Chunk c; c.emit_constant(std::move(v)); c.emit(op); c.emit(OpCode::Return);
    return c;
}
static Chunk two(Value a, Value b, OpCode op)
{
    Chunk c; c.emit_constant(std::move(a)); c.emit_constant(std::move(b));
    c.emit(op); c.emit(OpCode::Return); return c;
}

static void check_vm_errors()
{
    vm::VM::Capabilities out; out.insert("io.stdout");
    expect(run(one(Value::int_v(1), OpCode::Print)).ok == false, "print nocap");
    expect(run(one(Value::string_v("x"), OpCode::ReadLine)).ok == false,
           "readline nocap");
    expect(run(one(Value::string_v("no/such/r11.txt"), OpCode::FsReadText),
               out).ok == false, "fsread missing");
    vm::VM::Capabilities io; io.insert("io.stdout"); io.insert("io.stdin");
    io.insert("io.tty"); io.insert("rng.seeded");
    expect(run(one(Value::int_v(1), OpCode::TtyClear)).ok == false,
           "tty nocap kind");
    expect(run(one(Value::int_v(1), OpCode::RngNextInt)).ok == false,
           "rng nocap");
    // Vec ops on wrong/null kinds.
    Value nv; nv.kind = vm::ValueKind::Vec;
    expect(run(one(nv, OpCode::VecLen)).ok == false, "vec len null");
    expect(run(two(Value::vec_v(2), Value::bool_v(true), OpCode::VecPush))
               .ok == false, "vec push bool into int vec");
    expect(run(two(Value::vec_v(2), Value::int_v(0), OpCode::VecGet))
               .ok == false, "vec get empty oob");
    auto vv = Value::vec_v(2); vv.vec_value->items.push_back(Value::int_v(7));
    expect(run(two(vv, Value::int_v(0), OpCode::VecGet)).ok, "vec get ok");
    expect(run(two(vv, Value::bool_v(true), OpCode::VecSet)).ok == false,
           "vec set missing idx stack");
    // Array ops.
    expect(run(two(Value::array_v("Int", {Value::int_v(1)}),
                   Value::int_v(5), OpCode::ArrayGet)).ok == false,
           "array get oob");
    expect(run(one(Value::array_v("Int", {Value::int_v(1)}),
                   OpCode::ArrayLen)).ok, "array len ok");
    // Enum ops: EnumUnwrap takes enum+variant string-const u16 operands.
    Chunk eu;
    eu.emit_constant(Value::enum_v("E", "A", Value::int_v(3)));
    const auto ei = eu.add_constant(Value::string_v("E"));
    const auto vi = eu.add_constant(Value::string_v("A"));
    eu.emit(OpCode::EnumUnwrap);
    eu.emit_u16(static_cast<std::uint16_t>(ei));
    eu.emit_u16(static_cast<std::uint16_t>(vi));
    eu.emit(OpCode::Return);
    expect(run(eu).ok, "enum unwrap ok");
    Chunk eu_bad;
    eu_bad.emit_constant(Value::int_v(1)); eu_bad.emit(OpCode::EnumUnwrap);
    expect(run(eu_bad).ok == false, "enum unwrap truncated");
    // Float comparisons (ternary chain in vm.cpp L2026).
    Chunk fc;
    fc.emit_constant(Value::f64_v(1.0)); fc.emit_constant(Value::f64_v(2.0));
    fc.emit(OpCode::LessEqualFloat); fc.emit(OpCode::Return);
    expect(run(fc).ok, "float le ok");
    Chunk fc2;
    fc2.emit_constant(Value::f64_v(2.0)); fc2.emit_constant(Value::f64_v(2.0));
    fc2.emit(OpCode::GreaterEqualFloat); fc2.emit(OpCode::Return);
    expect(run(fc2).ok, "float ge ok");
    // Truncated long jump + invalid opcode.
    Chunk tj; tj.emit(OpCode::JumpLong);
    expect(run(tj).ok == false, "jump long truncated");
    Chunk bad; bad.code.push_back(0xFF); bad.emit(OpCode::Return);
    expect(run(bad).ok == false, "invalid opcode");
    // FsWrite to missing parent (with fs caps via io? uses capabilities fs.*)
    vm::VM::Capabilities fs; fs.insert("fs.write"); fs.insert("fs.read");
    Chunk w; w.emit_constant(Value::string_v("no_dir_r11/f.txt"));
    w.emit_constant(Value::string_v("hi")); w.emit(OpCode::FsWriteText);
    w.emit(OpCode::Return);
    expect(run(w, fs).ok == false, "fswrite missing parent");
}

int main()
{
    check_headers();
    check_vm_errors();
    std::cout << "coverage_r11_vm_types_tests: passed\n";
    return 0;
}
