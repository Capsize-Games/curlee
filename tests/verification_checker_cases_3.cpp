// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "verification_checker_test_support.h"
using namespace checker_test_support;

static void added_case_201()
{
    // A struct parameter with an untracked (String) field verifies: the
    // field is skipped when binding per-field symbols.
    {
        const std::string source =
            "struct S { x: String; }\n"
            "fn f(s: S) -> Int [ ensures result == 0; ] {\n"
            "  return 0;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "string field struct");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected struct with String field to verify");
        }
    }
}

static void added_case_202()
{
    // A ghost function with an unsupported parameter type is rejected. (The
    // CLI filters "verification does not support type '...'" diagnostics as
    // non-fatal, so this is asserted via verify_program, not the CLI.)
    {
        const std::string source =
            "ghost fn g(x: String) -> Int { return 0; }\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "ghost string param");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected verification to fail for ghost String param");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "verification does not support type 'String'"))
        {
            fail(
                "expected unsupported-type diagnostic for ghost String param");
        }
    }
}

static void added_case_203()
{
    // Calling that ghost function fails the same way: the rejection fires
    // at registration, so the call site never matters.
    {
        const std::string source =
            "ghost fn g(x: String) -> Int { return 0; }\n"
            "fn main() -> Int { return g(\"hi\"); }\n";
        const auto verified =
            verify_program(source, "ghost string param call");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected verification to fail for ghost String param call");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "verification does not support type 'String'"))
        {
            fail("expected unsupported-type diagnostic for ghost String param "
                 "call");
        }
    }
}

static void added_case_204()
{
    // A ghost function with a Bool parameter binds a Bool snapshot at the
    // call site (the Bool arm of the caller-snapshot binder).
    {
        const std::string source = "ghost fn g(b: Bool) -> Bool [\n"
                                   "  ensures result == b;\n"
                                   "]\n"
                                   "{\n"
                                   "  return b;\n"
                                   "}\n"
                                   "fn main() -> Int {\n"
                                   "  let v: Bool = g(true);\n"
                                   "  return 0;\n"
                                   "}\n";
        const auto verified =
            verify_program(source, "ghost bool param snapshot");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected ghost Bool param call to verify");
        }
    }
}

static void added_case_205()
{
    // A struct literal passed as a call argument binds per-field call-arg
    // symbols for the callee.
    {
        const std::string source =
            "struct Pt { x: Int; }\n"
            "fn f(p: Pt) -> Int { return p.x; }\n"
            "fn main() -> Int { return f(Pt{ x: 3 }); }\n";
        const auto verified =
            verify_program(source, "struct literal call arg");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected struct literal call argument to verify");
        }
    }
}

static void added_case_206()
{
    // A member access passed to a float-signature callee walks the member
    // for obligations without treating it as a struct-array read. (A
    // mixed String/Int callee would also walk, but the String parameter
    // itself is an unsupported-type diagnostic, so the float callee keeps
    // this shape verifiable.)
    {
        const std::string source =
            "struct Pt { x: Int; }\n"
            "fn h(n: Int, y: F32) -> Int { return n; }\n"
            "fn main() -> Int {\n"
            "  let p: Pt = Pt{ x: 1 };\n"
            "  let f: F32 = 1.0;\n"
            "  return h(p.x, f);\n"
            "}\n";
        const auto verified = verify_program(source, "member call arg walk");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected member call argument to verify");
        }
    }
}

static void added_case_207()
{
    // A symbolic index that is unbounded at the call site fails the
    // bounds obligation discharged while walking the call argument. (A
    // float-signature callee walks its arguments without introducing an
    // unsupported-type diagnostic of its own.)
    {
        const std::string source =
            "fn h(n: Int, y: F32) -> Int { return n; }\n"
            "fn main(i: Int) -> Int {\n"
            "  let a: [Int; 2] = [1, 2];\n"
            "  let f: F32 = 1.0;\n"
            "  return h(a[i], f);\n"
            "}\n";
        const auto verified = verify_program(source, "walked symbolic oob");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected walked symbolic index to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "array index out of bounds for 'a'"))
        {
            fail("expected bounds diagnostic for walked symbolic index");
        }
    }
}

static void added_case_208()
{
    // A mixed scalar plus `&mut`-array call verifies: the scalar parameter
    // exercises the forget-mut-facts scan's skip for non-array parameters.
    {
        const std::string source =
            "fn f(x: Int, a: &mut [Int; 2]) -> Int { return x; }\n"
            "fn main() -> Int {\n"
            "  let m: [Int; 2] = [1, 2];\n"
            "  return f(1, &mut m);\n"
            "}\n";
        const auto verified =
            verify_program(source, "mixed scalar mut-array call");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected mixed scalar mut-array call to verify");
        }
    }
}

static void added_case_209()
{
    // A valid static array invariant verifies against its literal
    // initializer.
    {
        const std::string source =
            "static a: [Int; 2] = [0; 2] invariant a[0] >= 0;\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "valid static invariant");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected valid static invariant to verify");
        }
    }
}

static void added_case_210()
{
    // A violated static array invariant fails against its initializer.
    {
        const std::string source =
            "static a: [Int; 2] = [0; 2] invariant a[0] > 5;\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified =
            verify_program(source, "violated static invariant");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected violated static invariant to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "does not hold for its initial value"))
        {
            fail("expected initial-value diagnostic for violated static "
                 "invariant");
        }
    }
}

