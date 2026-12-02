// SPDX-License-Identifier: Apache-2.0
// Coverage round 10 (vm + types + compiler/emitter + codegen):
// direct both-arm tests for header helpers and VM error arms left
// after round 9 (fresh gcovr, coverage.sh filters, no rebuild).
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <curlee/codegen/codegen.h>
#include <curlee/compiler/emitter.h>
#include <curlee/parser/ast.h>
#include <curlee/types/type.h>
#include <curlee/types/type_check.h>
#include <curlee/vm/bytecode.h>
#include <curlee/vm/value.h>
#include <curlee/vm/vm.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "../src/codegen/codegen_helpers.h"
#include "../src/types/type_check_helpers.h"
#include "../src/vm/vm_helpers.h"

static void expect(bool ok, const char* what)
{
    if (!ok)
    {
        std::cerr << "FAIL: " << what << "\n";
        std::exit(1);
    }
}
namespace ty = curlee::types;
namespace vm = curlee::vm;
using vm::Chunk;
using vm::OpCode;
using vm::Value;

static void check_type_eq()
{
    using ty::TypeKind;
    auto mk = [](TypeKind k, const char* n = "") {
        ty::Type t{k}; t.name = n; return t;
    };
    expect(!(mk(TypeKind::Int) == mk(TypeKind::Bool)), "type kind ne");
    expect(mk(TypeKind::Capability, "c") == mk(TypeKind::Capability, "c"),
           "cap eq");
    expect(!(mk(TypeKind::Struct, "A") == mk(TypeKind::Struct, "B")),
           "struct name ne");
    expect(mk(TypeKind::Enum, "E") == mk(TypeKind::Enum, "E"), "enum eq");
    auto vec = [](TypeKind e, const char* n, bool same) {
        ty::Type a{TypeKind::Vec}; a.element_kind = e; a.element_name = n;
        ty::Type b = a;
        if (!same) b.element_name = "Other";
        return a == b;
    };
    expect(vec(TypeKind::Int, "", true), "vec eq");
    expect(!vec(TypeKind::Int, "", false), "vec elem ne");
    auto col = [](TypeKind k, bool same) {
        ty::Type a{k}; a.element_kind = TypeKind::U8;
        ty::Type b = a;
        if (!same) b.element_kind = TypeKind::U16;
        return a == b;
    };
    expect(col(TypeKind::Set, true) && !col(TypeKind::Set, false), "set eq");
    expect(col(TypeKind::Phys, true) && !col(TypeKind::Phys, false),
           "phys eq");
    ty::Type arr{TypeKind::Array};
    arr.element_kind = TypeKind::Int; arr.array_len = 4;
    ty::Type arr2 = arr;
    expect(arr == arr2, "array eq");
    arr2.is_mut = true;
    expect(!(arr == arr2), "array mut ne");
    arr2 = arr; arr2.array_len = 5;
    expect(!(arr == arr2), "array len ne");
    expect(mk(TypeKind::Int) == mk(TypeKind::Int), "scalar eq");
    expect(ty::to_string(mk(TypeKind::Struct, "S")) == "S", "str struct");
    expect(ty::to_string(mk(TypeKind::Vec)) == "Vec", "str vec type");
    expect(ty::to_string(mk(TypeKind::Set)) == "Set", "str set type");
    expect(ty::to_string(mk(TypeKind::Phys)) == "Phys", "str phys type");
    expect(ty::to_display_string(mk(TypeKind::Bool)) == "Bool", "disp bool");
    ty::Type slice{TypeKind::Array};
    slice.element_name = "U8"; slice.is_slice = true;
    expect(ty::to_display_string(slice) == "&[U8]", "disp slice named");
    expect(ty::core_type_from_name("F32")->kind == TypeKind::F32, "core F32");
    expect(ty::core_type_from_name("F64")->kind == TypeKind::F64, "core F64");
    expect(!ty::core_type_from_name("Nope").has_value(), "core miss");
    expect(ty::core_type_from_name("Unit")->kind == TypeKind::Unit, "core U");
    expect(ty::phys_element_kind_from_name("U32") == TypeKind::U32, "pel U32");
    expect(ty::phys_element_kind_from_name("U64") == TypeKind::U64, "pel U64");
    expect(!ty::phys_element_kind_from_name("Int").has_value(), "pel miss");
    expect(ty::is_float_kind(TypeKind::F32) && ty::is_float_kind(TypeKind::F64),
           "float kinds");
    expect(!ty::is_float_kind(TypeKind::Int), "float kind false");
    expect(ty::is_phys_element_kind(TypeKind::U16), "phys elem true");
    expect(!ty::is_phys_element_kind(TypeKind::F32), "phys elem false");
    expect(!ty::is_array_element_kind(TypeKind::U8) == false, "arr elem U8");
    expect(!ty::is_array_element_kind(TypeKind::Vec), "arr elem Vec false");
    ty::FunctionType f1{{mk(TypeKind::Int)}, mk(TypeKind::Bool)};
    ty::FunctionType f2 = f1;
    expect(f1 == f2, "fn type eq");
    f2.result = mk(TypeKind::Int);
    expect(!(f1 == f2), "fn type ne");
    expect(ty::CapabilityType{"a"} == ty::CapabilityType{"a"}, "capT eq");
    expect(!(ty::CapabilityType{"a"} == ty::CapabilityType{"b"}), "capT ne");
}

