// SPDX-License-Identifier: Apache-2.0
// VM/runtime tests for issue #390: general `Vec<T>`, `Option<T>`,
// `Result<T>`, string-keyed `Map<V>` and postfix `?`. Covers value
// equality/display, the full pipeline happy paths per element kind, the
// `?` propagation paths, every VM error arm via hand-built chunks, and
// the emitter's direct-unit paths (no type info, bad shapes).
#include <cstdlib>
#include <curlee/codegen/codegen.h>
#include <curlee/compiler/emitter.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/ast.h>
#include <curlee/parser/ast_walk.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include <curlee/vm/bytecode.h>
#include <curlee/vm/value.h>
#include <curlee/vm/vm.h>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace vm = curlee::vm;

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static curlee::parser::Program parse_or_fail(std::string_view source,
                                             const std::string& what)
{
    const auto lexed = curlee::lexer::lex(source);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        fail("lex failed for " + what);
    }
    const auto& tokens = std::get<std::vector<curlee::lexer::Token>>(lexed);
    auto parsed = curlee::parser::parse(tokens);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(parsed))
    {
        fail("parse failed for " + what);
    }
    return std::get<curlee::parser::Program>(std::move(parsed));
}

// Full pipeline without imports: lex -> parse -> type-check -> emit (with
// TypeInfo, as the CLI does) -> run on the VM.
static vm::VmResult run_source(std::string_view source,
                               const std::string& what)
{
    auto program = parse_or_fail(source, what);
    const auto typed = curlee::types::type_check(program);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(typed))
    {
        fail("type check failed for " + what);
    }
    const auto& info = std::get<curlee::types::TypeInfo>(typed);
    const auto emitted = curlee::compiler::emit_bytecode(program, &info);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(emitted))
    {
        fail("emission failed for " + what);
    }
    vm::VM machine;
    return machine.run(std::get<vm::Chunk>(std::move(emitted)));
}

static void expect_int(std::string_view source, std::int64_t want,
                       const std::string& what)
{
    const auto res = run_source(source, what);
    if (!res.ok || res.value.kind != vm::ValueKind::Int ||
        res.value.int_value != want)
    {
        fail("expected " + std::to_string(want) + " for " + what + ": " +
             res.error);
    }
}

static void expect_run_error(std::string_view source,
                             const std::string& needle,
                             const std::string& what)
{
    const auto res = run_source(source, what);
    if (res.ok || res.error.find(needle) == std::string::npos)
    {
        fail("expected runtime error '" + needle + "' for " + what +
             " (got ok=" + (res.ok ? "1" : "0") + " '" + res.error + "')");
    }
}

// A chunk running one operand-carrying container opcode: the u16 operand
// names `type_name` through a string constant.
static vm::Chunk chunk_with_operand(vm::OpCode op,
                                    const std::string& type_name)
{
    vm::Chunk c;
    const std::size_t idx = c.add_constant(vm::Value::string_v(type_name));
    c.emit(op);
    c.emit_u16(static_cast<std::uint16_t>(idx));
    c.emit(vm::OpCode::Return);
    return c;
}

static void expect_chunk_error(const vm::Chunk& chunk,
                               const std::string& needle,
                               const std::string& what)
{
    vm::VM machine;
    const auto res = machine.run(chunk);
    if (res.ok || res.error != needle)
    {
        fail("expected chunk error '" + needle + "' for " + what +
             " (got ok=" + (res.ok ? "1" : "0") + " '" + res.error + "')");
    }
}

static void check_value_equality()
{
    using vm::Value;
    using vm::ValueKind;
    // Option equality: presence, spelling, payload.
    if (!(Value::option_v(true, "Int", Value::int_v(1)) ==
          Value::option_v(true, "Int", Value::int_v(1))))
    {
        fail("option some equality");
    }
    if (Value::option_v(true, "Int", Value::int_v(1)) ==
        Value::option_v(true, "Int", Value::int_v(2)))
    {
        fail("option payload inequality");
    }
    if (Value::option_v(true, "Int", Value::int_v(1)) ==
        Value::option_v(false, "Int"))
    {
        fail("option presence inequality");
    }
    if (Value::option_v(true, "Int", Value::int_v(1)) ==
        Value::option_v(true, "Bool", Value::bool_v(true)))
    {
        fail("option spelling inequality");
    }
    if (!(Value::option_v(false, "Int") == Value::option_v(false, "Int")))
    {
        fail("option none equality");
    }
    if (!(Value{} == Value{}))
    {
        fail("unit equality");
    }
    // Null handles compare null-only.
    Value null_opt;
    null_opt.kind = ValueKind::Option;
    Value null_opt2;
    null_opt2.kind = ValueKind::Option;
    if (!(null_opt == null_opt2))
    {
        fail("null option equality");
    }
    if (null_opt == Value::option_v(false, "Int"))
    {
        fail("null vs some option inequality");
    }
    if (Value::option_v(false, "Int") == null_opt)
    {
        fail("option vs null inequality");
    }
    // Result equality: status, spelling, message, payload.
    if (!(Value::result_v(true, "Int", Value::int_v(1)) ==
          Value::result_v(true, "Int", Value::int_v(1))))
    {
        fail("result ok equality");
    }
    if (Value::result_v(true, "Int", Value::int_v(1)) ==
        Value::result_v(false, "Int", Value::unit_v(), "x"))
    {
        fail("result status inequality");
    }
    if (Value::result_v(false, "Int", Value::unit_v(), "x") ==
        Value::result_v(false, "Int", Value::unit_v(), "y"))
    {
        fail("result message inequality");
    }
    if (Value::result_v(false, "Int", Value::unit_v(), "x") ==
        Value::result_v(false, "Bool", Value::unit_v(), "x"))
    {
        fail("result spelling inequality");
    }
    if (Value::result_v(true, "Int", Value::int_v(1)) ==
        Value::result_v(true, "Int", Value::int_v(2)))
    {
        fail("result payload inequality");
    }
    Value null_res;
    null_res.kind = ValueKind::Result;
    Value null_res2;
    null_res2.kind = ValueKind::Result;
    if (!(null_res == null_res2))
    {
        fail("null result equality");
    }
    if (null_res == Value::result_v(true, "Int", Value::int_v(1)))
    {
        fail("null vs ok result inequality");
    }
    // Map equality: spelling, capacity, entries in order.
    Value m1 = Value::map_v("Int", 8);
    m1.map_value->items.emplace_back("a", Value::int_v(1));
    Value m2 = Value::map_v("Int", 8);
    m2.map_value->items.emplace_back("a", Value::int_v(1));
    if (!(m1 == m2))
    {
        fail("map equality");
    }
    Value m3 = Value::map_v("Int", 8);
    m3.map_value->items.emplace_back("a", Value::int_v(2));
    if (m1 == m3)
    {
        fail("map value inequality");
    }
    Value m4 = Value::map_v("Bool", 8);
    m4.map_value->items.emplace_back("a", Value::bool_v(true));
    if (m1 == m4)
    {
        fail("map spelling inequality");
    }
    Value m5 = Value::map_v("Int", 4);
    m5.map_value->items.emplace_back("a", Value::int_v(1));
    if (m1 == m5)
    {
        fail("map capacity inequality");
    }
    Value null_map;
    null_map.kind = ValueKind::Map;
    Value null_map2;
    null_map2.kind = ValueKind::Map;
    if (!(null_map == null_map2))
    {
        fail("null map equality");
    }
    if (null_map == m1 || m1 == null_map)
    {
        fail("null vs live map inequality");
    }
    if (Value::int_v(1) == Value::bool_v(true))
    {
        fail("cross-kind inequality");
    }
}

