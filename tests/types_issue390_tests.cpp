// SPDX-License-Identifier: Apache-2.0
// Type-checker tests for issue #390: general `Vec<T>`, `Option<T>`,
// `Result<T>`, string-keyed `Map<V>` and postfix `?`. Happy paths bind
// every constructor/observer per element kind; sad paths assert the
// fail-closed diagnostics (bad element types, kind mismatches, bad `?`
// shapes, ghost/static misuse).
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/ast.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type.h>
#include <curlee/types/type_check.h>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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

static void expect_ok(std::string_view source, const std::string& what)
{
    const auto program = parse_or_fail(source, what);
    const auto typed = curlee::types::type_check(program);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(typed))
    {
        std::string messages;
        for (const auto& d :
             std::get<std::vector<curlee::diag::Diagnostic>>(typed))
        {
            messages += d.message + "\n";
        }
        fail("expected success for " + what + ":\n" + messages);
    }
}

static void expect_fail_with(std::string_view source,
                             const std::string& needle,
                             const std::string& what)
{
    const auto program = parse_or_fail(source, what);
    const auto typed = curlee::types::type_check(program);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(typed))
    {
        fail("expected failure for " + what);
    }
    for (const auto& d :
         std::get<std::vector<curlee::diag::Diagnostic>>(typed))
    {
        if (d.message.find(needle) != std::string::npos)
        {
            return;
        }
    }
    fail("expected '" + needle + "' for " + what);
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
    {"F32", "f32", "f32(1.5)"},
    {"F64", "f64", "1.5"},
};

static void check_vec_happy()
{
    for (const auto& k : kKinds)
    {
        const std::string src =
            "fn main() -> Int {\n"
            "  let v: Vec<" +
            std::string(k.kind) + "> = __vec_new_" + std::string(k.suffix) +
            "(4);\n"
            "  __vec_push_" +
            std::string(k.suffix) + "(v, " + std::string(k.lit) + ");\n" +
            "  __vec_set_" + std::string(k.suffix) + "(v, 0, " +
            std::string(k.lit) + ");\n" +
            "  let x: " + std::string(k.kind) + " = __vec_get_" +
            std::string(k.suffix) + "(v, 0);\n" +
            "  return __vec_len_" + std::string(k.suffix) + "(v);\n" +
            "}\n";
        expect_ok(src, "Vec happy " + std::string(k.kind));
    }
    expect_ok("fn main() -> Int {\n"
              "  let v: Vec = __vec_new_int(4);\n"
              "  __vec_push_int(v, 1);\n"
              "  return __vec_len_int(v);\n"
              "}\n",
              "bare Vec still means Vec<Int>");
}

static void check_option_happy()
{
    for (const auto& k : kKinds)
    {
        const std::string src =
            "fn main() -> Int {\n"
            "  let o: Option<" +
            std::string(k.kind) + "> = __option_some_" +
            std::string(k.suffix) + "(" + std::string(k.lit) + ");\n" +
            "  let u: " + std::string(k.kind) + " = __option_unwrap(o);\n" +
            "  let n: Option<" + std::string(k.kind) + "> = __option_none_" +
            std::string(k.suffix) + "();\n" +
            "  if (__option_is_some(o)) {\n" +
            "    if (__option_is_none(n)) {\n"
            "      return 1;\n"
            "    }\n"
            "  }\n"
            "  return 0;\n"
            "}\n";
        expect_ok(src, "Option happy " + std::string(k.kind));
    }
}

static void check_result_happy()
{
    for (const auto& k : kKinds)
    {
        const std::string src =
            "fn main() -> Int {\n"
            "  let r: Result<" +
            std::string(k.kind) + "> = __result_ok_" +
            std::string(k.suffix) + "(" + std::string(k.lit) + ");\n" +
            "  let e: Result<" + std::string(k.kind) + "> = __result_err_" +
            std::string(k.suffix) + "(\"boom\");\n" +
            "  let u: " + std::string(k.kind) +
            " = __result_unwrap(r);\n" +
            "  let m: String = __result_unwrap_err(e);\n" +
            "  if (__result_is_ok(r)) {\n" +
            "    if (__result_is_err(e)) {\n"
            "      return 1;\n"
            "    }\n"
            "  }\n"
            "  return 0;\n"
            "}\n";
        expect_ok(src, "Result happy " + std::string(k.kind));
    }
}

