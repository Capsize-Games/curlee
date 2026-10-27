// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "verification_checker_test_support.h"
using namespace checker_test_support;

static void added_case_001()
{
    // Float junction conditions: && / || / ! over F64 comparisons.
    {
        const std::string source = R"(
fn m(a: F64, b: F64, c: F64, d: F64) -> F64
  [ requires a >= 0.0 && a <= 100.0;
    requires b >= 0.0 && b <= 100.0;
    requires c >= 0.0 && c <= 100.0;
    requires d >= 0.0 && d <= 100.0;
    ensures result >= 0.0 && result <= 100.0; ] {
  if ((a >= b) && (c <= d)) { return a; }
  return b;
}
)";
        const auto verified = verify_program(source, "float && junction");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected float && junction program to verify");
        }
    }
}

static void added_case_002()
{
    {
        const std::string source = R"(
fn m(a: F64, b: F64) -> F64
  [ requires a >= 0.0 && a <= 100.0;
    requires b >= 0.0 && b <= 100.0;
    ensures result >= 0.0 && result <= 100.0; ] {
  if (!(a >= b)) { return b; }
  return a;
}
)";
        const auto verified =
            verify_program(source, "float negation junction");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected float negation program to verify");
        }
    }
}

static void added_case_003()
{
    {
        const std::string source = R"(
fn m(a: F64, b: F64, c: F64, d: F64) -> F64
  [ requires a >= 0.0 && a <= 100.0;
    requires b >= 0.0 && b <= 100.0;
    requires c >= 0.0 && c <= 100.0;
    requires d >= 0.0 && d <= 100.0;
    ensures result >= 0.0 && result <= 100.0; ] {
  if ((a > b) || (c < d)) { return a; }
  return b;
}
)";
        const auto verified = verify_program(source, "float || junction");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected float || junction program to verify");
        }
    }
}

static void added_case_004()
{
    // continue inside for, break/continue outside loops are hard errors.
    {
        const std::string source = R"(
fn main() -> Int {
  let total: Int = 0;
  for (i in 0..10) {
    if (i == 5) { continue; }
    total = total + i;
  }
  return total;
}
)";
        const auto verified = verify_program(source, "for continue program");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected for/continue program to verify");
        }
    }
}

static void added_case_005()
{
    {
        const auto verified =
            verify_program("fn main() -> Int {\n  break;\n  return 0;\n}\n",
                           "break outside loop");
        if (std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected break outside a loop to fail");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "break"))
        {
            fail("expected break diagnostic to mention break");
        }
    }
}

static void added_case_006()
{
    {
        const auto verified =
            verify_program("fn main() -> Int {\n  continue;\n  return 0;\n}\n",
                           "continue outside loop");
        if (std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected continue outside a loop to fail");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "continue"))
        {
            fail("expected continue diagnostic to mention continue");
        }
    }
}

static void added_case_007()
{
    // Const Int list global with a negated element (surface-reachable).
    {
        const std::string source = R"(
const xs: [Int; 3] = [1, -2, 3];
fn main() -> Int {
  return xs[0] + xs[1] + xs[2];
}
)";
        const auto verified = verify_program(source, "const negated list");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected const negated-element list to verify");
        }
    }
}

static void added_case_008()
{
    // Ghost snapshot of a Bool parameter.
    {
        const std::string source = R"(
fn main(x: Bool) -> Bool [ ensures result == x; ] {
  ghost let snap = x;
  return snap;
}
)";
        const auto verified = verify_program(source, "ghost bool snapshot");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected ghost bool snapshot program to verify");
        }
    }
}

static void added_case_009()
{
    // F32 bounded identity verifies through the F32 literal path.
    {
        const std::string source = R"(
fn m(x: F32) -> F32
  [ requires x >= 0.0 && x <= 100.0;
    ensures result >= 0.0 && result <= 100.0; ] {
  return x;
}
)";
        const auto verified = verify_program(source, "f32 identity");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected f32 identity program to verify");
        }
    }
}

static void added_case_010()
{
    // Mixing an Int name with a float literal in a contract fails.
    {
        const std::string source = R"(
fn m(x: Int) -> Int [ requires x > 1.5; ] {
  return x;
}
)";
        const auto verified = verify_program(source, "mixed requires");
        if (std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected mixed Int/float contract to fail");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "cannot be compared"))
        {
            fail("expected mixing diagnostic for float/Int contract");
        }
    }
}

static void added_case_011()
{
    // A non-finite F32 literal fails at emission once the F32 type is known.
    {
        const std::string source = "fn main() -> F32 { return 1e40; }\n";
        const auto program =
            parse_program_or_fail(source, "non-finite F32 literal");
        const auto typed = curlee::types::type_check(program);
        if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                typed))
        {
            fail("expected type checking to succeed for non-finite F32 "
                 "literal");
        }
        const auto emitted = curlee::compiler::emit_bytecode(
            program, &std::get<curlee::types::TypeInfo>(typed));
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                emitted))
        {
            fail("expected emission to fail for non-finite F32 literal");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(emitted),
                "is not a finite F32 value"))
        {
            fail("expected F32 finiteness diagnostic");
        }
    }
}

