// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "../src/codegen/codegen_helpers.h"
#include "codegen_direct_test_support.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <variant>
namespace fs = std::filesystem;
void run_codegen_case_group_1();
void run_codegen_case_group_2();
void run_codegen_case_group_4();

static void check_codegen_phys_errors_case_01()
{

    expect_codegen_contains("fn main(pm: cap phys.mem) -> U32 {\n"
                            "  unsafe {\n"
                            "    let fb: Phys<U32> = phys<U32>(0xFD00_0000);\n"
                            "    fb.write(3735928559);\n"
                            "    return fb.read();\n"
                            "  }\n"
                            "}\n",
                            "volatile", "phys read write");
}

static void check_codegen_phys_errors_case_02()
{

    expect_codegen_diag("fn main() -> Int {\n"
                        "  let x: Int = 0;\n"
                        "  return x.read();\n"
                        "}\n",
                        "unknown Phys value", "non-phys read base");
}

static void check_codegen_phys_errors_case_03()
{

    expect_codegen_diag("fn mk() -> Int {\n"
                        "  return 1;\n"
                        "}\n"
                        "fn main() -> Int {\n"
                        "  return mk().read();\n"
                        "}\n",
                        "non-literal Phys value is not supported",
                        "call phys read base");
}

static void check_codegen_phys_errors_case_04()
{

    expect_codegen_diag("fn main(pm: cap phys.mem) -> Unit {\n"
                        "  unsafe {\n"
                        "    let fb: Phys<U32> = phys<U32>(0xFD00_0000);\n"
                        "    fb.write(nosuch());\n"
                        "  }\n"
                        "  return;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad write value");
}

static void check_codegen_phys_errors_case_05()
{

    expect_codegen_diag("fn main() -> Int {\n"
                        "  let a: [Int; 2] = [1, 2];\n"
                        "  return a[nosuch()];\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad index");
}

static void check_codegen_phys_errors_case_06()
{

    expect_codegen_diag("fn foo(x: Int) -> Int {\n"
                        "  return x;\n"
                        "}\n"
                        "fn main() -> Int {\n"
                        "  return foo([1, 2]);\n"
                        "}\n",
                        "array literals are only supported",
                        "array literal arg");
}

static void check_codegen_phys_errors_case_07()
{

    expect_codegen_diag("fn main(pm: cap phys.mem) -> U16 {\n"
                        "  unsafe {\n"
                        "    return port_inw(nosuch());\n"
                        "  }\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad port address");
}

static void check_codegen_phys_errors_case_08()
{

    expect_codegen_diag("fn main(pm: cap phys.mem) -> Int {\n"
                        "  unsafe {\n"
                        "    let v: U8 = phys_read_u8(nosuch());\n"
                        "  }\n"
                        "  return 0;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad runtime read addr");
}

static void check_codegen_phys_errors_case_09()
{

    expect_codegen_diag("fn main(pm: cap phys.mem) -> Int {\n"
                        "  unsafe {\n"
                        "    phys_write_u8(nosuch(), 0);\n"
                        "  }\n"
                        "  return 0;\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad runtime write addr");
}

static void check_codegen_phys_errors_case_10()
{

    expect_codegen_diag("fn main() -> Int {\n"
                        "  let q: [U8; 2] = [0; 2];\n"
                        "  return addr_of(nosuch());\n"
                        "}\n",
                        "unknown function 'nosuch'", "bad addr_of target");
}

static void check_codegen_phys_errors()
{
    check_codegen_phys_errors_case_01();
    check_codegen_phys_errors_case_02();
    check_codegen_phys_errors_case_03();
    check_codegen_phys_errors_case_04();
    check_codegen_phys_errors_case_05();
    check_codegen_phys_errors_case_06();
    check_codegen_phys_errors_case_07();
    check_codegen_phys_errors_case_08();
    check_codegen_phys_errors_case_09();
    check_codegen_phys_errors_case_10();
}