static void check_map_happy()
{
    for (const auto& k : kKinds)
    {
        const std::string src =
            "fn main() -> Int {\n"
            "  let m: Map<" +
            std::string(k.kind) + "> = __map_new_" +
            std::string(k.suffix) + "(8);\n" +
            "  __map_set_" + std::string(k.suffix) + "(m, \"k\", " +
            std::string(k.lit) + ");\n" +
            "  let u: " + std::string(k.kind) + " = __map_get_" +
            std::string(k.suffix) + "(m, \"k\");\n" +
            "  if (__map_has(m, \"k\")) {\n" +
            "    if (__map_remove(m, \"k\")) {\n"
            "      return __map_len(m);\n"
            "    }\n"
            "  }\n"
            "  return 0;\n"
            "}\n";
        expect_ok(src, "Map happy " + std::string(k.kind));
    }
}

static void check_try_happy()
{
    expect_ok("fn bump(o: Option<Int>) -> Option<Int> {\n"
              "  let x: Int = o? + 1;\n"
              "  return __option_some_int(x);\n"
              "}\n"
              "fn main() -> Int {\n"
              "  return __option_unwrap(bump(__option_some_int(41)));\n"
              "}\n",
              "try on Option with propagation");
    expect_ok("fn fallible(ok: Bool) -> Result<Int> {\n"
              "  if (ok) {\n"
              "    return __result_ok_int(1);\n"
              "  }\n"
              "  return __result_err_int(\"nope\");\n"
              "}\n"
              "fn use_it(ok: Bool) -> Result<Int> {\n"
              "  let x: Int = fallible(ok)?;\n"
              "  return __result_ok_int(x + 1);\n"
              "}\n"
              "fn main() -> Int {\n"
              "  return __result_unwrap(use_it(true));\n"
              "}\n",
              "try on Result with propagation");
    // Same container kind with a different payload type is fine: the
    // propagated None/Err inhabits every payload.
    expect_ok("fn bump(o: Option<Int>) -> Option<Bool> {\n"
              "  let x: Int = o?;\n"
              "  return __option_some_bool(true);\n"
              "}\n"
              "fn main() -> Int {\n"
              "  return 0;\n"
              "}\n",
              "try with differing payload types");
    // Assignment form joins the same path as `let`.
    expect_ok("fn bump(o: Option<Int>) -> Option<Int> {\n"
              "  let x: Int = 0;\n"
              "  x = o?;\n"
              "  return __option_some_int(x);\n"
              "}\n"
              "fn main() -> Int {\n"
              "  return 0;\n"
              "}\n",
              "try in assignment position");
}

static void check_type_name_sad()
{
    expect_fail_with("fn main() -> Int {\n"
                     "  let v: Vec<Nope> = __vec_new_int(4);\n"
                     "  return 0;\n"
                     "}\n",
                     "unsupported Vec element type 'Nope'", "Vec<Nope>");
    expect_fail_with("fn main() -> Int {\n"
                     "  let v: Vec<Unit> = __vec_new_int(4);\n"
                     "  return 0;\n"
                     "}\n",
                     "unsupported Vec element type 'Unit'", "Vec<Unit>");
    expect_fail_with("fn main() -> Int {\n"
                     "  let o: Option = __option_none_int();\n"
                     "  return 0;\n"
                     "}\n",
                     "Option requires an element type argument", "bare Option");
    expect_fail_with("fn main() -> Int {\n"
                     "  let r: Result = __result_err_int(\"x\");\n"
                     "  return 0;\n"
                     "}\n",
                     "Result requires an element type argument", "bare Result");
    expect_fail_with("fn main() -> Int {\n"
                     "  let m: Map = __map_new_int(4);\n"
                     "  return 0;\n"
                     "}\n",
                     "Map requires an element type argument", "bare Map");
    expect_fail_with("fn main() -> Int {\n"
                     "  let o: Option<Unit> = __option_none_int();\n"
                     "  return 0;\n"
                     "}\n",
                     "unsupported Option element type 'Unit'", "Option<Unit>");
    expect_fail_with("fn main() -> Int {\n"
                     "  let r: Result<Nope> = __result_err_int(\"x\");\n"
                     "  return 0;\n"
                     "}\n",
                     "unsupported Result element type 'Nope'", "Result<Nope>");
    expect_fail_with("fn main() -> Int {\n"
                     "  let m: Map<Int> = __map_new_int(4);\n"
                     "  return __map_get_bool(m, \"k\");\n"
                     "}\n",
                     "map argument must be Map<Bool>", "Map kind mismatch");
}

