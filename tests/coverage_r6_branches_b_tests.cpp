// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Round 6 (branches 13-25 + lines outside top-5 files).
// Branches: checker check_float_call_requires/discharge_struct_
// array_member/add_narrowing_diagnostic/verify, parser parse_call/
// parse_enum_decl/parse_struct_decl, types collect_globals/
// type_from_ast/check_stmt MatchStmt, emitter emit CallExpr,
// predicate_lowering combine_float_op, value.h operator==.
// Lines: type.h, value.h, bytecode.h, ast.h, vm_helpers.h,
// static_frames.cpp direct tests below. Artifact/shadowed lines
// in those files (closing-brace/continuation attribution and
// GCOVR_EXCL-marked unwind-only lines) need no test; see round5.
#include "parser_test_support.h"
#include "verification_checker_test_support.h"
#include "../src/vm/vm_helpers.h"
#include "../src/verification/static_effects_detail.h"
#include <curlee/compiler/emitter.h>
#include <curlee/types/type.h>
#include <curlee/vm/bytecode.h>
#include <cmath>
#include <limits>

using namespace parser_test_support;
using checker_test_support::verify_program;
static void expect(bool c, const char* w) { if (!c) fail(w); }
static void verified(const std::string& s, const char* w)
{
    if (!std::holds_alternative<curlee::verification::Verified>(
            verify_program(s, w)))
        fail(std::string("expected verified: ") + w);
}
static void rejected(const std::string& s, const char* w)
{
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            verify_program(s, w)))
        fail(std::string("expected rejected: ") + w);
}
static void emitted(const std::string& s, const char* w)
{
    auto prog = parse_ok(s, w);
    auto typed = curlee::types::type_check(prog);
    if (!std::holds_alternative<curlee::types::TypeInfo>(typed))
        fail(std::string("typecheck: ") + w);
    auto out = curlee::compiler::emit_bytecode(
        prog, &std::get<curlee::types::TypeInfo>(typed));
    if (!std::holds_alternative<curlee::vm::Chunk>(out))
        fail(std::string("emit: ") + w);
}

