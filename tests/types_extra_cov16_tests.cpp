// SPDX-License-Identifier: Apache-2.0
//
// Coverage round 16 for include/curlee/types/type.h: sweep every
// TypeKind through to_string(TypeKind)/to_string(Type)/
// to_display_string, every equality arm (kind/name/state/element/
// length/slice/ref/mut mismatches), both named-type resolvers over
// every accepted name plus rejects, and every element-kind predicate.
#include <cstdlib>
#include <curlee/types/type.h>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace
{

[[noreturn]] void fail(const std::string& message)
{
    std::cerr << "FAIL: " << message << "\n";
    std::exit(1);
}

void expect(bool condition, const std::string& what)
{
    if (!condition)
    {
        fail(what);
    }
}

using curlee::types::Type;
using curlee::types::TypeKind;
using K = TypeKind;

const std::vector<K>& all_kinds()
{
    static const std::vector<K> kinds = {
        K::Int,   K::Bool, K::String, K::Unit, K::Capability,
        K::Vec,   K::Set,  K::Struct, K::Enum, K::U8,
        K::U16,   K::U32,  K::U64,    K::F32,  K::F64,
        K::Phys,  K::Ptr,  K::Array,  K::Box,
    };
    return kinds;
}

// Selected through a runtime index so the constexpr callees below
// execute at runtime (never constant-folded away).
K kind_at(std::size_t i)
{
    return all_kinds().at(i);
}

Type type_of_kind(K kind)
{
    Type t{};
    t.kind = kind;
    // Nominal kinds stringify through their names; a fixed name keeps the
    // sweep's non-empty assertions meaningful for every kind.
    t.name = "N";
    return t;
}

void check_to_string_kind()
{
    for (std::size_t i = 0; i < all_kinds().size(); ++i)
    {
        const std::string_view s = curlee::types::to_string(kind_at(i));
        expect(!s.empty(), "to_string(TypeKind) names every kind");
    }
    expect(curlee::types::to_string(K::Int) == "Int", "kind Int");
    expect(curlee::types::to_string(K::Bool) == "Bool", "kind Bool");
    expect(curlee::types::to_string(K::Capability) == "cap", "kind cap");
    expect(curlee::types::to_string(K::Set) == "Set", "kind Set");
    expect(curlee::types::to_string(K::Enum) == "Enum", "kind Enum");
    expect(curlee::types::to_string(K::U16) == "U16", "kind U16");
    expect(curlee::types::to_string(K::Box) == "Box", "kind Box");
}

void check_to_string_type()
{
    for (std::size_t i = 0; i < all_kinds().size(); ++i)
    {
        const Type t = type_of_kind(kind_at(i));
        const std::string_view s = curlee::types::to_string(t);
        expect(!s.empty(), "to_string(Type) names every kind");
    }
    Type named{};
    named.kind = K::Struct;
    named.name = "Point";
    expect(curlee::types::to_string(named) == "Point", "struct name");
    named.kind = K::Enum;
    named.name = "Color";
    expect(curlee::types::to_string(named) == "Color", "enum name");
    Type vec = type_of_kind(K::Vec);
    expect(curlee::types::to_string(vec) == "Vec", "vec");
    Type set = type_of_kind(K::Set);
    expect(curlee::types::to_string(set) == "Set", "set");
    Type phys = type_of_kind(K::Phys);
    expect(curlee::types::to_string(phys) == "Phys", "phys");
}

void check_display_string()
{
    for (std::size_t i = 0; i < all_kinds().size(); ++i)
    {
        const std::string s =
            curlee::types::to_display_string(type_of_kind(kind_at(i)));
        expect(!s.empty(), "to_display_string names every kind");
    }
    // Stateful nominal: `File<Open>` (both stateful and stateless).
    Type f{};
    f.kind = K::Struct;
    f.name = "File";
    f.state = "Open";
    expect(curlee::types::to_display_string(f) == "File<Open>",
           "stateful struct");
    Type g{};
    g.kind = K::Enum;
    g.name = "Mode";
    expect(curlee::types::to_display_string(g) == "Mode",
           "stateless enum");
    Type c{};
    c.kind = K::Capability;
    c.name = "IO";
    c.state = "Live";
    expect(curlee::types::to_display_string(c) == "IO<Live>",
           "stateful capability");
    // Arrays: anonymous sized, named sized, slice, unknown length.
    Type a{};
    a.kind = K::Array;
    a.element_name = {};
    a.element_kind = K::U8;
    a.array_len = 8;
    expect(curlee::types::to_display_string(a) == "[U8; 8]", "sized array");
    Type an = a;
    an.element_name = "Byte";
    expect(curlee::types::to_display_string(an) == "[Byte; 8]",
           "named array");
    Type no_kind = a;
    no_kind.element_kind = std::nullopt;
    expect(curlee::types::to_display_string(no_kind) == "[Int; 8]",
           "anonymous array defaults to Int");
    Type sl = a;
    sl.is_slice = true;
    expect(curlee::types::to_display_string(sl) == "&[U8]", "slice");
    Type unk = a;
    unk.array_len = std::nullopt;
    expect(curlee::types::to_display_string(unk) == "[U8; <unknown>]",
           "unsized array");
    // Box: anonymous and named element.
    Type b{};
    b.kind = K::Box;
    b.element_name = {};
    b.element_kind = K::Int;
    expect(curlee::types::to_display_string(b) == "Box<[Int]>",
           "box anon");
    Type bn = b;
    bn.element_name = "Word";
    expect(curlee::types::to_display_string(bn) == "Box<[Word]>",
           "box named");
}

void check_type_equality()
{
    Type a = type_of_kind(K::Int);
    Type b = type_of_kind(K::Int);
    expect(a == b, "int equals int");
    expect(!(a == type_of_kind(K::Bool)), "kind mismatch");
    // Nominal name/state arms.
    Type s1 = type_of_kind(K::Struct);
    s1.name = "Point";
    Type s2 = s1;
    expect(s1 == s2, "struct equals");
    s2.name = "Other";
    expect(!(s1 == s2), "struct name mismatch");
    s2 = s1;
    s2.state = "Open";
    expect(!(s1 == s2), "struct state mismatch");
    Type e1 = type_of_kind(K::Capability);
    e1.name = "IO";
    Type e2 = e1;
    expect(e1 == e2, "cap equals");
    e2.state = "Live";
    expect(!(e1 == e2), "cap state mismatch");
    Type n1 = type_of_kind(K::Enum);
    n1.name = "Color";
    Type n2 = n1;
    expect(n1 == n2, "enum equals");
    n2.name = "Shape";
    expect(!(n1 == n2), "enum name mismatch");
    // Element arms: Vec / Set / Phys / Ptr / Box.
    for (const K k :
         {K::Vec, K::Set, K::Phys, K::Ptr, K::Box})
    {
        Type v1 = type_of_kind(k);
        v1.element_kind = K::U8;
        Type v2 = v1;
        expect(v1 == v2, "element equals");
        v2.element_kind = K::U16;
        expect(!(v1 == v2), "element kind mismatch");
        v2 = v1;
        v2.element_name = "Byte";
        expect(!(v1 == v2), "element name mismatch");
    }
    // Array: length, slice, ref and mut arms.
    Type r1 = type_of_kind(K::Array);
    r1.element_kind = K::Int;
    r1.array_len = 4;
    Type r2 = r1;
    expect(r1 == r2, "array equals");
    r2.array_len = 8;
    expect(!(r1 == r2), "array len mismatch");
    r2 = r1;
    r2.is_slice = true;
    expect(!(r1 == r2), "array slice mismatch");
    r2 = r1;
    r2.is_ref = true;
    expect(!(r1 == r2), "array ref mismatch");
    r2 = r1;
    r2.is_mut = true;
    expect(!(r1 == r2), "array mut mismatch");
    r2 = r1;
    r2.element_name = "Word";
    expect(!(r1 == r2), "array name mismatch");
    expect(type_of_kind(K::Unit) == type_of_kind(K::Unit),
           "unit equals unit");
}

void check_named_equality()
{
    curlee::types::FunctionType f1{{type_of_kind(K::Int)},
                                   type_of_kind(K::Bool)};
    curlee::types::FunctionType f2 = f1;
    expect(f1 == f2, "function equals");
    f2.result = type_of_kind(K::Int);
    expect(!(f1 == f2), "function result mismatch");
    f2 = f1;
    f2.params.push_back(type_of_kind(K::String));
    expect(!(f1 == f2), "function params mismatch");
    curlee::types::CapabilityType c1{"IO"};
    curlee::types::CapabilityType c2{"IO"};
    expect(c1 == c2, "capability equals");
    curlee::types::CapabilityType c3{"Net"};
    expect(!(c1 == c3), "capability mismatch");
}

void check_resolvers()
{
    for (const char* name :
         {"Int", "Bool", "String", "Unit", "U8", "U16", "U32", "U64",
          "F32", "F64"})
    {
        const auto t = curlee::types::core_type_from_name(name);
        expect(t.has_value(), std::string("core name: ") + name);
    }
    expect(!curlee::types::core_type_from_name("Struct").has_value(),
           "core rejects Struct");
    expect(!curlee::types::core_type_from_name("").has_value(),
           "core rejects empty");
    expect(!curlee::types::core_type_from_name("int").has_value(),
           "core is case-sensitive");
    for (const char* name : {"U8", "U16", "U32", "U64"})
    {
        expect(curlee::types::phys_element_kind_from_name(name).has_value(),
               std::string("phys name: ") + name);
    }
    expect(!curlee::types::phys_element_kind_from_name("Int").has_value(),
           "phys rejects Int");
    expect(!curlee::types::phys_element_kind_from_name("F32").has_value(),
           "phys rejects F32");
    expect(!curlee::types::phys_element_kind_from_name("").has_value(),
           "phys rejects empty");
}

void check_predicates()
{
    for (std::size_t i = 0; i < all_kinds().size(); ++i)
    {
        const K k = kind_at(i);
        const bool is_arr = curlee::types::is_array_element_kind(k);
        const bool is_box = curlee::types::is_box_element_kind(k);
        const bool is_flt = curlee::types::is_float_kind(k);
        const bool is_phys = curlee::types::is_phys_element_kind(k);
        expect(!is_arr || !is_flt || k == K::F32 || k == K::F64,
               "predicate consistency");
        (void)is_box;
        (void)is_phys;
    }
    expect(curlee::types::is_array_element_kind(K::Int), "array Int");
    expect(curlee::types::is_array_element_kind(K::F32), "array F32");
    expect(!curlee::types::is_array_element_kind(K::Bool), "array not Bool");
    expect(!curlee::types::is_array_element_kind(K::Struct),
           "array not Struct");
    expect(curlee::types::is_box_element_kind(K::U64), "box U64");
    expect(!curlee::types::is_box_element_kind(K::F32), "box not F32");
    expect(!curlee::types::is_box_element_kind(K::Bool), "box not Bool");
    expect(curlee::types::is_float_kind(K::F64), "float F64");
    expect(!curlee::types::is_float_kind(K::Int), "float not Int");
    expect(curlee::types::is_phys_element_kind(K::U8), "phys U8");
    expect(!curlee::types::is_phys_element_kind(K::F32), "phys not F32");
}

} // namespace

int main()
{
    check_to_string_kind();
    check_to_string_type();
    check_display_string();
    check_type_equality();
    check_named_equality();
    check_resolvers();
    check_predicates();
    std::cout << "types_extra_cov16_tests: all passed\n";
    return 0;
}
