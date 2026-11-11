// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage round 8 for src/verification/checker.cpp.
// Each case drives both arms of a genuine source-level branch left
// uncovered in the round-8 gcovr report through the full parse ->
// type-check -> verify pipeline. Inlined stdlib/z3 branches and
// parser/typechecker-shadowed arms are excluded in checker.cpp with
// GCOVR_EXCL_BR_LINE markers, not exercised here.
#include "verification_checker_test_support.h"

using checker_test_support::fail;
using checker_test_support::has_message_substr;
using checker_test_support::verify_program;

static void expect_verified(const std::string& src, const char* what)
{
    const auto res = verify_program(src, what);
    if (!std::holds_alternative<curlee::verification::Verified>(res))
        fail(std::string("expected verified for ") + what);
}

static void expect_rejected(const std::string& src, const char* what,
                            const std::string& needle)
{
    const auto res = verify_program(src, what);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(res))
        fail(std::string("expected diagnostics for ") + what);
    const auto& diags =
        std::get<std::vector<curlee::diag::Diagnostic>>(res);
    if (!has_message_substr(diags, needle))
        fail(std::string("expected diagnostic containing '") + needle +
             "' for " + what);
}

// int_literal_to_decimal (L373/L387/L395/L399): decimal, lower-hex,
// upper-hex (0X and A-F), underscore and >2^64 lexeme arms.
static void check_literal_arms()
{
    expect_verified("fn f() -> Int { return 171; }\n"
                    "fn main() -> Int { return f(); }\n",
                    "decimal literal");
    expect_verified("fn f() -> Int { return 0xab; }\n"
                    "fn main() -> Int { return f(); }\n",
                    "lower hex literal");
    expect_verified("fn f() -> Int { return 0XAB; }\n"
                    "fn main() -> Int { return f(); }\n",
                    "upper hex literal");
    expect_verified("fn f() -> Int { return 1_000; }\n"
                    "fn main() -> Int { return f(); }\n",
                    "underscore literal");
    expect_verified("fn f() -> Int { return 0x1_0000_0000_0000_0000; }\n"
                    "fn main() -> Int { return f(); }\n",
                    "big hex literal");
}

// Runtime phys read widths (L2002 u64 arm and siblings) and the
// variable-port else arm of L4153/L4154 (literal arm is round 7).
static void check_phys_and_port_arms()
{
    expect_verified("fn main(pm: cap phys.mem, a: Int) -> Int {\n"
                    "  unsafe { let v: U8 = phys_read_u8(a);\n"
                    "    phys_write_u8(a, v); }\n"
                    "  return 0; }\n",
                    "runtime phys u8");
    expect_verified("fn main(pm: cap phys.mem, a: Int) -> Int {\n"
                    "  unsafe { let v: U16 = phys_read_u16(a);\n"
                    "    phys_write_u16(a, v); }\n"
                    "  return 0; }\n",
                    "runtime phys u16");
    expect_verified("fn main(pm: cap phys.mem, a: Int) -> Int {\n"
                    "  unsafe { let v: U32 = phys_read_u32(a);\n"
                    "    phys_write_u32(a, v); }\n"
                    "  return 0; }\n",
                    "runtime phys u32");
    expect_verified("fn main(pm: cap phys.mem, a: Int) -> Int {\n"
                    "  unsafe { let v: U64 = phys_read_u64(a);\n"
                    "    phys_write_u64(a, v); }\n"
                    "  return 0; }\n",
                    "runtime phys u64");
    expect_verified("fn f(pm: cap phys.mem, port: Int) -> Int {\n"
                    "  unsafe {\n"
                    "    let v: U8 = port_inb(port);\n"
                    "    port_outb(port, v);\n"
                    "  }\n"
                    "  return 0;\n}\n"
                    "fn main() -> Int { return 0; }\n",
                    "variable port arm");
    expect_verified("fn main(pm: cap phys.mem) -> Int {\n"
                    "  unsafe { return port_inb(0X3FD); }\n}\n",
                    "upper hex port literal");
}

// Float conversion arms L3173 (F32->F64) and L3177 (F64->F32).
static void check_float_conversion_arms()
{
    expect_verified("fn f(y: F32) -> F64 { return f64(y); }\n"
                    "fn main() -> Int { return 0; }\n",
                    "f32 to f64 widening");
    expect_verified("fn f(y: F64) -> F32 { return f32(y); }\n"
                    "fn main() -> Int { return 0; }\n",
                    "f64 to f32 narrowing");
    expect_verified("fn f(n: Int) -> F64 { return f64(n); }\n"
                    "fn main() -> Int { return 0; }\n",
                    "int to f64 conversion");
}

// Enum signature arm (L972), struct-field kind arms (L1012/L1093)
// and struct literal call-arg binding.
static void check_enum_and_struct_arms()
{
    expect_verified("enum E { A; B; }\n"
                    "fn f(e: E) -> Int { return 0; }\n"
                    "fn main() -> Int { return f(E::A); }\n",
                    "enum parameter");
    expect_verified("struct S { x: String; }\n"
                    "fn f(s: S) -> Int [ ensures result == 0; ] {\n"
                    "  return 0;\n}\n"
                    "fn main() -> Int { return 0; }\n",
                    "string field struct");
    expect_verified("struct Pt { x: Int; }\n"
                    "fn f(p: Pt) -> Int { return p.x; }\n"
                    "fn main() -> Int { return f(Pt{ x: 3 }); }\n",
                    "struct literal call arg");
}

// Contract arms: provable ensures verifies, unprovable ensures is
// rejected (solver Unsat vs Sat arms around check_obligation).
static void check_contract_arms()
{
    expect_verified("fn f(a: Int) -> Int\n"
                    "  [ requires a >= 0; ensures result >= 0; ]\n"
                    "{ return a; }\n"
                    "fn main() -> Int { return f(1); }\n",
                    "provable ensures");
    expect_rejected("fn f() -> Int [ ensures result > 100; ] "
                    "{ return 1; }\n"
                    "fn main() -> Int { return f(); }\n",
                    "unprovable ensures", "ensures");
    expect_verified("fn f(a: Int) -> Int\n"
                    "  [ requires a > 0; ensures result > 0; ]\n"
                    "{ return a; }\n"
                    "fn main() -> Int { return f(2); }\n",
                    "requires call ok");
    expect_rejected("fn f(a: Int) -> Int\n"
                    "  [ requires a > 0; ensures result > 0; ]\n"
                    "{ return a; }\n"
                    "fn main() -> Int { return f(0); }\n",
                    "requires call violated", "requires");
}

int main()
{
    check_literal_arms();
    check_phys_and_port_arms();
    check_float_conversion_arms();
    check_enum_and_struct_arms();
    check_contract_arms();
    return 0;
}
