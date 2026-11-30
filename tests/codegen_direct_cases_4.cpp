// SPDX-License-Identifier: Apache-2.0
#include "../src/codegen/codegen_helpers.h"
#include "codegen_direct_test_support.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <variant>
namespace fs = std::filesystem;

static void check_codegen_call_errors_case_01()
{

    expect_codegen_diag("fn main() -> Int {\n"
                        "  return f32(1, 2);\n"
                        "}\n",
                        "expects exactly one argument", "f32 arity");
}

static void check_codegen_call_errors_case_02()
{

    expect_codegen_diag("enum E { A; B; }\n"
                        "fn main() -> Int {\n"
                        "  let e: E = E::A;\n"
                        "  if (variant_is(e)) {\n"
                        "    return 1;\n"
                        "  }\n"
                        "  return 0;\n"
                        "}\n",
                        "expects exactly 2 arguments", "variant_is arity");
}

static void check_codegen_call_errors_case_03()
{

    expect_codegen_diag("enum E { A; B; }\n"
                        "fn main() -> Int {\n"
                        "  let e: E = E::A;\n"
                        "  if (variant_is(e, 1)) {\n"
                        "    return 1;\n"
                        "  }\n"
                        "  return 0;\n"
                        "}\n",
                        "expects second argument Enum::Variant",
                        "variant_is shape");
}

static void check_codegen_call_errors_case_04()
{

    expect_codegen_diag("enum E { A; B; }\n"
                        "fn main() -> Int {\n"
                        "  return variant_is(nosuch(), E::A);\n"
                        "}\n",
                        "unknown function 'nosuch'",
                        "bad variant_is scrutinee");
}

static void check_codegen_call_errors_case_05()
{

    expect_codegen_diag("enum E { A; B; }\n"
                        "fn main() -> Int {\n"
                        "  let e: E = E::A;\n"
                        "  return variant_unwrap(e);\n"
                        "}\n",
                        "expects exactly 2 arguments", "variant_unwrap arity");
}

static void check_codegen_call_errors_case_06()
{

    expect_codegen_diag("enum E { A; B; }\n"
                        "fn main() -> Int {\n"
                        "  let e: E = E::A;\n"
                        "  return variant_unwrap(e, 1);\n"
                        "}\n",
                        "expects second argument Enum::Variant",
                        "variant_unwrap shape");
}

static void check_codegen_call_errors_case_07()
{

    expect_codegen_diag("enum E { A; B; }\n"
                        "fn main() -> Int {\n"
                        "  let e: E = E::A;\n"
                        "  return variant_unwrap(e, E::A);\n"
                        "}\n",
                        "requires a payload-bearing variant",
                        "payload-less unwrap");
}

static void check_codegen_call_errors_case_08()
{

    expect_codegen_diag("enum E { V(Int); }\n"
                        "fn main() -> Int {\n"
                        "  let e: E = E::V(3);\n"
                        "  return variant_unwrap(nosuch(), E::V);\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad unwrap scrutinee");
}

static void check_codegen_call_errors_case_09()
{

    expect_codegen_diag("enum E { V(Int); }\n"
                        "fn main() -> Int {\n"
                        "  let e: E = E::V(1, 2);\n"
                        "  return 0;\n"
                        "}\n",
                        "accept at most one payload argument",
                        "enum ctor arity");
}

static void check_codegen_call_errors_case_10()
{

    expect_codegen_diag("fn main() -> Int {\n"
                        "  return python_ffi.call(1);\n"
                        "}\n",
                        "python_ffi", "python_ffi call");
}

static void check_codegen_call_errors_case_11()
{

    expect_codegen_diag(
        "fn main() -> Int {\n"
        "  return foo().bar();\n"
        "}\n",
        "only name calls and module-qualified calls are supported",
        "chained call callee");
}

static void check_codegen_call_errors_case_12()
{

    expect_codegen_diag("fn main() -> Int {\n"
                        "  return a.b.c();\n"
                        "}\n",
                        "unknown module qualifier", "module qualifier call");
}

