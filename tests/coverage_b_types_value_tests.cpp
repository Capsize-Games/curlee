// SPDX-License-Identifier: Apache-2.0
// Worker B (ranks 6-10): direct header coverage for type.h / value.h.
#include <cmath>
#include <cstdlib>
#include <curlee/types/type.h>
#include <curlee/vm/value.h>
#include <iostream>
#include <limits>
#include <optional>
#include <string>

static void expect_true(bool v, const char* what)
{
    if (!v)
    {
        std::cerr << "FAIL: expected true: " << what << "\n";
        std::exit(1);
    }
}

static void expect_false(bool v, const char* what)
{
    if (v)
    {
        std::cerr << "FAIL: expected false: " << what << "\n";
        std::exit(1);
    }
}

static void expect_eq(std::string_view got, std::string_view want,
                      const char* what)
{
    if (got != want)
    {
        std::cerr << "FAIL: " << what << ": got='" << got << "' want='"
                  << want << "'\n";
        std::exit(1);
    }
}

using curlee::types::Type;
using curlee::types::TypeKind;
using curlee::vm::Value;
using curlee::vm::ValueKind;
using curlee::vm::VecElementKind;

static void check_type_equality()
{
    using namespace curlee::types;
    expect_false(Type{.kind = TypeKind::Int} == Type{.kind = TypeKind::Bool},
                 "kind mismatch");
    expect_true(Type{.kind = TypeKind::Capability, .name = "Cap"} ==
                    Type{.kind = TypeKind::Capability, .name = "Cap"},
                "capability same name");
    expect_false(Type{.kind = TypeKind::Capability, .name = "A"} ==
                     Type{.kind = TypeKind::Capability, .name = "B"},
                 "capability diff name");
    expect_false(Type{.kind = TypeKind::Enum, .name = "A"} ==
                     Type{.kind = TypeKind::Enum, .name = "B"},
                 "enum diff name");
    const Type vec_i{.kind = TypeKind::Vec, .element_kind = TypeKind::Int};
    expect_true(vec_i == Type{.kind = TypeKind::Vec,
                              .element_kind = TypeKind::Int},
                "vec same");
    expect_false(vec_i == Type{.kind = TypeKind::Vec,
                               .element_kind = TypeKind::Bool},
                 "vec elem diff");
    expect_false(vec_i == Type{.kind = TypeKind::Vec,
                               .element_kind = TypeKind::Int,
                               .element_name = "X"},
                 "vec elem name diff");
    expect_true(Type{.kind = TypeKind::Set, .element_kind = TypeKind::Int} ==
                    Type{.kind = TypeKind::Set, .element_kind = TypeKind::Int},
                "set same");
    expect_false(Type{.kind = TypeKind::Set, .element_kind = TypeKind::Int} ==
                     Type{.kind = TypeKind::Set, .element_kind = TypeKind::U8},
                 "set diff");
    expect_true(Type{.kind = TypeKind::Phys, .element_kind = TypeKind::U32} ==
                    Type{.kind = TypeKind::Phys, .element_kind = TypeKind::U32},
                "phys same");
    expect_false(Type{.kind = TypeKind::Phys, .element_kind = TypeKind::U32} ==
                     Type{.kind = TypeKind::Phys, .element_kind = TypeKind::U64},
                 "phys diff");
    Type arr{.kind = TypeKind::Array, .element_kind = TypeKind::Int,
             .element_name = "Int", .array_len = 4};
    expect_true(arr == arr, "array same");
    Type other = arr;
    other.array_len = 5;
    expect_false(arr == other, "array len diff");
    other = arr;
    other.is_slice = true;
    expect_false(arr == other, "array slice diff");
    other = arr;
    other.is_ref = true;
    expect_false(arr == other, "array ref diff");
    other = arr;
    other.is_mut = true;
    expect_false(arr == other, "array mut diff");
    expect_true(Type{.kind = TypeKind::String} == Type{.kind = TypeKind::String},
                "scalar same");
}

