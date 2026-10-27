// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "verification_checker_test_support.h"
using namespace checker_test_support;

static void added_case_301()
{
    // A ghost snapshot of a String expression is rejected: strings have
    // no solver carrier. (The message prefix differs from the filtered
    // "does not support type '...'" family, so this is CLI-faithful.)
    {
        const std::string source = "fn main() -> Int {\n"
                                   "  ghost let s = \"hi\";\n"
                                   "  return 0;\n"
                                   "}\n";
        const auto verified = verify_program(source, "ghost let string");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected ghost String snapshot to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "verification does not support String expressions"))
        {
            fail("expected String-expression diagnostic for ghost let");
        }
    }
}

static void added_case_302()
{
    // A ghost snapshot of a Bool binds a Bool snapshot constant.
    {
        const std::string source = "fn main(x: Int) -> Int {\n"
                                   "  ghost let g = true;\n"
                                   "  return x;\n"
                                   "}\n";
        const auto verified = verify_program(source, "ghost let bool");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected ghost Bool snapshot to verify");
        }
    }
}

static void added_case_303()
{
    // A ghost snapshot of a struct literal is rejected: only scalar
    // snapshots are modelable.
    {
        const std::string source = "struct Pt { x: Int; }\n"
                                   "fn main() -> Int {\n"
                                   "  ghost let g = Pt{ x: 1 };\n"
                                   "  return 0;\n"
                                   "}\n";
        const auto verified = verify_program(source, "ghost let struct");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected ghost struct snapshot to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "unsupported expression in verification"))
        {
            fail("expected unsupported-expression diagnostic for ghost struct "
                 "let");
        }
    }
}

static void added_case_304()
{
    // A contract-block ghost let over a Bool parameter binds a Bool
    // snapshot at each call site (the callee-snapshot binder's Bool
    // arm, which body-level ghost lets never reach).
    {
        const std::string source = "fn idb(b: Bool) -> Bool\n"
                                   "  [ ghost let flag = b;\n"
                                   "    ensures result == flag; ]\n"
                                   "{\n"
                                   "  return b;\n"
                                   "}\n"
                                   "fn main() -> Int {\n"
                                   "  let t: Bool = true;\n"
                                   "  let v: Bool = idb(t);\n"
                                   "  return 0;\n"
                                   "}\n";
        const auto verified =
            verify_program(source, "contract ghost let bool");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected contract Bool snapshot to verify");
        }
    }
}

static void added_case_305()
{
    // A contract float literal that underflows to zero is rejected.
    {
        const std::string source =
            "fn f(x: F32) -> F32 [ requires x > 1e-999; ] "
            "{ return x; }\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified =
            verify_program(source, "underflowing float literal");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected underflowing float literal to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "underflows to zero in F64"))
        {
            fail("expected underflow diagnostic for float literal");
        }
    }
}

static void added_case_306()
{
    // A contract float literal in the subnormal range is rejected: the
    // error model does not cover subnormals.
    {
        const std::string source =
            "fn f(x: F64) -> F64 [ requires x > 1e-310; ] "
            "{ return x; }\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified =
            verify_program(source, "subnormal float literal");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected subnormal float literal to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "in the subnormal range of F64"))
        {
            fail("expected subnormal diagnostic for float literal");
        }
    }
}

static void added_case_307()
{
    // A contract float literal outside the representable range is
    // rejected.
    {
        const std::string source = "fn f(x: F64) -> F64 [ requires x < "
                                   "99999999999999999999999e999999999; ] "
                                   "{ return x; }\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified =
            verify_program(source, "unrepresentable float literal");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail(
                "expected unrepresentable float literal to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "outside the representable range of F64"))
        {
            fail("expected range diagnostic for float literal");
        }
    }
}

static void added_case_308()
{
    // Arithmetic mixing a float with an Int is rejected in a predicate.
    {
        const std::string source =
            "fn f(x: F32) -> F32 [ requires x + 1 > 0.0; ] "
            "{ return x; }\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified =
            verify_program(source, "float-int arithmetic mix");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected float-int mix to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "cannot be combined with an Int/Bool value"))
        {
            fail("expected mixing diagnostic for float-int arithmetic");
        }
    }
}

static void added_case_309()
{
    // Comparing a float with an Int is rejected in a predicate.
    {
        const std::string source = "fn f(x: F32) -> F32 [ requires x > 1; ] "
                                   "{ return x; }\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified =
            verify_program(source, "float-int comparison mix");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected float-int comparison to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "cannot be compared with an Int/Bool value"))
        {
            fail("expected mixing diagnostic for float-int comparison");
        }
    }
}