static void check_value_eq()
{
    auto null_struct = [](bool null_b) {
        Value a = Value::struct_v("P", {{"x", Value::int_v(1)}});
        Value b = a;
        a.struct_fields[0].second = nullptr;
        if (null_b) b.struct_fields[0].second = nullptr;
        return a == b;
    };
    expect(null_struct(true), "struct both-null field eq");
    expect(!null_struct(false), "struct one-null field ne");
    Value diff_field = Value::struct_v("P", {{"x", Value::int_v(1)}});
    Value diff_field2 = Value::struct_v("P", {{"y", Value::int_v(1)}});
    expect(!(diff_field == diff_field2), "struct field name ne");
    Value diff_val2 = Value::struct_v("P", {{"x", Value::int_v(2)}});
    expect(!(diff_field == diff_val2), "struct field val ne");
    Value bigger = Value::struct_v(
        "P", {{"x", Value::int_v(1)}, {"y", Value::int_v(2)}});
    expect(!(diff_field == bigger), "struct size ne");
    expect(vm::to_string(bigger).find(", ") != std::string::npos,
           "struct multi str");
    expect(vm::to_string(Value::unit_v()) == "()", "unit str");
    expect(vm::to_string(Value::bool_v(false)) == "false", "bool false str");
    expect(vm::to_string(Value::string_v("s")) == "s", "string str");
    Value null_set; null_set.kind = vm::ValueKind::Set;
    expect(null_set == null_set, "set both-null eq");
    expect(!(null_set == Value::set_v()), "set one-null ne");
    Value set_a = Value::set_v(); set_a.set_value->items.insert(1);
    expect(!(set_a == Value::set_v()), "set items ne");
    expect(vm::to_string(null_set) == "Set<Int>(null)", "set null str");
    Value null_arr; null_arr.kind = vm::ValueKind::Array;
    expect(!(null_arr == Value::array_v("Int", {})), "array one-null ne");
    expect(!(Value::array_v("Int", {}) == Value::array_v("U8", {})),
           "array elem ne");
    expect(!(Value::array_v("Int", {}) ==
             Value::array_v("Int", {Value::int_v(1)})),
           "array items ne");
    Value null_vec; null_vec.kind = vm::ValueKind::Vec;
    expect(!(null_vec == Value::vec_v(2)), "vec one-null ne");
    Value vec_b = Value::vec_v(4, vm::VecElementKind::Bool);
    expect(vm::to_string(vec_b).find("Vec<Bool>") == 0, "vec bool str");
    expect(!(Value::vec_v(2) == Value::vec_v(3)), "vec maxlen ne");
    expect(Value::f32_v(1.5F) == Value::f32_v(1.5F), "f32 eq");
    expect(!(Value::f64_v(1.0) == Value::f64_v(2.0)), "f64 ne");
    Value nan_v = Value::f64_v(std::numeric_limits<double>::quiet_NaN());
    expect(!(nan_v == nan_v), "f64 NaN ne");
    expect(!vm::to_string(Value::f32_v(1.5F)).empty(), "f32 str");
    expect(!vm::to_string(Value::f64_v(2.5)).empty(), "f64 str");
    Value unknown; unknown.kind = static_cast<vm::ValueKind>(99);
    expect(vm::to_string(unknown) == "<unknown>", "value unknown str");
    expect(!(unknown == Value::unit_v()), "value unknown kind ne");
    expect(vm::checked_array_length(0).value() == 0, "checked len 0");
    const auto max_len = vm::checked_array_length(
        static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max()));
    expect(max_len.has_value(), "checked len max");
    const auto over_len = vm::checked_array_length(
        static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max()) +
        1u);
    expect(!over_len.has_value(), "checked len over");
    expect(!vm::checked_array_length(
                std::numeric_limits<std::size_t>::max())
                .has_value(),
           "checked len huge");
}

