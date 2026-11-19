// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include <iostream>
#include <memory>
#include <string>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static void expect_diag(const curlee::types::TypeCheckResult& res,
                        const std::string& substr)
{
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(res))
    {
        fail("expected diagnostics containing: " + substr);
    }
    const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(res);
    for (const auto& d : diags)
    {
        if (d.message.find(substr) != std::string::npos)
        {
            return;
        }
    }
    fail("did not find diagnostic containing: " + substr);
}

static void expect_ok(const curlee::types::TypeCheckResult& res)
{
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(res))
    {
        const auto& diags =
            std::get<std::vector<curlee::diag::Diagnostic>>(res);
        std::cerr << "unexpected diagnostics:\n";
        for (const auto& d : diags)
        {
            std::cerr << "  - " << d.message << "\n";
        }
        fail("expected type checking to succeed");
    }
}

// Shared type-check driver: lex, parse, then type-check.
static curlee::types::TypeCheckResult
run_tc(const std::string& src)
{
    const auto lexed = curlee::lexer::lex(src);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        fail("lex failed");
    }
    const auto toks =
        std::get<std::vector<curlee::lexer::Token>>(lexed);
    const auto parsed = curlee::parser::parse(toks);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            parsed))
    {
        fail("parse failed");
    }
    return curlee::types::type_check(
        std::get<curlee::parser::Program>(parsed));
}

using namespace curlee;

// Relocated wave coverage.
static void check_types_cov_b7_p1()
{
        // A grouped callee is not a direct call.
        expect_diag(run_tc("fn f(x: Int) -> Int { return x; }\n"
                           "fn main() -> Int { return (f)(1); }"),
                    "only direct calls are supported (callee must be a name)");
        // Unknown callees name the missing function.
        expect_diag(run_tc("fn main() -> Int { return nosuchfn(1); }"),
                    "unknown function 'nosuchfn'");
        // Wrong argument counts name the callee.
        expect_diag(run_tc("fn f(x: Int) -> Int { return x; }\n"
                           "fn main() -> Int { return f(1, 2); }"),
                    "wrong number of arguments for call to 'f'");
        // A failing argument stops the mismatch check for that argument.
        expect_diag(run_tc("fn f(x: Int) -> Int { return x; }\n"
                           "fn main() -> Int { return f(nosuch); }"),
                    "unknown name 'nosuch'");
        // python_ffi.call is de-scoped: unknown qualifier, no
        // capability check.
        expect_diag(run_tc("fn main() -> Unit {\n"
                           "  unsafe { python_ffi.call(); }\n"
                           "}"),
                    "unknown module qualifier in call: 'python_ffi'");
        // Conversion builtins accept Int, F32, and F64 arguments.
        expect_ok(run_tc("fn main() -> F32 { return f32(1); }"));
        expect_ok(run_tc("fn main() -> F64 { return f64(1.5); }"));
        expect_ok(run_tc("fn f(x: Int) -> F64 { return f64(x); }\n"
                         "fn main() -> Int { return 0; }"));
        expect_ok(run_tc("fn main() -> F32 { return f32(1.5); }"));
        // Runtime builtins type-check on their success paths.
        expect_ok(run_tc("fn main(s: cap io.stdin) -> String {\n"
                         "  return __read_line(s);\n"
                         "}"));
        expect_ok(run_tc("fn main(r: cap fs.read) -> String {\n"
                         "  return __fs_read_text(\"p\", r);\n"
                         "}"));
        expect_ok(run_tc("fn main(w: cap fs.write) -> Unit {\n"
                         "  __fs_write_text(\"p\", \"x\", w);\n"
                         "  return;\n"
                         "}"));
        expect_ok(run_tc("fn main(t: cap io.tty) -> Unit {\n"
                         "  __tty_clear(t);\n"
                         "  return;\n"
                         "}"));
        expect_ok(run_tc("fn main(t: cap io.tty) -> Unit {\n"
                         "  __tty_write_at(0, 0, \"x\", t);\n"
                         "  return;\n"
                         "}"));
        expect_ok(run_tc("fn main(t: cap io.tty) -> Unit {\n"
                         "  __tty_flush(t);\n"
                         "  return;\n"
                         "}"));
        expect_ok(run_tc("fn main(r: cap rng.seeded) -> Int {\n"
                         "  return __rng_next_int(10, r);\n"
                         "}"));
        expect_ok(run_tc("fn main() -> Unit {\n"
                         "  __vec_new_int(4);\n"
                         "  return;\n"
                         "}"));
}