static void check_codegen_call_errors_case_13()
{

    expect_codegen_diag("fn main() -> Int {\n"
                        "  return nosuch();\n"
                        "}\n",
                        "unknown function 'nosuch'", "unknown call");
}

static void check_codegen_call_errors_case_14()
{

    expect_codegen_diag("ghost fn idn(x: Int) -> Int {\n"
                        "  return x;\n"
                        "}\n"
                        "fn main() -> Int {\n"
                        "  return idn(1);\n"
                        "}\n",
                        "cannot call ghost function", "ghost call");
}

static void check_codegen_call_errors_case_15()
{

    expect_codegen_diag("fn foo(x: Int) -> Int {\n"
                        "  return x;\n"
                        "}\n"
                        "fn main() -> Int {\n"
                        "  return foo(1, 2);\n"
                        "}\n",
                        "expects 1 argument(s)", "call arity");
}

static void check_codegen_call_errors_case_16()
{

    expect_codegen_diag("fn foo(p: Phys<U32>) -> Int {\n"
                        "  return 0;\n"
                        "}\n"
                        "fn main() -> Int {\n"
                        "  return foo(1);\n"
                        "}\n",
                        "Phys argument", "bad phys call arg");
}

static void check_codegen_call_errors_case_17()
{

    expect_codegen_diag("fn foo(p: Phys<U32>) -> Int {\n"
                        "  return 0;\n"
                        "}\n"
                        "fn main() -> Int {\n"
                        "  return foo(bar);\n"
                        "}\n",
                        "unknown Phys value", "unknown phys call arg");
}

static void check_codegen_call_errors_case_18()
{

    expect_codegen_diag("fn foo(x: Int) -> Int {\n"
                        "  return x;\n"
                        "}\n"
                        "fn main() -> Int {\n"
                        "  return foo(nosuch());\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad call argument");
}

static void check_codegen_call_errors_case_19()
{

    expect_codegen_contains("fn foo(p: Phys<U32>) -> Int {\n"
                            "  return 0;\n"
                            "}\n"
                            "fn main() -> Int {\n"
                            "  return foo(phys<U32>(0x1000));\n"
                            "}\n",
                            "uintptr_t", "phys literal call arg");
}

static void check_codegen_slice_abi()
{
    const std::string source =
        "static values: [Int; 4] = [0; 4];\n"
        "static __curlee_slice_len_0: Int = 3;\n"
        "static __curlee_slice_len_1: [Int; 1] = [0; 1];\n"
        "fn fixed(a: &[Int; 4]) -> Int { return len(a); }\n"
        "fn size(a: &[Int]) -> Int { return len(a); }\n"
        "fn slice(a: &[Int], __curlee_slice_len_0: Int) -> Int {\n"
        "  let __curlee_slice_len_0_: Int = 2;\n"
        "  return len(a) + __curlee_slice_len_0 + __curlee_slice_len_0_;\n"
        "}\n"
        "fn forward(a: &[Int]) -> Int { return slice(&a, 1); }\n"
        "fn global_slice(a: &[Int]) -> Int {\n"
        "  return len(a) + __curlee_slice_len_0;\n"
        "}\n"
        "fn ref_global(prefix: Int, a: &[Int]) -> Int {\n"
        "  return size(&__curlee_slice_len_1) + prefix;\n"
        "}\n"
        "fn local_size_minus_five() -> Int {\n"
        "  let local: [Int; 4] = [0; 4];\n"
        "  return len(local) - 5;\n"
        "}\n"
        "fn main() -> Int { return fixed(&values) + slice(&values, 1) +\n"
        "  forward(&values); }\n";
    expect_codegen_contains(source, "curlee_fixed(int64_t* a)",
                            "fixed reference keeps pointer ABI");
    expect_codegen_contains(source,
                            "curlee_slice(int64_t* a, int64_t __curlee_slice_len_0__, "
                            "int64_t __curlee_slice_len_0)",
                            "slice lowers pointer and collision-safe length ABI");
    expect_codegen_contains(source,
                            "curlee_slice(a, __curlee_slice_len_0, 1)",
                            "nested slice forwards runtime length");
    expect_codegen_contains(source,
                            "curlee_slice(values, (int64_t)(sizeof(values) / "
                            "sizeof((values)[0])), 1)",
                            "fixed array passes its actual length");
    expect_codegen_contains(source, "return ((int64_t)(4) - 5);",
                            "fixed-array len is signed 64-bit Int before arithmetic");
    expect_codegen_contains(source,
                            "curlee_global_slice(int64_t* a, "
                            "int64_t __curlee_slice_len_0_)",
                            "slice length avoids a referenced global name");
    expect_codegen_contains(source,
                            "curlee_ref_global(int64_t prefix, int64_t* a, "
                            "int64_t __curlee_slice_len_1_)",
                            "slice length avoids a RefArg-only global name");
    expect_codegen_contains(source,
                            "if (__curlee_slice_len_0__ < 0) "
                            "curlee_bounds_guard(0, 0,",
                            "native slice boundary accepts empty slices only");
}