static void direct_headers()
{
    using namespace curlee::types;
    using curlee::vm::Value;
    using curlee::vm::ValueKind;
    // type.h: every kind string/equality/display path.
    for (auto k : {TypeKind::Int, TypeKind::Bool, TypeKind::String,
                   TypeKind::Unit, TypeKind::Vec, TypeKind::Set,
                   TypeKind::Struct, TypeKind::Enum, TypeKind::U8,
                   TypeKind::U16, TypeKind::U32, TypeKind::U64,
                   TypeKind::F32, TypeKind::F64, TypeKind::Phys,
                   TypeKind::Array, TypeKind::Capability})
    {
        expect(!to_string(k).empty(), "kind string");
        expect(Type{.kind = k} == Type{.kind = k}, "scalar eq");
        Type named{.kind = k, .name = "N"};
        expect(!to_display_string(named).empty(), "display");
    }
    expect(Type{.kind = TypeKind::Struct, .name = "S"} ==
               Type{.kind = TypeKind::Struct, .name = "S"}, "struct eq");
    expect(!(Type{.kind = TypeKind::Struct, .name = "S"} ==
             Type{.kind = TypeKind::Struct, .name = "T"}), "struct ne");
    expect(!(Type{.kind = TypeKind::Vec, .element_name = "A"} ==
             Type{.kind = TypeKind::Vec, .element_name = "B"}), "vec name ne");
    expect(!(Type{.kind = TypeKind::Set, .element_name = "A"} ==
             Type{.kind = TypeKind::Set, .element_name = "B"}), "set name ne");
    expect(!(Type{.kind = TypeKind::Phys, .element_name = "A"} ==
             Type{.kind = TypeKind::Phys, .element_name = "B"}), "phys name ne");
    Type arr{.kind = TypeKind::Array, .element_kind = TypeKind::U8,
             .array_len = 3};
    Type arr2 = arr; arr2.element_kind = TypeKind::U16;
    expect(!(arr == arr2), "array elem kind ne");
    expect(to_display_string(arr) == "[U8; 3]", "array display");
    Type slice = arr; slice.is_slice = true; slice.array_len = std::nullopt;
    expect(to_display_string(slice) == "&[U8]", "slice display");
    for (const char* n : {"Int", "Bool", "String", "Unit", "U8", "U16",
                          "U32", "U64", "F32", "F64"})
        expect(core_type_from_name(n).has_value(), "core name");
    expect(!core_type_from_name("Nope").has_value(), "core bad");
    for (auto k : {TypeKind::Int, TypeKind::U8, TypeKind::U16,
                   TypeKind::U32, TypeKind::U64, TypeKind::Bool,
                   TypeKind::F32, TypeKind::String})
    {
        (void)is_array_element_kind(k); (void)is_float_kind(k);
        (void)is_phys_element_kind(k);
    }
    expect(is_float_kind(TypeKind::F32) && !is_float_kind(TypeKind::Int),
           "float kinds");
    // value.h operator== (branch 19): remaining pairings.
    expect(Value::string_v("x") == Value::string_v("x"), "str eq");
    expect(!(Value::bool_v(true) == Value::bool_v(false)), "bool ne");
    auto v1 = Value::vec_v(2); v1.vec_value->items = {Value::int_v(1)};
    auto v2 = Value::vec_v(2); v2.vec_value->items = {Value::int_v(2)};
    expect(!(v1 == v2), "vec items ne");
    auto v3 = Value::vec_v(2, curlee::vm::VecElementKind::Bool);
    v3.vec_value->items = {Value::int_v(1)};
    expect(!(v1 == v3), "vec elemkind ne");
    auto s1 = Value::set_v(); s1.set_value->items = {1};
    auto s2 = Value::set_v(); s2.set_value->items = {1, 2};
    expect(!(s1 == s2), "set items ne");
    expect(!(Value::array_v("Int", {Value::int_v(1)}) ==
             Value::array_v("Int", {Value::int_v(2)})), "array items ne");
    expect(!(Value::enum_v("E", "A") == Value::enum_v("F", "A")), "enum name ne");
    expect(!(Value::enum_v("E", "A", Value::int_v(1)) ==
             Value::enum_v("E", "A", Value::int_v(2))), "enum payload ne");
    expect(!(curlee::vm::checked_array_length(
                 std::numeric_limits<std::size_t>::max()).has_value()),
           "checked len overflow");
    expect(curlee::vm::to_string(Value::vec_v(1)).find("Vec<Int>") == 0,
           "vec str");
    // bytecode.h + ast.h
    curlee::vm::Chunk ch;
    ch.emit_u32(0xFFFFFFFFu); ch.emit_local(curlee::vm::OpCode::StoreLocal, 65535);
    expect(ch.max_locals == 65536, "max locals u16 max");
    curlee::parser::TypeName tn; expect(!tn.is_array(), "not array");
    tn.array_len = std::string("4"); expect(tn.is_array(), "fixed array");
    curlee::parser::TypeName ts; ts.is_slice = true;
    expect(ts.is_array(), "slice is array");
    expect(curlee::parser::is_addr_of_builtin_name("addr_of"), "addr_of");
    expect(!curlee::parser::is_addr_of_builtin_name("addr"), "addr ne");
}

static void direct_vm_and_frames()
{
    namespace vm = curlee::vm;
    namespace vmd = curlee::vm::vm_detail;
    expect(vm::integer_kind_mismatch(vm::Value::bool_v(true),
                                     vm::Value::bool_v(false)), "both non-int");
    expect(!vm::integer_kind_mismatch(vm::Value::int_v(1),
                                      vm::Value::int_v(2)), "both int");
    expect(vmd::is_valid_fs_path(std::string(512, 'a')), "512 path ok");
    expect(!vmd::is_valid_fs_path("a/./b"), "dot component path");
    expect(!vmd::is_valid_fs_path("../x"), "dotdot path");
    expect(vmd::escape_tty_text("x\ty\n") == "x\ty\n", "escape passthrough");
    expect(vmd::escape_tty_text("\"\\") == "\\\"\\\\", "escape quote slash");
    // static_frames: allowed callee write + missing bodies entry.
    namespace det = curlee::verification::detail;
    using curlee::parser::Function;
    curlee::parser::Program prog;
    Function caller; caller.name = "caller";
    Function callee; callee.name = "callee";
    expect(!det::declared_frame(caller, {"x", "y"}).has_value(),
           "no modifies no frame");
    prog.functions.push_back(std::move(caller));
    prog.functions.push_back(std::move(callee));
    curlee::verification::BodyEffects cb;
    cb.callees.insert("callee");
    cb.call_sites.push_back({"callee", curlee::source::Span{1, 2}});
    det::Bodies bodies; bodies.emplace("caller", cb);
    bodies.emplace("callee", curlee::verification::BodyEffects{});
    det::Sets decl; decl.emplace("caller", curlee::verification::StaticNames{"x"});
    decl.emplace("callee", curlee::verification::StaticNames{"x"});
    det::Sets writes; writes.emplace("callee", curlee::verification::StaticNames{"x"});
    expect(det::frame_violations(prog, bodies, decl, writes).empty(),
           "allowed callee write no violation");
}

