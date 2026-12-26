// SPDX-License-Identifier: Apache-2.0
//
// Coverage for v1.12 container types/value/VM/type-checker/walker/verifier
// edge cases (issue #390).
#include <cstdlib>
#include <curlee/codegen/codegen.h>
#include <curlee/compiler/emitter.h>
#include <curlee/lexer/lexer.h>
#include <curlee/lexer/token.h>
#include <curlee/parser/ast.h>
#include <curlee/parser/parser.h>
#include <curlee/resolver/resolver.h>
#include <curlee/source/source_file.h>
#include <curlee/types/type.h>
#include <curlee/types/type_check.h>
#include <curlee/verification/checker.h>
#include <curlee/verification/total_expr_pred.h>
#include <curlee/vm/bytecode.h>
#include <curlee/vm/value.h>
#include <curlee/vm/vm.h>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace vm = curlee::vm;

namespace
{

using Diags = std::vector<curlee::diag::Diagnostic>;

[[noreturn]] void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

void expect(bool cond, const std::string& msg)
{
    if (!cond)
    {
        fail(msg);
    }
}

curlee::parser::Program parse_or_fail(std::string_view src,
                                      const std::string& what)
{
    const auto lexed = curlee::lexer::lex(src);
    expect(!std::holds_alternative<curlee::diag::Diagnostic>(lexed),
           "lex " + what);
    const auto& toks = std::get<std::vector<curlee::lexer::Token>>(lexed);
    auto parsed = curlee::parser::parse(toks);
    expect(!std::holds_alternative<Diags>(parsed), "parse " + what);
    return std::get<curlee::parser::Program>(std::move(parsed));
}

void expect_tc_fail(std::string_view src, const std::string& needle,
                    const std::string& what)
{
    const auto prog = parse_or_fail(src, what);
    const auto res = curlee::types::type_check(prog);
    expect(std::holds_alternative<Diags>(res), "expected tc fail: " + what);
    for (const auto& d : std::get<Diags>(res))
    {
        if (d.message.find(needle) != std::string::npos)
        {
            return;
        }
    }
    fail("expected '" + needle + "' for " + what);
}

vm::VmResult run_src(std::string_view src, const std::string& what)
{
    const auto prog = parse_or_fail(src, what);
    const auto typed = curlee::types::type_check(prog);
    expect(!std::holds_alternative<Diags>(typed), "tc " + what);
    const auto& info = std::get<curlee::types::TypeInfo>(typed);
    const auto emitted = curlee::compiler::emit_bytecode(prog, &info);
    expect(!std::holds_alternative<Diags>(emitted), "emit " + what);
    vm::VM machine;
    return machine.run(std::get<vm::Chunk>(emitted));
}

vm::Chunk op_with_type(vm::OpCode op, const std::string& type_name,
                       const std::vector<vm::Value>& stack)
{
    vm::Chunk c;
    for (const auto& v : stack)
    {
        c.emit_constant(v);
    }
    const std::size_t idx = c.add_constant(vm::Value::string_v(type_name));
    c.emit(op);
    c.emit_u16(static_cast<std::uint16_t>(idx));
    c.emit(vm::OpCode::Return);
    return c;
}

vm::Chunk stack_op(vm::OpCode op, const std::vector<vm::Value>& stack)
{
    vm::Chunk c;
    for (const auto& v : stack)
    {
        c.emit_constant(v);
    }
    c.emit(op);
    c.emit(vm::OpCode::Return);
    return c;
}

void expect_chunk_err(const vm::Chunk& c, const std::string& want,
                      const std::string& what)
{
    vm::VM machine;
    const auto r = machine.run(c);
    expect(!r.ok && r.error == want,
           what + ": got '" + r.error + "', want '" + want + "'");
}

void check_type_and_value_edges()
{
    using curlee::types::Type;
    using curlee::types::TypeKind;
    using curlee::types::to_display_string;
    using curlee::types::to_string;
    expect(to_string(TypeKind::Map) == "Map", "to_string Map kind");
    expect(to_string(Type{.kind = TypeKind::Option}) == "Option", "Option");
    expect(to_string(Type{.kind = TypeKind::Result}) == "Result", "Result");
    expect(to_string(Type{.kind = TypeKind::Map}) == "Map", "Map");
    const Type m_named{.kind = TypeKind::Map,
                       .element_kind = TypeKind::Int,
                       .element_name = "Int"};
    const Type o_kind{.kind = TypeKind::Option,
                      .element_kind = TypeKind::Bool};
    const Type r_def{.kind = TypeKind::Result};
    expect(to_display_string(m_named) == "Map<Int>", "display Map<Int>");
    expect(to_display_string(o_kind) == "Option<Bool>", "Option<Bool>");
    expect(to_display_string(r_def) == "Result<Int>", "display Result<Int>");
    const Type m_diff_k{.kind = TypeKind::Map,
                        .element_kind = TypeKind::Bool,
                        .element_name = "Int"};
    const Type m_diff_n{.kind = TypeKind::Map,
                        .element_kind = TypeKind::Int,
                        .element_name = "Other"};
    expect(!(m_named == m_diff_k) && !(m_named == m_diff_n), "Map Type eq");

    using vm::Value;
    Value null_res;
    null_res.kind = vm::ValueKind::Result;
    const Value ok_res = Value::result_v(true, "Int", Value::int_v(1));
    expect(!(ok_res == null_res), "ok vs null result");
    Value opt_a = Value::option_v(true, "Int");
    Value opt_b = Value::option_v(true, "Int");
    const Value opt_ok = Value::option_v(true, "Int", Value::int_v(1));
    expect(opt_a == opt_b && !(opt_a == opt_ok) && !(opt_ok == opt_a),
           "option null-payload eq");
    Value res_a = Value::result_v(true, "Int", Value::int_v(1));
    res_a.result_value->payload = nullptr;
    Value res_b = Value::result_v(true, "Int", Value::int_v(1));
    res_b.result_value->payload = nullptr;
    expect(res_a == res_b && !(res_a == ok_res) && !(ok_res == res_a),
           "result null-payload eq");
}

void check_type_checker_vec_and_map_sad()
{
    const std::vector<std::pair<std::string, std::string>> cases = {
        {"fn main() -> Int { return __vec_len_string(5); }",
         "vec argument must be Vec<String>"},
        {"fn main() -> Int { __vec_push_string(5, \"a\"); return 0; }",
         "vec argument must be Vec<String>"},
        {"fn main() -> Int { let s: String = __vec_get_string(5, 0); "
         "return 0; }",
         "vec argument must be Vec<String>"},
        {"fn main() -> Int { __vec_set_string(5, 0, \"a\"); return 0; }",
         "vec argument must be Vec<String>"},
        {"fn main() -> Int { let v: Vec<String> = __vec_new_string(4); "
         "__vec_set_string(v, true, \"a\"); return 0; }",
         "vec index must be Int"},
        {"fn main() -> Int { let v: Vec<U64> = __vec_new_u64(4); "
         "__vec_push_u64(v, -1); return 0; }",
         "vec value must be U64"},
        {"fn main() -> Int { let v: Vec<U32> = __vec_new_u32(4); "
         "__vec_push_u32(v, 999999999999999999999999); return 0; }",
         "vec value must be U32"},
        {"fn main() -> Int { let v: Vec<Bool> = __vec_new_bool(2); "
         "return __vec_len_u8(v); }",
         "vec argument must be Vec<U8>"},
        {"fn main() -> Int { __map_has(5, \"k\"); return 0; }",
         "map argument must be Map<V>, got Int"},
        {"fn main() -> Int { __map_set_int(5, \"k\", 1); return 0; }",
         "map argument must be Map<Int>"},
        {"fn main() -> Int { let m: Map<Int> = __map_new_int(4); "
         "__map_set_int(m, 5, 1); return 0; }",
         "map key must be String"},
        {"fn main() -> Int { let m: Map<Int> = __map_new_int(4); "
         "__map_remove(m, 5); return 0; }",
         "map key must be String"},
    };
    for (const auto& [src, needle] : cases)
    {
        expect_tc_fail(src, needle, needle);
    }
}

void check_type_checker_unknown_args()
{
    const std::vector<std::string> cases = {
        "fn main() -> Int { let v: Vec<String> = __vec_new_string(nope); "
        "return 0; }",
        "fn main() -> Int { let v: Vec<String> = __vec_new_string(4); "
        "let s: String = __vec_get_string(v, nope); return 0; }",
        "fn main() -> Int { let v: Vec<String> = __vec_new_string(4); "
        "__vec_set_string(v, nope, \"a\"); return 0; }",
        "fn main() -> Int { let r: Result<Int> = __result_err_int(nope); "
        "return 0; }",
        "fn main() -> Int { return __result_unwrap(nope); }",
        "fn main() -> Int { let m: Map<Int> = __map_new_int(nope); "
        "return 0; }",
        "fn f() -> Option<Int> { let x: Int = nope?; "
        "return __option_some_int(x); } fn main() -> Int { return 0; }",
    };
    for (const auto& src : cases)
    {
        expect_tc_fail(src, "unknown name 'nope'", "unknown arg");
    }
}

void check_vm_handle_and_underflow_edges()
{
    using vm::OpCode;
    using vm::Value;
    using vm::ValueKind;
    auto null_of = [](ValueKind k) { Value v; v.kind = k; return v; };
    const Value nv = null_of(ValueKind::Vec);
    const Value no = null_of(ValueKind::Option);
    const Value nr = null_of(ValueKind::Result);
    const Value nm = null_of(ValueKind::Map);

    expect_chunk_err(op_with_type(OpCode::VecSetT, "Int", {Value::int_v(1)}),
                     "stack underflow", "set 1-item underflow");
    expect_chunk_err(op_with_type(OpCode::MapSet, "Int", {Value::int_v(1)}),
                     "stack underflow", "map set 1-item underflow");
    expect_chunk_err(stack_op(OpCode::MapRemove, {Value::string_v("k")}),
                     "stack underflow", "map remove handle missing");
    expect_chunk_err(
        op_with_type(OpCode::VecPushT, "Int", {nv, Value::int_v(1)}),
        "vec value must be Vec", "push null vec");
    expect_chunk_err(
        op_with_type(OpCode::VecSetT, "Int",
                     {nv, Value::int_v(0), Value::int_v(1)}),
        "vec value must be Vec", "set null vec");
    expect_chunk_err(stack_op(OpCode::OptionIsNone, {no}),
                     "option value must be Option<T>", "is_none null");
    expect_chunk_err(stack_op(OpCode::ResultIsErr, {nr}),
                     "result value must be Result<T>", "is_err null");
    expect_chunk_err(stack_op(OpCode::ResultUnwrapErr, {nr}),
                     "result value must be Result<T>", "unwrap_err null");
    expect_chunk_err(stack_op(OpCode::MapHas, {nm, Value::string_v("k")}),
                     "map value must be Map<V>", "map has null");
    expect_chunk_err(
        op_with_type(OpCode::MapGet, "Int",
                     {Value::int_v(1), Value::string_v("k")}),
        "map value must be Map<V>", "map get non-map");
    expect_chunk_err(
        op_with_type(OpCode::MapGet, "Int", {nm, Value::string_v("k")}),
        "map value must be Map<V>", "map get null");
    expect_chunk_err(
        op_with_type(OpCode::MapSet, "Int",
                     {Value::int_v(1), Value::string_v("k"), Value::int_v(2)}),
        "map value must be Map<V>", "map set non-map");
    expect_chunk_err(
        op_with_type(OpCode::MapSet, "Int",
                     {nm, Value::string_v("k"), Value::int_v(2)}),
        "map value must be Map<V>", "map set null");
    expect_chunk_err(stack_op(OpCode::MapRemove, {nm, Value::string_v("k")}),
                     "map value must be Map<V>", "map remove null");
}

void check_vm_vec_set_range_and_capacity()
{
    using vm::OpCode;
    using vm::Value;
    using vm::VecElementKind;
    expect_chunk_err(
        op_with_type(OpCode::VecSetT, "U16",
                     {Value::vec_v(2, VecElementKind::U16), Value::int_v(0),
                      Value::int_v(70000)}),
        "vec value out of range for U16", "set u16 overflow");
    expect_chunk_err(
        op_with_type(OpCode::VecSetT, "U32",
                     {Value::vec_v(2, VecElementKind::U32), Value::int_v(0),
                      Value::int_v(5000000000LL)}),
        "vec value out of range for U32", "set u32 overflow");
    expect_chunk_err(
        op_with_type(OpCode::VecSetT, "U64",
                     {Value::vec_v(2, VecElementKind::U64), Value::int_v(0),
                      Value::int_v(-1)}),
        "vec value out of range for U64", "set u64 negative");

    const auto cap = run_src(
        "fn main() -> Int { let v: Vec<Int> = __vec_new_int(1); "
        "__vec_push_int(v, 1); __vec_push_int(v, 2); return 0; }",
        "vec cap");
    expect(!cap.ok && cap.error == "vec capacity exceeded", "vec capacity");

    const auto cap_t = run_src(
        "fn main() -> Int { let v: Vec<U8> = __vec_new_u8(1); "
        "__vec_push_u8(v, 1); __vec_push_u8(v, 2); return 0; }",
        "vec_t cap");
    expect(!cap_t.ok && cap_t.error == "vec capacity exceeded",
           "vec_t capacity");
}

void check_vm_bounds_and_map_scan()
{
    for (const char* s : {
             "fn main() -> Int { let v: Vec<Int> = __vec_new_int(4); "
             "__vec_push_int(v, 1); return __vec_get_int(v, 1); }",
             "fn main() -> Int { let v: Vec<Int> = __vec_new_int(4); "
             "__vec_push_int(v, 1); __vec_set_int(v, -1, 2); return 0; }",
             "fn main() -> Int { let v: Vec<Int> = __vec_new_int(4); "
             "__vec_push_int(v, 1); __vec_set_int(v, 1, 2); return 0; }",
             "fn main() -> Int { let v: Vec<U8> = __vec_new_u8(4); "
             "__vec_push_u8(v, 1); let b: U8 = __vec_get_u8(v, -1); "
             "return 0; }",
             "fn main() -> Int { let v: Vec<U8> = __vec_new_u8(4); "
             "__vec_push_u8(v, 1); let b: U8 = __vec_get_u8(v, 1); "
             "return 0; }",
             "fn main() -> Int { let v: Vec<U8> = __vec_new_u8(4); "
             "__vec_push_u8(v, 1); __vec_set_u8(v, -1, 2); return 0; }",
             "fn main() -> Int { let v: Vec<U8> = __vec_new_u8(4); "
             "__vec_push_u8(v, 1); __vec_set_u8(v, 1, 2); return 0; }",
         })
    {
        const auto r = run_src(s, "vec bounds");
        expect(!r.ok && r.error == "vec index out of bounds", "vec bounds");
    }

    const auto scan = run_src(
        "fn main() -> Int { let m: Map<Int> = __map_new_int(4); "
        "__map_set_int(m, \"a\", 10); __map_set_int(m, \"b\", 20); "
        "if (!__map_has(m, \"b\")) { return 1; } "
        "let v: Int = __map_get_int(m, \"b\"); "
        "if (!__map_remove(m, \"b\")) { return 2; } "
        "return v + __map_len(m); }",
        "multi-key scan");
    expect(scan.ok && scan.value.int_value == 21, "multi-key map scan");
}

void check_try_walkers_and_misc()
{
    const auto tc_prog = parse_or_fail(
        "state File { Open, Closed }\n"
        "extern fn open() -> File<Open>;\n"
        "extern fn close(f: File<Open>) -> File<Closed>;\n"
        "extern fn sink(t: @linear Int) -> Unit;\n"
        "fn walk_try(t: @linear Int, o: Option<Int>, c: Bool) -> Option<Int> "
        "{\n"
        "  let fl: File<Open> = open();\n"
        "  let cl: File<Closed> = close(fl);\n"
        "  let a: Int = o?;\n"
        "  while (c) { let b: Int = o?; }\n"
        "  sink(t);\n"
        "  return __option_some_int(a);\n"
        "}\n"
        "fn main() -> Int { return 0; }\n",
        "try walkers");
    expect(!std::holds_alternative<Diags>(curlee::types::type_check(tc_prog)),
           "try production walkers type-check");

    const auto ver_prog = parse_or_fail(
        "fn cond_try(o: Option<Bool>, x: F64) -> Option<Int> {\n"
        "  if (o? && x < 1.0) { let b: Bool = o?; "
        "return __option_some_int(1); }\n"
        "  return __option_some_int(0);\n"
        "}\n"
        "fn main() -> Int { return 0; }\n",
        "try float cond");
    const auto ver_typed = curlee::types::type_check(ver_prog);
    expect(!std::holds_alternative<Diags>(ver_typed), "try float cond tc");
    const auto& ver_info = std::get<curlee::types::TypeInfo>(ver_typed);
    expect(!std::holds_alternative<Diags>(
               curlee::verification::verify(ver_prog, ver_info)),
           "try inside float condition degrades condition facts cleanly");

    const auto fail_prog = parse_or_fail(
        "fn need_pos(n: Int) -> Int [ requires n > 0; ] { return n; }\n"
        "fn call_try(o: Option<Int>) -> Option<Int> {\n"
        "  return __option_some_int(need_pos(o?));\n"
        "}\n"
        "fn main() -> Int { return 0; }\n",
        "try in call arg");
    const auto fail_typed = curlee::types::type_check(fail_prog);
    expect(!std::holds_alternative<Diags>(fail_typed), "try call arg tc");
    const auto& fail_info = std::get<curlee::types::TypeInfo>(fail_typed);
    expect(std::holds_alternative<Diags>(
               curlee::verification::verify(fail_prog, fail_info)),
           "try inside call argument fails verification");

    const auto eq_prog = parse_or_fail(
        "fn a(x: Int) -> Int { let y: Int = x?; return x; }\n"
        "fn b(x: Int) -> Int { return x; }\n"
        "equiv a == b;\n"
        "fn main() -> Int { return 0; }\n",
        "equiv try");
    curlee::types::TypeInfo empty_info;
    (void)curlee::verification::verify(eq_prog, empty_info);
}

void check_try_codegen_dump_token_resolver()
{
    const auto cg_prog = parse_or_fail(
        "fn slice_try(s: &[Int]) -> Int {\n"
        "  let y: Int = __option_some_int(1)?;\n"
        "  return y;\n"
        "}\n"
        "fn main() -> Int {\n"
        "  let b: Box<[Int]> = box_new::<Int>(1, 0);\n"
        "  let x: Int = __option_some_int(1)?;\n"
        "  box_free(b);\n"
        "  return x;\n"
        "}\n",
        "try codegen");
    expect(curlee::parser::dump(cg_prog).find("try(") != std::string::npos,
           "parser dump contains try(");
    curlee::types::TypeInfo info;
    expect(std::holds_alternative<Diags>(
               curlee::codegen::codegen_freestanding_c(cg_prog, &info)),
           "freestanding codegen rejects try");
    expect(curlee::lexer::to_string(curlee::lexer::TokenKind::Question) ==
               "question",
           "TokenKind::Question stringify");

    curlee::parser::Expr null_try;
    null_try.node = curlee::parser::TryExpr{.operand = nullptr};
    curlee::verification::NameSet empty_names;
    expect(!curlee::verification::total_expr_to_pred(null_try, empty_names,
                                                     empty_names)
                .has_value(),
           "TryExpr has no total pred");

    curlee::parser::Program forged;
    curlee::parser::Function fn;
    fn.name = "main";
    curlee::parser::Stmt stmt;
    stmt.node = curlee::parser::ExprStmt{.expr = std::move(null_try)};
    fn.body.stmts.push_back(std::move(stmt));
    forged.functions.push_back(std::move(fn));
    const curlee::source::SourceFile sf{.path = "forged.curlee",
                                        .contents = ""};
    const auto resolved = curlee::resolver::resolve(forged, sf);
    expect(!std::holds_alternative<Diags>(resolved),
           "forged null TryExpr resolves");
}

} // namespace

int main()
{
    check_type_and_value_edges();
    check_type_checker_vec_and_map_sad();
    check_type_checker_unknown_args();
    check_vm_handle_and_underflow_edges();
    check_vm_vec_set_range_and_capacity();
    check_vm_bounds_and_map_scan();
    check_try_walkers_and_misc();
    check_try_codegen_dump_token_resolver();
    std::cout << "coverage_v112_containers_try_tests: all passed\n";
    return 0;
}