static void check_codegen_slice_storage_defenses()
{
    const std::string parameter_source =
        "fn size(values: &[Int; 2]) -> Int { return 0; }\n"
        "fn main() -> Int { return 0; }\n";
    auto parameter_program = parse_for_codegen(
        parameter_source, "forged reference array parameter length");
    parameter_program.functions[0].params[0].type.array_len =
        "18446744073709551616";
    const auto parameter_result =
        curlee::codegen::codegen_freestanding_c(parameter_program);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            parameter_result))
    {
        fail("codegen accepted an overflowing reference array length");
    }
    bool found_parameter_length = false;
    for (const auto& diagnostic :
         std::get<std::vector<curlee::diag::Diagnostic>>(parameter_result))
    {
        found_parameter_length |= diagnostic.message ==
                                  "by-reference array parameter 'values': "
                                  "invalid length '18446744073709551616'";
    }
    if (!found_parameter_length)
    {
        std::string details;
        for (const auto& diagnostic :
             std::get<std::vector<curlee::diag::Diagnostic>>(parameter_result))
        {
            details += " [" + diagnostic.message + "]";
        }
        fail("codegen omitted the overflowing reference array length diagnostic:" +
             details);
    }

    const std::string static_source =
        "static values: [Int; 1] = [0; 1];\n"
        "fn main() -> Int { return 0; }\n";
    auto static_program =
        parse_for_codegen(static_source, "forged static slice defense");
    static_program.statics[0].type.is_ref = true;
    static_program.statics[0].type.is_slice = true;
    static_program.statics[0].type.array_len.reset();
    const auto static_result =
        curlee::codegen::codegen_freestanding_c(static_program);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            static_result))
    {
        fail("codegen accepted a forged slice static");
    }

    const std::string local_source =
        "fn main() -> Int {\n"
        "  let values: [Int; 1] = [0; 1];\n"
        "  return values[0];\n"
        "}\n";
    auto local_program = parse_for_codegen(local_source,
                                           "forged local slice defense");
    auto* local = std::get_if<curlee::parser::LetStmt>(
        &local_program.functions[0].body.stmts[0].node);
    if (local == nullptr)
    {
        fail("local slice defense fixture did not parse as a let");
    }
    local->type.is_ref = true;
    local->type.is_slice = true;
    local->type.array_len.reset();
    const auto local_result =
        curlee::codegen::codegen_freestanding_c(local_program);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            local_result))
    {
        fail("codegen accepted a forged local slice");
    }

    const std::string bad_shape_source =
        "fn main() -> Int {\n"
        "  let values: [Int; 1] = [0; 1];\n"
        "  return len(values);\n"
        "}\n";
    for (const std::string bad_length :
         {"not-a-number", "2tail", "-1", "0", "18446744073709551616"})
    {
        auto bad_shape_program = parse_for_codegen(
            bad_shape_source, "forged fixed array length");
        auto* bad_shape = std::get_if<curlee::parser::LetStmt>(
            &bad_shape_program.functions[0].body.stmts[0].node);
        if (bad_shape == nullptr)
        {
            fail("forged fixed array length fixture did not parse as a let");
        }
        bad_shape->type.array_len = bad_length;
        const auto bad_shape_result =
            curlee::codegen::codegen_freestanding_c(bad_shape_program);
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                bad_shape_result))
        {
            fail("codegen accepted a forged fixed array length");
        }
        bool found_bad_length = false;
        for (const auto& diagnostic :
             std::get<std::vector<curlee::diag::Diagnostic>>(bad_shape_result))
        {
            const std::string expected_message =
                bad_length == "0" ? "invalid length '0'"
                                   : "fixed array has an invalid length";
            if (diagnostic.message == expected_message)
            {
                found_bad_length = true;
            }
        }
        if (!found_bad_length)
        {
            fail("codegen omitted malformed length '" + bad_length +
                 "' diagnostic; got '" +
                 std::get<std::vector<curlee::diag::Diagnostic>>(
                     bad_shape_result)
                     .front()
                     .message +
                 "'");
        }
    }
}