static void check_value_display()
{
    using vm::Value;
    // Every VecElementKind spelling renders (covers vec_kind_spelling).
    const std::vector<std::pair<vm::VecElementKind, std::string>> kinds = {
        {vm::VecElementKind::Int, "Vec<Int>(len=0/3)"},
        {vm::VecElementKind::Bool, "Vec<Bool>(len=0/3)"},
        {vm::VecElementKind::String, "Vec<String>(len=0/3)"},
        {vm::VecElementKind::U8, "Vec<U8>(len=0/3)"},
        {vm::VecElementKind::U16, "Vec<U16>(len=0/3)"},
        {vm::VecElementKind::U32, "Vec<U32>(len=0/3)"},
        {vm::VecElementKind::U64, "Vec<U64>(len=0/3)"},
        {vm::VecElementKind::F32, "Vec<F32>(len=0/3)"},
        {vm::VecElementKind::F64, "Vec<F64>(len=0/3)"},
    };
    for (const auto& [kind, want] : kinds)
    {
        if (vm::to_string(Value::vec_v(3, kind)) != want)
        {
            fail("vec display for " + want);
        }
    }
    if (vm::to_string(Value::option_v(true, "Int", Value::int_v(7))) !=
        "Option<Int>(some=7)")
    {
        fail("option some display");
    }
    if (vm::to_string(Value::option_v(false, "Int")) != "Option<Int>(none)")
    {
        fail("option none display");
    }
    if (vm::to_string(Value::result_v(true, "String",
                                      Value::string_v("ok"))) !=
        "Result<String>(ok=ok)")
    {
        fail("result ok display");
    }
    if (vm::to_string(Value::result_v(false, "Int", Value::unit_v(),
                                      "bad")) != "Result<Int>(err=bad)")
    {
        fail("result err display");
    }
    Value m = Value::map_v("Bool", 5);
    if (vm::to_string(m) != "Map<Bool>(len=0/5)")
    {
        fail("map display");
    }
    vm::Value null_opt;
    null_opt.kind = vm::ValueKind::Option;
    if (vm::to_string(null_opt) != "Option<?>(null)")
    {
        fail("null option display");
    }
    vm::Value null_res;
    null_res.kind = vm::ValueKind::Result;
    if (vm::to_string(null_res) != "Result<?>(null)")
    {
        fail("null result display");
    }
    vm::Value null_map;
    null_map.kind = vm::ValueKind::Map;
    if (vm::to_string(null_map) != "Map<?>(null)")
    {
        fail("null map display");
    }
    // Some with a null payload and Ok with a null payload render safely.
    vm::Value some_null = Value::option_v(true, "Int");
    some_null.option_value->payload = nullptr;
    if (vm::to_string(some_null) != "Option<Int>(none)")
    {
        fail("some-null display");
    }
    vm::Value ok_null = Value::result_v(true, "Int", Value::unit_v());
    ok_null.result_value->payload = nullptr;
    if (vm::to_string(ok_null) != "Result<Int>(ok=<null>)")
    {
        fail("ok-null display");
    }
    // Null-payload equality: two Some values with null payloads are equal,
    // mixed null/non-null payloads are not.
    vm::Value some_null2 = Value::option_v(true, "Int");
    some_null2.option_value->payload = nullptr;
    if (!(some_null == some_null2))
    {
        fail("some-null equality");
    }
    if (some_null == Value::option_v(true, "Int", Value::int_v(1)))
    {
        fail("some-null vs payload inequality");
    }
    vm::Value ok_null2 = Value::result_v(true, "Int", Value::unit_v());
    ok_null2.result_value->payload = nullptr;
    if (!(ok_null == ok_null2))
    {
        fail("ok-null equality");
    }
}

struct KindCase
{
    std::string_view kind;
    std::string_view suffix;
    std::string_view lit;
};

static constexpr KindCase kKinds[] = {
    {"Int", "int", "7"},
    {"Bool", "bool", "true"},
    {"String", "string", "\"hi\""},
    {"U8", "u8", "7"},
    {"U16", "u16", "7"},
    {"U32", "u32", "7"},
    {"U64", "u64", "7"},
    {"F32", "f32", "f32(0.5)"},
    {"F64", "f64", "0.5"},
};

static void check_vec_pipeline()
{
    for (const auto& k : kKinds)
    {
        // Int/U8/U16/U32 widen in arithmetic; U64 does not, so only the
        // widening kinds return payload + len.
        const bool widening = std::string(k.kind) == "Int" ||
                              std::string(k.kind) == "U8" ||
                              std::string(k.kind) == "U16" ||
                              std::string(k.kind) == "U32";
        const std::string get_check =
            widening
                ? "  return __vec_get_" + std::string(k.suffix) + "(v, 0) + " +
                      "__vec_len_" + std::string(k.suffix) + "(v);\n"
                : "  __vec_set_" + std::string(k.suffix) + "(v, 0, " +
                      std::string(k.lit) + ");\n" +
                      "  return __vec_len_" + std::string(k.suffix) +
                      "(v);\n";
        const std::string src =
            "fn main() -> Int {\n"
            "  let v: Vec<" +
            std::string(k.kind) + "> = __vec_new_" + std::string(k.suffix) +
            "(4);\n"
            "  __vec_push_" +
            std::string(k.suffix) + "(v, " + std::string(k.lit) + ");\n" +
            get_check + "}\n";
        // Widening Int-likes return payload + len (7 + 1); the rest return
        // len (1).
        expect_int(src, widening ? 8 : 1,
                   "Vec pipeline " + std::string(k.kind));
    }
    // String payloads flow through push/get/set (comparisons are
    // Int-only, so the length is the observable).
    expect_int("fn main() -> Int {\n"
               "  let v: Vec<String> = __vec_new_string(4);\n"
               "  __vec_push_string(v, \"hi\");\n"
               "  __vec_push_string(v, \"yo\");\n"
               "  __vec_set_string(v, 0, __vec_get_string(v, 1));\n"
               "  let s: String = __vec_get_string(v, 0);\n"
               "  return __vec_len_string(v);\n"
               "}\n",
               2, "Vec<String> round trip");
}