static void check_vec_sad()
{
    expect_fail_with("fn main() -> Int {\n"
                     "  let v: Vec<Int> = __vec_new_int(4);\n"
                     "  return __vec_len_bool(v);\n"
                     "}\n",
                     "vec argument must be Vec<Bool>", "vec len kind mismatch");
    expect_fail_with("fn main() -> Int {\n"
                     "  let v: Vec<Int> = __vec_new_int(4);\n"
                     "  __vec_push_bool(v, true);\n"
                     "  return 0;\n"
                     "}\n",
                     "vec argument must be Vec<Bool>", "vec push kind mismatch");
    expect_fail_with("fn main() -> Int {\n"
                     "  let v: Vec<String> = __vec_new_string(4);\n"
                     "  return __vec_len_int(v);\n"
                     "}\n",
                     "vec argument must be Vec<Int>", "vec len kind mismatch");
    expect_fail_with("fn main() -> Int {\n"
                     "  let v: Vec<String> = __vec_new_string(\"x\");\n"
                     "  return 0;\n"
                     "}\n",
                     "vec max length must be Int", "vec max type");
    expect_fail_with("fn main() -> Int {\n"
                     "  let v: Vec<String> = __vec_new_string(4);\n"
                     "  return __vec_get_string(v, true);\n"
                     "}\n",
                     "vec index must be Int", "vec index type");
    expect_fail_with("fn main() -> Int {\n"
                     "  let v: Vec<U8> = __vec_new_u8(4);\n"
                     "  __vec_push_u8(v, 300);\n"
                     "  return 0;\n"
                     "}\n",
                     "vec value must be U8", "vec u8 overflow literal");
    expect_fail_with("fn main() -> Int {\n"
                     "  let v: Vec<U8> = __vec_new_u8(4);\n"
                     "  let i: Int = 7;\n"
                     "  __vec_push_u8(v, i);\n"
                     "  return 0;\n"
                     "}\n",
                     "vec value must be U8", "vec u8 non-literal Int");
    expect_fail_with("fn main() -> Int {\n"
                     "  let v: Vec<String> = __vec_new_string(4);\n"
                     "  __vec_push_string(v, 1);\n"
                     "  return 0;\n"
                     "}\n",
                     "vec value must be String", "vec string value type");
    expect_fail_with("fn main() -> Int {\n"
                     "  let v: Vec<U16> = __vec_new_u16(4);\n"
                     "  __vec_set_u16(v, 0, true);\n"
                     "  return 0;\n"
                     "}\n",
                     "vec value must be U16", "vec set value type");
    expect_fail_with("fn main() -> Int {\n"
                     "  let v: Vec<String> = __vec_new_string(4);\n"
                     "  __vec_push_string(v, \"x\", \"y\");\n"
                     "  return 0;\n"
                     "}\n",
                     "expects exactly 2 argument(s)", "vec push arity");
    expect_fail_with("fn main() -> Int {\n"
                     "  let v: Vec<String> = __vec_new_zzz(4);\n"
                     "  return 0;\n"
                     "}\n",
                     "unknown function '__vec_new_zzz'", "vec unknown suffix");
    expect_fail_with("fn main() -> Int {\n"
                     "  let v: Vec<String> = __vec_sort_string(__vec_new_string(2), \"x\");\n"
                     "  return 0;\n"
                     "}\n",
                     "unknown function '__vec_sort_string'", "vec unknown op");
}