static void check_codegen_slice_error_paths()
{
    expect_codegen_diag(
        "fn main() -> Int { return len(); }\n",
        "len expects exactly one argument", "slice len wrong arity");
    expect_codegen_diag(
        "fn main() -> Int { return len(1); }\n",
        "len expects an array or slice binding name",
        "slice len non-binding argument");
    expect_codegen_diag(
        "fn size(values: &[Int]) -> Int { return len(values); }\n"
        "fn main() -> Int { return size(1); }\n",
        "slice argument must be a by-reference array binding",
        "slice call non-reference argument");
}

static void check_codegen_slice_identifier_walk()
{
    const std::string source =
        "enum Choice { A; B(Int); }\n"
        "struct Data { field: Int; }\n"
        "static values: [Int; 1] = [0; 1];\n"
        "fn size(values: &[Int]) -> Int { return len(values); }\n"
        "fn walk(a: &[Int], pm: cap phys.mem) -> Int {\n"
        "  ghost let g0: Int = true;\n"
        "  ghost let g1: Int = 1.25;\n"
        "  ghost let g2: Int = \"text\";\n"
        "  ghost let g3: Int = Choice::A;\n"
        "  ghost let g4: Int = (__curlee_slice_len_0 + 1);\n"
        "  ghost let g5: Int = Data { field: __curlee_slice_len_0 }.field;\n"
        "  ghost let g6: Int = -__curlee_slice_len_0;\n"
        "  ghost let g7: Int = phys<U32>(4096);\n"
        "  ghost let g8: Int = phys<U32>(4096).read();\n"
        "  ghost let g9: Int = phys<U32>(4096).write(__curlee_slice_len_0);\n"
        "  ghost let g10: Int = port_inb(__curlee_slice_len_0);\n"
        "  ghost let g11: Int = port_outb(__curlee_slice_len_0, 0);\n"
        "  ghost let g12: Int = phys_read_u32(__curlee_slice_len_0);\n"
        "  ghost let g13: Int = phys_write_u32(__curlee_slice_len_0, 0);\n"
        "  ghost let g14: Int = addr_of(values);\n"
        "  ghost let g15: Int = values[__curlee_slice_len_0];\n"
        "  ghost let g16: Int = [__curlee_slice_len_0; 1];\n"
        "  ghost let g17: Int = size(&__curlee_slice_len_0);\n"
        "  ghost let g18: Int = [1, __curlee_slice_len_0];\n"
        "  let local: [Int; 1] = [0; 1];\n"
        "  local[0] = 1;\n"
        "  let assigned: Int = 0;\n"
        "  assigned = 1;\n"
        "  len(a);\n"
        "  { let nested: Int = 0; }\n"
        "  if (true) { let then_value: Int = 0; } else { }\n"
        "  if (false) { let no_else_value: Int = 0; }\n"
        "  while (false) { break; continue; }\n"
        "  for (i in 0..1) { let loop_value: Int = i; }\n"
        "  unsafe { }\n"
        "  let choice: Choice = Choice::A;\n"
        "  match (choice) {\n"
        "    Choice::A => { let arm_value: Int = 0; }\n"
        "    Choice::B(payload) => { let arm_payload: Int = payload; }\n"
        "  }\n"
        "  return 0;\n"
        "}\n"
        "fn main() -> Int { return 0; }\n";
    const std::string generated = codegen_ok_text(
        source, "slice identifier collector covers expression and statement nodes");
    if (generated.find("curlee_walk(int64_t* a, int64_t __curlee_slice_len_0_)") ==
        std::string::npos)
    {
        fail("slice identifier collection missed a nested identifier or AST node");
    }
    const std::string unit_source =
        "fn sink(a: &[Int]) { return; }\n"
        "fn main() -> Int { return 0; }\n";
    const std::string unit_generated =
        codegen_ok_text(unit_source, "slice collector sees unit return");
    if (unit_generated.find("curlee_sink(int64_t* a, int64_t ") ==
        std::string::npos)
    {
        fail("slice identifier collection failed on a valueless return");
    }
}