static void check_option_pipeline()
{
    for (const auto& k : kKinds)
    {
        const std::string src =
            "fn main() -> Int {\n"
            "  let o: Option<" +
            std::string(k.kind) + "> = __option_some_" +
            std::string(k.suffix) + "(" + std::string(k.lit) + ");\n" +
            "  let n: Option<" + std::string(k.kind) + "> = __option_none_" +
            std::string(k.suffix) +
            "();\n"
            "  if (__option_is_some(o)) {\n"
            "    if (__option_is_none(n)) {\n"
            "      if (__option_is_some(n)) {\n"
            "        return 0;\n"
            "      }\n"
            "      return 1;\n"
            "    }\n"
            "  }\n"
            "  return 0;\n"
            "}\n";
        expect_int(src, 1, "Option pipeline " + std::string(k.kind));
    }
    expect_run_error("fn main() -> Int {\n"
                     "  let o: Option<Int> = __option_none_int();\n"
                     "  return __option_unwrap(o);\n"
                     "}\n",
                     "option unwrap on None", "unwrap None");
}

static void check_result_pipeline()
{
    for (const auto& k : kKinds)
    {
        const std::string src =
            "fn main() -> Int {\n"
            "  let r: Result<" +
            std::string(k.kind) + "> = __result_ok_" +
            std::string(k.suffix) + "(" + std::string(k.lit) + ");\n" +
            "  let e: Result<" + std::string(k.kind) + "> = __result_err_" +
            std::string(k.suffix) +
            "(\"boom\");\n"
            "  let u: " + std::string(k.kind) +
            " = __result_unwrap(r);\n" +
            "  let m: String = __result_unwrap_err(e);\n" +
            "  if (__result_is_ok(r)) {\n"
            "    if (__result_is_err(e)) {\n"
            "      return 1;\n"
            "    }\n"
            "  }\n"
            "  return 0;\n"
            "}\n";
        expect_int(src, 1, "Result pipeline " + std::string(k.kind));
    }
    expect_run_error("fn main() -> Int {\n"
                     "  let r: Result<Int> = __result_err_int(\"bad\");\n"
                     "  return __result_unwrap(r);\n"
                     "}\n",
                     "bad", "unwrap Err reports message");
    expect_run_error("fn main() -> Int {\n"
                     "  let r: Result<Int> = __result_err_int(\"\");\n"
                     "  return __result_unwrap(r);\n"
                     "}\n",
                     "result unwrap on Err", "unwrap empty Err");
    expect_run_error("fn main() -> String {\n"
                     "  let r: Result<Int> = __result_ok_int(1);\n"
                     "  return __result_unwrap_err(r);\n"
                     "}\n",
                     "result unwrap_err on Ok", "unwrap_err on Ok");
}

static void check_map_pipeline()
{
    for (const auto& k : kKinds)
    {
        const std::string src =
            "fn main() -> Int {\n"
            "  let m: Map<" +
            std::string(k.kind) + "> = __map_new_" +
            std::string(k.suffix) +
            "(8);\n"
            "  __map_set_" +
            std::string(k.suffix) + "(m, \"k\", " + std::string(k.lit) + ");\n" +
            "  __map_set_" + std::string(k.suffix) +
            "(m, \"k\", " + std::string(k.lit) + ");\n" +
            "  if (__map_has(m, \"k\")) {\n"
            "    if (__map_remove(m, \"k\")) {\n"
            "      if (__map_has(m, \"k\")) {\n"
            "        return 0;\n"
            "      }\n"
            "      return __map_len(m);\n"
            "    }\n"
            "  }\n"
            "  return 0;\n"
            "}\n";
        // Replace keeps one entry; remove empties it: len 0.
        expect_int(src, 0, "Map pipeline " + std::string(k.kind));
    }
    expect_run_error("fn main() -> Int {\n"
                     "  let m: Map<Int> = __map_new_int(4);\n"
                     "  return __map_get_int(m, \"missing\");\n"
                     "}\n",
                     "map key not found: 'missing'", "map missing key");
    expect_run_error("fn main() -> Int {\n"
                     "  let v: Vec<Int> = __vec_new_int(1);\n"
                     "  __vec_push_int(v, 1);\n"
                     "  __vec_push_int(v, 2);\n"
                     "  return 0;\n"
                     "}\n",
                     "vec capacity exceeded", "vec over capacity");
    expect_run_error("fn main() -> Int {\n"
                     "  let m: Map<Int> = __map_new_int(1);\n"
                     "  __map_set_int(m, \"a\", 1);\n"
                     "  __map_set_int(m, \"b\", 2);\n"
                     "  return 0;\n"
                     "}\n",
                     "map capacity exceeded", "map over capacity");
    expect_run_error("fn main() -> Int {\n"
                     "  let v: Vec<Int> = __vec_new_int(4);\n"
                     "  __vec_push_int(v, 1);\n"
                     "  return __vec_get_int(v, 5);\n"
                     "}\n",
                     "vec index out of bounds", "vec get OOB");
}

static void check_try_pipeline()
{
    // Some-path unwraps; None-path early-returns the propagated None.
    expect_int("fn bump(o: Option<Int>) -> Option<Int> {\n"
               "  let x: Int = o? + 1;\n"
               "  return __option_some_int(x);\n"
               "}\n"
               "fn main() -> Int {\n"
               "  let a: Option<Int> = bump(__option_some_int(41));\n"
               "  let b: Option<Int> = bump(__option_none_int());\n"
               "  if (__option_is_none(b)) {\n"
               "    return __option_unwrap(a);\n"
               "  }\n"
               "  return 0;\n"
               "}\n",
               42, "try Some/None propagation");
    // Err-path propagates the message through nested `?`.
    expect_int("fn inner(ok: Bool) -> Result<Int> {\n"
               "  if (ok) {\n"
               "    return __result_ok_int(40);\n"
               "  }\n"
               "  return __result_err_int(\"bad\");\n"
               "}\n"
               "fn outer(ok: Bool) -> Result<Int> {\n"
               "  let x: Int = inner(ok)?;\n"
               "  return __result_ok_int(x + 2);\n"
               "}\n"
               "fn main() -> Int {\n"
               "  let a: Result<Int> = outer(true);\n"
               "  let b: Result<Int> = outer(false);\n"
               "  if (__result_is_err(b)) {\n"
               "    let m: String = __result_unwrap_err(b);\n"
               "    return __result_unwrap(a);\n"
               "  }\n"
               "  return 0;\n"
               "}\n",
               42, "try Ok/Err propagation");
}