static void check_codegen_port_walkers()
{
    // A port read in the call-argument position still triggers the
    // freestanding port prologue.
    expect_codegen_contains("fn foo(x: U8) -> Int {\n"
                            "  return 0;\n"
                            "}\n"
                            "fn main() -> Int {\n"
                            "  return foo(port_inb(0x3FD));\n"
                            "}\n",
                            "curlee_port_inb", "port call argument");
    // A port write in a then-block is found by the statement walker.
    expect_codegen_contains("fn main(pm: cap phys.mem) -> Int {\n"
                            "  unsafe {\n"
                            "    let x: Int = 0;\n"
                            "    if (x == 0) {\n"
                            "      port_outb(0x3FD, 0);\n"
                            "    }\n"
                            "  }\n"
                            "  return x;\n"
                            "}\n",
                            "curlee_port_outb", "port then block");
    // A port read as a match scrutinee is found by the expression walker.
    expect_codegen_contains("enum E { A; B; }\n"
                            "fn main() -> Int {\n"
                            "  match (port_inw(0x3FD)) {\n"
                            "    E::A => {\n"
                            "      return 1;\n"
                            "    }\n"
                            "    E::B => {\n"
                            "      return 0;\n"
                            "    }\n"
                            "  }\n"
                            "}\n",
                            "curlee_port_inw", "port match scrutinee");
    // A ghost let holding a port read is found by the statement walker.
    expect_codegen_contains("fn main() -> Int {\n"
                            "  ghost let g = port_inw(0x3FD);\n"
                            "  return 0;\n"
                            "}\n",
                            "curlee_port_inw", "port ghost let");
    // A contract ghost let holding a port read is found by the program walker.
    expect_codegen_contains(
        "fn main() -> Int [ ghost let g = port_inw(0x3FD); ] {\n"
        "  return 0;\n"
        "}\n",
        "curlee_port_inw", "port contract ghost");
}

static void check_codegen_helper_units()
{
    using curlee::codegen::codegen_detail::c_type_for_phys_element;
    using curlee::codegen::codegen_detail::escape_c_string;
    using curlee::codegen::codegen_detail::find_main;
    using curlee::codegen::codegen_detail::index_base_name;
    using curlee::codegen::codegen_detail::is_float_divmod;
    using curlee::codegen::codegen_detail::narrowing_bound_literal;
    // escape_c_string doubles quotes and backslashes.
    if (escape_c_string("a\"b\\c") != "a\\\"b\\\\c")
    {
        fail("expected C-string escaping to double quotes and backslashes");
    }
    // index_base_name unwraps groups and falls back for non-names.
    curlee::parser::Expr inner;
    inner.id = 0;
    inner.node = curlee::parser::NameExpr{.name = "arr"};
    curlee::parser::Expr grouped;
    grouped.id = 1;
    grouped.node = curlee::parser::GroupExpr{
        .inner = std::make_unique<curlee::parser::Expr>(std::move(inner))};
    if (index_base_name(grouped) != "arr")
    {
        fail("expected grouped base to unwrap to 'arr'");
    }
    curlee::parser::Expr call_base;
    call_base.id = 1;
    call_base.node = curlee::parser::CallExpr{.callee = nullptr, .args = {}};
    if (index_base_name(call_base) != "?")
    {
        fail("expected non-name base to fall back to '?'");
    }
    // narrowing_bound_literal covers U16/U32 arms.
    if (narrowing_bound_literal(curlee::types::TypeKind::U16) != "65536")
    {
        fail("expected U16 bound literal 65536");
    }
    if (narrowing_bound_literal(curlee::types::TypeKind::U32) != "4294967296")
    {
        fail("expected U32 bound literal 4294967296");
    }
    // Unknown phys kinds fall back defensively.
    if (c_type_for_phys_element("Bogus") != "uint32_t")
    {
        fail("expected unknown phys kind to fall back to uint32_t");
    }
    if (c_type_for_phys_element("U64") != "uint64_t")
    {
        fail("expected U64 to map to uint64_t");
    }
    // Null type info means the integer reading.
    if (is_float_divmod(nullptr, 0))
    {
        fail("expected null type info to report non-float division");
    }
    // A program without main has no entry point.
    curlee::parser::Program no_main;
    if (find_main(no_main) != nullptr)
    {
        fail("expected no entry point in a main-less program");
    }
}

static void check_narrowing_loop_guards()
{
    // Loop-carried stores into U16/U32 arrays pass plain `check` but are
    // unproven for every iteration, so freestanding C wraps them in a
    // bounds guard parameterized by one past the element max.
    const struct
    {
        const char* name;
        const char* kind;
        const char* bound;
    } cases[] = {{"u16", "U16", "65536"}, {"u32", "U32", "4294967296"}};
    for (const auto& c : cases)
    {
        const fs::path fixture =
            fs::temp_directory_path() /
            ("curlee_narrowing_loop_" + std::string(c.name) + "_" +
             std::to_string(
                 std::chrono::steady_clock::now().time_since_epoch().count()) +
             ".curlee");
        {
            std::ofstream source(fixture, std::ios::binary);
            if (!source)
            {
                fail("failed to create narrowing loop source");
            }
            source << "fn main() -> Int {\n"
                   << "  let t: [" << c.kind << "; 8] = [0; 8];\n"
                   << "  let i: Int = 0;\n"
                   << "  let v: Int = 0;\n"
                   << "  while (i < 8) { t[0] = v; v = v + 1; i = i + 1; }\n"
                   << "  return 0;\n"
                   << "}\n";
        }
        std::string out;
        std::string err;
        const int rc = run_cli(
            {"curlee", "build", "-o", "-", fixture.string()}, out, err);
        std::error_code ignored;
        fs::remove(fixture, ignored);
        if (rc != 0)
        {
            fail(std::string("expected narrowing loop to build: ") + err);
        }
        if (out.find(c.bound) == std::string::npos)
        {
            fail(std::string("expected bound ") + c.bound + " in generated C");
        }
    }
}

