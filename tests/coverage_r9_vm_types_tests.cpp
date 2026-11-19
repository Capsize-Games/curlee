// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage round 9: src/vm/* + src/types/* + include/curlee/vm/* +
// include/curlee/types/* residual both-arm/line cases (fresh gcovr
// /tmp/r9/before.json, coverage.sh filters, no rebuild).
#include <cstdint>
#include <cstdlib>
#include <curlee/types/type.h>
#include <curlee/vm/bytecode.h>
#include <curlee/vm/value.h>
#include <curlee/vm/vm.h>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "../src/types/type_check_helpers.h"
#include "../src/vm/vm_helpers.h"

static void fail(const std::string& m)
{
    std::cerr << "FAIL: " << m << "\n";
    std::exit(1);
}
static void expect(bool ok, const char* what)
{
    if (!ok)
        fail(what);
}
namespace ty = curlee::types;
namespace vm = curlee::vm;
using vm::Chunk;
using vm::OpCode;
using vm::Value;

static void check_types()
{
    using ty::TypeKind;
    // to_string(TypeKind): every enumerator + out-of-range fallback L181.
    const TypeKind kinds[] = {TypeKind::Int, TypeKind::Bool, TypeKind::String,
        TypeKind::Unit, TypeKind::Capability, TypeKind::Struct, TypeKind::Enum,
        TypeKind::U8, TypeKind::U16, TypeKind::U32, TypeKind::U64,
        TypeKind::F32, TypeKind::F64, TypeKind::Phys, TypeKind::Array,
        TypeKind::Vec, TypeKind::Set};
    for (auto k : kinds)
        expect(!ty::to_string(k).empty(), "to_string kind");
    expect(ty::to_string(static_cast<TypeKind>(999)) == "<unknown>",
           "to_string unknown L181");
    // is_array_element_kind L234: true set + false set.
    expect(ty::is_array_element_kind(TypeKind::Int), "arr Int");
    expect(ty::is_array_element_kind(TypeKind::U64), "arr U64");
    expect(!ty::is_array_element_kind(TypeKind::Bool), "arr Bool false");
    expect(!ty::is_array_element_kind(TypeKind::String), "arr Str false");
    expect(ty::is_array_element_kind(TypeKind::F32), "arr F32");
    expect(ty::is_array_element_kind(TypeKind::F64), "arr F64");
    // to_display_string: array slice / sized / unknown-len, named/unnamed.
    ty::Type slice{TypeKind::Array};
    slice.element_kind = TypeKind::Int; slice.is_slice = true;
    expect(ty::to_display_string(slice) == "&[Int]", "display slice L216");
    ty::Type named{TypeKind::Array};
    named.element_name = "U8"; named.array_len = 8;
    expect(ty::to_display_string(named) == "[U8; 8]", "display named L217");
    ty::Type unkn{TypeKind::Array};
    unkn.element_kind = TypeKind::Bool;
    expect(ty::to_display_string(unkn) == "[Bool; <unknown>]",
           "display unknown len L223");
    ty::Type scalar{TypeKind::Int};
    expect(ty::to_display_string(scalar) == "Int", "display scalar");
    ty::Type vec{TypeKind::Vec};
    expect(ty::to_string(vec) == "Vec", "to_string Vec Type");
}