// Operand-carrying opcode with stack values pushed first, then the
// string-constant operand, then Return.
static vm::Chunk op_with_type(vm::OpCode op, const std::string& type,
                              std::vector<vm::Value> stack_vals)
{
    vm::Chunk c;
    for (auto& v : stack_vals)
    {
        c.emit_constant(std::move(v));
    }
    const std::size_t idx = c.add_constant(vm::Value::string_v(type));
    c.emit(op);
    c.emit_u16(static_cast<std::uint16_t>(idx));
    c.emit(vm::OpCode::Return);
    return c;
}

// Stack values followed directly by the opcode (for observer opcodes
// that read no operand).
static vm::Chunk stack_only(vm::OpCode op,
                            std::vector<vm::Value> stack_vals)
{
    vm::Chunk c;
    for (auto& v : stack_vals)
    {
        c.emit_constant(std::move(v));
    }
    c.emit(op);
    c.emit(vm::OpCode::Return);
    return c;
}

// One truncated-operand chunk per operand-carrying opcode: the shared
// operand reader fails before any pop, so each opcode reports its own
// "invalid X element type" diagnostic.
static void check_truncated_operands()
{
    using vm::OpCode;
    const std::vector<std::pair<OpCode, std::string>> cases = {
        {OpCode::VecNewT, "invalid vec element type"},
        {OpCode::VecLenT, "invalid vec element type"},
        {OpCode::VecPushT, "invalid vec element type"},
        {OpCode::VecGetT, "invalid vec element type"},
        {OpCode::VecSetT, "invalid vec element type"},
        {OpCode::OptionSome, "invalid option element type"},
        {OpCode::OptionNone, "invalid option element type"},
        {OpCode::ResultOk, "invalid result element type"},
        {OpCode::ResultErr, "invalid result element type"},
        {OpCode::MapNew, "invalid map element type"},
        {OpCode::MapGet, "invalid map element type"},
        {OpCode::MapSet, "invalid map element type"},
    };
    for (const auto& [op, want] : cases)
    {
        vm::Chunk c;
        c.emit(op);
        c.emit(vm::OpCode::Return);
        expect_chunk_error(c, want, "truncated operand");
    }
    // The shared reader also rejects a non-string constant and an
    // unknown spelling (covered once; the reader is shared).
    {
        vm::Chunk c;
        const std::size_t idx = c.add_constant(vm::Value::int_v(0));
        c.emit(vm::OpCode::VecNewT);
        c.emit_u16(static_cast<std::uint16_t>(idx));
        c.emit(vm::OpCode::Return);
        expect_chunk_error(c, "invalid vec element type", "non-string operand");
    }
    {
        vm::Chunk c = chunk_with_operand(vm::OpCode::VecNewT, "Nope");
        c.code.insert(c.code.begin(),
                      {static_cast<std::uint8_t>(vm::OpCode::Constant), 0,
                       0});
        expect_chunk_error(c, "invalid vec element type", "unknown spelling");
    }
}

static vm::Value null_vec()
{
    vm::Value v;
    v.kind = vm::ValueKind::Vec;
    return v;
}

static vm::Value null_option()
{
    vm::Value v;
    v.kind = vm::ValueKind::Option;
    return v;
}

static vm::Value null_result()
{
    vm::Value v;
    v.kind = vm::ValueKind::Result;
    return v;
}

static vm::Value null_map()
{
    vm::Value v;
    v.kind = vm::ValueKind::Map;
    return v;
}

// Chunks with a valid operand but a short stack: underflow arms.
static void check_underflow_arms()
{
    using vm::OpCode;
    // Bare opcode: every pop missing.
    for (const auto op :
         {OpCode::VecLenT, OpCode::VecGetT, OpCode::VecSetT,
          OpCode::VecPushT, OpCode::OptionSome, OpCode::OptionIsSome,
          OpCode::OptionIsNone, OpCode::OptionUnwrap, OpCode::ResultOk,
          OpCode::ResultErr, OpCode::ResultIsOk, OpCode::ResultIsErr,
          OpCode::ResultUnwrap, OpCode::ResultUnwrapErr, OpCode::MapLen,
          OpCode::MapHas, OpCode::MapGet, OpCode::MapSet, OpCode::MapRemove})
    {
        vm::Chunk c;
        // A valid operand where the opcode reads one, so the failure is
        // the pop, not the operand.
        const std::size_t idx = c.add_constant(vm::Value::string_v("Int"));
        c.emit(op);
        if (op == OpCode::VecNewT || op == OpCode::VecLenT ||
            op == OpCode::VecPushT || op == OpCode::VecGetT ||
            op == OpCode::VecSetT || op == OpCode::OptionSome ||
            op == OpCode::OptionNone || op == OpCode::ResultOk ||
            op == OpCode::ResultErr || op == OpCode::MapNew ||
            op == OpCode::MapGet || op == OpCode::MapSet)
        {
            c.emit_u16(static_cast<std::uint16_t>(idx));
        }
        c.emit(vm::OpCode::Return);
        expect_chunk_error(c, "stack underflow", "bare opcode underflow");
    }
    // One value present, handle missing (middle of the `||` chain).
    {
        vm::Chunk c = op_with_type(OpCode::VecPushT, "Int",
                                   {vm::Value::int_v(1)});
        expect_chunk_error(c, "stack underflow", "push handle missing");
    }
    {
        vm::Chunk c =
            op_with_type(OpCode::VecGetT, "Int", {vm::Value::int_v(0)});
        expect_chunk_error(c, "stack underflow", "get handle missing");
    }
    {
        vm::Chunk c = op_with_type(OpCode::MapGet, "Int",
                                   {vm::Value::string_v("k")});
        expect_chunk_error(c, "stack underflow", "map get handle missing");
    }
    {
        vm::Chunk c = stack_only(OpCode::MapHas, {vm::Value::string_v("k")});
        expect_chunk_error(c, "stack underflow", "map has handle missing");
    }
    {
        vm::Chunk c = op_with_type(
            OpCode::VecSetT, "Int",
            {vm::Value::int_v(1), vm::Value::int_v(0)});
        expect_chunk_error(c, "stack underflow", "set handle missing");
    }
    {
        vm::Chunk c = op_with_type(
            OpCode::MapSet, "Int",
            {vm::Value::int_v(1), vm::Value::string_v("k")});
        expect_chunk_error(c, "stack underflow", "map set handle missing");
    }
    // VecNewT/OptionNone/ResultErr/MapNew underflow with valid operands.
    {
        vm::Chunk c = chunk_with_operand(OpCode::VecNewT, "Int");
        expect_chunk_error(c, "stack underflow", "vec new underflow");
    }
    {
        vm::Chunk c = chunk_with_operand(OpCode::ResultErr, "Int");
        expect_chunk_error(c, "stack underflow", "result err underflow");
    }
    {
        vm::Chunk c = chunk_with_operand(OpCode::MapNew, "Int");
        expect_chunk_error(c, "stack underflow", "map new underflow");
    }
}