static void check_option_sad()
{
    expect_fail_with("fn main() -> Int {\n"
                     "  let o: Option<Int> = __option_some_int(1, 2);\n"
                     "  return 0;\n"
                     "}\n",
                     "expects exactly 1 argument(s)", "option some arity");
    expect_fail_with("fn main() -> Int {\n"
                     "  let o: Option<Int> = __option_some_bool(1);\n"
                     "  return 0;\n"
                     "}\n",
                     "option value must be Bool", "option some value type");
    expect_fail_with("fn main() -> Int {\n"
                     "  let o: Option<U8> = __option_some_u8(300);\n"
                     "  return 0;\n"
                     "}\n",
                     "option value must be U8", "option some u8 overflow");
    expect_fail_with("fn main() -> Int {\n"
                     "  let o: Option<Int> = __option_some_zzz(1);\n"
                     "  return 0;\n"
                     "}\n",
                     "unknown function '__option_some_zzz'", "option unknown suffix");
    expect_fail_with("fn main() -> Int {\n"
                     "  let o: Option<Int> = __option_none_int(1);\n"
                     "  return 0;\n"
                     "}\n",
                     "expects exactly 0 argument(s)", "option none arity");
    expect_fail_with("fn main() -> Int {\n"
                     "  return __option_is_some(5);\n"
                     "}\n",
                     "option argument must be Option<T>, got Int",
                     "option is_some non-option");
    expect_fail_with("fn main() -> Int {\n"
                     "  return __option_is_none(nope);\n"
                     "}\n",
                     "unknown name 'nope'", "option is_none unknown arg");
    expect_fail_with("fn main() -> Int {\n"
                     "  return __option_unwrap(5);\n"
                     "}\n",
                     "option argument must be Option<T>, got Int",
                     "option unwrap non-option");
    expect_fail_with("fn main() -> Int {\n"
                     "  return __option_unwrap(nope);\n"
                     "}\n",
                     "unknown name 'nope'", "option unwrap unknown arg");
}

static void check_result_sad()
{
    expect_fail_with("fn main() -> Int {\n"
                     "  let r: Result<Int> = __result_ok_bool(1);\n"
                     "  return 0;\n"
                     "}\n",
                     "result value must be Bool", "result ok value type");
    expect_fail_with("fn main() -> Int {\n"
                     "  let r: Result<U16> = __result_ok_u16(70000);\n"
                     "  return 0;\n"
                     "}\n",
                     "result value must be U16", "result ok u16 overflow");
    expect_fail_with("fn main() -> Int {\n"
                     "  let r: Result<Int> = __result_err_int(5);\n"
                     "  return 0;\n"
                     "}\n",
                     "result error must be String", "result err message type");
    expect_fail_with("fn main() -> Int {\n"
                     "  return __result_is_ok(5);\n"
                     "}\n",
                     "result argument must be Result<T>, got Int",
                     "result is_ok non-result");
    expect_fail_with("fn main() -> Int {\n"
                     "  return __result_is_err(nope);\n"
                     "}\n",
                     "unknown name 'nope'", "result is_err unknown arg");
    expect_fail_with("fn main() -> Int {\n"
                     "  return __result_unwrap(5);\n"
                     "}\n",
                     "result argument must be Result<T>, got Int",
                     "result unwrap non-result");
    expect_fail_with("fn main() -> Int {\n"
                     "  return __result_unwrap_err(5);\n"
                     "}\n",
                     "result argument must be Result<T>, got Int",
                     "result unwrap_err non-result");
    expect_fail_with("fn main() -> Int {\n"
                     "  return __result_unwrap_err(nope);\n"
                     "}\n",
                     "unknown name 'nope'", "result unwrap_err unknown arg");
    expect_fail_with("fn main() -> Int {\n"
                     "  let r: Result<Int> = __result_ok_zzz(1);\n"
                     "  return 0;\n"
                     "}\n",
                     "unknown function '__result_ok_zzz'", "result unknown suffix");
}

