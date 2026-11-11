// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage round 7 (branch 0) for src/verification/checker.cpp.
// Each case drives both arms of a genuine source-level branch left
// uncovered in /tmp/r7/branches.md through the full parse ->
// type-check -> verify pipeline. Inlined stdlib/variant branches
// with no source-level decision are excluded in checker.cpp with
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

// L2129 parse_port_literal hex arm + decimal arm; L2651-L2653
// opaque_contract_message port vs MMIO arms.
static void check_port_and_opaque_arms()
{
    expect_verified("fn main(pm: cap phys.mem) -> U32 {\n"
                    "  unsafe {\n"
                    "    port_outb(0x3FB, 0x03);\n"
                    "    let lsr: U8 = port_inb(0x3FD);\n"
                    "    port_outb(0x3F8, lsr);\n"
                    "    return port_inl(0xCFC);\n"
                    "  }\n}\n",
                    "hex port literal arm L2129");
    expect_verified("fn main(pm: cap phys.mem) -> U32 {\n"
                    "  unsafe {\n"
                    "    let lsr: U8 = port_inb(1021);\n"
                    "    port_outb(1016, lsr);\n"
                    "    return port_inl(3324);\n"
                    "  }\n}\n",
                    "decimal port literal arm L2129");
    expect_rejected("fn main(pm: cap phys.mem) -> Int {\n"
                    "  unsafe {\n"
                    "    let v: U8 where v > 0 = port_inb(0x3FD);\n"
                    "  }\n  return 0;\n}\n",
                    "opaque port refinement L2652", "opaque port");
    expect_rejected("fn main(pm: cap phys.mem) -> Int {\n"
                    "  unsafe {\n"
                    "    let reg: Phys<U32> = phys<U32>(0xFE00_0000);\n"
                    "    let v: U32 where v > 0 = reg.read();\n"
                    "  }\n  return 0;\n}\n",
                    "opaque MMIO refinement L2653", "opaque MMIO");
}

// L4103 PhysWriteExpr lowering + runtime phys write happy arms.
static void check_phys_write_arms()
{
    expect_verified("fn main(pm: cap phys.mem) -> Unit {\n"
                    "  unsafe {\n"
                    "    let fb: Phys<U32> = phys<U32>(0xFD00_0000);\n"
                    "    fb.write(0xFF8800);\n"
                    "    let v: U32 = fb.read();\n"
                    "  }\n  return;\n}\n",
                    "Phys write/read happy L4103");
    expect_verified("fn main(pm: cap phys.mem) -> Int {\n"
                    "  unsafe {\n"
                    "    phys_write_u8(1048576, 0x01);\n"
                    "    phys_write_u32(1048576, 0x00FF00);\n"
                    "  }\n  return 0;\n}\n",
                    "runtime phys write happy");
}

// L3938 ShiftRight bitwise arm + L8998 continue-in-loop arm.
static void check_shift_and_loop_arms()
{
    expect_verified("fn f(a: Int) -> Int\n"
                    "  [ requires a >= 0 && a < 100; ensures result >= 0; ]\n"
                    "{ return (a >> 1) * 2; }\n"
                    "fn main() -> Int { return f(8); }\n",
                    "shift-right arm L3938");
    expect_verified("fn f(n: Int) -> Int\n"
                    "  [ requires n >= 0; ensures result >= 0; ] {\n"
                    "  let i: Int = 0;\n"
                    "  while (i < n) [ invariant 0 <= i && i <= n;\n"
                    "    decreases n - i; ] {\n"
                    "    i = i + 1;\n"
                    "    if (i == 2) { continue; }\n"
                    "  }\n"
                    "  return i;\n"
                    "}\n"
                    "fn main() -> Int { return f(4); }\n",
                    "continue arm L8998");
}

// Float obligation arms: discharged vs rejected ensures.
static void check_float_arms()
{
    expect_verified("fn f(x: F64) -> F64 { return x; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "float identity happy");
    expect_rejected("fn f() -> Int [ ensures result > 100; ] "
                    "{ return 1; }\n"
                    "fn main() -> Int { return f(); }\n",
                    "ensures discharge sad", "ensures");
}

int main()
{
    check_port_and_opaque_arms();
    check_phys_write_arms();
    check_shift_and_loop_arms();
    check_float_arms();
    return 0;
}