static void added_case_012()
{
    // --- Opaque-read contracts (port I/O, MMIO, module statics) ---
    // A `where` refinement on a port-read binding is rejected with the
    // port-I/O message plus the opaque note, never silently passed.
    {
        const std::string source =
            "fn main(pm: cap phys.mem) -> U16 {\n"
            "  unsafe {\n"
            "    let v: U16 where v > 0 = port_inw(0x3FD);\n"
            "    return v;\n"
            "  }\n"
            "}\n";
        const auto verified = verify_program(source, "port refinement test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail(
                "expected verification to fail for port-read refinement test");
        }
        const auto& diags =
            std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(
                diags,
                "cannot prove refinement on opaque port I/O read value"))
        {
            fail("expected port-I/O refinement diagnostic");
        }
        if (!any_note_has_substr(diags, "port I/O read is opaque"))
        {
            fail("expected port-I/O opaque note");
        }
    }
}

static void added_case_013()
{
    // A `where` refinement on an MMIO-read binding names the MMIO kind.
    {
        const std::string source =
            "fn main(pm: cap phys.mem) -> U8 {\n"
            "  unsafe {\n"
            "    let v: U8 where v > 0 = phys_read_u8(4096);\n"
            "    return v;\n"
            "  }\n"
            "}\n";
        const auto verified = verify_program(source, "mmio refinement test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail(
                "expected verification to fail for MMIO-read refinement test");
        }
        const auto& diags =
            std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(
                diags, "cannot prove refinement on opaque MMIO read value"))
        {
            fail("expected MMIO refinement diagnostic");
        }
        if (!any_note_has_substr(diags, "MMIO read is opaque"))
        {
            fail("expected MMIO opaque note");
        }
    }
}

static void added_case_014()
{
    // A refinement mentioning a module-level static names the global kind.
    {
        const std::string source = "static g: Int = 5;\n"
                                   "fn main() -> Int {\n"
                                   "  let v: Int where v == g = 1;\n"
                                   "  return v;\n"
                                   "}\n";
        const auto verified = verify_program(source, "global refinement test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected verification to fail for global refinement test");
        }
        const auto& diags =
            std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "cannot prove contract on module-level "
                                       "mutable state (opaque to the "
                                       "verifier)"))
        {
            fail("expected module-state refinement diagnostic");
        }
        if (!any_note_has_substr(diags,
                                 "module-level mutable state is opaque"))
        {
            fail("expected module-state opaque note");
        }
    }
}

static void added_case_015()
{
    // Unsigned element-kind parameters are opaque: a `requires` on one is
    // rejected rather than assumed.
    {
        const std::string source =
            "fn f(v: U16) -> U16 [ requires v > 0; ] {\n"
            "  return v;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified =
            verify_program(source, "opaque param requires test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected verification to fail for opaque param requires "
                 "test");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "cannot prove contract on opaque MMIO read value"))
        {
            fail("expected opaque param requires diagnostic");
        }
    }
}

static void added_case_016()
{
    // A `where` refinement on an unsigned element-kind parameter is rejected.
    {
        const std::string source = "fn f(v: U16 where v > 0) -> U16 {\n"
                                   "  return v;\n"
                                   "}\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified =
            verify_program(source, "opaque param refinement test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected verification to fail for opaque param refinement "
                 "test");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "cannot prove contract on opaque MMIO read value"))
        {
            fail("expected opaque param refinement diagnostic");
        }
    }
}

static void added_case_017()
{
    // Returning a port read directly with an `ensures` on `result` names the
    // port kind and the result noun.
    {
        const std::string source =
            "fn f(pm: cap phys.mem) -> U16 [ ensures result > 0; ] {\n"
            "  unsafe {\n"
            "    return port_inw(0x3FD);\n"
            "  }\n"
            "}\n"
            "fn main() -> Int {\n"
            "  return 0;\n"
            "}\n";
        const auto verified =
            verify_program(source, "port return ensures test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected verification to fail for port return ensures test");
        }
        const auto& diags =
            std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(
                diags, "cannot prove ensures on opaque port I/O read result"))
        {
            fail("expected port return ensures diagnostic");
        }
        if (!any_note_has_substr(diags, "port I/O read is opaque"))
        {
            fail("expected port return opaque note");
        }
    }
}

void run_added_verification_checker_cases_1()
{
    added_case_001();
    added_case_002();
    added_case_003();
    added_case_004();
    added_case_005();
    added_case_006();
    added_case_007();
    added_case_008();
    added_case_009();
    added_case_010();
    added_case_011();
    added_case_012();
    added_case_013();
    added_case_014();
    added_case_015();
    added_case_016();
    added_case_017();
}