static void check_type_strings()
{
    using namespace curlee::types;
    const TypeKind kinds[] = {TypeKind::Int,  TypeKind::Bool, TypeKind::String,
                              TypeKind::Unit, TypeKind::Capability,
                              TypeKind::Vec,  TypeKind::Set,  TypeKind::Struct,
                              TypeKind::Enum, TypeKind::U8,   TypeKind::U16,
                              TypeKind::U32,  TypeKind::U64,  TypeKind::F32,
                              TypeKind::F64,  TypeKind::Phys, TypeKind::Array};
    const char* names[] = {"Int", "Bool", "String", "Unit", "cap", "Vec",
                           "Set", "Struct", "Enum", "U8", "U16", "U32",
                           "U64", "F32", "F64", "Phys", "Array"};
    for (std::size_t i = 0; i < 17; ++i)
    {
        expect_eq(to_string(kinds[i]), names[i], "to_string kind");
    }
    expect_eq(to_string(static_cast<TypeKind>(99)), "<unknown>", "bad kind");
    expect_eq(to_string(Type{.kind = TypeKind::Capability, .name = "Fd"}),
              "Fd", "to_string capability");
    expect_eq(to_string(Type{.kind = TypeKind::Vec}), "Vec", "type vec");
    expect_eq(to_string(Type{.kind = TypeKind::Set}), "Set", "type set");
    expect_eq(to_string(Type{.kind = TypeKind::Phys}), "Phys", "type phys");
    expect_eq(to_string(Type{.kind = TypeKind::F64}), "F64", "type f64");
    expect_eq(to_display_string(Type{.kind = TypeKind::Int}), "Int", "disp int");
    Type slice{.kind = TypeKind::Array, .element_name = "U8", .is_slice = true};
    expect_eq(to_display_string(slice), "&[U8]", "disp slice");
    Type fixed{.kind = TypeKind::Array, .element_kind = TypeKind::Int,
               .array_len = 8};
    expect_eq(to_display_string(fixed), "[Int; 8]", "disp fixed");
    Type named{.kind = TypeKind::Array, .element_name = "U16", .array_len = 2};
    expect_eq(to_display_string(named), "[U16; 2]", "disp named elem");
    Type unknown{.kind = TypeKind::Array, .element_kind = TypeKind::U32};
    expect_eq(to_display_string(unknown), "[U32; <unknown>]", "disp unknown len");
    Type box_named{.kind = TypeKind::Box, .element_name = "U16"};
    expect_eq(to_display_string(box_named), "Box<[U16]>", "disp box named");
    Type box_anon{.kind = TypeKind::Box, .element_kind = TypeKind::U32};
    expect_eq(to_display_string(box_anon), "Box<[U32]>", "disp box kind");
    Type box_default{.kind = TypeKind::Box};
    expect_eq(to_display_string(box_default), "Box<[Int]>", "disp box default");
    // Heap-allocated element names exercise the long-string append arms.
    const std::string long_name(200, 'A');
    Type box_long{.kind = TypeKind::Box, .element_name = long_name};
    expect_true(to_display_string(box_long).find(long_name) !=
                    std::string::npos,
                "disp box long name");
    Type arr_long{.kind = TypeKind::Array, .element_name = long_name,
                  .array_len = 1};
    expect_true(to_display_string(arr_long).find(long_name) !=
                    std::string::npos,
                "disp array long name");
    FunctionType fa{{Type{.kind = TypeKind::Int}}, Type{.kind = TypeKind::Bool}};
    FunctionType fb = fa;
    expect_true(fa == fb, "function type same");
    fb.result = Type{.kind = TypeKind::Int};
    expect_false(fa == fb, "function type result diff");
    fb = fa;
    fb.params.clear();
    expect_false(fa == fb, "function type params diff");
    expect_true(CapabilityType{"x"} == CapabilityType{"x"}, "cap type same");
    expect_false(CapabilityType{"x"} == CapabilityType{"y"}, "cap type diff");
}