// Wrong-container and null-handle guards per opcode.
static void check_handle_guards()
{
    using vm::OpCode;
    // Non-Vec value where a handle is required.
    expect_chunk_error(op_with_type(OpCode::VecLenT, "Int",
                                    {vm::Value::int_v(1)}),
                       "vec value must be Vec", "len non-vec");
    expect_chunk_error(
        op_with_type(OpCode::VecPushT, "Int",
                     {vm::Value::int_v(1), vm::Value::int_v(2)}),
        "vec value must be Vec", "push non-vec");
    expect_chunk_error(op_with_type(OpCode::VecGetT, "Int",
                                    {vm::Value::int_v(1), vm::Value::int_v(0)}),
                       "vec value must be Vec", "get non-vec");
    expect_chunk_error(op_with_type(OpCode::VecSetT, "Int",
                                    {vm::Value::int_v(1), vm::Value::int_v(0),
                                     vm::Value::int_v(2)}),
                       "vec value must be Vec", "set non-vec");
    // Null handles fail the same guard.
    expect_chunk_error(op_with_type(OpCode::VecLenT, "Int", {null_vec()}),
                       "vec value must be Vec", "len null vec");
    expect_chunk_error(op_with_type(OpCode::VecGetT, "Int",
                                    {null_vec(), vm::Value::int_v(0)}),
                       "vec value must be Vec", "get null vec");
    // Kind mismatch between handle and operand.
    expect_chunk_error(
        op_with_type(OpCode::VecLenT, "Bool",
                     {vm::Value::vec_v(2, vm::VecElementKind::Int)}),
        "vec value must be Vec<Bool>", "len kind mismatch");
    expect_chunk_error(
        op_with_type(OpCode::VecPushT, "Bool",
                     {vm::Value::vec_v(2, vm::VecElementKind::Int),
                      vm::Value::bool_v(true)}),
        "vec value must be Vec<Bool>", "push kind mismatch");
    expect_chunk_error(
        op_with_type(OpCode::VecGetT, "Bool",
                     {vm::Value::vec_v(2, vm::VecElementKind::Int),
                      vm::Value::int_v(0)}),
        "vec value must be Vec<Bool>", "get kind mismatch");
    expect_chunk_error(
        op_with_type(OpCode::VecSetT, "Bool",
                     {vm::Value::vec_v(2, vm::VecElementKind::Int),
                      vm::Value::int_v(0), vm::Value::bool_v(true)}),
        "vec value must be Vec<Bool>", "set kind mismatch");
    // Max-length and message shape guards.
    expect_chunk_error(op_with_type(OpCode::VecNewT, "Int",
                                    {vm::Value::bool_v(true)}),
                       "vec max length must be Int", "new max type");
    expect_chunk_error(op_with_type(OpCode::VecNewT, "Int",
                                    {vm::Value::int_v(-1)}),
                       "vec max length must be >= 0", "new negative max");
    expect_chunk_error(op_with_type(OpCode::VecGetT, "Int",
                                    {vm::Value::vec_v(2),
                                     vm::Value::bool_v(true)}),
                       "vec index out of bounds", "get index type");
    expect_chunk_error(op_with_type(OpCode::MapNew, "Int",
                                    {vm::Value::bool_v(true)}),
                       "map max size must be Int", "map new max type");
    expect_chunk_error(op_with_type(OpCode::MapNew, "Int",
                                    {vm::Value::int_v(-2)}),
                       "map max size must be >= 0", "map new negative max");
    expect_chunk_error(op_with_type(OpCode::ResultErr, "Int",
                                    {vm::Value::int_v(1)}),
                       "result error must be String", "err message type");
    // Observer kind guards, including null handles.
    expect_chunk_error(stack_only(OpCode::OptionIsSome, {vm::Value::int_v(1)}),
                       "option value must be Option<T>", "is_some non-option");
    expect_chunk_error(stack_only(OpCode::OptionIsSome, {null_option()}),
                       "option value must be Option<T>", "is_some null");
    expect_chunk_error(stack_only(OpCode::OptionIsNone, {vm::Value::int_v(1)}),
                       "option value must be Option<T>", "is_none non-option");
    expect_chunk_error(stack_only(OpCode::OptionUnwrap, {vm::Value::int_v(1)}),
                       "option value must be Option<T>", "unwrap non-option");
    expect_chunk_error(stack_only(OpCode::OptionUnwrap, {null_option()}),
                       "option value must be Option<T>", "unwrap null");
    {
        vm::Value corrupt = vm::Value::option_v(true, "Int");
        corrupt.option_value->payload = nullptr;
        expect_chunk_error(stack_only(OpCode::OptionUnwrap, {corrupt}),
                           "option value is corrupt", "unwrap corrupt some");
    }
    expect_chunk_error(stack_only(OpCode::ResultIsOk, {vm::Value::int_v(1)}),
                       "result value must be Result<T>", "is_ok non-result");
    expect_chunk_error(stack_only(OpCode::ResultIsOk, {null_result()}),
                       "result value must be Result<T>", "is_ok null");
    expect_chunk_error(stack_only(OpCode::ResultIsErr, {vm::Value::int_v(1)}),
                       "result value must be Result<T>", "is_err non-result");
    expect_chunk_error(stack_only(OpCode::ResultUnwrap, {vm::Value::int_v(1)}),
                       "result value must be Result<T>", "unwrap non-result");
    expect_chunk_error(stack_only(OpCode::ResultUnwrap, {null_result()}),
                       "result value must be Result<T>", "unwrap null");
    {
        vm::Value corrupt = vm::Value::result_v(true, "Int", vm::Value::unit_v());
        corrupt.result_value->payload = nullptr;
        expect_chunk_error(stack_only(OpCode::ResultUnwrap, {corrupt}),
                           "result value is corrupt", "unwrap corrupt ok");
    }
    expect_chunk_error(stack_only(OpCode::ResultUnwrapErr, {vm::Value::int_v(1)}),
                       "result value must be Result<T>", "unwrap_err non-result");
    expect_chunk_error(stack_only(OpCode::MapLen, {vm::Value::int_v(1)}),
                       "map value must be Map<V>", "map len non-map");
    expect_chunk_error(stack_only(OpCode::MapLen, {null_map()}),
                       "map value must be Map<V>", "map len null");
    expect_chunk_error(
        stack_only(OpCode::MapHas, {vm::Value::int_v(1), vm::Value::string_v("k")}),
        "map value must be Map<V>", "map has non-map");
    expect_chunk_error(
        stack_only(OpCode::MapRemove, {vm::Value::int_v(1), vm::Value::string_v("k")}),
        "map value must be Map<V>", "map remove non-map");
    // Map key shape and handle-kind guards.
    expect_chunk_error(
        op_with_type(OpCode::MapGet, "Int",
                     {vm::Value::map_v("Int", 4), vm::Value::int_v(1)}),
        "map key must be String", "map get key type");
    expect_chunk_error(
        op_with_type(OpCode::MapSet, "Int",
                     {vm::Value::map_v("Int", 4), vm::Value::int_v(1),
                      vm::Value::int_v(2)}),
        "map key must be String", "map set key type");
    expect_chunk_error(
        stack_only(OpCode::MapHas, {vm::Value::map_v("Int", 4), vm::Value::int_v(1)}),
        "map key must be String", "map has key type");
    expect_chunk_error(
        stack_only(OpCode::MapRemove, {vm::Value::map_v("Int", 4), vm::Value::int_v(1)}),
        "map key must be String", "map remove key type");
    expect_chunk_error(
        op_with_type(OpCode::MapGet, "Bool",
                     {vm::Value::map_v("Int", 4), vm::Value::string_v("k")}),
        "map value must be Map<Bool>", "map get kind mismatch");
    expect_chunk_error(
        op_with_type(OpCode::MapSet, "Bool",
                     {vm::Value::map_v("Int", 4), vm::Value::string_v("k"),
                      vm::Value::bool_v(true)}),
        "map value must be Map<Bool>", "map set kind mismatch");
}