static void check_types_cov_b7_p2()
{
        expect_ok(run_tc("fn main() -> Int {\n"
                         "  return __vec_len_int(__vec_new_int(4));\n"
                         "}"));
        expect_ok(run_tc("fn main() -> Unit {\n"
                         "  __vec_push_int(__vec_new_int(4), 1);\n"
                         "  return;\n"
                         "}"));
        expect_ok(run_tc("fn main() -> Int {\n"
                         "  return __vec_get_int(__vec_new_int(4), 0);\n"
                         "}"));
        expect_ok(run_tc("fn main() -> Unit {\n"
                         "  __vec_set_int(__vec_new_int(4), 0, 1);\n"
                         "  return;\n"
                         "}"));
        expect_ok(run_tc("fn main() -> Unit {\n"
                         "  __vec_new_bool(4);\n"
                         "  return;\n"
                         "}"));
        expect_ok(run_tc("fn main() -> Int {\n"
                         "  return __vec_len_bool(__vec_new_bool(4));\n"
                         "}"));
        expect_ok(run_tc("fn main() -> Unit {\n"
                         "  __vec_push_bool(__vec_new_bool(4), false);\n"
                         "  return;\n"
                         "}"));
        expect_ok(run_tc("fn main() -> Bool {\n"
                         "  return __vec_get_bool(__vec_new_bool(4), 0);\n"
                         "}"));
        expect_ok(run_tc("fn main() -> Unit {\n"
                         "  __vec_set_bool(__vec_new_bool(4), 0, false);\n"
                         "  return;\n"
                         "}"));
        expect_ok(run_tc("fn main() -> Bool {\n"
                         "  return __set_has_int(__set_new_int(), 1);\n"
                         "}"));
        expect_ok(run_tc("fn main() -> Unit {\n"
                         "  __set_insert_int(__set_new_int(), 1);\n"
                         "  return;\n"
                         "}"));
        // A missing tty capability names the capability.
        expect_diag(run_tc("fn main(t: Int) -> Unit {\n"
                           "  __tty_clear(t);\n"
                           "  return;\n"
                           "}"),
                    "missing capability value 'io.tty'");
        // Enum calls reject unknown enums, variants, and arities.
        expect_diag(run_tc("fn main() -> Int { return F::A(1); }"),
                    "unknown enum type 'F'");
        expect_diag(run_tc("enum E { A; }\n"
                           "fn main() -> Int { return E::Nope(1); }"),
                    "unknown variant 'Nope' for enum 'E'");
}

static void check_types_cov_b7_p3()
{
        expect_diag(run_tc("enum E { A; }\n"
                           "fn main() -> Int { return E::A(1); }"),
                    "does not take a payload");
        // A payload-less variant constructs with empty parentheses
        // (covers the args-empty arc, type_check.cpp:2652).
        expect_ok(run_tc("enum E { V; }\n"
                         "fn main() -> Int {\n"
                         "  let e: E = E::V();\n"
                         "  return 0;\n"
                         "}"));
        expect_diag(run_tc("enum E { A(Int); }\n"
                           "fn main() -> Int { return E::A(1, 2); }"),
                    "expects exactly 1 payload argument");
        expect_diag(run_tc("enum E { A(Int); }\n"
                           "fn main() -> Int { return E::A(nosuch); }"),
                    "unknown name 'nosuch'");
        // Enum expressions reject unknown enums, variants, and payloads.
        expect_diag(run_tc("fn main() -> Int { return E::A; }"),
                    "unknown enum type 'E'");
        expect_diag(run_tc("enum E { A; }\n"
                           "fn main() -> E { return E::Nope; }"),
                    "unknown variant 'Nope' for enum 'E'");
        expect_diag(run_tc("enum E { A(Int); }\n"
                           "fn main() -> E { return E::A; }"),
                    "requires a payload; use E::A(expr)");
        // Phys reads and writes type-check on their success paths.
        expect_ok(run_tc("fn main(pm: cap phys.mem) -> U8 {\n"
                         "  unsafe {\n"
                         "    let p: Phys<U8> = phys<U8>(0x4000);\n"
                         "    return p.read();\n"
                         "  }\n"
                         "}"));
        expect_ok(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                         "  unsafe {\n"
                         "    let p: Phys<U16> = phys<U16>(0x4000);\n"
                         "    p.write(1);\n"
                         "    return 0;\n"
                         "  }\n"
                         "}"));
        // read() on a non-Phys value is rejected.
        expect_diag(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                           "  unsafe {\n"
                           "    let x: Int = 0;\n"
                           "    return x.read();\n"
                           "  }\n"
                           "}"),
                    "read() can only be called on a Phys<T> value");
}

