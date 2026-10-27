// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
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
    expect_codegen_contains(source,
                            "(int64_t)(sizeof(local) / sizeof((local)[0]))",
                            "fixed-array len has signed Int representation");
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
    auto static_program = parse_for_codegen(
        "static values: [Int; 1] = [0; 1];\n"
        "fn main() -> Int { return 0; }\n",
        "forged static slice defense");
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

    auto local_program = parse_for_codegen(
        "fn main() -> Int {\n"
        "  let values: [Int; 1] = [0; 1];\n"
        "  return values[0];\n"
        "}\n",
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
}

void run_codegen_case_group_4()
{
    check_codegen_call_errors();
}