static void added_case_211()
{
    // A list initializer that reads module state is not modelable, so the
    // static invariant cannot be checked against it.
    {
        const std::string source =
            "static b: Int = 3;\n"
            "static a: [Int; 2] = [b, 0] invariant a[0] >= 0;\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified =
            verify_program(source, "static list init reads global");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected unmodelable static list init to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "cannot check the invariant of 'a' against this initializer"))
        {
            fail("expected initializer diagnostic for static list init");
        }
    }
}

static void added_case_212()
{
    // A repeat initializer that reads module state is likewise unmodelable.
    {
        const std::string source =
            "static b: Int = 3;\n"
            "static a: [Int; 2] = [b; 2] invariant a[0] >= 0;\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified =
            verify_program(source, "static repeat init reads global");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected unmodelable static repeat init to fail "
                 "verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "cannot check the invariant of 'a' against this initializer"))
        {
            fail("expected initializer diagnostic for static repeat init");
        }
    }
}

static void added_case_213()
{
    // An invariant on a struct-element static is rejected: only arrays of
    // Int or unsigned elements are supported.
    {
        const std::string source = "struct Pt { x: Int; }\n"
                                   "static a: [Pt; 2] = [Pt{ x: 1 }; 2] "
                                   "invariant a[0].x >= 0;\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified =
            verify_program(source, "struct static invariant");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected struct static invariant to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "an invariant is supported on arrays of Int or unsigned "
                "elements only"))
        {
            fail("expected element-kind diagnostic for struct static "
                 "invariant");
        }
    }
}

static void added_case_214()
{
    // A requires-guarded unsigned callee alongside a port read is a hard
    // error, not a silent skip: the callee-side contract check refuses
    // the opaque unsigned parameter.
    //
    // NOTE: this pins the callee-side diagnostic. The call-site
    // provenance check below needs an actual call with a U8-typed
    // opaque argument.
    {
        const std::string source =
            "fn consume(x: U8) -> Int [ requires x <= 10; ] { return 0; }\n"
            "fn main(pm: cap phys.mem) -> U16 {\n"
            "  unsafe {\n"
            "    return port_inw(0x60);\n"
            "  }\n"
            "}\n";
        const auto verified =
            verify_program(source, "port read guarded unsigned call");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected port read guarded call to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "cannot prove contract on opaque MMIO read value"))
        {
            fail("expected opaque-contract diagnostic for port read guarded "
                 "call");
        }
    }
}

static void added_case_215()
{
    // A U8-typed port read passed to a requires-guarded unsigned
    // parameter is a hard error at the call site: opaque argument
    // provenance for a non-scalar parameter never degrades to a model.
    {
        const std::string source =
            "fn consume(x: U8) -> Int [ requires x <= 10; ] { return 0; }\n"
            "fn main(pm: cap phys.mem) -> Int {\n"
            "  unsafe {\n"
            "    return consume(port_inb(0x60));\n"
            "  }\n"
            "}\n";
        const auto verified =
            verify_program(source, "port read guarded call site");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected port read guarded call to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "cannot prove call contract on opaque port I/O read argument"))
        {
            fail("expected call-site diagnostic for port read guarded call");
        }
    }
}

static void added_case_216()
{
    // A port read passed to a requires-guarded Int parameter fails the
    // contract normally with a model.
    {
        const std::string source =
            "fn consume(x: Int) -> Int [ requires x <= 10; ] { return x; }\n"
            "fn main(pm: cap phys.mem) -> Int {\n"
            "  unsafe {\n"
            "    return consume(port_inw(0x60));\n"
            "  }\n"
            "}\n";
        const auto verified =
            verify_program(source, "port read guarded int call");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected port read int call to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "requires clause not satisfied"))
        {
            fail("expected requires diagnostic for port read int call");
        }
    }
}

static void added_case_217()
{
    // A module-array read passed to a requires-guarded unsigned parameter
    // is the same callee-side hard error: module contents are opaque to
    // the solver, so the contract on the unsigned parameter cannot be
    // proved.
    {
        const std::string source =
            "static g: [U8; 2] = [0; 2];\n"
            "fn consume(x: U8) -> Int [ requires x <= 10; ] "
            "{ return 0; }\n"
            "fn main() -> Int { return consume(g[0]); }\n";
        const auto verified =
            verify_program(source, "global array read guarded call");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected global array read guarded call to fail "
                 "verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "cannot prove contract on opaque MMIO read value"))
        {
            fail("expected opaque-contract diagnostic for global array read "
                 "call");
        }
    }
}

static void added_case_218()
{
    // A list initializer with a non-literal element verifies: elements
    // that do not lower to literal Ints simply get no per-slot fact.
    {
        const std::string source = "fn main(x: Int) -> Int {\n"
                                   "  let a: [Int; 3] = [x, 0, 1];\n"
                                   "  return a[1];\n"
                                   "}\n";
        const auto verified =
            verify_program(source, "non-literal list element");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected non-literal list element to verify");
        }
    }
}

static void added_case_219()
{
    // A repeat initializer longer than the per-slot bound verifies
    // without per-slot facts.
    {
        const std::string source = "fn main() -> Int {\n"
                                   "  let a: [Int; 65] = [0; 65];\n"
                                   "  return a[3];\n"
                                   "}\n";
        const auto verified =
            verify_program(source, "long repeat initializer");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected long repeat initializer to verify");
        }
    }
}

void run_added_verification_checker_cases_3()
{
    added_case_201();
    added_case_202();
    added_case_203();
    added_case_204();
    added_case_205();
    added_case_206();
    added_case_207();
    added_case_208();
    added_case_209();
    added_case_210();
    added_case_211();
    added_case_212();
    added_case_213();
    added_case_214();
    added_case_215();
    added_case_216();
    added_case_217();
    added_case_218();
    added_case_219();
}