// Index-shape guards: out-of-bounds, negative, and mistyped indices,
// plus an operand index past the constant pool.
static void check_index_guards()
{
    using vm::OpCode;
    expect_run_error("fn main() -> Int {\n"
                     "  let v: Vec<Int> = __vec_new_int(4);\n"
                     "  __vec_push_int(v, 1);\n"
                     "  return __vec_get_int(v, -1);\n"
                     "}\n",
                     "vec index out of bounds", "get negative index");
    expect_chunk_error(op_with_type(OpCode::VecSetT, "Int",
                                    {vm::Value::vec_v(2), vm::Value::bool_v(true),
                                     vm::Value::int_v(1)}),
                       "vec index out of bounds", "set bool index");
    {
        vm::Chunk c;
        c.emit(vm::OpCode::VecLenT);
        c.emit_u16(99);
        c.emit(vm::OpCode::Return);
        expect_chunk_error(c, "invalid vec element type",
                           "operand index past the pool");
    }
    // Removing a missing key reports false instead of failing.
    expect_int("fn main() -> Int {\n"
               "  let m: Map<Int> = __map_new_int(4);\n"
               "  if (__map_remove(m, \"nope\")) {\n"
               "    return 1;\n"
               "  }\n"
               "  return __map_len(m);\n"
               "}\n",
               0, "remove missing key");
}

// Payload-kind and unsigned-range guards per storing opcode.
static void check_value_guards()
{
    using vm::OpCode;
    // Kind mismatches (covers container_value_matches arms).
    expect_chunk_error(
        op_with_type(OpCode::VecPushT, "Int",
                     {vm::Value::vec_v(2), vm::Value::bool_v(true)}),
        "vec element must be Int", "push bool into Int vec");
    expect_chunk_error(
        op_with_type(OpCode::VecPushT, "Bool",
                     {vm::Value::vec_v(2, vm::VecElementKind::Bool),
                      vm::Value::int_v(1)}),
        "vec element must be Bool", "push int into Bool vec");
    expect_chunk_error(
        op_with_type(OpCode::VecPushT, "String",
                     {vm::Value::vec_v(2, vm::VecElementKind::String),
                      vm::Value::int_v(1)}),
        "vec element must be String", "push int into String vec");
    expect_chunk_error(
        op_with_type(OpCode::VecPushT, "F32",
                     {vm::Value::vec_v(2, vm::VecElementKind::F32),
                      vm::Value::int_v(1)}),
        "vec element must be F32", "push int into F32 vec");
    expect_chunk_error(
        op_with_type(OpCode::VecPushT, "F64",
                     {vm::Value::vec_v(2, vm::VecElementKind::F64),
                      vm::Value::int_v(1)}),
        "vec element must be F64", "push int into F64 vec");
    expect_chunk_error(
        op_with_type(OpCode::VecSetT, "Int",
                     {vm::Value::vec_v(2), vm::Value::int_v(0),
                      vm::Value::bool_v(true)}),
        "vec value must be Int", "set bool into Int vec");
    expect_chunk_error(
        op_with_type(OpCode::OptionSome, "Int", {vm::Value::bool_v(true)}),
        "option value must be Int", "some bool for Int");
    expect_chunk_error(
        op_with_type(OpCode::ResultOk, "String", {vm::Value::int_v(1)}),
        "result value must be String", "ok int for String");
    expect_chunk_error(
        op_with_type(OpCode::MapSet, "Bool",
                     {vm::Value::map_v("Bool", 4), vm::Value::string_v("k"),
                      vm::Value::int_v(1)}),
        "map value must be Bool", "map set int for Bool");
    // Unsigned range: every width overflows (covers the width chain).
    expect_chunk_error(
        op_with_type(OpCode::VecPushT, "U8",
                     {vm::Value::vec_v(2, vm::VecElementKind::U8),
                      vm::Value::int_v(256)}),
        "vec element out of range for U8", "push u8 overflow");
    expect_chunk_error(
        op_with_type(OpCode::VecPushT, "U16",
                     {vm::Value::vec_v(2, vm::VecElementKind::U16),
                      vm::Value::int_v(70000)}),
        "vec element out of range for U16", "push u16 overflow");
    expect_chunk_error(
        op_with_type(OpCode::VecPushT, "U32",
                     {vm::Value::vec_v(2, vm::VecElementKind::U32),
                      vm::Value::int_v(5000000000LL)}),
        "vec element out of range for U32", "push u32 overflow");
    expect_chunk_error(
        op_with_type(OpCode::VecPushT, "U64",
                     {vm::Value::vec_v(2, vm::VecElementKind::U64),
                      vm::Value::int_v(-1)}),
        "vec element out of range for U64", "push u64 negative");
    expect_chunk_error(
        op_with_type(OpCode::VecSetT, "U8",
                     {vm::Value::vec_v(2, vm::VecElementKind::U8),
                      vm::Value::int_v(0), vm::Value::int_v(-3)}),
        "vec value out of range for U8", "set u8 negative");
    expect_chunk_error(op_with_type(OpCode::OptionSome, "U16",
                                    {vm::Value::int_v(70000)}),
                       "option value out of range for U16", "some u16 overflow");
    expect_chunk_error(op_with_type(OpCode::ResultOk, "U32",
                                    {vm::Value::int_v(5000000000LL)}),
                       "result value out of range for U32", "ok u32 overflow");
    expect_chunk_error(
        op_with_type(OpCode::MapSet, "U64",
                     {vm::Value::map_v("U64", 4), vm::Value::string_v("k"),
                      vm::Value::int_v(-1)}),
        "map value out of range for U64", "map set u64 negative");
}