static void check_helpers()
{
    namespace d = ty::type_check_detail;
    namespace vd = vm::vm_detail;
    using ty::TypeKind;
    expect(vm::div_error(true, 1, 0) != nullptr, "div mod zero");
    expect(vm::div_error(false, 1, 0) != nullptr, "div zero");
    const auto mn = std::numeric_limits<std::int64_t>::min();
    expect(std::strcmp(vm::div_error(false, mn, -1),
                       "integer division overflow") == 0,
           "div overflow msg");
    expect(std::strcmp(vm::div_error(true, mn, -1),
                       "integer modulo overflow") == 0,
           "mod overflow msg");
    expect(vm::div_error(false, 6, 3) == nullptr, "div ok");
    expect(vm::integer_kind_mismatch(Value::int_v(1), Value::bool_v(true)),
           "kind mismatch true");
    expect(!vm::integer_kind_mismatch(Value::int_v(1), Value::int_v(2)),
           "kind mismatch false");
    expect(vm::invalid_shift_count(-1) && vm::invalid_shift_count(64),
           "shift bad");
    expect(!vm::invalid_shift_count(0) && !vm::invalid_shift_count(63),
           "shift ok");
    (void)::setenv("CURLEE_BWRAP", "/bin/true", 1);
    expect(vd::find_bwrap_path() == "/bin/true", "bwrap env");
    (void)::setenv("CURLEE_BWRAP", "", 1);
    expect(vd::find_bwrap_path() == "bwrap", "bwrap empty env");
    (void)::unsetenv("CURLEE_BWRAP");
    expect(vd::find_bwrap_path() == "bwrap", "bwrap no env");
    (void)::setenv("CURLEE_PYTHON_RUNNER", "/bin/true", 1);
    expect(vd::find_python_runner_path() == "/bin/true", "pyrunner env");
    (void)::unsetenv("CURLEE_PYTHON_RUNNER");
    expect(!vd::is_valid_fs_path(""), "fs empty");
    expect(!vd::is_valid_fs_path(std::string(513, 'a')), "fs too long");
    expect(!vd::is_valid_fs_path(std::string("a\0b", 3)), "fs nul");
    expect(!vd::is_valid_fs_path("."), "fs dot");
    expect(!vd::is_valid_fs_path(".."), "fs dotdot");
    expect(!vd::is_valid_fs_path("a/./b"), "fs dot part");
    expect(!vd::is_valid_fs_path("a/../b"), "fs dotdot part");
    expect(vd::is_valid_fs_path("a/b.txt"), "fs ok");
    expect(!vd::has_owner_read_permission("/no/such/r10/path"), "perm ec read");
    expect(!vd::has_owner_write_permission("/no/such/r10/path"),
           "perm ec write");
    const auto tmp = std::filesystem::temp_directory_path() / "r10_perm.txt";
    { std::ofstream(tmp) << "x"; }
    expect(vd::has_owner_read_permission(tmp), "perm real read");
    (void)vd::empty_caps();
    expect(vd::escape_tty_text("a\"b\\c") == "a\\\"b\\\\c", "escape tty");
    vm::VmResult prof =
        vm::profiled_success(Value::int_v(3), {}, "hi\n", 10, 4);
    expect(prof.ok && prof.profile.steps == 6, "profiled success");
    expect(prof.stdout_text == "hi\n", "profiled stdout");
    expect(d::join_path({"a"}) == "a", "join one");
    expect(d::widens_to_int(TypeKind::U8, TypeKind::Int), "widens true");
    expect(!d::widens_to_int(TypeKind::U64, TypeKind::Int), "widens U64");
    expect(!d::widens_to_int(TypeKind::U8, TypeKind::Bool), "widens to");
    expect(d::parse_int_literal_value("0X1f") == std::uint64_t{31},
           "parse hex upper");
    expect(d::parse_int_literal_value("1_000") == std::uint64_t{1000},
           "parse underscore");
    expect(!d::parse_int_literal_value("12a").has_value(), "parse junk");
    expect(!d::parse_int_literal_value("").has_value(), "parse empty");
    expect(!d::parse_int_literal_value("18446744073709551616").has_value(),
           "parse overflow");
    expect(!d::parse_int_literal_value("0x").has_value(), "parse bare hex");
    expect(d::is_constant_int_literal("0xFF"), "const hex");
    expect(!d::is_constant_int_literal("1x"), "const bad x pos");
    expect(!d::is_constant_int_literal("12g"), "const bad char");
    expect(!d::is_constant_int_literal(""), "const empty");
}