static void check_codegen_call_errors()
{
    check_codegen_call_errors_case_01();
    check_codegen_call_errors_case_02();
    check_codegen_call_errors_case_03();
    check_codegen_call_errors_case_04();
    check_codegen_call_errors_case_05();
    check_codegen_call_errors_case_06();
    check_codegen_call_errors_case_07();
    check_codegen_call_errors_case_08();
    check_codegen_call_errors_case_09();
    check_codegen_call_errors_case_10();
    check_codegen_call_errors_case_11();
    check_codegen_call_errors_case_12();
    check_codegen_call_errors_case_13();
    check_codegen_call_errors_case_14();
    check_codegen_call_errors_case_15();
    check_codegen_call_errors_case_16();
    check_codegen_call_errors_case_17();
    check_codegen_call_errors_case_18();
    check_codegen_call_errors_case_19();
    check_codegen_slice_abi();
    check_codegen_slice_storage_defenses();
    check_codegen_slice_error_paths();
    check_codegen_slice_identifier_walk();
    // Box<[T]> (issues #353/#354) lowers to the bounded arena in
    // freestanding C: the allocation, index access and free all use
    // the emitted descriptor helpers.
    expect_codegen_contains(
        "fn main() -> Int {\n"
        "  let b: Box<[Int]> = box_new::<Int>(2, 5);\n"
        "  box_free(b);\n"
        "  return 0;\n"
        "}\n",
        "curlee_box_arena_words", "box arena storage");
    expect_codegen_contains(
        "fn main() -> Int {\n"
        "  let b: Box<[Int]> = box_new::<Int>(2, 5);\n"
        "  box_free(b);\n"
        "  return 0;\n"
        "}\n",
        "curlee_box b = curlee_box_new_i64(2, 5);", "box allocation");
    // Stored owners stay unsupported: the type checker rejects them,
    // and codegen keeps the same rejection instead of storing one.
    expect_codegen_diag("struct Holder {\n"
                        "  b: Box<[Int]>;\n"
                        "}\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "type 'Box' is not supported in freestanding target",
                        "box struct store rejection");
    expect_codegen_diag("extern fn ext(b: Box<[Int]>) -> Int;\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "Box<[T]> cannot cross an extern boundary",
                        "box extern rejection");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  let b: Box<[Bool]> = box_new::<Bool>(1, true);\n"
                        "  box_free(b);\n"
                        "  return 0;\n"
                        "}\n",
                        "unsupported box element type 'Bool'",
                        "box unsupported element rejection");
    expect_codegen_diag("static b: Box<[Int]> = box_new::<Int>(1, 0);\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n",
                        "Box<[T]> owners cannot be stored in statics",
                        "box static store rejection");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  let b: Box<[Int]> = box_new::<Int>(1, 1);\n"
                        "  let v: Bool = box_ok(b, b);\n"
                        "  box_free(b);\n"
                        "  return 0;\n"
                        "}\n",
                        "box_ok expects exactly one argument",
                        "box_ok arity rejection");
    expect_codegen_diag("fn main() -> Int {\n"
                        "  let v: Bool = box_ok(5);\n"
                        "  return 0;\n"
                        "}\n",
                        "box_ok expects a Box binding name",
                        "box_ok argument rejection");
}