// Forge the operand's checked type for a `?` node found by walking `root`.
static void forge_try_operand_type(curlee::parser::Expr& root,
                                  curlee::types::TypeInfo& info,
                                  curlee::types::TypeKind kind)
{
    auto visit = [&](const curlee::parser::Expr& sub)
    {
        if (std::holds_alternative<curlee::parser::TryExpr>(sub.node))
        {
            const auto* try_expr =
                std::get_if<curlee::parser::TryExpr>(&sub.node);
            if (try_expr != nullptr && try_expr->operand != nullptr)
            {
                info.expr_types[try_expr->operand->id] =
                    curlee::types::Type{
                        .kind = kind,
                        .element_kind = curlee::types::TypeKind::Int,
                        .element_name = "Int"};
            }
        }
    };
    curlee::parser::for_each_subexpr(root, visit);
}

static void expect_emit_error(std::string_view source,
                              const std::string& needle,
                              const std::string& what)
{
    auto program = parse_or_fail(source, what);
    const auto emitted = curlee::compiler::emit_bytecode(program);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            emitted))
    {
        fail("expected emission failure for " + what);
    }
    for (const auto& d :
         std::get<std::vector<curlee::diag::Diagnostic>>(emitted))
    {
        if (d.message.find(needle) != std::string::npos)
        {
            return;
        }
    }
    fail("expected '" + needle + "' for " + what);
}

// Budget exhaustion at each charging store.
static void check_budget_guards()
{
    using vm::OpCode;
    auto tiny = []()
    {
        vm::VmRunOptions opts;
        opts.memory.max_bytes = 0;
        return opts;
    };
    auto expect_oom = [&](const vm::Chunk& chunk, const std::string& what)
    {
        vm::VM machine;
        const auto res = machine.run(chunk, 100000, vm::VM::Capabilities{},
                                     tiny());
        if (res.ok || res.error != "out of memory")
        {
            fail("expected out of memory for " + what + " (got ok=" +
                 (res.ok ? "1" : "0") + " '" + res.error + "')");
        }
    };
    expect_oom(op_with_type(OpCode::VecPushT, "Int",
                            {vm::Value::vec_v(4), vm::Value::int_v(1)}),
               "push budget");
    expect_oom(op_with_type(OpCode::OptionSome, "Int", {vm::Value::int_v(1)}),
               "some budget");
    expect_oom(op_with_type(OpCode::ResultOk, "Int", {vm::Value::int_v(1)}),
               "ok budget");
    expect_oom(op_with_type(OpCode::ResultErr, "Int",
                            {vm::Value::string_v("boom")}),
               "err budget");
    expect_oom(op_with_type(OpCode::MapSet, "Int",
                            {vm::Value::map_v("Int", 4),
                             vm::Value::string_v("k"), vm::Value::int_v(1)}),
               "map set budget");
}

