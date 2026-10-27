// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "verification_checker_test_support.h"
using namespace checker_test_support;

static void added_case_101()
{
    // A callee whose `ensures` mentions a module static fails both at its own
    // exit and where the clause is inherited at the call site.
    {
        const std::string source =
            "static g: Int = 5;\n"
            "fn get() -> Int [ ensures result == g; ] {\n"
            "  return g;\n"
            "}\n"
            "fn main() -> Int { return get(); }\n";
        const auto verified = verify_program(source, "global ensures test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected verification to fail for global ensures test");
        }
        const auto& diags =
            std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "cannot prove ensures on module-level "
                                       "mutable state (opaque to the "
                                       "verifier)"))
        {
            fail("expected module-state ensures diagnostic");
        }
        if (!any_note_has_substr(diags,
                                 "module-level mutable state is opaque"))
        {
            fail("expected module-state ensures note");
        }
    }
}

static void added_case_102()
{
    // A port address that overflows uint64 is not a constant literal, even
    // though the lexer accepts the digits: the return is lowered because the
    // function carries an `ensures` clause.
    {
        const std::string source =
            "fn main(pm: cap phys.mem) -> U16 [ ensures true; ] {\n"
            "  unsafe {\n"
            "    return port_inw(0xFFFFFFFFFFFFFFFFFF);\n"
            "  }\n"
            "}\n";
        const auto verified = verify_program(source, "port overflow test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected verification to fail for overflowing port literal");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "port I/O address must be a constant literal"))
        {
            fail("expected constant-literal diagnostic for overflowing port");
        }
    }
}

static void added_case_103()
{
    // A loop invariant mentioning a module static is rejected as an opaque
    // contract rather than lowered.
    {
        const std::string source = "static g: Int = 0;\n"
                                   "fn main() -> Int {\n"
                                   "  let i: Int = 0;\n"
                                   "  let n: Int = 10;\n"
                                   "  while (i < n)\n"
                                   "    [ invariant 0 <= i && g == 0; ]\n"
                                   "  {\n"
                                   "    let _dummy: Int = i + 1;\n"
                                   "  }\n"
                                   "  return i;\n"
                                   "}\n";
        const auto verified = verify_program(source, "global invariant test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected verification to fail for global invariant test");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "cannot prove contract on module-level mutable state (opaque "
                "to the "
                "verifier)"))
        {
            fail("expected module-state invariant diagnostic");
        }
    }
}

static void added_case_104()
{
    // --- Float, literal and array edge diagnostics ---

    // A non-finite F32 literal in a verified return is rejected once the
    // function carries a contract (which forces lowering of the return).
    {
        const std::string source =
            "fn f() -> F32 [ ensures result > 0.0; ] {\n"
            "  return 1e40;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "non-finite F32 return");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected verification to fail for non-finite F32 return");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "outside the representable range of F32"))
        {
            fail("expected range diagnostic for non-finite F32 return");
        }
    }
}

static void added_case_105()
{
    // Non-linear Int multiplication is rejected in contracts.
    {
        const std::string source =
            "fn f(x: Int, y: Int) -> Int [ ensures result == x * y; ] {\n"
            "  return x * y;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "non-linear mult");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail(
                "expected verification to fail for non-linear multiplication");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "non-linear multiplication is not supported"))
        {
            fail("expected non-linear diagnostic for Int multiplication");
        }
    }
}

static void added_case_106()
{
    // A float `<` in a branch condition verifies (covers the float Less path).
    {
        const std::string source = "fn f(x: F32, y: F32) -> Int {\n"
                                   "  if (x < y) {\n"
                                   "    return 1;\n"
                                   "  }\n"
                                   "  return 0;\n"
                                   "}\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "float less branch");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected float `<` branch to verify");
        }
    }
}

static void added_case_107()
{
    // A lowercase hex port literal verifies and exercises the lowercase
    // digit conversion (the callee contract rejects the opaque result, which
    // is asserted; the literal lowering runs first).
    {
        const std::string source =
            "fn f(pm: cap phys.mem) -> U16 [ ensures result > 0; ] {\n"
            "  unsafe {\n"
            "    return port_inw(0xab);\n"
            "  }\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "lowercase hex port");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail(
                "expected verification to fail for lowercase hex port return");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "cannot prove ensures on opaque port I/O read result"))
        {
            fail("expected opaque diagnostic for lowercase hex port return");
        }
    }
}

static void added_case_108()
{
    // A constant out-of-bounds index is rejected at type-check time (see the
    // direct type_check test in types_extra_tests.cpp).
    // A narrowing store outside the element range is rejected.
    {
        const std::string source = "fn main() -> Int {\n"
                                   "  let a: [U8; 2] = [0; 2];\n"
                                   "  a[0] = 300;\n"
                                   "  return 0;\n"
                                   "}\n";
        const auto verified = verify_program(source, "narrowing store");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected verification to fail for out-of-range narrowing "
                 "store");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "narrowing store out of range"))
        {
            fail("expected range diagnostic for narrowing store");
        }
    }
}