static void check_type_names()
{
    using namespace curlee::types;
    const char* good[] = {"Int", "Bool", "String", "Unit", "U8",
                          "U16", "U32",  "U64",    "F32",  "F64"};
    for (const char* n : good)
    {
        expect_true(core_type_from_name(n).has_value(), "core name known");
    }
    expect_true(core_type_from_name("Int")->kind == TypeKind::Int, "core Int");
    expect_true(core_type_from_name("F32")->kind == TypeKind::F32, "core F32");
    expect_false(core_type_from_name("").has_value(), "core empty");
    expect_false(core_type_from_name("int").has_value(), "core lowercase");
    expect_false(core_type_from_name("Float").has_value(), "core Float");
    expect_true(phys_element_kind_from_name("U8") == TypeKind::U8, "phys U8");
    expect_true(phys_element_kind_from_name("U16") == TypeKind::U16, "phys U16");
    expect_true(phys_element_kind_from_name("U32") == TypeKind::U32, "phys U32");
    expect_true(phys_element_kind_from_name("U64") == TypeKind::U64, "phys U64");
    expect_false(phys_element_kind_from_name("Int").has_value(), "phys Int");
    expect_false(phys_element_kind_from_name("").has_value(), "phys empty");
    expect_true(is_array_element_kind(TypeKind::Int), "arr elem Int");
    expect_true(is_array_element_kind(TypeKind::U64), "arr elem U64");
    expect_false(is_array_element_kind(TypeKind::Bool), "arr elem Bool");
    expect_true(is_array_element_kind(TypeKind::F32), "arr elem F32");
    expect_true(is_array_element_kind(TypeKind::F64), "arr elem F64");
    expect_true(is_float_kind(TypeKind::F32), "float F32");
    expect_true(is_float_kind(TypeKind::F64), "float F64");
    expect_false(is_float_kind(TypeKind::Int), "float Int");
    expect_true(is_phys_element_kind(TypeKind::U16), "phys kind U16");
    expect_false(is_phys_element_kind(TypeKind::U8) == false, "phys kind U8");
    expect_false(is_phys_element_kind(TypeKind::Bool), "phys kind Bool");
}

static void check_value_factories()
{
    expect_true(Value::int_v(-7).kind == ValueKind::Int, "int kind");
    expect_true(Value::int_v(-7).int_value == -7, "int payload");
    expect_true(Value::bool_v(true).bool_value, "bool payload");
    const float in = 1.1F;
    expect_true(Value::f32_v(in).float_value == static_cast<double>(in),
                "f32 widened");
    expect_true(Value::f32_v(in).kind == ValueKind::F32, "f32 kind");
    expect_true(Value::f64_v(2.5).float_value == 2.5, "f64 payload");
    expect_eq(Value::string_v("hi").string_value, "hi", "string payload");
    expect_true(Value::unit_v().kind == ValueKind::Unit, "unit kind");
    auto st = Value::struct_v("P", {{"x", Value::int_v(1)}});
    expect_true(st.kind == ValueKind::Struct && st.struct_fields.size() == 1,
                "struct factory");
    auto vec = Value::vec_v(3);
    expect_true(vec.vec_value != nullptr && vec.vec_value->max_len == 3,
                "vec factory");
    auto vec_b = Value::vec_v(2, VecElementKind::Bool);
    expect_true(vec_b.vec_value->element_kind == VecElementKind::Bool,
                "vec bool kind");
    expect_true(Value::set_v().set_value != nullptr, "set factory");
    auto en = Value::enum_v("E", "A", Value::int_v(9));
    expect_true(en.payload != nullptr && en.payload->int_value == 9,
                "enum payload");
    expect_true(Value::enum_v("E", "A").payload == nullptr, "enum no payload");
    // Lvalue payloads copy into the optional instead of moving.
    Value live_pay = Value::int_v(7);
    auto en_copy = Value::enum_v("E", "A", live_pay);
    expect_true(en_copy.payload != nullptr && en_copy.payload->int_value == 7,
                "enum lvalue payload");
    expect_true(live_pay.int_value == 7, "enum lvalue payload kept");
    const Value frozen_pay = Value::int_v(8);
    auto en_frozen = Value::enum_v("E", "A", frozen_pay);
    expect_true(en_frozen.payload != nullptr &&
                    en_frozen.payload->int_value == 8,
                "enum const lvalue payload");
    // A disengaged lvalue optional copies to a disengaged payload.
    std::optional<Value> no_pay;
    auto en_none = Value::enum_v("E", "A", no_pay);
    expect_true(en_none.payload == nullptr, "enum disengaged lvalue");
    auto arr = Value::array_v("Int", {Value::int_v(1), Value::int_v(2)});
    expect_true(arr.array_value != nullptr && arr.array_value->items.size() == 2,
                "array factory");
    auto len = curlee::vm::checked_array_length(42);
    expect_true(len.has_value() && *len == 42, "checked length");
    expect_true(curlee::vm::checked_array_length(0).has_value(), "length zero");
}