// Direct emitter checks without type information (the no-checker harness):
// `?` needs checked types, unknown names stay unknown, and arities are
// enforced at emission too.
static void check_emitter_direct()
{
    // `?` without TypeInfo is a precise diagnostic, not a crash.
    {
        expect_emit_error("fn main() -> Int {\n"
                          "  let o: Option<Int> = __option_some_int(1);\n"
                          "  return __option_unwrap(o)?;\n"
                          "}\n",
                          "`?` requires type information", "try without info");
    }
    // A null operand is a precise diagnostic (forged-AST probe).
    {
        auto program = parse_or_fail(
            "fn main() -> Int {\n"
            "  return 0;\n"
            "}\n",
            "null try parse");
        auto& ret = std::get<curlee::parser::ReturnStmt>(
            program.functions[0].body.stmts[0].node);
        ret.value = curlee::parser::Expr{};
        ret.value->node = curlee::parser::TryExpr{.operand = nullptr};
        const auto emitted = curlee::compiler::emit_bytecode(program);
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                emitted))
        {
            fail("expected null-try diagnostic");
        }
        bool saw = false;
        for (const auto& d :
             std::get<std::vector<curlee::diag::Diagnostic>>(emitted))
        {
            if (d.message.find("invalid try expression") != std::string::npos)
            {
                saw = true;
            }
        }
        if (!saw)
        {
            fail("expected invalid-try diagnostic for null operand");
        }
    }
    // Unknown container names and shapes never reach an opcode.
    for (const std::string name :
         {"__vec_zzz", "__vec_sort_string", "__vec_new_zzz",
          "__option_some_zzz", "__option_none_zzz", "__result_ok_zzz",
          "__result_err_zzz", "__map_new_zzz", "__map_get_zzz",
          "__map_set_zzz"})
    {
        expect_emit_error("fn main() -> Int {\n  " + name + "(1);\n  return 0;\n}\n",
                          "unknown function", "bogus builtin " + name);
    }
    // Arity is enforced at emission for the new families.
    expect_emit_error("fn main() -> Int {\n"
                      "  __vec_push_string(__vec_new_string(2));\n"
                      "  return 0;\n"
                      "}\n",
                      "expects exactly 2 argument(s)", "emission arity");
    // `?` whose operand type is missing from TypeInfo fails closed.
    {
        auto program = parse_or_fail(
            "fn main() -> Int {\n"
            "  let o: Option<Int> = __option_some_int(1);\n"
            "  return __option_unwrap(o?);\n"
            "}\n",
            "try unknown operand parse");
        curlee::types::TypeInfo info;
        const auto emitted = curlee::compiler::emit_bytecode(program, &info);
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                emitted))
        {
            fail("expected operand-type diagnostic");
        }
        bool saw = false;
        for (const auto& d :
             std::get<std::vector<curlee::diag::Diagnostic>>(emitted))
        {
            if (d.message.find("`?` requires an Option<T> or Result<T> operand") !=
                std::string::npos)
            {
                saw = true;
            }
        }
        if (!saw)
        {
            fail("expected operand-type diagnostic for unknown try operand");
        }
    }
    // A nested emission failure inside a well-typed `?` is reported.
    {
        auto program = parse_or_fail(
            "fn main() -> Int {\n"
            "  let o: Option<Int> = __option_some_int(nope)?;\n"
            "  return 0;\n"
            "}\n",
            "try operand failure parse");
        curlee::types::TypeInfo info;
        auto& let = std::get<curlee::parser::LetStmt>(
            program.functions[0].body.stmts[0].node);
        forge_try_operand_type(let.value, info,
                               curlee::types::TypeKind::Option);
        const auto emitted = curlee::compiler::emit_bytecode(program, &info);
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                emitted))
        {
            fail("expected operand-failure diagnostic");
        }
        bool saw = false;
        for (const auto& d :
             std::get<std::vector<curlee::diag::Diagnostic>>(emitted))
        {
            if (d.message.find("unknown name 'nope'") != std::string::npos)
            {
                saw = true;
            }
        }
        if (!saw)
        {
            fail("expected nested unknown-name diagnostic");
        }
    }
    // `?` in `main` takes the Return path (covered through the
    // no-checker harness, since checked `main` cannot use `?`).
    {
        auto program = parse_or_fail(
            "fn main() -> Int {\n"
            "  let o: Option<Int> = __option_some_int(1);\n"
            "  return __option_unwrap(o?);\n"
            "}\n",
            "try in main parse");
        curlee::types::TypeInfo info;
        auto& ret = std::get<curlee::parser::ReturnStmt>(
            program.functions[0].body.stmts[1].node);
        forge_try_operand_type(*ret.value, info,
                               curlee::types::TypeKind::Option);
        const auto emitted = curlee::compiler::emit_bytecode(program, &info);
        if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                emitted))
        {
            fail("expected forged-info try emission to succeed");
        }
    }
        // A wrong-kind forged operand fails closed instead of emitting.
    {
        auto program = parse_or_fail(
            "fn main() -> Int {\n"
            "  let o: Option<Int> = __option_some_int(1);\n"
            "  return __option_unwrap(o?);\n"
            "}\n",
            "try wrong kind parse");
        curlee::types::TypeInfo info;
        auto& ret = std::get<curlee::parser::ReturnStmt>(
            program.functions[0].body.stmts[1].node);
        forge_try_operand_type(*ret.value, info,
                               curlee::types::TypeKind::Int);
        const auto emitted = curlee::compiler::emit_bytecode(program, &info);
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                emitted))
        {
            fail("expected wrong-kind diagnostic");
        }
        bool saw = false;
        for (const auto& d :
             std::get<std::vector<curlee::diag::Diagnostic>>(emitted))
        {
            if (d.message.find("`?` requires an Option<T> or Result<T> operand") !=
                std::string::npos)
            {
                saw = true;
            }
        }
        if (!saw)
        {
            fail("expected wrong-kind diagnostic for forged try operand");
        }
    }
}

// The C targets reject `?` with a precise diagnostic. The program stays
// clear of the up-front signature gates (no Option/Result parameters or
// returns) so emission reaches the `?` node: the operand's own builtin
// rejection fires first, then the `?` diagnostic.
static void check_codegen_try_rejection()
{
    for (const bool hosted : {false, true})
    {
        auto program = parse_or_fail(
            "fn main() -> Int {\n"
            "  let x: Int = __option_some_int(1)?;\n"
            "  return x;\n"
            "}\n",
            "try codegen parse");
        curlee::types::TypeInfo info;
        const auto result = hosted
                                ? curlee::codegen::codegen_hosted_c(program,
                                                                   &info)
                                : curlee::codegen::codegen_freestanding_c(
                                      program, &info);
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                result))
        {
            fail("expected C rejection of `?`");
        }
        bool saw = false;
        for (const auto& d :
             std::get<std::vector<curlee::diag::Diagnostic>>(result))
        {
            if (d.message.find("`?` is not supported in") != std::string::npos)
            {
                saw = true;
            }
        }
        if (!saw)
        {
            fail("expected C try rejection diagnostic");
        }
    }
    // A null operand is still a precise diagnostic (forged AST probe).
    {
        auto program = parse_or_fail(
            "fn main() -> Int {\n"
            "  return 0;\n"
            "}\n",
            "null try parse");
        curlee::parser::Expr root;
        root.span = program.functions[0].span;
        root.node = curlee::parser::TryExpr{.operand = nullptr};
        curlee::parser::Program probe;
        curlee::parser::Function fn;
        fn.name = "main";
        fn.span = program.functions[0].span;
        curlee::parser::Block body;
        curlee::parser::Stmt stmt;
        stmt.span = root.span;
        stmt.node = curlee::parser::ExprStmt{.expr = std::move(root)};
        body.stmts.push_back(std::move(stmt));
        body.span = root.span;
        fn.body = std::move(body);
        curlee::parser::TypeName ret;
        ret.name = "Int";
        fn.return_type = std::move(ret);
        probe.functions.push_back(std::move(fn));
        curlee::types::TypeInfo info;
        const auto result =
            curlee::codegen::codegen_freestanding_c(probe, &info);
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                result))
        {
            fail("expected null-try diagnostic");
        }
    }
}

int main()
{
    check_value_equality();
    check_value_display();
    check_vec_pipeline();
    check_option_pipeline();
    check_result_pipeline();
    check_map_pipeline();
    check_try_pipeline();
    check_truncated_operands();
    check_underflow_arms();
    check_handle_guards();
    check_index_guards();
    check_value_guards();
    check_budget_guards();
    check_emitter_direct();
    check_codegen_try_rejection();
    return 0;
}