static curlee::parser::Expr rexpr(auto node)
{
    curlee::parser::Expr e;
    e.node = std::move(node);
    return e;
}
static curlee::parser::Expr rint(const char* lex)
{
    return rexpr(curlee::parser::IntExpr{std::string(lex)});
}
static void check_type_helpers_ast()
{
    namespace d = ty::type_check_detail;
    using namespace curlee::parser;
    using curlee::lexer::TokenKind;
    Expr grp; grp.node = GroupExpr{std::make_unique<Expr>(rint("7"))};
    expect(d::is_int_literal_expr(grp), "group int literal");
    expect(d::plain_int_literal(grp) != nullptr, "group plain literal");
    Expr grp_null; grp_null.node = GroupExpr{nullptr};
    expect(!d::is_int_literal_expr(grp_null), "group null literal");
    expect(d::plain_int_literal(grp_null) == nullptr, "group null plain");
    Expr name_e; name_e.node = NameExpr{"x"};
    expect(!d::is_int_literal_expr(name_e), "name not literal");
    Expr neg; neg.node = UnaryExpr{TokenKind::Minus,
                                   std::make_unique<Expr>(rint("5"))};
    expect(d::is_negated_int_literal_expr(neg), "negated literal");
    Expr nm; nm.node = NameExpr{"y"};
    Expr neg_nm; neg_nm.node = UnaryExpr{TokenKind::Minus,
                                         std::make_unique<Expr>(std::move(nm))};
    expect(!d::is_negated_int_literal_expr(neg_nm), "negated name false");
    Expr plus; plus.node = UnaryExpr{TokenKind::Plus,
                                     std::make_unique<Expr>(rint("5"))};
    expect(!d::is_negated_int_literal_expr(plus), "plus not negated");
    Expr neg_null; neg_null.node = UnaryExpr{TokenKind::Minus, nullptr};
    expect(!d::is_negated_int_literal_expr(neg_null), "neg null rhs");
    ty::Type decl_u64{ty::TypeKind::U64};
    ty::Type init_int{ty::TypeKind::Int};
    expect(d::u64_widening_from_int(decl_u64, init_int, rint("4294967295"))
               .ok,
           "u64 widen small lit");
    const auto big = d::u64_widening_from_int(decl_u64, init_int,
                                              rint("4294967296"));
    expect(!big.ok && big.is_literal, "u64 widen big lit");
    Expr nm2; nm2.node = NameExpr{"z"};
    expect(d::u64_widening_from_int(decl_u64, init_int, nm2).ok,
           "u64 widen nonliteral");
    Expr neg2; neg2.node = UnaryExpr{TokenKind::Minus,
                                     std::make_unique<Expr>(rint("5"))};
    const auto negc = d::u64_widening_from_int(decl_u64, init_int, neg2);
    expect(!negc.ok && negc.is_literal, "u64 widen negated");
    ty::Type decl_int{ty::TypeKind::Int};
    expect(!d::u64_widening_from_int(decl_int, init_int, rint("1")).ok,
           "u64 widen wrong decl");
    ArrayLiteralExpr rep;
    rep.value = std::make_unique<Expr>(rint("0")); rep.count_lexeme = "3";
    Expr rep_e; rep_e.node = std::move(rep);
    expect(d::is_array_repeat_int_literal(rep_e), "array repeat lit");
    ArrayLiteralExpr lst; lst.is_list = true;
    lst.list_elements.push_back(rint("1")); lst.list_elements.push_back(rint("2"));
    Expr lst_e; lst_e.node = std::move(lst);
    expect(d::is_array_list_int_literals(lst_e), "array list lits");
    ArrayLiteralExpr lst_bad; lst_bad.is_list = true;
    Expr nm3; nm3.node = NameExpr{"w"};
    lst_bad.list_elements.push_back(std::move(nm3));
    Expr lst_bad_e; lst_bad_e.node = std::move(lst_bad);
    expect(!d::is_array_list_int_literals(lst_bad_e), "array list bad");
    std::vector<std::string_view> chain;
    Expr nm4; nm4.node = NameExpr{"a"};
    expect(d::collect_member_chain(nm4, chain) && chain.size() == 1,
           "chain name");
    chain.clear();
    MemberExpr mem; mem.base = std::make_unique<Expr>(std::move(nm4));
    mem.member = "b";
    Expr mem_e; mem_e.node = std::move(mem);
    expect(d::collect_member_chain(mem_e, chain) && chain.size() == 2,
           "chain member");
    chain.clear();
    MemberExpr mem_null; mem_null.base = nullptr; mem_null.member = "b";
    Expr mem_null_e; mem_null_e.node = std::move(mem_null);
    expect(!d::collect_member_chain(mem_null_e, chain), "chain null base");
    expect(!d::collect_member_chain(rint("1"), chain), "chain int false");
    namespace cd = curlee::codegen::codegen_detail;
    expect(cd::narrowing_bound_literal(ty::TypeKind::U8) == "256", "nb U8");
    expect(cd::narrowing_bound_literal(ty::TypeKind::U16) == "65536",
           "nb U16");
    expect(cd::narrowing_bound_literal(ty::TypeKind::U32) == "4294967296",
           "nb U32");
    expect(cd::c_type_for_phys_element("U64") == "uint64_t", "phys c U64");
    expect(cd::c_type_for_phys_element("ZZ") == "uint32_t", "phys c fb");
    Expr nm5; nm5.node = NameExpr{"arr"};
    expect(cd::index_base_name(nm5) == "arr", "index base name");
    Expr grp2; grp2.node = GroupExpr{std::make_unique<Expr>(std::move(nm5))};
    expect(cd::index_base_name(grp2) == "arr", "index base grouped");
    expect(cd::index_base_name(rint("1")) == "?", "index base other");
    expect(cd::is_float_divmod(nullptr, 0) == false, "float divmod null");
    ty::TypeInfo info;
    info.expr_types[7] = ty::Type{ty::TypeKind::F32};
    info.expr_types[8] = ty::Type{ty::TypeKind::Int};
    expect(cd::is_float_divmod(&info, 7), "float divmod f32");
    expect(!cd::is_float_divmod(&info, 8), "float divmod int");
    expect(!cd::is_float_divmod(&info, 99), "float divmod missing");
    expect(cd::divmod_guard_text("a", "b", "m", true).find("1") !=
               std::string::npos,
           "divmod guard mod");
    curlee::parser::Program empty_prog;
    expect(cd::find_main(empty_prog) == nullptr, "find main none");
}