static void check_types_cov_b7_p4()
{
        // write() on a non-Phys value is rejected.
        expect_diag(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                           "  unsafe {\n"
                           "    let x: Int = 0;\n"
                           "    x.write(1);\n"
                           "    return 0;\n"
                           "  }\n"
                           "}"),
                    "write() can only be called on a Phys<T> value");
        // write() with a mismatched value names both sides.
        expect_diag(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                           "  unsafe {\n"
                           "    let p: Phys<U8> = phys<U8>(0x4000);\n"
                           "    p.write(true);\n"
                           "    return 0;\n"
                           "  }\n"
                           "}"),
                    "write() value type mismatch");
        // An unsupported Phys element kind is rejected.
        expect_diag(run_tc("fn main() -> Int {\n"
                           "  let p: Phys<Bool> = phys<Bool>(0x4000);\n"
                           "  return 0;\n"
                           "}"),
                    "unsupported Phys element kind 'Bool'");
        // Port reads return each width; writes accept each width.
        expect_ok(run_tc("fn main(pm: cap phys.mem) -> U16 {\n"
                         "  unsafe { return port_inw(5); }\n"
                         "}"));
        expect_ok(run_tc("fn main(pm: cap phys.mem) -> U32 {\n"
                         "  unsafe { return port_inl(5); }\n"
                         "}"));
        expect_ok(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                         "  unsafe {\n"
                         "    port_outw(960, 72);\n"
                         "    return 0;\n"
                         "  }\n"
                         "}"));
        expect_ok(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                         "  unsafe {\n"
                         "    port_outl(960, 72);\n"
                         "    return 0;\n"
                         "  }\n"
                         "}"));
        // A non-Int port address is rejected.
        expect_diag(run_tc("fn main(pm: cap phys.mem) -> U8 {\n"
                           "  unsafe { return port_inb(true); }\n"
                           "}"),
                    "port I/O address must be an Int expression");
}

static void check_types_cov_b7_p5()
{
        // A mismatched port value names the operation.
        expect_diag(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                           "  unsafe {\n"
                           "    port_outb(960, true);\n"
                           "    return 0;\n"
                           "  }\n"
                           "}"),
                    "port I/O value type mismatch for 'port_outb'");
        // A value of exactly the port width matches (covers the
        // value-equals-expected arc, type_check.cpp:3452).
        expect_ok(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                         "  unsafe {\n"
                         "    let x: U8 = port_inb(0x3FD);\n"
                         "    port_outb(0x3FD, x);\n"
                         "    return 0;\n"
                         "  }\n"
                         "}"));
        // A value of exactly the Phys width matches on write()
        // (covers the value-equals-expected arc, type_check.cpp:3376).
        expect_ok(run_tc("fn main(pm: cap phys.mem) -> Int {\n"
                         "  unsafe {\n"
                         "    let fb: Phys<U32> = phys<U32>(0x4000);\n"
                         "    let v: U32 = phys_read_u32(0x4000);\n"
                         "    fb.write(v);\n"
                         "    return 0;\n"
                         "  }\n"
                         "}"));
        // Runtime phys reads accept Int and U64 addresses.
        expect_ok(run_tc("fn main(pm: cap phys.mem) -> U8 {\n"
                         "  unsafe { return phys_read_u8(4096); }\n"
                         "}"));
        expect_ok(run_tc("fn main(pm: cap phys.mem) -> U16 {\n"
                         "  unsafe { return phys_read_u16(4096); }\n"
                         "}"));
        expect_ok(run_tc("fn main(pm: cap phys.mem) -> U32 {\n"
                         "  unsafe { return phys_read_u32(4096); }\n"
                         "}"));
        expect_ok(run_tc("fn main(pm: cap phys.mem) -> U64 {\n"
                         "  unsafe { return phys_read_u64(4096); }\n"
                         "}"));
        expect_ok(run_tc("fn main(pm: cap phys.mem) -> U8 {\n"
                         "  unsafe {\n"
                         "    let fb: U64 = 4096;\n"
                         "    return phys_read_u8(fb);\n"
                         "  }\n"
                         "}"));
        expect_diag(run_tc("fn main(pm: cap phys.mem) -> U8 {\n"
                           "  unsafe { return phys_read_u8(true); }\n"
                           "}"),
                    "runtime phys read address must be an Int or U64");
}

int main()
{
    check_types_cov_b7_p1();
    check_types_cov_b7_p2();
    check_types_cov_b7_p3();
    check_types_cov_b7_p4();
    check_types_cov_b7_p5();
    std::cout << "types_extra_cov5_tests: all passed\n";
    return 0;
}