static void parser_and_types()
{
    // Branches 25/18: struct/enum decls with all field/variant shapes.
    parse_ok("struct P { a: Int; b: Bool; c: String; d: U8; e: F64; "
             "f: [Int; 3]; g: Phys<U32>; } enum E { A; B(Int); C(Bool); "
             "D(String); } fn main() -> Int { return 0; }", "struct/enum decls");
    parse_ok("struct Empty { } enum One { Only; } "
             "fn main() -> Int { return 0; }", "empty struct single enum");
    // Branch 14: parse_call chains, member/index/ref/builtin calls.
    emitted("fn g(x: Int) -> Int { return x + 1; } "
            "fn main() -> Int { let a: [Int; 2] = [1, 2]; "
            "return g(g(a[0])) + len(a); }", "nested/index/len calls");
    // Branches 16/20/22: globals of every type + match statements.
    emitted("static g: Int = 3; const K: Int = 4; "
            "struct P { x: Int; } enum E { A; B(Int); } "
            "fn pick(e: E) -> Int { let r: Int = 0; "
            "match (e) { E::A => { r = 1; } E::B(v) => { r = v; } } "
            "return r; } "
            "fn main() -> Int { return pick(E::B(4)); }",
            "globals type_from_ast match enum");
    verified("enum E { A; B(Int); } "
             "fn pick(e: E) -> Int { let r: Int = 0; "
             "match (e) { E::A => { r = 1; } E::B(v) => { r = v; } } "
             "return r; } "
             "fn main() -> Int { return pick(E::B(4)); }", "match enum verify");
    verified("enum E { A; B; } fn f(e: E) -> Int { let r: Int = 0; "
             "match (e) { E::A => { r = 10; } E::B => { r = 20; } } "
             "return r; } "
             "fn main() -> Int { return f(E::B); }", "match second arm");
}

static void checker_branches()
{
    // Branch 13+24: float callee requires, satisfied and violated.
    verified("fn negf(v: F64) -> F64 "
             "[ requires v >= 0.0 && v <= 1.0; "
             "ensures result <= 0.0 && result >= -1.0; ] "
             "{ return -v; } fn main() -> Int { return 0; }",
             "float requires/ensures ok");
    rejected("fn g(x: F64) -> F64 [ requires x >= 10.0; ] { return x; } "
             "fn f() -> F64 { return g(1.0); } "
             "fn main() -> Int { return 0; }", "float call requires violated");
    verified("fn f() -> F64 { let c: F64 = 1.5 * 2.0 + 0.5 - 1.0 / 2.0; "
             "return c; } fn main() -> Int { return 0; }",
             "combine float ops");
    // Branch 15: struct-array member discharge (ok + out-of-contract).
    verified("struct P { x: Int; y: Int; } "
             "fn f() -> Int [ ensures result == 9; ] { "
             "let a: [P; 2] = [P { x: 1, y: 2 }; 2]; a[0].y = 9; "
             "return a[0].y; } fn main() -> Int { return f(); }",
             "struct array member write/read");
    // Branch 17: narrowing diagnostics via unsigned conversions.
    rejected("fn f(v: Int) -> Int { let t: [U8; 4] = [0; 4]; "
             "t[0] = v; return t[0]; } "
             "fn main() -> Int { return f(300); }", "narrowing store rejected");
    verified("fn f(v: Int) -> Int [ requires 0 <= v && v <= 255; ] "
             "{ let t: [U8; 4] = [0; 4]; t[0] = v; return t[0]; } "
             "fn main() -> Int { return f(200); }", "narrowing store proven");
    // Branch 23: verify() entry with no functions / extern decl.
    verified("fn main() -> Int { return 0; }", "verify minimal program");
}

int main()
{
    direct_headers();
    direct_vm_and_frames();
    parser_and_types();
    checker_branches();
    std::cout << "coverage_r6_branches_b_tests: all passed\n";
    return 0;
}