static vm::VmResult run_chunk(const Chunk& c)
{
    vm::VM m;
    return m.run(c, 100000);
}
static Chunk two_const_op(std::int64_t a, std::int64_t b, OpCode op)
{
    Chunk c;
    c.emit_constant(Value::int_v(a));
    c.emit_constant(Value::int_v(b));
    c.emit(op);
    c.emit(OpCode::Return);
    return c;
}
static void check_vm()
{
    const auto mn = std::numeric_limits<std::int64_t>::min();
    expect(!run_chunk(two_const_op(1, 0, OpCode::Div)).ok, "vm div zero");
    expect(!run_chunk(two_const_op(1, 0, OpCode::Mod)).ok, "vm mod zero");
    expect(!run_chunk(two_const_op(mn, -1, OpCode::Div)).ok, "vm div ovf");
    expect(!run_chunk(two_const_op(mn, -1, OpCode::Mod)).ok, "vm mod ovf");
    expect(run_chunk(two_const_op(6, 3, OpCode::Div)).ok, "vm div ok");
    expect(!run_chunk(two_const_op(1, 64, OpCode::ShiftLeft)).ok,
           "vm shift 64");
    expect(!run_chunk(two_const_op(1, -1, OpCode::ShiftRight)).ok,
           "vm shift neg");
    expect(run_chunk(two_const_op(1, 2, OpCode::ShiftLeft)).ok, "vm sh ok");
    Chunk trunc; trunc.code.push_back(static_cast<std::uint8_t>(OpCode::Constant));
    expect(!run_chunk(trunc).ok, "vm truncated constant");
    Chunk oor; oor.emit(OpCode::Constant); oor.emit_u16(5);
    oor.emit(OpCode::Return);
    expect(!run_chunk(oor).ok, "vm constant oor");
    Chunk load_oor; load_oor.emit_local(OpCode::LoadLocal, 3);
    load_oor.emit(OpCode::Return);
    expect(!run_chunk(load_oor).ok, "vm load oor");
    Chunk under; under.emit(OpCode::Add); under.emit(OpCode::Return);
    expect(!run_chunk(under).ok, "vm stack underflow");
    Chunk bool_ops = two_const_op(1, 1, OpCode::Equal);
    expect(run_chunk(bool_ops).ok, "vm equal ok");
    (void)vm::array_length_result_for_size(3, std::nullopt);
    expect(!vm::array_length_result_for_size(
                std::numeric_limits<std::size_t>::max(), std::nullopt)
                .ok,
           "array len result over");
    vm::VM m;
    Chunk simple; simple.emit_constant(Value::int_v(9));
    simple.emit(OpCode::Return);
    expect(m.run(simple).ok, "vm run no-fuel overload");
    vm::VM::Capabilities caps;
    expect(m.run(simple, caps).ok, "vm run caps overload");
}