static void check_map_sad()
{
    expect_fail_with("fn main() -> Int {\n"
                     "  let m: Map<Int> = __map_new_int(\"x\");\n"
                     "  return 0;\n"
                     "}\n",
                     "map max size must be Int", "map max type");
    expect_fail_with("fn main() -> Int {\n"
                     "  let m: Map<Int> = __map_new_int(4);\n"
                     "  return __map_len(5);\n"
                     "}\n",
                     "map argument must be Map<V>, got Int", "map len non-map");
    expect_fail_with("fn main() -> Int {\n"
                     "  let m: Map<Int> = __map_new_int(4);\n"
                     "  return __map_len(nope);\n"
                     "}\n",
                     "unknown name 'nope'", "map len unknown arg");
    expect_fail_with("fn main() -> Int {\n"
                     "  let m: Map<Int> = __map_new_int(4);\n"
                     "  __map_has(m, 5);\n"
                     "  return 0;\n"
                     "}\n",
                     "map key must be String", "map has key type");
    expect_fail_with("fn main() -> Int {\n"
                     "  let m: Map<Int> = __map_new_int(4);\n"
                     "  __map_has(nope, \"k\");\n"
                     "  return 0;\n"
                     "}\n",
                     "unknown name 'nope'", "map has unknown map");
    expect_fail_with("fn main() -> Int {\n"
                     "  let m: Map<Int> = __map_new_int(4);\n"
                     "  return __map_get_int(m, 5);\n"
                     "}\n",
                     "map key must be String", "map get key type");
    expect_fail_with("fn main() -> Int {\n"
                     "  let m: Map<Int> = __map_new_int(4);\n"
                     "  __map_set_int(m, \"k\", \"v\");\n"
                     "  return 0;\n"
                     "}\n",
                     "map value must be Int", "map set value type");
    expect_fail_with("fn main() -> Int {\n"
                     "  let m: Map<U8> = __map_new_u8(4);\n"
                     "  __map_set_u8(m, \"k\", 300);\n"
                     "  return 0;\n"
                     "}\n",
                     "map value must be U8", "map set u8 overflow");
    expect_fail_with("fn main() -> Int {\n"
                     "  let m: Map<Int> = __map_new_int(4);\n"
                     "  __map_set_int(m, \"k\");\n"
                     "  return 0;\n"
                     "}\n",
                     "expects exactly 3 argument(s)", "map set arity");
    expect_fail_with("fn main() -> Int {\n"
                     "  return __map_remove(5, \"k\");\n"
                     "}\n",
                     "map argument must be Map<V>, got Int", "map remove non-map");
    expect_fail_with("fn main() -> Int {\n"
                     "  let m: Map<Int> = __map_new_zzz(4);\n"
                     "  return 0;\n"
                     "}\n",
                     "unknown function '__map_new_zzz'", "map unknown suffix");
}

static void check_try_sad()
{
    expect_fail_with("fn bump(o: Option<Int>) -> Option<Int> {\n"
                     "  let x: Int = 1;\n"
                     "  let y: Int = x?;\n"
                     "  return __option_some_int(y);\n"
                     "}\n"
                     "fn main() -> Int {\n"
                     "  return 0;\n"
                     "}\n",
                     "`?` requires an Option<T> or Result<T> operand, got Int",
                     "try on Int operand");
    expect_fail_with("fn bump(o: Option<Int>) -> Int {\n"
                     "  let x: Int = o?;\n"
                     "  return x;\n"
                     "}\n"
                     "fn main() -> Int {\n"
                     "  return 0;\n"
                     "}\n",
                     "`?` on Option<T> requires the enclosing function to return "
                     "Option<T>, got Int",
                     "try with Int enclosing return");
    expect_fail_with("fn bump(o: Option<Int>) -> Result<Int> {\n"
                     "  let x: Int = o?;\n"
                     "  return __result_ok_int(x);\n"
                     "}\n"
                     "fn main() -> Int {\n"
                     "  return 0;\n"
                     "}\n",
                     "`?` on Option<T> requires the enclosing function to return "
                     "Option<T>, got Result<Int>",
                     "try Option in Result function");
    expect_fail_with("fn bump(r: Result<Int>) -> Option<Int> {\n"
                     "  let x: Int = r?;\n"
                     "  return __option_some_int(x);\n"
                     "}\n"
                     "fn main() -> Int {\n"
                     "  return 0;\n"
                     "}\n",
                     "`?` on Result<T> requires the enclosing function to return "
                     "Result<T>, got Option<Int>",
                     "try Result in Option function");
    expect_fail_with("ghost fn g(o: Option<Int>) -> Option<Int> {\n"
                     "  let x: Int = o?;\n"
                     "  return __option_some_int(x);\n"
                     "}\n"
                     "fn main() -> Int {\n"
                     "  return 0;\n"
                     "}\n",
                     "`?` is not supported in ghost functions", "try in ghost");
    expect_fail_with("static a: [Int; 1] = [__option_some_int(1)?];\n"
                     "fn main() -> Int {\n"
                     "  return a[0];\n"
                     "}\n",
                     "`?` on Option<T> used outside of a function body",
                     "try in static initializer");
    expect_fail_with("fn main() -> Int {\n"
                     "  let o: Option<Int> = __option_some_int(41);\n"
                     "  let x: Int = o?;\n"
                     "  return x;\n"
                     "}\n",
                     "`?` on Option<T> requires the enclosing function to return "
                     "Option<T>, got Int",
                     "try in main");
}