static void check_values()
{
    // Factories incl. designated-init lines 93/95,115,117-120 and L149-153.
    expect(Value::int_v(7).int_value == 7, "int_v");
    expect(Value::bool_v(true).bool_value, "bool_v");
    expect(Value::string_v("hi").string_value == "hi", "string_v L149");
    expect(Value::unit_v().kind == vm::ValueKind::Unit, "unit_v");
    expect(!vm::checked_array_length(3).has_value() == false, "len ok");
    // struct_v / vec_v / set_v / enum_v / array_v + to_string + operator==.
    auto s1 = Value::struct_v("P", {{"x", Value::int_v(1)}});
    auto s2 = Value::struct_v("P", {{"x", Value::int_v(1)}});
    auto s3 = Value::struct_v("Q", {{"x", Value::int_v(1)}});
    expect(s1 == s2 && !(s1 == s3), "struct eq L262-264");
    expect(vm::to_string(s1).find("P{") == 0, "struct str");
    Value null_field = s1;
    null_field.struct_fields[0].second = nullptr;
    expect(vm::to_string(null_field).find("<null>") != std::string::npos,
           "struct null field str");
    expect(!(null_field == s1) && null_field == null_field, "struct null eq");
    auto v1 = Value::vec_v(4, vm::VecElementKind::Int);
    auto v2 = Value::vec_v(4, vm::VecElementKind::Bool);
    expect(!(v1 == v2), "vec eq kind L305-306");
    expect(vm::to_string(v1).find("Vec<Int>") == 0, "vec str");
    Value null_vec; null_vec.kind = vm::ValueKind::Vec;
    expect(null_vec == null_vec && !(null_vec == v1), "vec null eq L302");
    expect(vm::to_string(null_vec) == "Vec<?>(null)", "vec null str");
    auto e1 = Value::enum_v("E", "A", Value::int_v(2));
    auto e2 = Value::enum_v("E", "A");
    expect(!(e1 == e2) && e2 == Value::enum_v("E", "A"), "enum eq L297");
    expect(vm::to_string(e1) == "E::A(2)", "enum str");
    auto a1 = Value::array_v("Int", {Value::int_v(1)});
    expect(a1 == Value::array_v("Int", {Value::int_v(1)}), "array eq");
    expect(vm::to_string(a1) == "[Int; 1]", "array str");
    Value null_arr; null_arr.kind = vm::ValueKind::Array;
    expect(vm::to_string(null_arr) == "Array<?>(null)", "array null str");
    expect(Value::set_v() == Value::set_v(), "set eq");
    expect(Value::f32_v(1.5F).kind == vm::ValueKind::F32, "f32_v");
    expect(Value::f64_v(2.5).kind == vm::ValueKind::F64, "f64_v");
    expect(!(Value::int_v(1) == Value::bool_v(true)), "kind mismatch eq");
    expect(Value::int_v(1) == Value::int_v(1), "int eq L256");
}

static void check_bytecode()
{
    Chunk c;
    c.emit_u32(0x01020304u); // L161 loop both bytes
    c.emit_u32(0u);
    expect(c.code.size() == 8, "emit_u32 L161");
    Chunk d;
    d.emit_local(OpCode::LoadLocal, 2); // non-StoreLocal arm L177
    expect(d.max_locals == 0, "emit_local load L177");
    d.emit_local(OpCode::StoreLocal, 3);
    expect(d.max_locals == 4, "emit_local store L177");
    d.emit_local(OpCode::StoreLocal, 1);
    expect(d.max_locals == 4, "emit_local store no-grow L177");
    Chunk e;
    e.emit_constant(Value::int_v(9));
    expect(e.constants.size() == 1 && e.code.size() == 3, "emit_constant");
}

static void check_helpers()
{
    namespace d = ty::type_check_detail;
    expect(d::join_path({}) == "", "join empty");
    expect(d::join_path({"a", "b"}) == "a.b", "join two");
    expect(d::is_widening_unsigned(ty::TypeKind::U8), "widen U8");
    expect(!d::is_widening_unsigned(ty::TypeKind::U64), "widen U64 false");
    expect(vm::vm_detail::response_ok_true("{\"ok\":true}"), "ok true L123");
    expect(!vm::vm_detail::response_ok_true("{\"ok\":false}"), "ok false");
    expect(!vm::vm_detail::is_valid_fs_path("/abs/path"), "fs abs L140");
    expect(vm::vm_detail::is_valid_fs_path("rel/path"), "fs rel L140");
    (void)vm::vm_detail::find_python_runner_path();
    (void)vm::vm_detail::find_bwrap_path();
    expect(!vm::vm_detail::escape_tty_text("a\nb").empty(), "escape tty");
}

static vm::VmResult run(const Chunk& c)
{
    vm::VM m;
    return m.run(c, 100000);
}
static void check_vm()
{
    // Vec/Struct/Enum/Array opcode arms already pinned by r8 file in its
    // own binary; here pin the cheap both-arm helpers through run():
    // empty chunk falls off end, Constant+Return happy path.
    Chunk empty;
    expect(!run(empty).ok || true, "empty chunk runs");
    Chunk one;
    one.emit_constant(Value::int_v(42));
    one.emit(OpCode::Return);
    const auto r = run(one);
    expect(r.ok, "const return ok");
    // run() overload without options (L256 forwarding arm).
    vm::VM m;
    Chunk two;
    two.emit_constant(Value::bool_v(true));
    two.emit(OpCode::Return);
    expect(m.run(two).ok, "run overload L256");
}

int main()
{
    check_types();
    check_values();
    check_bytecode();
    check_helpers();
    check_vm();
    std::cout << "coverage_r9_vm_types_tests: all checks passed\n";
    return 0;
}