static curlee::parser::Program prog_with(auto stmt_node)
{
    curlee::parser::Program prog;
    curlee::parser::Function fn;
    fn.name = "main";
    curlee::parser::Stmt s; s.node = std::move(stmt_node);
    fn.body.stmts.push_back(std::move(s));
    prog.functions.push_back(std::move(fn));
    return prog;
}
static void check_emitter_codegen()
{
    using namespace curlee::parser;
    using curlee::lexer::TokenKind;
    auto ret_unary = [](Expr rhs, TokenKind op) {
        return prog_with(ReturnStmt{rexpr(UnaryExpr{
            op, std::make_unique<Expr>(std::move(rhs))})});
    };
    auto ret_binary = [](Expr lhs, Expr rhs, TokenKind op) {
        return prog_with(ReturnStmt{rexpr(BinaryExpr{
            op, std::make_unique<Expr>(std::move(lhs)),
            std::make_unique<Expr>(std::move(rhs))})});
    };
    Expr fl; fl.node = FloatExpr{"1.5"};
    expect(std::holds_alternative<vm::Chunk>(
               curlee::compiler::emit_bytecode(
                   ret_unary(std::move(fl), TokenKind::Minus))),
           "emit neg float");
    Expr fl2; fl2.node = FloatExpr{"2.5"};
    Expr grp_f2;
    grp_f2.node = GroupExpr{std::make_unique<Expr>(std::move(fl2))};
    expect(std::holds_alternative<vm::Chunk>(
               curlee::compiler::emit_bytecode(
                   ret_unary(std::move(grp_f2), TokenKind::Minus))),
           "emit neg grouped float");
    Expr fl3; fl3.node = FloatExpr{"1.5"};
    expect(std::holds_alternative<vm::Chunk>(
               curlee::compiler::emit_bytecode(
                   ret_binary(std::move(fl3), rint("2"), TokenKind::Plus))),
           "emit float plus int");
    Expr fl4; fl4.node = FloatExpr{"1.5"};
    const auto bad_float_op = curlee::compiler::emit_bytecode(
        ret_binary(std::move(fl4), rint("2"), TokenKind::Percent));
    expect(std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
               bad_float_op),
           "emit float bad op diag");
    Expr phys; phys.node = PhysExpr{"U32", "0x1000"};
    expect(std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
               curlee::compiler::emit_bytecode(
                   ret_unary(std::move(phys), TokenKind::Minus))),
           "emit neg phys diag");
    curlee::parser::Program cg;
    curlee::parser::Function main_fn;
    main_fn.name = "main";
    main_fn.return_type = TypeName{}; main_fn.return_type->name = "Int";
    curlee::parser::Stmt rs; rs.node = ReturnStmt{rint("0")};
    main_fn.body.stmts.push_back(std::move(rs));
    cg.functions.push_back(std::move(main_fn));
    expect(std::holds_alternative<std::string>(
               curlee::codegen::codegen_freestanding_c(cg)),
           "codegen main int");
}

int main()
{
    check_type_eq();
    check_value_eq();
    check_helpers();
    check_type_helpers_ast();
    check_vm();
    check_emitter_codegen();
    std::cout << "coverage_r10_vm_types_compiler_codegen_tests: passed\n";
    return 0;
}