static void check_arity_sad()
{
    // One wrong-arity call per new builtin shape: the arity gate fires
    // before any argument is checked, so bare calls suffice.
    const std::vector<std::pair<std::string, std::string>> cases = {
        {"__vec_new_string()", "expects exactly 1 argument(s)"},
        {"__vec_len_string()", "expects exactly 1 argument(s)"},
        {"__vec_push_string(__vec_new_string(2))",
         "expects exactly 2 argument(s)"},
        {"__vec_get_string(__vec_new_string(2))",
         "expects exactly 2 argument(s)"},
        {"__vec_set_string(__vec_new_string(2), 0)",
         "expects exactly 3 argument(s)"},
        {"__option_some_int()", "expects exactly 1 argument(s)"},
        {"__option_none_int(1)", "expects exactly 0 argument(s)"},
        {"__option_is_some()", "expects exactly 1 argument(s)"},
        {"__option_is_none()", "expects exactly 1 argument(s)"},
        {"__option_unwrap()", "expects exactly 1 argument(s)"},
        {"__result_ok_int()", "expects exactly 1 argument(s)"},
        {"__result_err_int()", "expects exactly 1 argument(s)"},
        {"__result_is_ok()", "expects exactly 1 argument(s)"},
        {"__result_is_err()", "expects exactly 1 argument(s)"},
        {"__result_unwrap()", "expects exactly 1 argument(s)"},
        {"__result_unwrap_err()", "expects exactly 1 argument(s)"},
        {"__map_new_int()", "expects exactly 1 argument(s)"},
        {"__map_len()", "expects exactly 1 argument(s)"},
        {"__map_has(__map_new_int(2))", "expects exactly 2 argument(s)"},
        {"__map_get_int(__map_new_int(2))", "expects exactly 2 argument(s)"},
        {"__map_set_int(__map_new_int(2), \"k\")",
         "expects exactly 3 argument(s)"},
        {"__map_remove(__map_new_int(2))", "expects exactly 2 argument(s)"},
    };
    for (const auto& [call, needle] : cases)
    {
        expect_fail_with("fn main() -> Int {\n  " + call + ";\n  return 0;\n}\n",
                         needle, "arity " + call);
    }
}

static void check_inner_failure_sad()
{
    // An unresolvable argument reports its own diagnostic without a
    // cascade: the container guards pass through.
    expect_fail_with("fn main() -> Int {\n"
                     "  let v: Vec<String> = __vec_new_string(4);\n"
                     "  return __vec_len_string(nope);\n"
                     "}\n",
                     "unknown name 'nope'", "vec len unknown arg");
    expect_fail_with("fn main() -> Int {\n"
                     "  let m: Map<Int> = __map_new_int(4);\n"
                     "  return __map_get_int(nope, \"k\");\n"
                     "}\n",
                     "unknown name 'nope'", "map get unknown map");
    expect_fail_with("fn main() -> Int {\n"
                     "  let m: Map<Int> = __map_new_int(4);\n"
                     "  return __map_get_int(m, nope);\n"
                     "}\n",
                     "unknown name 'nope'", "map get unknown key");
    expect_fail_with("fn main() -> Int {\n"
                     "  let v: Vec<String> = __vec_new_string(4);\n"
                     "  __vec_push_string(v, nope);\n"
                     "  return 0;\n"
                     "}\n",
                     "unknown name 'nope'", "vec push unknown value");
}

static void check_box_under_try()
{
    // A Box-owning call hidden under `?` is still seen by the ownership
    // walk: the nested owning call is rejected, and the consume is
    // recorded so the later free is a use-after-move error.
    expect_fail_with("fn take(b: Box<[Int]>) -> Option<Int> {\n"
                     "  box_free(b);\n"
                     "  return __option_none_int();\n"
                     "}\n"
                     "fn f(b: Box<[Int]>) -> Option<Int> {\n"
                     "  let x: Int = take(b)?;\n"
                     "  box_free(b);\n"
                     "  return __option_some_int(x);\n"
                     "}\n"
                     "fn main() -> Int {\n"
                     "  return 0;\n"
                     "}\n",
                     "must appear as a whole statement, binding initializer, "
                     "or return",
                     "box-owning call nested under try");
}

int main()
{
    check_vec_happy();
    check_option_happy();
    check_result_happy();
    check_map_happy();
    check_try_happy();
    check_type_name_sad();
    check_vec_sad();
    check_option_sad();
    check_result_sad();
    check_map_sad();
    check_try_sad();
    check_arity_sad();
    check_inner_failure_sad();
    check_box_under_try();
    return 0;
}