static void added_case_310()
{
    // The float remainder operator is rejected in a predicate.
    {
        const std::string source =
            "fn f(x: F32) -> F32 [ requires x % 2.0 > 0.0; ] "
            "{ return x; }\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "float remainder");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected float remainder to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "'%' is not supported on floating-point operands"))
        {
            fail("expected remainder diagnostic for float operands");
        }
    }
}

static void added_case_311()
{
    // Bitwise operators reject float operands in a predicate.
    {
        const std::string source =
            "fn f(x: F32) -> F32 [ requires (x << 1) > 0.0; ] "
            "{ return x; }\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "float shift");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected float shift to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "bitwise operators do not support floating-point operands"))
        {
            fail("expected bitwise diagnostic for float shift");
        }
    }
}

static void added_case_312()
{
    // A struct member contract verifies on a plain name base.
    {
        const std::string source = "struct Pt { x: Int; }\n"
                                   "fn f(p: Pt) -> Int [ requires p.x > 0; ] "
                                   "{ return p.x; }\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "struct member contract");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected struct member contract to verify");
        }
    }
}

static void added_case_313()
{
    // A struct member access through a parenthesized base is rejected:
    // predicates require a plain name base.
    {
        const std::string source =
            "struct Pt { x: Int; }\n"
            "fn f(p: Pt) -> Int [ requires (p).x > 0; ] "
            "{ return p.x; }\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified =
            verify_program(source, "grouped member contract");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected grouped member contract to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "requires a plain name base"))
        {
            fail("expected plain-base diagnostic for grouped member");
        }
    }
}

static void added_case_314()
{
    // A member contract on a non-struct value is rejected.
    {
        const std::string source = "fn f(a: Int) -> Int [ requires a.x > 0; ] "
                                   "{ return a; }\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified =
            verify_program(source, "non-struct member contract");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected non-struct member contract to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "'a' is not a struct value here"))
        {
            fail("expected struct-value diagnostic for non-struct member");
        }
    }
}

static void added_case_315()
{
    // An unknown struct field in a contract is rejected.
    {
        const std::string source =
            "struct Pt { x: Int; }\n"
            "fn f(p: Pt) -> Int [ requires p.zzz > 0; ] "
            "{ return p.x; }\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "unknown field contract");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                verified))
        {
            fail("expected unknown field contract to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "unknown or unmodeled struct field 'zzz'"))
        {
            fail("expected unknown-field diagnostic for member contract");
        }
    }
}

static void added_case_316()
{
    // A fuel-bound function with an unsafe block verifies: costing
    // descends into the unsafe body.
    {
        const std::string source =
            "fn main(pm: cap phys.mem) -> Int [ fuel 50; ] {\n"
            "  unsafe {\n"
            "    let v: U8 = port_inb(0x60);\n"
            "    return 0;\n"
            "  }\n"
            "}\n";
        const auto verified = verify_program(source, "unsafe block fuel");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected unsafe block fuel program to verify");
        }
    }
}

static void added_case_317()
{
    // An empty unsafe block verifies under fuel: the empty body costs
    // zero.
    {
        const std::string source = "fn main() -> Int [ fuel 50; ] {\n"
                                   "  unsafe {\n"
                                   "  }\n"
                                   "  return 0;\n"
                                   "}\n";
        const auto verified = verify_program(source, "empty unsafe fuel");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected empty unsafe fuel program to verify");
        }
    }
}

static void added_case_318()
{
    // A parenthesized expression in a fuel function costs its inner
    // expression.
    {
        const std::string source = "fn main(x: Int) -> Int [ fuel 50; ] {\n"
                                   "  let y: Int = (x + 1);\n"
                                   "  return y;\n"
                                   "}\n";
        const auto verified =
            verify_program(source, "grouped expression fuel");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected grouped expression fuel program to verify");
        }
    }
}

static void added_case_319()
{
    // A fuel function with an else-less if verifies: costing collects
    // bindings from the taken branch only.
    {
        const std::string source = "fn main(x: Int) -> Int [ fuel 50; ] {\n"
                                   "  let y: Int = 0;\n"
                                   "  if (x > 0) {\n"
                                   "    y = 1;\n"
                                   "  }\n"
                                   "  return y;\n"
                                   "}\n";
        const auto verified = verify_program(source, "if without else fuel");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected if-without-else fuel program to verify");
        }
    }
}

void run_added_verification_checker_cases_4()
{
    added_case_301();
    added_case_302();
    added_case_303();
    added_case_304();
    added_case_305();
    added_case_306();
    added_case_307();
    added_case_308();
    added_case_309();
    added_case_310();
    added_case_311();
    added_case_312();
    added_case_313();
    added_case_314();
    added_case_315();
    added_case_316();
    added_case_317();
    added_case_318();
    added_case_319();
}