static void check_value_equality()
{
    expect_false(Value::int_v(1) == Value::bool_v(true), "value kind diff");
    expect_true(Value::int_v(3) == Value::int_v(3), "int eq");
    expect_false(Value::int_v(3) == Value::int_v(4), "int ne");
    expect_true(Value::bool_v(true) == Value::bool_v(true), "bool eq");
    expect_false(Value::string_v("a") == Value::string_v("b"), "string ne");
    expect_true(Value::unit_v() == Value::unit_v(), "unit eq");
    expect_true(Value::f64_v(1.5) == Value::f64_v(1.5), "f64 eq");
    expect_true(Value::f32_v(1.5F) == Value::f32_v(1.5F), "f32 eq");
    const double nan = std::numeric_limits<double>::quiet_NaN();
    expect_false(Value::f64_v(nan) == Value::f64_v(nan), "NaN ne itself");
    auto s1 = Value::struct_v("P", {{"x", Value::int_v(1)}});
    expect_true(s1 == Value::struct_v("P", {{"x", Value::int_v(1)}}), "struct eq");
    expect_false(s1 == Value::struct_v("Q", {{"x", Value::int_v(1)}}),
                 "struct name ne");
    expect_false(s1 == Value::struct_v("P", {}), "struct size ne");
    expect_false(s1 == Value::struct_v("P", {{"y", Value::int_v(1)}}),
                 "struct field ne");
    expect_false(s1 == Value::struct_v("P", {{"x", Value::int_v(2)}}),
                 "struct value ne");
    Value null_field = s1;
    null_field.struct_fields[0].second = nullptr;
    expect_false(null_field == s1, "struct null vs value");
    expect_true(null_field == null_field, "struct both null fields");
    expect_true(Value::enum_v("E", "A") == Value::enum_v("E", "A"), "enum eq");
    expect_false(Value::enum_v("E", "A") == Value::enum_v("E", "B"),
                 "enum variant ne");
    expect_false(Value::enum_v("E", "A", Value::int_v(1)) ==
                     Value::enum_v("E", "A"),
                 "enum payload presence ne");
    expect_true(Value::enum_v("E", "A", Value::int_v(1)) ==
                    Value::enum_v("E", "A", Value::int_v(1)),
                "enum payload eq");
    Value bare_vec{.kind = ValueKind::Vec};
    expect_true(bare_vec == bare_vec, "vec both null");
    expect_false(bare_vec == Value::vec_v(1), "vec null vs value");
    auto v1 = Value::vec_v(4);
    v1.vec_value->items = {Value::int_v(7)};
    auto v2 = Value::vec_v(4);
    v2.vec_value->items = {Value::int_v(7)};
    expect_true(v1 == v2, "vec eq");
    v2.vec_value->max_len = 5;
    expect_false(v1 == v2, "vec max_len ne");
    Value bare_set{.kind = ValueKind::Set};
    expect_true(bare_set == bare_set, "set both null");
    expect_false(bare_set == Value::set_v(), "set null vs value");
    auto set_a = Value::set_v();
    set_a.set_value->items = {1, 2};
    auto set_b = Value::set_v();
    set_b.set_value->items = {2, 1};
    expect_true(set_a == set_b, "set eq");
    Value bare_arr{.kind = ValueKind::Array};
    expect_true(bare_arr == bare_arr, "array both null");
    expect_false(bare_arr == Value::array_v("Int", {}), "array null vs value");
    expect_false(Value::array_v("Int", {}) == Value::array_v("U8", {}),
                 "array elem name ne");
    expect_true(Value::array_v("Int", {Value::int_v(1)}) ==
                    Value::array_v("Int", {Value::int_v(1)}),
                "array eq");
    expect_false(Value::array_v("Int", {Value::int_v(1)}) ==
                     Value::array_v("Int", {Value::int_v(2)}),
                 "array items ne");
    auto box_ok_arr = Value::array_v("Int", {Value::int_v(1)});
    auto box_bad_arr = Value::array_v("Int", {Value::int_v(1)});
    box_bad_arr.array_value->box_ok = false;
    expect_false(box_ok_arr == box_bad_arr, "array box_ok ne");
    box_ok_arr.array_value->box_ok = false;
    expect_true(box_ok_arr == box_bad_arr, "array box_ok both failed");
}