static void check_codegen_state_machines()
{
    // Typestate machines (issue #263) code-generate as opaque
    // placeholder structs: a forward typedef, a complete empty struct,
    // and by-value use in signatures and locals.
    const std::string source =
        "state File { Open, Closed }\n"
        "extern fn open() -> File<Open>;\n"
        "extern fn close(f: File<Open>) -> File<Closed>;\n"
        "fn main() -> Int {\n"
        "  let f: File<Open> = open();\n"
        "  let g: File<Closed> = close(f);\n"
        "  return 0;\n"
        "}\n";
    expect_codegen_contains(source, "typedef struct curlee_File curlee_File;",
                            "state machine forward typedef");
    expect_codegen_contains(source, "} curlee_File;",
                            "state machine placeholder struct");
    expect_codegen_contains(source, "extern curlee_File close(curlee_File f);",
                            "state machine handle in signature");
    expect_codegen_contains(source, "curlee_File f = open();",
                            "state machine local binding");
}

static void check_codegen_box_group_peeling()
{
    // A parenthesized box argument peels GroupExpr layers before the
    // binding-name check.
    expect_codegen_contains("fn main() -> Int {\n"
                            "  let b: Box<[Int]> = box_new::<Int>(2, 5);\n"
                            "  let v: Bool = box_ok((b));\n"
                            "  box_free(((b)));\n"
                            "  return 0;\n"
                            "}\n",
                            "curlee_box_is_ok(b)", "box_ok parenthesized");
    expect_codegen_contains("fn main() -> Int {\n"
                            "  let b: Box<[Int]> = box_new::<Int>(2, 5);\n"
                            "  let v: Bool = box_ok((b));\n"
                            "  box_free(((b)));\n"
                            "  return 0;\n"
                            "}\n",
                            "curlee_box_free_owner(b)",
                            "box_free parenthesized");
    // A group with a forged null payload is not a Name: the builtin
    // reports a binding-name diagnostic instead of crashing.
    // NOTE: the source text must outlive the program: the AST borrows
    // lexeme views from it, so a temporary would dangle (the failures
    // below would read garbage function names).
    const std::string forged_src =
        "fn main() -> Int {\n"
        "  let b: Box<[Int]> = box_new::<Int>(2, 5);\n"
        "  let v: Bool = box_ok((b));\n"
        "  return 0;\n"
        "}\n";
    auto program = parse_for_codegen(forged_src, "box_ok forged null group");
    bool nulled = false;
    for (auto& fn : program.functions)
    {
        for (auto& stmt : fn.body.stmts)
        {
            auto* let =
                std::get_if<curlee::parser::LetStmt>(&stmt.node);
            if (let == nullptr || let->name != "v")
                continue;
            auto* call =
                std::get_if<curlee::parser::CallExpr>(&let->value.node);
            if (call == nullptr || call->args.empty())
                continue;
            auto* group = std::get_if<curlee::parser::GroupExpr>(
                &call->args[0].node);
            if (group == nullptr)
                continue;
            group->inner = nullptr;
            nulled = true;
        }
    }
    if (!nulled)
        fail("could not find the box_ok group argument to null");
    const auto result =
        curlee::codegen::codegen_freestanding_c(std::move(program));
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            result))
        fail("expected codegen to fail for null group payload");
    bool found = false;
    std::string messages;
    for (const auto& d :
         std::get<std::vector<curlee::diag::Diagnostic>>(result))
    {
        messages += d.message + "\n";
        if (d.message.find("expects a Box binding name") !=
            std::string::npos)
            found = true;
    }
    if (!found)
        fail("expected a Box binding name diagnostic for null group, got:\n" +
             messages);
}

void run_codegen_case_group_4()
{
    check_codegen_call_errors();
    check_codegen_state_machines();
    check_codegen_box_group_peeling();
}