// Freestanding --link now compiles at -O2, not the implicit -O0
// (issue #291). These fixtures pin the emission properties that keep
// that safe: volatile MMIO stores that GCC must not elide or reorder,
// and a busy-wait loop whose port read must be re-polled, never hoisted
// into a single read or an eliminated loop.
static void check_codegen_opt_level_safety()
{
    // Literal-Phys write/read: the volatile store and the volatile load
    // survive (the store value is present, both derefs are volatile).
    expect_codegen_contains("fn main(pm: cap phys.mem) -> U32 {\n"
                            "  unsafe {\n"
                            "    let fb: Phys<U32> = phys<U32>(0xFD000000);\n"
                            "    fb.write(3735928559);\n"
                            "    return fb.read();\n"
                            "  }\n"
                            "}\n",
                            "(*(volatile uint32_t*)(uintptr_t)(0xFD000000)) "
                            "= (3735928559)",
                            "mmio write kept");
    expect_codegen_contains("fn main(pm: cap phys.mem) -> U32 {\n"
                            "  unsafe {\n"
                            "    let fb: Phys<U32> = phys<U32>(0xFD000000);\n"
                            "    fb.write(3735928559);\n"
                            "    return fb.read();\n"
                            "  }\n"
                            "}\n",
                            "return (*(volatile uint32_t*)(uintptr_t)"
                            "(0xFD000000));",
                            "mmio read kept");
    // Runtime-address write: the volatile store survives (issue #285).
    expect_codegen_contains("fn main(pm: cap phys.mem) -> Unit {\n"
                            "  unsafe {\n"
                            "    phys_write_u32(4160749568, 16744576);\n"
                            "  }\n"
                            "  return;\n"
                            "}\n",
                            "(*(volatile uint32_t*)(uintptr_t)(4160749568)) "
                            "= (16744576)",
                            "runtime mmio write kept");
    // Busy-wait re-poll: the volatile port read sits inside the loop
    // condition, so -O2 must re-execute it every iteration (the `inb`
    // helper is `__asm__ volatile`, a compiler barrier).
    const std::string wait_src =
        "const COM1_LSR: Int = 1021;\n"
        "const LSR_THR_EMPTY: Int = 32;\n"
        "fn wait_lsr(pm: cap phys.mem) -> Unit {\n"
        "  unsafe {\n"
        "    while ((port_inb(COM1_LSR) & LSR_THR_EMPTY) == 0) {\n"
        "      // busy-wait: the port is re-polled every iteration.\n"
        "    }\n"
        "  }\n"
        "  return;\n"
        "}\n"
        "fn main(pm: cap phys.mem) -> Unit {\n"
        "  wait_lsr(pm);\n"
        "  return;\n"
        "}\n";
    expect_codegen_contains(wait_src, "__asm__ volatile(\"inb",
                            "poll is a compiler barrier");
    const std::string wait_c = codegen_ok_text(wait_src, "busy-wait re-poll");
    const std::string::size_type loop_at = wait_c.find("while (");
    if (loop_at == std::string::npos)
    {
        fail("codegen output for busy-wait re-poll lacks 'while ('");
    }
    if (wait_c.find("curlee_port_inb", loop_at) == std::string::npos)
    {
        fail("codegen output for busy-wait re-poll hoists the port read "
             "out of the loop");
    }
}

void run_codegen_case_group_3()
{
    check_codegen_phys_errors();
    check_codegen_port_walkers();
    check_codegen_helper_units();
    check_narrowing_loop_guards();
    check_codegen_opt_level_safety();
}

void run_codegen_direct_cases()
{
    run_codegen_case_group_1();
    run_codegen_case_group_2();
    run_codegen_case_group_4();
    run_codegen_case_group_3();
}