static void check_value_strings()
{
    using curlee::vm::to_string;
    expect_eq(to_string(Value::int_v(-12)), "-12", "str int");
    expect_eq(to_string(Value::bool_v(true)), "true", "str true");
    expect_eq(to_string(Value::bool_v(false)), "false", "str false");
    expect_eq(to_string(Value::string_v("abc")), "abc", "str string");
    expect_eq(to_string(Value::unit_v()), "()", "str unit");
    auto st = Value::struct_v("P", {{"x", Value::int_v(1)},
                                    {"y", Value::bool_v(true)}});
    expect_eq(to_string(st), "P{x: 1, y: true}", "str struct");
    Value null_field = st;
    null_field.struct_fields[0].second = nullptr;
    expect_true(to_string(null_field).find("<null>") != std::string::npos,
                "str struct null");
    expect_eq(to_string(Value::enum_v("E", "A")), "E::A", "str enum bare");
    expect_eq(to_string(Value::enum_v("E", "A", Value::int_v(3))), "E::A(3)",
              "str enum payload");
    expect_eq(to_string(Value{.kind = ValueKind::Vec}), "Vec<?>(null)",
              "str vec null");
    auto vec = Value::vec_v(5, VecElementKind::Bool);
    expect_true(to_string(vec).find("Vec<Bool>(len=0/5)") == 0, "str vec bool");
    expect_true(to_string(Value::vec_v(5)).find("Vec<Int>") == 0, "str vec int");
    expect_eq(to_string(Value{.kind = ValueKind::Set}), "Set<Int>(null)",
              "str set null");
    auto set_v = Value::set_v();
    set_v.set_value->items = {4};
    expect_eq(to_string(set_v), "Set<Int>(len=1)", "str set");
    expect_eq(to_string(Value{.kind = ValueKind::Array}), "Array<?>(null)",
              "str array null");
    expect_eq(to_string(Value::array_v("U8", {Value::int_v(1)})), "[U8; 1]",
              "str array");
    expect_false(to_string(Value::f64_v(1.25)).empty(), "str f64");
    expect_false(to_string(Value::f32_v(1.25F)).empty(), "str f32");
}

int main()
{
    check_type_equality();
    check_type_strings();
    check_type_names();
    check_value_factories();
    check_value_equality();
    check_value_strings();
    std::cout << "OK\n";
    return 0;
}