static void added_case_109()
{
    // A `true` Bool const folds and verifies in contracts and bodies.
    {
        const std::string source = "const B: Bool = true;\n"
                                   "fn main() -> Bool [ ensures B; ] {\n"
                                   "  return B;\n"
                                   "}\n";
        const auto verified = verify_program(source, "true Bool const");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected true Bool const to verify");
        }
    }
}

static void added_case_110()
{
    // Static invariants: a good initializer verifies, a bad one fails.
    {
        const std::string good =
            "static level: [Int; 4] = [0; 4]\n"
            "  invariant forall i in 0..4: 0 <= level[i] && "
            "level[i] <= 100;\n"
            "fn main() -> Int {\n"
            "  return 0;\n"
            "}\n";
        const auto verified = verify_program(good, "static invariant good");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected good static invariant to verify");
        }
    }
}

static void added_case_111()
{
    {
        const std::string bad =
            "static level: [Int; 4] = [200; 4]\n"
            "  invariant forall i in 0..4: 0 <= level[i] && "
            "level[i] <= 100;\n"
            "fn main() -> Int {\n"
            "  return 0;\n"
            "}\n";
        const auto verified = verify_program(bad, "static invariant bad");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected verification to fail for bad static invariant");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "does not hold for its initial value"))
        {
            fail("expected initial-value diagnostic for bad static invariant");
        }
    }
}

static void added_case_112()
{
    // A zero-length array type is rejected at type-check time (see the
    // direct type_check test in types_extra_tests.cpp).
    // Reassigning a float variable from another float variable verifies.
    {
        const std::string source = "fn main() -> F32 {\n"
                                   "  let x: F32 = 0.0;\n"
                                   "  let y: F32 = 0.0;\n"
                                   "  y = x;\n"
                                   "  return y;\n"
                                   "}\n";
        const auto verified = verify_program(source, "float var reassignment");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected float variable reassignment to verify");
        }
    }
}

static void added_case_113()
{
    // Int -> F32 conversion lowers (the magnitude obligation fires after).
    {
        const std::string source =
            "fn f(x: Int) -> F32 [ ensures result > 0.0; ] {\n"
            "  return f32(x);\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "int to f32 conversion");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected verification to fail for Int to F32 conversion");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "exact only for a value within the format's exact-integer "
                "limit"))
        {
            fail("expected exactness diagnostic for Int to F32 conversion");
        }
    }
}

static void added_case_114()
{
    // F32 -> F64 widening lowers (the magnitude obligation fires after).
    {
        const std::string source =
            "fn f(y: F32) -> F64 [ ensures result > 0.0; ] {\n"
            "  return f64(y);\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "f32 to f64 widening");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected verification to fail for F32 to F64 widening");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "magnitude obligation not discharged"))
        {
            fail("expected magnitude diagnostic for F32 to F64 widening");
        }
    }
}

static void added_case_115()
{
    // F64 -> F32 narrowing lowers with rounding (magnitude fires after).
    {
        const std::string source =
            "fn f(y: F64) -> F32 [ ensures result > 0.0; ] {\n"
            "  return f32(y);\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "f64 to f32 narrowing");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected verification to fail for F64 to F32 narrowing");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "magnitude obligation not discharged"))
        {
            fail("expected magnitude diagnostic for F64 to F32 narrowing");
        }
    }
}

static void added_case_116()
{
    // A symbolic out-of-bounds read is rejected by the verifier (the
    // type checker only gates constant indices).
    {
        const std::string source =
            "fn f(i: Int) -> Int [ requires i == 5; ] {\n"
            "  let a: [Int; 2] = [1, 2];\n"
            "  return a[i];\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "symbolic oob read");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected verification to fail for symbolic out-of-bounds "
                 "read");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "array index out of bounds for 'a'"))
        {
            fail("expected bounds diagnostic for symbolic out-of-bounds read");
        }
    }
}

static void added_case_117()
{
    // A negative narrowing store to a U64 array names the non-negativity
    // rule (the U8 "max 255" variant is covered by the narrowing test).
    {
        const std::string source = "fn main() -> Int {\n"
                                   "  let a: [U64; 2] = [0; 2];\n"
                                   "  a[0] = 0 - 5;\n"
                                   "  return 0;\n"
                                   "}\n";
        const auto verified = verify_program(source, "negative u64 store");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected verification to fail for negative U64 store");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "narrowing store out of range for 'a' (U64, must be "
                "non-negative)"))
        {
            fail("expected non-negativity diagnostic for negative U64 store");
        }
    }
}

void run_added_verification_checker_cases_2()
{
    added_case_101();
    added_case_102();
    added_case_103();
    added_case_104();
    added_case_105();
    added_case_106();
    added_case_107();
    added_case_108();
    added_case_109();
    added_case_110();
    added_case_111();
    added_case_112();
    added_case_113();
    added_case_114();
    added_case_115();
    added_case_116();
    added_case_117();
}
