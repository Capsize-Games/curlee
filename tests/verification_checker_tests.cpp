// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include <cstdlib>
#include <curlee/compiler/emitter.h>
#include <curlee/diag/diagnostic.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/source/span.h>
#include <curlee/types/type_check.h>
#include <curlee/verification/checker.h>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static curlee::parser::Program parse_program_or_fail(std::string_view source,
                                                     const std::string& what)
{
    const auto lexed = curlee::lexer::lex(source);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        fail("expected lexing to succeed for " + what);
    }

    const auto& tokens = std::get<std::vector<curlee::lexer::Token>>(lexed);
    auto parsed = curlee::parser::parse(tokens);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(parsed))
    {
        fail("expected parsing to succeed for " + what);
    }

    return std::get<curlee::parser::Program>(std::move(parsed));
}

static std::variant<curlee::verification::Verified, std::vector<curlee::diag::Diagnostic>>
verify_program(std::string_view source, const std::string& what)
{
    auto program = parse_program_or_fail(source, what);

    const auto typed = curlee::types::type_check(program);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(typed))
    {
        fail("expected type checking to succeed for " + what);
    }

    const auto& type_info = std::get<curlee::types::TypeInfo>(typed);
    return curlee::verification::verify(program, type_info);
}

// Like verify_program, but also captures the unproven-array-access spans
// (the list `curlee check --strict-loops` and codegen's runtime guard both
// consume) so a test can assert which accesses were, or were not, proven
// sound for every loop iteration.
static std::variant<curlee::verification::Verified, std::vector<curlee::diag::Diagnostic>>
verify_program_accesses(std::string_view source, const std::string& what,
                        std::vector<curlee::source::Span>& out_unproven)
{
    auto program = parse_program_or_fail(source, what);

    const auto typed = curlee::types::type_check(program);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(typed))
    {
        fail("expected type checking to succeed for " + what);
    }

    const auto& type_info = std::get<curlee::types::TypeInfo>(typed);
    return curlee::verification::verify(program, type_info, nullptr,
                                        &out_unproven);
}

static bool has_message_substr(const std::vector<curlee::diag::Diagnostic>& diags,
                               std::string_view needle)
{
    for (const auto& d : diags)
    {
        if (d.message.find(needle) != std::string::npos)
        {
            return true;
        }
    }
    return false;
}

static bool any_note_has_prefix(const std::vector<curlee::diag::Diagnostic>& diags,
                                std::string_view prefix)
{
    for (const auto& d : diags)
    {
        for (const auto& n : d.notes)
        {
            if (n.message.rfind(prefix, 0) == 0)
            {
                return true;
            }
        }
    }
    return false;
}

static bool any_note_has_substr(const std::vector<curlee::diag::Diagnostic>& diags,
                                std::string_view needle)
{
    for (const auto& d : diags)
    {
        for (const auto& n : d.notes)
        {
            if (n.message.find(needle) != std::string::npos)
            {
                return true;
            }
        }
    }
    return false;
}

int main()
{
    {
        // Call-site checking: requires clause should be enforced on calls.
        const std::string source = "fn take_nonzero(x: Int where x > 0) -> Int [\n"
                                   "  requires x != 0;\n"
                                   "] {\n"
                                   "  return x;\n"
                                   "}\n"
                                   "fn main() -> Int {\n"
                                   "  return take_nonzero(0);\n"
                                   "}\n";

        const auto verified = verify_program(source, "requires clause call-site test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for requires clause call-site test");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "requires clause not satisfied"))
        {
            fail("expected requires clause not satisfied diagnostic");
        }
        if (!any_note_has_prefix(diags, "goal: "))
        {
            fail("expected goal note for requires failure");
        }
        if (!any_note_has_prefix(diags, "model:"))
        {
            fail("expected model note for requires failure");
        }
        if (!any_note_has_prefix(diags, "hint:"))
        {
            fail("expected hint note for requires failure");
        }
    }

    {
        // Return checking: ensures clause should be enforced.
        const std::string source = "fn pos() -> Int [\n"
                                   "  ensures result > 0;\n"
                                   "] {\n"
                                   "  return 0;\n"
                                   "}\n"
                                   "fn main() -> Int {\n"
                                   "  return pos();\n"
                                   "}\n";

        const auto verified = verify_program(source, "ensures clause return test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for ensures clause return test");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "ensures clause not satisfied"))
        {
            fail("expected ensures clause not satisfied diagnostic");
        }
        if (!any_note_has_prefix(diags, "goal: "))
        {
            fail("expected goal note for ensures failure");
        }
        if (!any_note_has_prefix(diags, "model:"))
        {
            fail("expected model note for ensures failure");
        }
        if (!any_note_has_prefix(diags, "hint:"))
        {
            fail("expected hint note for ensures failure");
        }
    }

    {
        // Expressions in verification: non-linear multiplication is rejected.
        const std::string source = "fn bad_mul(a: Int, b: Int) -> Int [\n"
                                   "  ensures result > 0;\n"
                                   "] {\n"
                                   "  return a * b;\n"
                                   "}\n"
                                   "fn main() -> Int {\n"
                                   "  return bad_mul(2, 3);\n"
                                   "}\n";

        const auto verified = verify_program(source, "non-linear multiplication test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for non-linear multiplication test");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "non-linear multiplication is not supported"))
        {
            fail("expected non-linear multiplication diagnostic");
        }
    }

    {
        // Expressions in verification: calls are not supported in expressions lowered to the
        // solver.
        const std::string source = "fn id(x: Int) -> Int { return x; }\n"
                                   "fn main() -> Int [ ensures result > 0; ] {\n"
                                   "  return id(1);\n"
                                   "}\n";

        const auto verified = verify_program(source, "calls unsupported in verification expr test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for call-in-expression test");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "calls are not supported in verification expressions"))
        {
            fail("expected calls unsupported diagnostic");
        }
    }

    {
        // Signature filtering: verification only supports Int/Bool.
        const std::string source = "fn bad_param(x: String) -> Int { return 0; }\n"
                                   "fn main() -> Int { return 0; }\n";

        const auto verified = verify_program(source, "unsupported signature type test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for unsupported signature type test");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "verification does not support type"))
        {
            fail("expected unsupported type diagnostic for signature");
        }
    }

    {
        // Let refinements on non-scalar types are rejected.
        const std::string source = "struct S { x: Int; }\n"
                                   "fn main() -> Int {\n"
                                   "  let s: S where s > 0 = S{ x: 1 };\n"
                                   "  return 0;\n"
                                   "}\n";

        const auto verified = verify_program(source, "non-scalar refinement test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for non-scalar refinement test");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "verification does not support refinements on non-scalar"))
        {
            fail("expected non-scalar refinement diagnostic");
        }
    }

    {
        // Let bindings of unsupported scalar types are rejected.
        const std::string source = "fn main() -> Int {\n"
                                   "  let s: String = \"hi\";\n"
                                   "  return 0;\n"
                                   "}\n";

        const auto verified = verify_program(source, "unsupported let type test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for unsupported let type test");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "verification does not support type 'String'"))
        {
            fail("expected unsupported let type diagnostic");
        }
    }

    {
        // Predicate rendering: bool literals stringify as "true"/"false".
        const std::string source = "fn main() -> Int [\n"
                                   "  ensures true && false;\n"
                                   "] {\n"
                                   "  return 0;\n"
                                   "}\n";

        const auto verified = verify_program(source, "bool literal predicate rendering test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for bool literal predicate rendering test");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "ensures clause not satisfied"))
        {
            fail("expected ensures failure diagnostic for bool literal predicate rendering test");
        }
        if (!any_note_has_prefix(diags, "goal: (true && false)"))
        {
            fail("expected goal note to include rendered bool literals for bool literal predicate");
        }
    }

    {
        // Bool literals in runtime expressions are supported by verifier lowering.
        const std::string source = "fn bad_bool() -> Bool [\n"
                                   "  ensures result;\n"
                                   "] {\n"
                                   "  return false;\n"
                                   "}\n"
                                   "fn main() -> Int { return 0; }\n";

        const auto verified = verify_program(source, "bool literal return lowering test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for bool literal return lowering test");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "ensures clause not satisfied"))
        {
            fail("expected ensures failure diagnostic for bool literal return lowering test");
        }
        if (!any_note_has_prefix(diags, "goal: result"))
        {
            fail("expected goal note 'goal: result' for bool literal return lowering test");
        }
    }

    {
        // Bool result modeling: include result in model vars for Bool results.
        // Use a non-literal Bool expression so lowering succeeds.
        const std::string source = "fn bad_bool() -> Bool [\n"
                                   "  ensures result;\n"
                                   "] {\n"
                                   "  return 0 == 1;\n"
                                   "}\n"
                                   "fn main() -> Int { return 0; }\n";

        const auto verified = verify_program(source, "bool result model var test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for bool result model var test");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "ensures clause not satisfied"))
        {
            fail("expected ensures failure diagnostic for bool result model var test");
        }
        if (!any_note_has_prefix(diags, "goal: result"))
        {
            fail("expected goal note 'goal: result' for bool result model var test");
        }
        if (!any_note_has_prefix(diags, "model:"))
        {
            fail("expected model note for bool result model var test");
        }
    }

    {
        // Goal string coverage: exercise a variety of operators in goal rendering.
        const std::string source = "fn f() -> Int [\n"
                                   "  ensures ((result > 0) && !(result != 0)) || (result < 0);\n"
                                   "] {\n"
                                   "  return 0;\n"
                                   "}\n"
                                   "fn main() -> Int { return f(); }\n";

        const auto verified = verify_program(source, "goal operator rendering test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for goal operator rendering test");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "ensures clause not satisfied"))
        {
            fail("expected ensures failure diagnostic for goal operator rendering test");
        }
        if (!any_note_has_prefix(diags, "goal: "))
        {
            fail("expected a goal note for goal operator rendering test");
        }
        if (!any_note_has_substr(diags, "&&") || !any_note_has_substr(diags, "||") ||
            !any_note_has_substr(diags, "!=") || !any_note_has_substr(diags, "!") ||
            !any_note_has_substr(diags, ">") || !any_note_has_substr(diags, "<"))
        {
            fail("expected goal note to include rendered operators for goal operator rendering "
                 "test");
        }
    }

    {
        // Bool parameter model vars: include param bool vars in model rendering.
        const std::string source = "fn take_true(b: Bool) -> Int [\n"
                                   "  requires b == true;\n"
                                   "] {\n"
                                   "  return 0;\n"
                                   "}\n"
                                   "fn main() -> Int {\n"
                                   "  return take_true(false);\n"
                                   "}\n";

        const auto verified = verify_program(source, "bool param model var test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for bool param model var test");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "requires clause not satisfied"))
        {
            for (const auto& d : diags)
            {
                std::cerr << "diag: " << d.message << "\n";
                for (const auto& n : d.notes)
                {
                    std::cerr << "note: " << n.message << "\n";
                }
            }
            fail("expected requires failure diagnostic for bool param model var test");
        }
        if (!any_note_has_prefix(diags, "goal: ") || !any_note_has_substr(diags, "b") ||
            !any_note_has_substr(diags, "=="))
        {
            fail("expected goal note to include b and == for bool param model var test");
        }
        if (!any_note_has_prefix(diags, "model:"))
        {
            fail("expected model note for bool param model var test");
        }
    }

    {
        // If/else checking: cover path-fact injection for then/else branches.
        // The else branch returns 0, which violates ensures result > 0.
        const std::string source = "fn f(x: Int) -> Int [\n"
                                   "  ensures result > 0;\n"
                                   "] {\n"
                                   "  if (x > 0) {\n"
                                   "    return 1;\n"
                                   "  } else {\n"
                                   "    return 0;\n"
                                   "  }\n"
                                   "}\n"
                                   "fn main() -> Int { return f(0); }\n";

        const auto verified = verify_program(source, "if/else fact injection test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for if/else fact injection test");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "ensures clause not satisfied"))
        {
            fail("expected ensures failure diagnostic for if/else fact injection test");
        }
        if (!any_note_has_prefix(diags, "goal: "))
        {
            fail("expected goal note for if/else fact injection test");
        }
    }

    {
        // While checking: cover condition lowering and loop body traversal.
        // The call in the body should trigger call-site checking.
        const std::string source = "fn take_true(b: Bool) -> Int [\n"
                                   "  requires b == true;\n"
                                   "] {\n"
                                   "  return 0;\n"
                                   "}\n"
                                   "fn main() -> Int {\n"
                                   "  while (0 == 0) {\n"
                                   "    take_true(false);\n"
                                   "    return 0;\n"
                                   "  }\n"
                                   "  return 0;\n"
                                   "}\n";

        const auto verified = verify_program(source, "while condition traversal test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for while condition traversal test");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "requires clause not satisfied"))
        {
            fail("expected requires failure diagnostic for while condition traversal test");
        }
        if (!any_note_has_prefix(diags, "goal: "))
        {
            fail("expected goal note for while condition traversal test");
        }
    }

    {
        // Non-scalar let without refinements is allowed.
        const std::string source = "struct S { x: Int; }\n"
                                   "fn main() -> Int {\n"
                                   "  let s: S = S{ x: 1 };\n"
                                   "  return 0;\n"
                                   "}\n";

        const auto verified = verify_program(source, "non-scalar let without refinement test");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected verification to succeed for non-scalar let without refinement test");
        }
    }

    {
        // Expr call-walk coverage: traverse Unary/Binary/Group nodes.
        const std::string source = "fn main() -> Int {\n"
                                   "  let b: Bool = !((0 == 1) && (1 == 1));\n"
                                   "  return 0;\n"
                                   "}\n";

        const auto verified = verify_program(source, "expr traversal unary/binary/group test");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected verification to succeed for expr traversal unary/binary/group test");
        }
    }

    {
        // Scalar let refinements: a refinement on an Int let introduces a fact.
        const std::string source = "fn main() -> Int [ ensures result > 0; ] {\n"
                                   "  let x: Int where x > 0 = 1;\n"
                                   "  return x;\n"
                                   "}\n";

        const auto verified = verify_program(source, "scalar let refinement fact test");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected verification to succeed for scalar let refinement fact test");
        }
    }

    {
        // Predicate lowering failure in requires clauses should surface as a diagnostic.
        const std::string source = "fn f(x: Int) -> Int [ requires y > 0; ] {\n"
                                   "  return x;\n"
                                   "}\n"
                                   "fn main() -> Int { return f(0); }\n";

        const auto verified = verify_program(source, "unknown name in requires test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for unknown name in requires test");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "unknown predicate name"))
        {
            fail("expected unknown name diagnostic for requires predicate lowering");
        }
    }

    {
        // Expression lowering: a struct field IS usable once the verifier can
        // see through the binding's own shape (a struct literal, here) — see
        // struct_value_fields in checker.cpp. A struct value the verifier
        // canNOT see through (returned from a call, here) still fails
        // closed, with its own clean diagnostic rather than silently being
        // treated as Int/unconstrained.
        const std::string source = "struct S { x: Int; }\n"
                                   "fn make() -> S { return S{ x: 1 }; }\n"
                                   "fn f(x: Int) -> Int [ requires x > 0; ] { return x; }\n"
                                   "fn main() -> Int {\n"
                                   "  let s: S = make();\n"
                                   "  f(s.x);\n"
                                   "  return 0;\n"
                                   "}\n";

        const auto verified =
            verify_program(source, "untraceable struct member test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected an untraceable struct's field to fail");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "is not a struct value here"))
        {
            fail("expected a 'not a struct value' diagnostic");
        }
    }

    {
        // Same untraceable-struct case, in return position instead of a call
        // argument.
        const std::string source = "struct S { x: Int; }\n"
                                   "fn make() -> S { return S{ x: 0 }; }\n"
                                   "fn bad() -> Int [ ensures result > 0; ] {\n"
                                   "  let s: S = make();\n"
                                   "  return s.x;\n"
                                   "}\n"
                                   "fn main() -> Int { return bad(); }\n";

        const auto verified =
            verify_program(source, "untraceable struct return test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected an untraceable struct return's field to fail");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "is not a struct value here"))
        {
            fail("expected a 'not a struct value' diagnostic");
        }
    }

    {
        // python_ffi.call(...) should not be treated as a verifier-checked call.
        const std::string source = "fn main(p: cap python.ffi) -> Int {\n"
                                   "  unsafe { python_ffi.call(); }\n"
                                   "  return 0;\n"
                                   "}\n";

        const auto verified = verify_program(source, "python_ffi.call skip call-site check");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected verification to succeed for python_ffi.call skip call-site check");
        }
    }

    {
        // If/else path-sensitivity: the verifier checks both branches, but it should also
        // add a condition fact to each branch scope. This makes unreachable branches (under
        // the added fact) safe even if they contain failing call-site obligations.
        const std::string source =
            "fn req_pos(x: Int) -> Int [ requires x > 0; ] { return x; }\n"
            "fn main() -> Int {\n"
            "  if (!(true && (false || true))) {\n"
            "    // Condition is logically false; this branch gets a false fact.\n"
            "    req_pos(0);\n"
            "  } else {\n"
            "    req_pos(1);\n"
            "  }\n"
            "  return 0;\n"
            "}\n";

        const auto verified = verify_program(source, "if/else path-sensitive facts test");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected verification to succeed for if/else path-sensitive facts test");
        }
    }

    {
        // Unsafe statements should introduce a nested scope for facts/vars, but still check calls.
        const std::string source = "fn req_pos(x: Int) -> Int [ requires x > 0; ] { return x; }\n"
                                   "fn main() -> Int {\n"
                                   "  unsafe { req_pos(1); }\n"
                                   "  return 0;\n"
                                   "}\n";

        const auto verified = verify_program(source, "unsafe scope call checking test");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected verification to succeed for unsafe scope call checking test");
        }
    }

    {
        // While condition lowering: calls are not supported in solver-side expressions, so the
        // condition fact will be absent; still, call checking should run and not crash.
        const std::string source = "fn cond() -> Bool { return true; }\n"
                                   "fn req_pos(x: Int) -> Int [ requires x > 0; ] { return x; }\n"
                                   "fn main() -> Int {\n"
                                   "  while (cond()) {\n"
                                   "    req_pos(1);\n"
                                   "    return 0;\n"
                                   "  }\n"
                                   "  return 0;\n"
                                   "}\n";

        const auto verified = verify_program(source, "while condition call lowering test");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected verification to succeed for while condition call lowering test");
        }
    }

    {
        // Expression lowering: '/' lowers to truncating division (issue
        // #270). An unconstrained x can violate `result > 0` (e.g. x <= 0
        // truncates to <= 0), so the ensures still fails, but via the
        // contract, not an unsupported-op error.
        const std::string source = "fn bad_div(x: Int) -> Int [ ensures result > 0; ] {\n"
                                   "  return x / 2;\n"
                                   "}\n"
                                   "fn main() -> Int { return bad_div(1); }\n";

        const auto verified = verify_program(source, "division unsupported in verification expr");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for division in verification expr");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "ensures clause not satisfied"))
        {
            fail("expected ensures clause diagnostic for division");
        }
    }

    {
        // Goal rendering: exercise <=, >=, +, -, * in goal notes.
        const std::string source = "fn arith(x: Int) -> Int [\n"
                                   "  requires (x + 1) <= 0;\n"
                                   "  requires (x - 1) >= 0;\n"
                                   "  requires (x * 2) >= 0;\n"
                                   "] {\n"
                                   "  return x;\n"
                                   "}\n"
                                   "fn main() -> Int {\n"
                                   "  arith(0);\n"
                                   "  arith(-1);\n"
                                   "  return 0;\n"
                                   "}\n";

        const auto verified = verify_program(source, "goal <= >= + - * rendering test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for goal <= >= + - * rendering test");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "requires clause not satisfied"))
        {
            fail("expected requires failure for goal <= >= + - * rendering test");
        }
        if (!any_note_has_prefix(diags, "goal: "))
        {
            fail("expected goal note for goal <= >= + - * rendering test");
        }
        if (!any_note_has_substr(diags, "<=") || !any_note_has_substr(diags, ">=") ||
            !any_note_has_substr(diags, "+") || !any_note_has_substr(diags, "-") ||
            !any_note_has_substr(diags, "*"))
        {
            fail("expected goal note to include <=, >=, +, -, * for goal <= >= + - * rendering "
                 "test");
        }
    }

    {
        // Expression lowering: unknown name errors should point at the name.
        const std::string source = "fn f(x: Int) -> Int [\n"
                                   "  ensures x > y;\n"
                                   "] {\n"
                                   "  return x;\n"
                                   "}\n"
                                   "fn main() -> Int { return f(0); }\n";

        const auto verified = verify_program(source, "unknown name in ensures expr lowering");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for unknown name in ensures expr lowering");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "unknown predicate name") &&
            !has_message_substr(diags, "unknown name 'y'"))
        {
            fail("expected unknown name diagnostic for y");
        }
    }

    {
        // Bool var lookup: ensure NameExpr lowering finds bool vars.
        const std::string source = "fn f(b: Bool) -> Int [ ensures b; ] { return 0; }\n"
                                   "fn main() -> Int { return f(false); }\n";

        const auto verified = verify_program(source, "bool NameExpr lowering");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for bool NameExpr lowering");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "ensures clause not satisfied"))
        {
            fail("expected ensures failure for bool NameExpr lowering");
        }
        if (!any_note_has_prefix(diags, "goal: ") || !any_note_has_substr(diags, "b"))
        {
            fail("expected goal note to mention b for bool NameExpr lowering");
        }
    }

    {
        // BlockStmt: explicit blocks should introduce a verifier scope.
        const std::string source = "fn main() -> Int {\n"
                                   "  { let x: Int = 0; }\n"
                                   "  return 0;\n"
                                   "}\n";

        const auto verified = verify_program(source, "BlockStmt scope push/pop");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected verification to succeed for BlockStmt scope push/pop");
        }
    }

    {
        // Ensure verifier call-scanning visits ScopedNameExpr nodes.
        const std::string source = "enum E { A; }\n"
                                   "fn main() -> Int [ ensures result == 0; ] {\n"
                                   "  let e: E = E::A;\n"
                                   "  return 0;\n"
                                   "}\n";

        const auto verified = verify_program(source, "ScopedNameExpr visited in verifier");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected verification to succeed for ScopedNameExpr visitor coverage");
        }
    }

    {
        // Match statements are traversed conservatively by the verifier.
        const std::string source = "enum E { A; B; }\n"
                                   "fn main() -> Int [ ensures result >= 0; ] {\n"
                                   "  match (E::A) {\n"
                                   "    E::A => { return 1; }\n"
                                   "    E::B => { return 2; }\n"
                                   "  }\n"
                                   "  return 0;\n"
                                   "}\n";

        const auto verified = verify_program(source, "match traversal in verifier");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected verification success for match traversal test");
        }
    }

    {
        // Match arms with null body pointers (manually-shaped AST) are handled conservatively.
        const std::string source = "enum E { A; }\n"
                                   "fn main() -> Int [ ensures result >= 0; ] {\n"
                                   "  match (E::A) {\n"
                                   "    E::A => { return 1; }\n"
                                   "  }\n"
                                   "  return 0;\n"
                                   "}\n";

        auto program = parse_program_or_fail(source, "match traversal null-body verifier test");
        if (program.functions.empty() || program.functions[0].body.stmts.empty())
        {
            fail("expected parsed function with statements");
        }

        auto* match_stmt =
            std::get_if<curlee::parser::MatchStmt>(&program.functions[0].body.stmts[0].node);
        if (match_stmt == nullptr || match_stmt->arms.empty())
        {
            fail("expected first statement to be match with at least one arm");
        }
        match_stmt->arms[0].body.reset();

        const auto typed = curlee::types::type_check(program);
        if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(typed))
        {
            fail("expected type checking success for null-body verifier match test");
        }

        const auto& type_info = std::get<curlee::types::TypeInfo>(typed);
        const auto verified = curlee::verification::verify(program, type_info);
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected verification success for null-body verifier match test");
        }
    }

    {
        // Phys<T> is freestanding-only: the verifier treats it as uninterpreted (opaque)
        // and must not error on the type or on phys/read/write expression nodes.
        const std::string source = "fn main(pm: cap phys.mem) -> Unit [ ensures true; ] {\n"
                                   "  unsafe {\n"
                                   "    let fb: Phys<U32> = phys<U32>(0xFD00_0000);\n"
                                   "    fb.write(0xFF8800);\n"
                                   "    let v: U32 = fb.read();\n"
                                   "  }\n"
                                   "  return;\n"
                                   "}\n";

        const auto verified = verify_program(source, "Phys treated as uninterpreted in verifier");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
            for (const auto& d : diags)
            {
                std::cerr << "DIAG: " << d.message << "\n";
            }
            fail("expected verification to succeed for Phys program (uninterpreted type)");
        }
    }

    {
        // Phys<T> read values are opaque: a refinement on a read() result cannot be proven and
        // must fail with the opaque-value note (issue #253, documented restriction).
        const std::string source = "fn main(pm: cap phys.mem) -> Int {\n"
                                   "  unsafe {\n"
                                   "    let reg: Phys<U32> = phys<U32>(0xFE00_0000);\n"
                                   "    let v: U32 where v > 0 = reg.read();\n"
                                   "  }\n"
                                   "  return 0;\n"
                                   "}\n";

        const auto verified = verify_program(source, "Phys opaque read contract test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for opaque MMIO read contract");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "cannot prove refinement on opaque MMIO read value"))
        {
            fail("expected opaque-read refinement diagnostic");
        }
        if (!any_note_has_substr(diags, "MMIO read is opaque; cannot prove this contract"))
        {
            fail("expected opaque-read note attached to diagnostic");
        }
    }

    {
        // Opaque provenance is transitive: a refinement on an alias of a read() result must
        // also fail (review gap #3).
        const std::string source = "fn main(pm: cap phys.mem) -> Int {\n"
                                   "  unsafe {\n"
                                   "    let reg: Phys<U32> = phys<U32>(0xFE00_0000);\n"
                                   "    let v: U32 = reg.read();\n"
                                   "    let w: U32 = v;\n"
                                   "    let x: U32 where x > 0 = w;\n"
                                   "  }\n"
                                   "  return 0;\n"
                                   "}\n";

        const auto verified = verify_program(source, "Phys opaque read transitive alias test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for transitive opaque alias refinement");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "cannot prove refinement on opaque MMIO read value"))
        {
            fail("expected opaque-read refinement diagnostic for transitive alias");
        }
        if (!any_note_has_substr(diags, "MMIO read is opaque; cannot prove this contract"))
        {
            fail("expected opaque-read note for transitive alias");
        }
    }

    {
        // An opaque read value must never silently satisfy a requires-guarded call with an
        // unsigned parameter (review gap #1).
        const std::string source = "fn consume(x: U32) -> Int [\n"
                                   "  requires x > 0;\n"
                                   "] {\n"
                                   "  return 0;\n"
                                   "}\n"
                                   "fn main(pm: cap phys.mem) -> Int {\n"
                                   "  unsafe {\n"
                                   "    let reg: Phys<U32> = phys<U32>(0xFE00_0000);\n"
                                   "    let v: U32 = reg.read();\n"
                                   "    return consume(v);\n"
                                   "  }\n"
                                   "}\n";

        const auto verified = verify_program(source, "Phys opaque read requires-call test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for requires-guarded call on opaque read");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "opaque MMIO read"))
        {
            fail("expected opaque-read diagnostic for requires-guarded call");
        }
        if (!any_note_has_substr(diags, "MMIO read is opaque; cannot prove this contract"))
        {
            fail("expected opaque-read note for requires-guarded call");
        }
    }

    {
        // A function returning an opaque read value cannot satisfy `ensures result > 0`
        // (review gap #2).
        const std::string source = "fn read_reg(pm: cap phys.mem) -> U32 [\n"
                                   "  ensures result > 0;\n"
                                   "] {\n"
                                   "  unsafe {\n"
                                   "    let reg: Phys<U32> = phys<U32>(0xFE00_0000);\n"
                                   "    return reg.read();\n"
                                   "  }\n"
                                   "}\n"
                                   "fn main() -> Int {\n"
                                   "  return 0;\n"
                                   "}\n";

        const auto verified = verify_program(source, "Phys opaque read ensures-result test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for ensures on opaque read result");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "cannot prove ensures on opaque MMIO read result"))
        {
            fail("expected opaque-read ensures diagnostic");
        }
        if (!any_note_has_substr(diags, "MMIO read is opaque; cannot prove this contract"))
        {
            fail("expected opaque-read note for ensures");
        }
    }

    // Extern functions (issue #256): an extern declaration with non-trivial
    // contracts is a trusted boundary — the contracts are ASSUMED (a Note is
    // emitted), never proven against the (empty) body, and verification still
    // succeeds.
    {
        const std::string source = R"(
extern fn f(x: Int) -> Int [ requires x > 0; ensures result > 0; ];
fn main() -> Unit { return; }
)";
        auto program = parse_program_or_fail(source, "extern with non-trivial contracts");
        const auto typed = curlee::types::type_check(program);
        if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(typed))
        {
            fail("expected type checking to succeed for extern with contracts");
        }
        const auto& type_info = std::get<curlee::types::TypeInfo>(typed);

        std::vector<curlee::diag::Diagnostic> notes;
        const auto verified = curlee::verification::verify(program, type_info, &notes);

        // Verification must SUCCEED: the extern contract is assumed, not proven.
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected extern with non-trivial contracts to verify (assumed)");
        }

        // The trust transfer must be surfaced as a Note.
        if (!has_message_substr(notes, "extern boundary: contract assumed, not verified"))
        {
            fail("expected extern boundary Note diagnostic");
        }
    }

    // Extern fn without contracts still gets the boundary Note.
    {
        const std::string source = R"(
extern fn putc(c: Int) -> Unit;
fn main() -> Unit { return; }
)";
        auto program = parse_program_or_fail(source, "extern without contracts");
        const auto typed = curlee::types::type_check(program);
        if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(typed))
        {
            fail("expected type checking to succeed for extern without contracts");
        }
        const auto& type_info = std::get<curlee::types::TypeInfo>(typed);

        std::vector<curlee::diag::Diagnostic> notes;
        const auto verified = curlee::verification::verify(program, type_info, &notes);
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected extern without contracts to verify");
        }
        if (!has_message_substr(notes, "extern boundary: contract assumed, not verified"))
        {
            fail("expected extern boundary Note for body-less extern");
        }
    }

    // =====================================================================
    // Issue #260 M1: Ghost functions, ghost-let snapshots, and post-state
    // (ensures) inheritance at call sites.
    // =====================================================================

    // Ghost function with scalar signature referenced in an ensures clause
    // lowers to an uninterpreted function application. With no axioms, the
    // uninterpreted call is opaque: an obligation that cannot be proven from
    // facts fails (fail-closed), documenting that ghost bodies are NOT inlined
    // in the M1 fragment.
    {
        const std::string source = R"(
ghost fn g(x: Int) -> Int [ ensures result >= 0; ] {
  return x;
}
fn main() -> Int [ ensures g(1) >= 0; ] {
  return 0;
}
)";
        const auto verified = verify_program(source, "ghost fn uninterpreted call test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected unconstrained ghost fn call to fail verification");
        }
    }

    // Ghost function whose own ensures are provable verifies, even though its
    // body is never emitted. This is the core "ghost code is checked but
    // erased" acceptance criterion.
    {
        const std::string source = R"(
ghost fn g(x: Int) -> Int [ ensures result == x + 1; ] {
  return x + 1;
}
fn main() -> Int [ ensures true; ] {
  return 0;
}
)";
        const auto verified = verify_program(source, "ghost fn provable ensures test");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected ghost fn with provable ensures to verify");
        }
    }

    // Ghost function calls in predicates lower to uninterpreted functions: a
    // predicate obligation that is an equality with itself (g(1) == g(1)) is
    // trivially provable regardless of the uninterpreted function's value.
    {
        const std::string source = R"(
ghost fn g(x: Int) -> Int [ ensures result == x + 1; ] {
  return x + 1;
}
fn main() -> Int [ ensures g(1) == g(1); ] {
  return 0;
}
)";
        const auto verified = verify_program(source, "ghost fn predicate reflexivity test");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected reflexive ghost call predicate to verify");
        }
    }

    // Ghost let snapshot: `ghost let snap = x;` freezes the current value of x
    // into a fresh solver constant. A later predicate that references `snap`
    // sees the frozen value (snap == x, and x == 5, so snap == 5 is provable).
    {
        const std::string source = R"(
fn main() -> Int [ ensures result == 5; ] {
  let x: Int = 5;
  ghost let snap = x;
  return snap;
}
)";
        const auto verified = verify_program(source, "ghost let snapshot test");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected ghost let snapshot program to verify");
        }
    }

    // Post-state inheritance: after a call passes its requires, the callee's
    // ensures become caller-side facts. `inc(x)` ensures `result > x`; a
    // caller that must prove `y > x` after `let y = inc(x);` verifies.
    {
        const std::string source = R"(
fn inc(x: Int) -> Int [ ensures result > x; ] {
  return x + 1;
}
fn main() -> Int [ ensures result > 0; ] {
  let x: Int = 5;
  let y: Int = inc(x);
  return y;
}
)";
        const auto verified = verify_program(source, "ensures inheritance call-site test");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected ensures inheritance to make caller obligation provable");
        }
    }

    // Negative control: a caller obligation that requires a callee post-state
    // the callee does NOT provide must still fail (ensures inheritance is not
    // a blanket "anything holds" rule).
    {
        const std::string source = R"(
fn id(x: Int) -> Int { return x; }
fn main() -> Int [ ensures result > 5; ] {
  let x: Int = 5;
  let y: Int = id(x);
  return y;
}
)";
        const auto verified = verify_program(source, "no-ensures inheritance control test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected call without ensures to fail caller obligation");
        }
    }

    // Contract-block ghost snapshot (roadmap canonical pattern): the snapshot
    // name declared in the `[...]` block is visible to the function's own
    // `ensures`. `transfer` guarantees `result == src_before` where
    // `src_before` froze the pre-state value of `src`; returning `src`
    // satisfies it.
    {
        const std::string source = R"(
fn transfer(src: Int, dst: Int) -> Int
  [ ghost let src_before = src;
    ensures result == src_before; ]
{
  return src;
}
fn main() -> Int { return transfer(5, 0); }
)";
        const auto verified = verify_program(source, "contract-block snapshot positive test");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected contract-block snapshot ensures to verify");
        }
    }

    // Negative control: an `ensures` referencing a snapshot name that is NOT
    // declared in the contract block must fail (unknown name).
    {
        const std::string source = R"(
fn f(x: Int) -> Int [ ensures result == not_declared; ] { return x; }
fn main() -> Int { return f(1); }
)";
        const auto verified = verify_program(source, "contract-block snapshot negative test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected unknown snapshot name in ensures to fail");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        // The verifier's predicate lowering rejects an undeclared snapshot name.
        if (!has_message_substr(diags, "unknown predicate name 'not_declared'"))
        {
            fail("expected unknown predicate name diagnostic for undeclared snapshot");
        }
    }

    // Call-site inheritance of callee snapshots: the caller can discharge its
    // own obligation using the callee's inherited ensures, which references the
    // callee's snapshot re-lowered to the caller's argument.
    {
        const std::string source = R"(
fn transfer(src: Int, dst: Int) -> Int
  [ ghost let src_before = src;
    ensures result == src_before; ]
{
  return src;
}
fn main() -> Int [ ensures result == 5; ] {
  let y: Int = transfer(5, 0);
  return y;
}
)";
        const auto verified = verify_program(source, "call-site callee snapshot inheritance test");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected call-site inheritance of callee snapshot to verify");
        }
    }

    // Callee-unprovable-ensures isolation: a callee whose own ensures are
    // unprovable from its body must itself fail, so the inherited fact is never
    // trusted from an unverified callee.
    {
        const std::string source = R"(
fn bad(x: Int) -> Int [ ensures result > 100; ] { return x; }
fn main() -> Int [ ensures result > 100; ] {
  let y: Int = bad(5);
  return y;
}
)";
        const auto verified = verify_program(source, "callee-unprovable-ensures isolation test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected unprovable callee ensures to fail (isolation)");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "ensures clause not satisfied"))
        {
            fail("expected ensures failure diagnostic for unprovable callee");
        }
    }

    // Snapshot stability under rebinding: the contract-block snapshot freezes
    // the pre-state value; a later re-binding of the source in a nested scope
    // does not affect the snapshot. (The language has no `var`/assignment yet,
    // so this demonstrates the snapshot semantics under the actual rebinding
    // semantics available today.)
    {
        const std::string source = R"(
fn f() -> Int
  [ ghost let snap = 5;
    ensures result == snap; ]
{
  let x: Int = 0;   // rebind in a nested scope; snap is unaffected
  return 5;
}
fn main() -> Int { return f(); }
)";
        const auto verified = verify_program(source, "snapshot rebinding stability test");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected snapshot to survive a later source rebinding");
        }
    }

    // Soundness regression: a caller local whose name collides with the callee's
    // snapshot name must NOT let the inherited ensures resolve the snapshot to
    // the caller's value. The callee's snapshot always wins, so `ensures
    // result == 99` (false at runtime: y == 5) must fail.
    {
        const std::string source = R"(
fn t(x: Int) -> Int
  [ ghost let snap = x;
    ensures result == snap; ]
{
  return x;
}
fn main() -> Int [ ensures result == 99; ] {
  let snap: Int = 99;   // caller local with the same name as the callee snapshot
  let y: Int = t(5);    // y == 5 at runtime
  return y;
}
)";
        const auto verified = verify_program(source, "snapshot-name collision caller-local test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected caller-local snapshot-name collision to fail (soundness)");
        }
    }

    // Soundness regression: a caller contract-block ghost let whose name
    // collides with the callee's snapshot name must also fail (the callee's
    // snapshot, bound from the caller's argument, wins).
    {
        const std::string source = R"(
fn t(x: Int) -> Int
  [ ghost let snap = x;
    ensures result == snap; ]
{
  return x;
}
fn main() -> Int
  [ ghost let snap = 100;
    ensures result == snap; ]
{
  let y: Int = t(5);    // y == 5 at runtime
  return y;
}
)";
        const auto verified =
            verify_program(source, "snapshot-name collision caller-ghost-let test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected caller ghost-let snapshot-name collision to fail (soundness)");
        }
    }

    // Positive control for the collision fix: with NO collision, the caller
    // proves its obligation via the callee's inherited ensures + snapshot.
    {
        const std::string source = R"(
fn t(x: Int) -> Int
  [ ghost let snap = x;
    ensures result == snap; ]
{
  return x;
}
fn main() -> Int [ ensures result == 5; ] {
  let y: Int = t(5);
  return y;
}
)";
        const auto verified = verify_program(source, "snapshot collision positive control");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected collision-free inherited snapshot ensures to verify");
        }
    }

    // A callee whose `requires` references its own contract-block snapshot must
    // be provable at the call site too (the resolver permits `requires` to use
    // snapshot names; the call-site lowering must make them visible).
    {
        const std::string source = R"(
fn t(x: Int) -> Int
  [ ghost let snap = x;
    requires snap >= 0;
    ensures result == snap; ]
{
  return x;
}
fn main() -> Int { return t(5); }
)";
        const auto verified = verify_program(source, "requires-snapshot call-site test");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected requires referencing own snapshot to verify at call site");
        }
    }

    // --- Loop invariants and decreases (issue #261) ---

    // A valid invariant-only loop contract verifies: entry, preservation and
    // post-state obligations are all discharged.
    {
        const std::string source = R"(
fn main() -> Int {
  let i: Int = 0;
  let n: Int = 10;
  while (i < n)
    [ invariant 0 <= i && i <= n; ]
  {
    let _dummy: Int = i + 1;
  }
  return i;
}
)";
        const auto verified = verify_program(source, "valid loop invariant");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected valid loop invariant to verify");
        }
    }

    // A loop invariant that does not hold at entry fails with the entry
    // obligation diagnostic and a counterexample model.
    {
        const std::string source = R"(
fn main() -> Int {
  let i: Int = 5;
  let n: Int = 10;
  while (i < n)
    [ invariant i >= 100 && i <= n;
      decreases n - i; ]
  {
    let _dummy: Int = i + 1;
  }
  return i;
}
)";
        const auto verified = verify_program(source, "bad loop invariant entry");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected bad loop invariant to fail verification");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "loop invariant does not hold at loop entry"))
        {
            fail("expected loop invariant entry diagnostic");
        }
    }

    // A non-decreasing variant fails loudly with a span-precise counterexample.
    // Under the MVP's immutability, a `decreases` clause can never be satisfied
    // (the loop state never changes), which is exactly the fail-closed behavior
    // the Zero-External-Test epic requires.
    {
        const std::string source = R"(
fn main() -> Int {
  let i: Int = 0;
  let n: Int = 10;
  while (i < n)
    [ invariant 0 <= i && i <= n;
      decreases n - i; ]
  {
    let _dummy: Int = i + 1;
  }
  return i;
}
)";
        const auto verified = verify_program(source, "non-decreasing variant");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected non-decreasing variant to fail verification");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "decreases expression does not strictly decrease"))
        {
            fail("expected decreases decrease diagnostic");
        }
    }

    // Post-state inheritance: the invariant (and !cond) are facts after the
    // loop, so a later contract referencing the loop-carried variable proves.
    {
        const std::string source = R"(
fn main() -> Int {
  let i: Int = 0;
  let n: Int = 10;
  while (i < n)
    [ invariant 0 <= i && i <= n; ]
  {
    let _dummy: Int = i + 1;
  }
  let done: Int = i; // i <= n is a post-loop fact from the invariant
  return done;
}
)";
        const auto verified = verify_program(source, "loop post-state inheritance");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected post-loop invariant facts to be usable in the continuation");
        }
    }

    // Shadowing in a loop body is SOUND since issue #268 (assignment) landed:
    // the verifier binds each declaration/assignment to a FRESH Z3 symbol (the
    // documented "fresh symbols per binding" requirement), so a shadowing
    // `let i: Int = -5;` inside the body is a distinct constant and the
    // preservation obligation re-checks the invariant against the post-body
    // state, NOT the invariant fact assumed at loop entry. A shadowed value
    // that violates the invariant or variant therefore fails loudly.
    {
        const std::string source = R"(
fn main() -> Int {
  let i: Int = 0;
  let n: Int = 10;
  while (i < n)
    [ invariant 0 <= i && i <= n;
      decreases n - i; ]
  {
    let i: Int = -5;
    let _dummy: Int = i + 1;
  }
  return i;
}
)";
        const auto verified = verify_program(source, "loop shadowing quirk regression");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected shadowed loop-carried variable to fail verification (fresh symbols)");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "loop invariant is not preserved by an iteration"))
        {
            fail("expected the preservation obligation to report the shadowed invariant");
        }
    }

    // Preservation is checked against the POST-mutation state (not vacuous):
    // since issue #268 the body's shadowing `let i: Int = 100;` rebinds `i` to
    // a fresh solver constant, so the invariant `i <= n` is re-proven against
    // the shadowed value (100 <= 10 is false) and preservation fails.
    {
        const std::string source = R"(
fn main() -> Int {
  let i: Int = 0;
  let n: Int = 10;
  while (i < n)
    [ invariant i <= n; ]
  {
    let i: Int = 100;
    let _dummy: Int = i;
  }
  return i;
}
)";
        const auto verified = verify_program(source, "vacuous preservation semantics");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected shadowing that violates the invariant to fail verification");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "loop invariant is not preserved by an iteration"))
        {
            fail("expected the preservation obligation to report the violated invariant");
        }
    }

    // --- Static fuel bounds / WCET (issue #262) ---

    // A fuel-annotated straight-line function with a sufficient bound verifies.
    {
        const std::string source = R"(
fn add(a: Int, b: Int) -> Int
  [ fuel 100; ]
{
  let sum: Int = a + b;
  return sum;
}

fn main() -> Int {
  return add(1, 2);
}
)";
        const auto verified = verify_program(source, "fuel straight-line ok");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected sufficient fuel bound to verify");
        }
    }

    // ---------------------------------------------------------------------
    // Assignment statements (issue #268)
    // ---------------------------------------------------------------------

    // `let x: Int = 0; x = x + 1;` parses, type-checks, verifies, and the
    // reassignment is modeled with a fresh solver symbol.
    {
        const std::string source = R"(
fn main() -> Int {
  let x: Int = 0;
  x = x + 1;
  x = x * 2;
  return x;
}
)";
        const auto verified = verify_program(source, "straight-line assignment");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected straight-line assignment to verify");
        }
    }

    // A `while` loop with a `decreases` variant that MUTATES the loop-carried
    // variable (the bounded-sum case from docs/loop-contracts.md): the variant
    // is provable only because assignment makes D_after < D_before real.
    {
        const std::string source = R"(
fn sum_to(n: Int) -> Int [
  requires n >= 0;
  ensures result >= 0;
]
{
  let total: Int = 0;
  let i: Int = 0;
  while (i < n)
    [ invariant 0 <= i && i <= n && total >= 0;
      decreases n - i; ]
  {
    i = i + 1;
    total = total + i;
  }
  return total;
}

fn main() -> Int {
  return sum_to(3);
}
)";
        const auto verified = verify_program(source, "bounded-sum loop with mutation");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected bounded-sum loop with mutated loop-carried variable to verify");
        }
    }

    // The invariant is re-checked against the POST-mutation state: a body that
    // breaks the invariant (total exceeds n once i is large) fails, because the
    // preservation proof quantifies over every state satisfying invariant &&
    // cond (loop-carried variables are abstracted), not just the first
    // iteration.
    {
        const std::string source = R"(
fn main() -> Int {
  let total: Int = 0;
  let i: Int = 0;
  let n: Int = 10;
  while (i < n)
    [ invariant 0 <= i && i <= n && total <= n;
      decreases n - i; ]
  {
    total = total + i;
    i = i + 1;
  }
  return total;
}
)";
        const auto verified = verify_program(source, "broken invariant via mutation");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected mutation that breaks the invariant to fail verification");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "loop invariant is not preserved by an iteration"))
        {
            fail("expected the preservation obligation to report the broken invariant");
        }
    }

    // ---------------------------------------------------------------------
    // Fixed-size arrays (issue #278)
    // ---------------------------------------------------------------------

    // Acceptance #1: `let q: [Int; 8] = [0; 8]; q[0] = 42; let v: Int = q[0];`
    // verifies — the array binding is modeled in the solver (select/store) and
    // the constant index is trivially in bounds.
    {
        const std::string source = R"(
fn main() -> Int {
  let q: [Int; 8] = [0; 8];
  q[0] = 42;
  let v: Int = q[0];
  return v;
}
)";
        const auto verified = verify_program(source, "array acceptance #1");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected array let + indexed read/write to verify");
        }
    }

    // The per-access bounds obligation is discharged for a SYMBOLIC index when
    // the loop invariant bounds it: `requires n <= 8` + `invariant 0 <= i &&
    // i <= n` + the loop condition `i < n` imply `0 <= i < 8` at every `q[i]`
    // inside the loop (issue MVP: "the loop-invariant machinery can discharge
    // this for bounded ring indices").
    {
        const std::string source = R"(
fn fill(n: Int) -> Int [
  requires 0 <= n && n <= 8;
]
{
  let q: [Int; 8] = [0; 8];
  let i: Int = 0;
  while (i < n)
    [ invariant 0 <= i && i <= n;
      decreases n - i; ]
  {
    q[i] = i * 2;
    i = i + 1;
  }
  let v: Int = q[0];
  return v;
}

fn main() -> Int {
  return fill(3);
}
)";
        const auto verified = verify_program(source, "bounded symbolic array index");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected bounded symbolic array index to verify via loop invariant");
        }
    }

    // A SYMBOLIC index with no bounding facts fails the per-access bounds
    // obligation (no silent OOB even for non-constant indices).
    {
        const std::string source = R"(
fn main(i: Int) -> Int {
  let q: [Int; 8] = [0; 8];
  let v: Int = q[i];
  return v;
}
)";
        const auto verified = verify_program(source, "unproven symbolic array index");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected unproven symbolic array index to fail verification");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "array index out of bounds for 'q'"))
        {
            fail("expected the bounds obligation to report the unproven index");
        }
    }

    // Read-over-write coherence: `q[0] = 5; let v = q[0];` models exactly via
    // Z3 store/select, so `ensures result == 5` is provable.
    {
        const std::string source = R"(
fn coherence() -> Int [
  ensures result == 5;
]
{
  let q: [Int; 8] = [0; 8];
  q[0] = 5;
  let v: Int = q[0];
  return v;
}

fn main() -> Int {
  return coherence();
}
)";
        const auto verified = verify_program(source, "array read-over-write coherence");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected array read-over-write coherence contract to verify");
        }
    }

    // A loop that writes array elements and accumulates a scalar: with the
    // scalar in the invariant, the sum contract is provable (the array is
    // abstracted at loop entry; only bounds + read-over-write coherence matter).
    {
        const std::string source = R"(
fn sum_fill(n: Int) -> Int [
  requires 0 <= n && n <= 8;
  ensures result >= 0;
]
{
  let q: [Int; 8] = [0; 8];
  let total: Int = 0;
  let i: Int = 0;
  while (i < n)
    [ invariant 0 <= i && i <= n && total >= 0;
      decreases n - i; ]
  {
    q[i] = i;
    total = total + q[i];
    i = i + 1;
  }
  return total;
}

fn main() -> Int {
  return sum_fill(3);
}
)";
        const auto verified = verify_program(source, "loop with array writes and scalar sum");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected array-writing loop with bounded scalar sum to verify");
        }
    }

    // The loop POST-STATE carries the loop-carried bindings into the
    // continuation (review rework: the continuation previously saw the PRE-loop
    // binding, so a false postcondition like `result == 0` verified vacuously
    // and the true `result == n` failed). A TRUE postcondition over the final
    // loop-carried value must now verify.
    {
        const std::string source = R"(
fn count_to(n: Int) -> Int [
  requires n >= 0;
  ensures result == n;
]
{
  let total: Int = 0;
  let i: Int = 0;
  while (i < n)
    [ invariant 0 <= i && i <= n && total == i;
      decreases n - i; ]
  {
    i = i + 1;
    total = total + 1;
  }
  return total;
}

fn main() -> Int {
  return count_to(3);
}
)";
        const auto verified = verify_program(source, "loop post-state true postcondition");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected the loop post-state to carry loop-carried values so "
                 "`ensures result == n` verifies");
        }
    }

    // The loop post-state must NOT make a false postcondition about a
    // loop-carried value verifiable: `bad(5)` returns 5, so `ensures
    // result == 0` must be rejected (this was the reopened #268 finding — the
    // continuation saw the pre-loop `total == 0` and accepted it vacuously).
    {
        const std::string source = R"(
fn bad(n: Int) -> Int [
  requires n >= 0;
  ensures result == 0;
]
{
  let total: Int = 0;
  let i: Int = 0;
  while (i < n)
    [ invariant 0 <= i && i <= n && total == i;
      decreases n - i; ]
  {
    i = i + 1;
    total = total + 1;
  }
  return total;
}

fn main() -> Int {
  return bad(5);
}
)";
        const auto verified = verify_program(source, "loop post-state false postcondition");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected a false postcondition over a loop-carried value to be rejected");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "ensures clause not satisfied"))
        {
            fail("expected the ensures diagnostic for the false loop postcondition");
        }
    }

    // A branch that ASSIGNS a variable must join its post-state into the
    // continuation: `if (c) { x = 1; }` leaves x in {0, 1}, so the false
    // postcondition `result == 0` must be rejected (the continuation used to
    // see the pre-branch binding pinned to 0 and accepted it vacuously).
    {
        const std::string source = R"(
fn f(c: Bool) -> Int [
  ensures result == 0;
]
{
  let x: Int = 0;
  if (c) {
    x = 1;
  }
  return x;
}

fn main() -> Int {
  return f(true);
}
)";
        const auto verified = verify_program(source, "branch join false postcondition");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected a false postcondition after a mutating branch to be rejected");
        }
    }

    // The branch join is precise: the disjunction of the reachable values is
    // provable from the continuation.
    {
        const std::string source = R"(
fn f(c: Bool) -> Int [
  ensures result == 0 || result == 1;
]
{
  let x: Int = 0;
  if (c) {
    x = 1;
  }
  return x;
}

fn main() -> Int {
  return f(true);
}
)";
        const auto verified = verify_program(source, "branch join disjunction");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected the disjunction of branch-end values to verify after an if");
        }
    }

    // If/else with both branches assigning: x' is exactly {1, 2}.
    {
        const std::string source = R"(
fn f(c: Bool) -> Int [
  ensures result == 1 || result == 2;
]
{
  let x: Int = 0;
  if (c) {
    x = 1;
  } else {
    x = 2;
  }
  return x;
}

fn main() -> Int {
  return f(true);
}
)";
        const auto verified = verify_program(source, "if/else join disjunction");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected if/else branch join to verify the disjunction");
        }
    }

    // If/else join must not let the continuation assume a specific branch:
    // `result == 1` is false when the else branch runs (x == 2).
    {
        const std::string source = R"(
fn f(c: Bool) -> Int [
  ensures result == 1;
]
{
  let x: Int = 0;
  if (c) {
    x = 1;
  } else {
    x = 2;
  }
  return x;
}

fn main() -> Int {
  return f(true);
}
)";
        const auto verified = verify_program(source, "if/else join false postcondition");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected a false postcondition after if/else to be rejected");
        }
    }

    // Legacy loops (no contract block) that assign a variable leave its
    // post-loop value unknown: a false postcondition must not verify.
    {
        const std::string source = R"(
fn f(c: Bool) -> Int [
  ensures result == 0;
]
{
  let x: Int = 0;
  while (c) {
    x = x + 1;
  }
  return x;
}

fn main() -> Int {
  return f(true);
}
)";
        const auto verified = verify_program(source, "legacy loop assignment post-state");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected a false postcondition after a legacy mutating loop to be rejected");
        }
    }

    // Match arms are branches too: a name assigned in one arm joins to
    // {assigned value, pre-match value}.
    {
        const std::string source = R"(
enum E { A; B; }

fn f() -> Int [
  ensures result == 0 || result == 1;
]
{
  let x: Int = 0;
  match (E::A) {
    E::A => {
      x = 1;
    }
    E::B => {
      let _dummy: Int = 0;
    }
  }
  return x;
}

fn main() -> Int {
  return f();
}
)";
        const auto verified = verify_program(source, "match arm join disjunction");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected the disjunction of match-arm values to verify");
        }
    }

    // A name SHADOWED by a `let` inside a branch is branch-local: assignments
    // to it target the shadow, so the outer binding is unchanged after the if.
    {
        const std::string source = R"(
fn f(c: Bool) -> Int [
  ensures result == 0;
]
{
  let x: Int = 0;
  if (c) {
    let x: Int = 5;
    x = x + 1;
    let _dummy: Int = x;
  }
  return x;
}

fn main() -> Int {
  return f(true);
}
)";
        const auto verified = verify_program(source, "branch shadowing stays branch-local");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected a shadowed branch binding not to leak into the continuation");
        }
    }

    // The `fuel` clause's loop formula (D_0 + 1) * (cost(c) + cost(B)) is
    // exercisable by a genuinely bounded loop: D_0 = n at loop entry (the
    // variant is lowered against the PRE-loop bindings, not a post-mutation
    // symbol), so the input-dependent bound `20*n + 20` is met.
    {
        const std::string source = R"(
fn sum_to(n: Int) -> Int [
  requires n >= 0;
  fuel 20 * n + 20;
]
{
  let total: Int = 0;
  let i: Int = 0;
  while (i < n)
    [ invariant 0 <= i && i <= n;
      decreases n - i; ]
  {
    i = i + 1;
    total = total + i;
  }
  return total;
}

fn main() -> Int {
  return sum_to(3);
}
)";
        const auto verified = verify_program(source, "bounded loop under fuel clause");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected bounded loop with an input-dependent fuel bound to verify");
        }
    }

    // A bound that is too low fails with a span-precise counterexample.
    {
        const std::string source = R"(
fn add(a: Int, b: Int) -> Int
  [ fuel 0; ]
{
  let sum: Int = a + b;
  return sum;
}

fn main() -> Int {
  return add(1, 2);
}
)";
        const auto verified = verify_program(source, "fuel straight-line low");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected too-low fuel bound to fail verification");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "fuel bound may be exceeded"))
        {
            fail("expected fuel bound diagnostic");
        }
    }

    // Runtime-address physical writes are priced like any other volatile
    // store: address expression + value expression + the store instruction
    // (review regression, issue #285). Before the fix RuntimePhysWriteExpr
    // fell through to the leaf default priced at 0 instructions, so a
    // `[ fuel 1; ]` bound on one write VERIFIED — unsound for the M3
    // fuel/WCET guarantee on the fb.c pixel-write code this builtin unblocks.
    // The write costs addr (1) + value (1) + store (1), plus the `return` (1):
    // fuel 1 must fail and fuel 4 must verify.
    {
        const std::string source = R"(
fn poke(pm: cap phys.mem) -> Unit
  [ fuel 1; ]
{
  unsafe {
    phys_write_u32(1048576, 0xFF8800);
  }
  return;
}

fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "fuel phys write low");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected too-low fuel bound on runtime phys write to fail verification");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "fuel bound may be exceeded"))
        {
            fail("expected fuel bound diagnostic for runtime phys write");
        }
    }
    {
        const std::string source = R"(
fn poke(pm: cap phys.mem) -> Unit
  [ fuel 4; ]
{
  unsafe {
    phys_write_u32(1048576, 0xFF8800);
  }
  return;
}

fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "fuel phys write ok");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected sufficient fuel bound on runtime phys write to verify");
        }
    }

    // addr_of is priced like any other address leaf (issue #286): the address
    // computation is a single instruction (the array binding already lives in
    // a stack slot; codegen emits a plain cast). Regression guard mirroring
    // the RuntimePhysWriteExpr fuel review finding — before the leaf pricing,
    // an unhandled node fell through to a 0-instruction default and a too-low
    // fuel bound verified unsoundly. `let a = addr_of(q);` costs store (1) +
    // leaf (1), `return a;` costs return (1) + name (1): fuel 1 must fail and
    // fuel 4 must verify.
    {
        const std::string source = R"(
static rx_buf: [U8; 16] = [0; 16];

fn addr(pm: cap phys.mem) -> Int
  [ fuel 1; ]
{
  unsafe {
    let a: Int = addr_of(rx_buf);
    return a;
  }
}

fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "fuel addr_of low");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected too-low fuel bound on addr_of to fail verification");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "fuel bound may be exceeded"))
        {
            fail("expected fuel bound diagnostic for addr_of");
        }
    }
    {
        const std::string source = R"(
static rx_buf: [U8; 16] = [0; 16];

fn addr(pm: cap phys.mem) -> Int
  [ fuel 4; ]
{
  unsafe {
    let a: Int = addr_of(rx_buf);
    return a;
  }
}

fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "fuel addr_of ok");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected sufficient fuel bound on addr_of to verify");
        }
    }

    // A function without a `fuel` clause is unaffected (no fuel obligation).
    {
        const std::string source = R"(
fn add(a: Int, b: Int) -> Int {
  let sum: Int = a + b;
  return sum;
}

fn main() -> Int {
  return add(1, 2);
}
)";
        const auto verified = verify_program(source, "no fuel clause");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected function without fuel clause to verify");
        }
    }

    // A fuel-annotated function containing a loop WITHOUT a `decreases` variant
    // fails closed: the static WCET cannot be bounded.
    {
        const std::string source = R"(
fn count(n: Int) -> Int
  [ fuel 1000; ]
{
  let i: Int = 0;
  while (i < n) {
    let _dummy: Int = i + 1;
  }
  return i;
}

fn main() -> Int {
  return count(10);
}
)";
        const auto verified = verify_program(source, "fuel loop no decreases");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected fuel with loop-without-decreases to fail closed");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "fuel cost requires a 'decreases' variant"))
        {
            fail("expected loop-decreases fuel diagnostic");
        }
    }

    // Call-graph summation: a callee's declared fuel bound propagates into the
    // caller's cost. A caller budget too low to cover the callee fails.
    {
        const std::string source = R"(
fn helper(x: Int) -> Int
  [ fuel 5; ]
{
  return x + 1;
}

fn main() -> Int
  [ fuel 2; ]
{
  let a: Int = helper(1);
  return a;
}
)";
        const auto verified = verify_program(source, "fuel callgraph low");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected call-graph fuel budget too low to fail");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "fuel bound may be exceeded"))
        {
            fail("expected call-graph fuel bound diagnostic");
        }
    }

    // Call-graph summation (positive): a caller budget covering callee costs
    // verifies.
    {
        const std::string source = R"(
fn helper(x: Int) -> Int
  [ fuel 10; ]
{
  return x + 1;
}

fn main() -> Int
  [ fuel 100; ]
{
  let a: Int = helper(1);
  let b: Int = helper(2);
  return a + b;
}
)";
        const auto verified = verify_program(source, "fuel callgraph ok");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected call-graph fuel budget sufficient to verify");
        }
    }

    // Extern cost annotation: an extern with `[ fuel 1; ]` is a trusted cost;
    // a caller that accounts for it verifies.
    {
        const std::string source = R"(
extern fn __memcpy(dst: Int, src: Int, n: Int) -> Int [ fuel 10; ];

fn main() -> Int
  [ fuel 100; ]
{
  return __memcpy(0, 1, 2);
}
)";
        const auto verified = verify_program(source, "fuel extern ok");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected extern fuel annotation to verify");
        }
    }

    // Extern without a fuel annotation, called from a fuel-annotated function,
    // fails closed.
    {
        const std::string source = R"(
extern fn __memcpy(dst: Int, src: Int, n: Int) -> Int;

fn main() -> Int
  [ fuel 100; ]
{
  return __memcpy(0, 1, 2);
}
)";
        const auto verified = verify_program(source, "fuel extern missing");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected missing extern fuel annotation to fail closed");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "fuel cost: no fuel cost computable for callee"))
        {
            fail("expected missing-extern-fuel diagnostic");
        }
    }

    // --- Review regressions (soundness fixes) ---

    // DEFECT 1a: a call nested inside a binary expression must charge the
    // callee's declared fuel. `helper` declares fuel 5; the nested call in
    // `helper(1) + 2` pushes the true cost well above 7, so fuel 7 must FAIL.
    {
        const std::string source = R"(
fn helper(x: Int) -> Int
  [ fuel 5; ]
{
  return x + 1;
}

fn main() -> Int
  [ fuel 7; ]
{
  let a: Int = helper(1) + 2;
  return a;
}
)";
        const auto verified = verify_program(source, "fuel nested call low");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected nested-call fuel bound too low to fail");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "fuel bound may be exceeded"))
        {
            fail("expected nested-call fuel bound diagnostic");
        }
    }

    // DEFECT 1b: with a sufficient bound, the same nested call verifies.
    {
        const std::string source = R"(
fn helper(x: Int) -> Int
  [ fuel 5; ]
{
  return x + 1;
}

fn main() -> Int
  [ fuel 20; ]
{
  let a: Int = helper(1) + 2;
  return a;
}
)";
        const auto verified = verify_program(source, "fuel nested call ok");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected sufficient nested-call fuel bound to verify");
        }
    }

    // DEFECT 1c: a call nested inside an if-condition must be charged too.
    {
        const std::string source = R"(
fn helper(x: Int) -> Int
  [ fuel 5; ]
{
  return x + 1;
}

fn main() -> Int
  [ fuel 7; ]
{
  if (helper(1) > 0) {
    let a: Int = 1;
  } else {
    let b: Int = 2;
  }
  return 0;
}
)";
        const auto verified = verify_program(source, "fuel if-condition call");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected if-condition call fuel bound to be charged (fail)");
        }
    }

    // DEFECT 2a: a loop whose body shadows (rebinds) a name referenced by the
    // `decreases` variant must fail closed — the termination and fuel bounds
    // would otherwise be vacuous.
    {
        const std::string source = R"(
fn helper(x: Int) -> Int
  [ fuel 500; ]
{
  return x + 1;
}

fn main() -> Int
  [ fuel 1; ]
{
  let i: Int = 0;
  while (i < 3)
    [ invariant 0 <= i && i <= 3;
      decreases 3 - i; ]
  {
    let i: Int = i + 1;
    let x: Int = helper(1);
  }
  return i;
}
)";
        const auto verified = verify_program(source, "fuel shadowed loop variant");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected shadowed-loop variant to fail closed");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "shadowed in the loop body"))
        {
            fail("expected shadowed-variant diagnostic");
        }
    }

    // Secondary: recursion fails closed with a clear diagnostic instead of the
    // misleading "fuel bound may be exceeded".
    {
        const std::string source = R"(
fn count(n: Int) -> Int
  [ fuel 5; ]
{
  return count(n - 1);
}

fn main() -> Int
  [ fuel 100; ]
{
  return count(10);
}
)";
        const auto verified = verify_program(source, "fuel recursive call");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected recursive fuel cost to fail closed");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "recursive call: fuel cost is not bounded"))
        {
            fail("expected recursion fuel diagnostic");
        }
    }

    {
        // Bitwise operators (issue #270): each operator verifies when the
        // ensures matches the body expression (bit-precise 64-bit model).
        const std::string source = "fn bit_ops(x: Int) -> Int [\n"
                                   "  requires 0 <= x && x < 256;\n"
                                   "  ensures result == ((x & 15) | (x ^ 3));\n"
                                   "] {\n"
                                   "  return (x & 15) | (x ^ 3);\n"
                                   "}\n"
                                   "fn shifts(x: Int) -> Int [\n"
                                   "  requires 0 <= x && x < 256;\n"
                                   "  ensures result == ((x << 2) >> 4);\n"
                                   "] {\n"
                                   "  return (x << 2) >> 4;\n"
                                   "}\n"
                                   "fn complement(x: Int) -> Int [\n"
                                   "  ensures result == (~x);\n"
                                   "] {\n"
                                   "  return ~x;\n"
                                   "}\n"
                                   "fn main() -> Int [ ensures result == 0; ] {\n"
                                   "  bit_ops(0);\n"
                                   "  shifts(1);\n"
                                   "  complement(5);\n"
                                   "  return 0;\n"
                                   "}\n";

        const auto verified = verify_program(source, "bitwise ops verification");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected verification to succeed for bitwise ops");
        }
    }

    {
        // Modulo identity (issue #270): a % b == a - (a / b) * b for
        // non-negative operands (Z3 div/mod axioms).
        const std::string source = "fn mod_id(a: Int, b: Int) -> Int [\n"
                                   "  requires 0 <= a && 0 < b;\n"
                                   "  ensures result == a - (a / b) * b;\n"
                                   "] {\n"
                                   "  return a % b;\n"
                                   "}\n"
                                   "fn main() -> Int [ ensures result == 0; ] {\n"
                                   "  mod_id(17, 5);\n"
                                   "  mod_id(0, 1);\n"
                                   "  return 0;\n"
                                   "}\n";

        const auto verified = verify_program(source, "modulo identity verification");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected verification to succeed for modulo identity");
        }
    }

    {
        // Glyph bit-extraction equivalence (issue #270): the shift-based form
        // (bits >> 3) & 1 agrees with the division-based workaround
        // bits - (bits / 16) * 16 >= 8 for every nibble value.
        const std::string source = "fn glyph_shift(bits: Int) -> Int [\n"
                                   "  requires 0 <= bits && bits < 16;\n"
                                   "  ensures result == ((bits >> 3) & 1);\n"
                                   "] {\n"
                                   "  return (bits >> 3) & 1;\n"
                                   "}\n"
                                   "fn glyph_div(bits: Int) -> Bool [\n"
                                   "  requires 0 <= bits && bits < 16;\n"
                                   "  ensures result == (bits - (bits / 16) * 16 >= 8);\n"
                                   "] {\n"
                                   "  return bits - (bits / 16) * 16 >= 8;\n"
                                   "}\n"
                                   "fn glyph_equiv(bits: Int) -> Int [\n"
                                   "  requires 0 <= bits && bits < 16;\n"
                                   "  ensures result == 0;\n"
                                   "] {\n"
                                   "  let s: Int = glyph_shift(bits);\n"
                                   "  let d: Bool = glyph_div(bits);\n"
                                   "  if ((s & 1) != 0) {\n"
                                   "    if (d) { return 0; } else { return 1; }\n"
                                   "  } else {\n"
                                   "    if (!d) { return 0; } else { return 1; }\n"
                                   "  }\n"
                                   "}\n"
                                   "fn main() -> Int [ ensures result == 0; ] {\n"
                                   "  glyph_equiv(0);\n"
                                   "  glyph_equiv(15);\n"
                                   "  return 0;\n"
                                   "}\n";

        const auto verified = verify_program(source, "glyph equivalence verification");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected verification to succeed for glyph equivalence");
        }
    }

    {
        // Big-endian pack helper (issue #270): ns_wr32-style byte extraction
        // with >> and & verifies against a constant-folded call.
        const std::string source = "fn ns_wr32_top(v: Int) -> Int [\n"
                                   "  ensures result == ((v >> 24) & 255);\n"
                                   "] {\n"
                                   "  return (v >> 24) & 255;\n"
                                   "}\n"
                                   "fn main() -> Int [ ensures result == 0; ] {\n"
                                   "  let t: Int = ns_wr32_top(287454020);\n"
                                   "  if (t == 17) { return 0; } else { return 1; }\n"
                                   "}\n";

        const auto verified = verify_program(source, "big-endian pack verification");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected verification to succeed for big-endian pack");
        }
    }

    {
        // Unsigned port reads lower to their Int value (issue #274): a U8 read
        // can be bit-tested, compared, and arithmetically widened inside the
        // solver, while the value itself stays opaque (no contract can mention
        // it). The busy-wait pattern and a U8==U8 comparison verify with zero
        // obligations.
        const std::string source = "fn main(pm: cap phys.mem) -> Int [ ensures result == 0; ] {\n"
                                   "  unsafe {\n"
                                   "    let lsr: U8 = port_inb(0x3FD);\n"
                                   "    let wide: Int = lsr + 0;\n"
                                   "    let thr: U8 = lsr & 32;\n"
                                   "    let other: U8 = port_inb(0x3FE);\n"
                                   "    if ((lsr & 32) != 0) {\n"
                                   "      port_outb(0x3F8, 0x48);\n"
                                   "    }\n"
                                   "    if (lsr == other) {\n"
                                   "      return 0;\n"
                                   "    }\n"
                                   "    return wide - wide;\n"
                                   "  }\n"
                                   "}\n";

        const auto verified = verify_program(source, "unsigned read widening verification");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected verification to succeed for unsigned read widening");
        }
    }

    // ---------------------------------------------------------------------
    // Issue #305 phase F3 — floating-point contract verification.
    // ---------------------------------------------------------------------

    {
        // F3 end-to-end (issue #305 acceptance criterion 2): the §6 linear
        // contract `v + bias` over F64 parameters verifies, and so does the
        // literal-scaled `3.0 * v` shape. The bound on `leak` carries slack:
        // §4.3 step 5's margin rule means the exact 300.0 bound of the §6 prose
        // example is NOT in fragment (300 + the accumulated rounding error
        // exceeds 300), so the in-fragment spelling of that contract allows the
        // error budget.
        const std::string source =
            "fn neuron_step(v : F64, bias : F64) -> F64\n"
            "  [ requires v >= 0.0 && v <= 100.0;\n"
            "    requires bias >= 0.0 && bias <= 1.0;\n"
            "    ensures result >= 0.0 && result <= 200.0; ]\n"
            "{\n"
            "  return v + bias;\n"
            "}\n"
            "fn leak(v : F64) -> F64\n"
            "  [ requires v >= 0.0 && v <= 100.0;\n"
            "    ensures result >= 0.0 && result <= 301.0; ]\n"
            "{\n"
            "  return 3.0 * v;\n"
            "}\n"
            "fn main() -> Int {\n"
            "  let a : F64 = neuron_step(1.0, 0.5);\n"
            "  let b : F64 = leak(2.0);\n"
            "  return 0;\n"
            "}\n";

        const auto verified = verify_program(source, "float linear contract verification");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected verification to succeed for the linear float contract");
        }
    }

    {
        // float_magnitude_unprovable_fails (B1): the §4.3 step-4 magnitude
        // obligation is a proof obligation, not an assumption. `a * 1.0e200`
        // with `a` bounded near 1.0e200 is in fragment (literal-scaled) but its
        // real value is ~1.0e400, far outside F64's finite range.
        const std::string source =
            "fn m(a : F64) -> F64\n"
            "  [ requires a >= 1.0e200 && a <= 1.0e201;\n"
            "    ensures result >= 0.0; ]\n"
            "{\n"
            "  return a * 1.0e200;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";

        const auto verified = verify_program(source, "float magnitude unprovable");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for an unprovable float magnitude");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "floating-point magnitude obligation not discharged"))
        {
            fail("expected the magnitude obligation diagnostic");
        }
    }

    {
        // float_magnitude_provable_ok: the same shape inside the finite range
        // discharges cleanly.
        const std::string source =
            "fn m(a : F64) -> F64\n"
            "  [ requires a >= 1.0 && a <= 2.0;\n"
            "    ensures result >= 0.0 && result <= 5.0; ]\n"
            "{\n"
            "  return a * 2.0;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";

        const auto verified = verify_program(source, "float magnitude provable");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected verification to succeed for a provable float magnitude");
        }
    }

    {
        // float_cond_taken_branch_fact (B2, the review's counterexample): a float
        // comparison in a condition must install the MARGIN-CARRYING taken fact
        // `r_a + e_a >= r_b - e_b`, never the exact relation `r_a >= r_b`. With
        // `v in [-1,1]`, `w in [0,1e15]` and `a = v + w`, only `r_v >= -e_a` is
        // known inside the branch, so `ensures result >= 0.0` must NOT discharge
        // (the exact fact would give `r_v >= 0` and wrongly pass).
        const std::string source =
            "fn c(v : F64, w : F64) -> F64\n"
            "  [ requires v >= -1.0 && v <= 1.0;\n"
            "    requires w >= 0.0 && w <= 1.0e15;\n"
            "    ensures result >= 0.0; ]\n"
            "{\n"
            "  let a : F64 = v + w;\n"
            "  if (a >= 1.0e15)\n"
            "  {\n"
            "    return v;\n"
            "  }\n"
            "  return 0.0;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";

        const auto verified = verify_program(source, "float branch-fact counterexample");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("the B2 branch-fact counterexample must NOT discharge");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "ensures clause not satisfied"))
        {
            fail("expected the counterexample to fail its ensures clause");
        }
    }

    {
        // float_neg_clause_boundary_fails (issue #305 phase F3, the negation
        // role bug): `prove(!A)` was set to `deny(A)`, which is only a NECESSARY
        // consequence of `!A`, so `ensures !(result > d_lo)` was discharged from
        // a relation far weaker than the claim. The two literals straddle the
        // midpoint between 1.0 and its + neighbour (RN -> 1.0 vs 1.0 + 2^-52),
        // so `result > d_lo` is TRUE at runtime and the negated clause is false.
        // It was accepted (Verified) before this fix.
        const std::string source =
            "fn f() -> F64\n"
            "  [ requires true;\n"
            "    ensures !(result > "
            "1.00000000000000011102230246251565404236306680908203125); ]\n"
            "{\n"
            "  return 1.00000000000000011102230246251565404236326680908203125;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";

        const auto rejected = verify_program(source, "float negated clause boundary");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(rejected))
        {
            fail("the negated-clause boundary false proof must NOT discharge");
        }
        const auto& neg_diags = std::get<std::vector<curlee::diag::Diagnostic>>(rejected);
        if (!has_message_substr(neg_diags, "ensures clause not satisfied"))
        {
            fail("expected the negated-clause boundary case to fail its ensures clause");
        }
    }

    {
        // float_neg_clause_provable_ok: the provable negated fragment is
        // unweakened by the fix. For `v in [-1,0]`, `assume(v > 0.0)` is false,
        // so `prove(!(v > 0.0)) = !assume(v > 0.0)` is true. Negations whose
        // operands are `>=`/`<=`, and `!` composed with `&&`/`||`, are covered in
        // the same program.
        const std::string source =
            "fn neg_gt(v : F64) -> F64\n"
            "  [ requires v >= -1.0 && v <= 0.0;\n"
            "    ensures !(result > 0.0); ]\n"
            "{ return v; }\n"
            "fn neg_ge(v : F64) -> F64\n"
            "  [ requires v >= -1.0 && v <= 0.0;\n"
            "    ensures !(result >= 1.0); ]\n"
            "{ return v; }\n"
            "fn neg_le(v : F64) -> F64\n"
            "  [ requires v >= 0.0 && v <= 1.0;\n"
            "    ensures !(result <= -1.0); ]\n"
            "{ return v; }\n"
            "fn mixed(v : F64) -> F64\n"
            "  [ requires v >= -1.0 && v <= 0.0;\n"
            "    ensures !(result > 0.0) && result >= -1.0; ]\n"
            "{ return v; }\n"
            "fn or_case(v : F64) -> F64\n"
            "  [ requires v >= 0.0 && v <= 1.0;\n"
            "    ensures result <= 0.5 || result >= 0.5; ]\n"
            "{ return v; }\n"
            "fn main() -> Int { return 0; }\n";

        const auto verified = verify_program(source, "float provable negated clauses");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("the provable negated and non-negated float fragments must verify");
        }
    }

    {
        // float_compare_bool_binding_rejected (B2): a float comparison consumed
        // as a Bool VALUE has no fact position to attach the margin pair to, so
        // it is a span-precise hard error — here from the front end, which is the
        // position gate the verifier relies on (the CLI fixture
        // `check_float_reject_bool_position.curlee` pins the exact golden).
        const std::string source =
            "fn c(a : F64, b : F64) -> Int\n"
            "{\n"
            "  let flag : Bool = a >= b;\n"
            "  return 0;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";

        auto program = parse_program_or_fail(source, "float comparison as a Bool value");
        const auto typed = curlee::types::type_check(program);
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(typed))
        {
            fail("expected a float comparison in a Bool binding to be rejected");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(typed);
        if (!has_message_substr(diags, "floating-point comparisons are not supported in this"))
        {
            fail("expected the float-comparison-position hard error");
        }
    }

    {
        // float_mul_cross_term_margin (I5): the `|r_a| * e_b` cross term is
        // required, not negligible. With `a == 1000` and the inexact literal
        // `0.1` (e_b ~ 5.55e-18), the total budget is u*100 + 1000*e_b ~ 1.67e-14;
        // dropping the cross term leaves ~1.11e-14, which would wrongly satisfy
        // this bound. The assertion is that the contract FAILS.
        const std::string source =
            "fn f(a : F64) -> F64\n"
            "  [ requires a >= 1000.0 && a <= 1000.0;\n"
            "    ensures result <= 100.000000000000014; ]\n"
            "{\n"
            "  return a * 0.1;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";

        const auto verified = verify_program(source, "float multiplication cross term");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("the cross-term margin case must fail (the |r_a|*e_b term is carried)");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "ensures clause not satisfied"))
        {
            fail("expected the cross-term case to fail its ensures clause");
        }
    }

    {
        // float_div_floor_provable_ok / float_div_no_floor_fails (I5) and the
        // float_atom_in_int_position_rejected / non-linear / equality hard-error
        // rules, each asserted on its own message.
        const std::string ok_source =
            "fn d(a : F64) -> F64\n"
            "  [ requires a >= 0.0 && a <= 9.0;\n"
            "    ensures result >= 0.0 && result <= 5.0; ]\n"
            "{\n"
            "  return a / 2.0;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto ok = verify_program(ok_source, "float division with a provable floor");
        if (!std::holds_alternative<curlee::verification::Verified>(ok))
        {
            fail("expected verification to succeed for a provable divisor floor");
        }

        const std::string no_floor_source =
            "fn d(a : F64) -> F64\n"
            "  [ requires a >= 0.0 && a <= 9.0;\n"
            "    ensures result >= 0.0; ]\n"
            "{\n"
            "  return a / 0.0;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto no_floor =
            verify_program(no_floor_source, "float division with no positive floor");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(no_floor))
        {
            fail("expected verification to fail for a divisor with no positive floor");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(no_floor),
                "floating-point division requires a positive divisor floor"))
        {
            fail("expected the divisor-floor diagnostic");
        }

        const std::string symbolic_divisor_source =
            "fn d(a : F64, b : F64) -> F64\n"
            "  [ requires a >= 0.0 && a <= 9.0;\n"
            "    requires b >= 1.0 && b <= 2.0;\n"
            "    ensures result >= 0.0; ]\n"
            "{\n"
            "  return a / b;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto symbolic =
            verify_program(symbolic_divisor_source, "float division by a symbolic divisor");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(symbolic))
        {
            fail("expected a symbolic float divisor to be a hard error");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(symbolic),
                "division by a non-constant floating-point divisor"))
        {
            fail("expected the non-constant-divisor hard error");
        }

        const std::string nonlinear_source =
            "fn n(w : F64, x : F64) -> F64\n"
            "  [ requires w >= 0.0 && w <= 1.0;\n"
            "    requires x >= 0.0 && x <= 1.0;\n"
            "    ensures result >= 0.0; ]\n"
            "{\n"
            "  return w * x;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto nonlinear = verify_program(nonlinear_source, "symbolic float product");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(nonlinear))
        {
            fail("expected a symbolic float product to be a hard error");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(nonlinear),
                "non-linear multiplication of two floating-point terms"))
        {
            fail("expected the non-linear float product hard error");
        }

        const std::string equality_source =
            "fn e(v : F64) -> F64\n"
            "  [ requires v >= 0.0 && v <= 10.0;\n"
            "    ensures result == v + 1.0; ]\n"
            "{\n"
            "  return v + 1.0;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto equality = verify_program(equality_source, "computed float equality");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(equality))
        {
            fail("expected computed float equality to be a hard error");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(equality),
                "floating-point equality on a computed value has no margin"))
        {
            fail("expected the computed-equality hard error");
        }
    }

    {
        // float_atom_in_int_position_rejected (I6): the float carrier is a
        // distinctly-tagged sort, so a float atom can never pass the Int gate of
        // an Int-typed predicate slot — it is a hard error, never a silently
        // Int-lowered (and therefore wrongly proved) obligation.
        const std::string source =
            "fn f(a : F64, n : Int) -> Int\n"
            "  [ requires n > 0;\n"
            "    ensures result >= n; ]\n"
            "{\n"
            "  let k : Int = n + 0;\n"
            "  if (a >= 0.0)\n"
            "  {\n"
            "    return k;\n"
            "  }\n"
            "  return k;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";

        const auto verified = verify_program(source, "float atom in an Int position");
        // The mixed signature is the F3 fail-closed boundary; either way the
        // program must NOT verify silently.
        if (std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("a float atom must never be silently accepted in an Int/Bool position");
        }
    }

    {
        // float_ordering_insufficient_margin_fails (step 5): a comparison is
        // provable only when the gap strictly dominates e_a + e_b. `v + 1.0` with
        // `v in [0, 9]` cannot be proved `<= 10` (10 plus the accumulated
        // rounding error exceeds the bound), and `<= 10.001` can.
        const std::string tight =
            "fn t(v : F64) -> F64\n"
            "  [ requires v >= 0.0 && v <= 9.0;\n"
            "    ensures result <= 10.0; ]\n"
            "{\n"
            "  return v + 1.0;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto tight_res = verify_program(tight, "float ordering with no margin");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(tight_res))
        {
            fail("expected the insufficient-margin contract to fail");
        }
        if (!has_message_substr(std::get<std::vector<curlee::diag::Diagnostic>>(tight_res),
                                "ensures clause not satisfied"))
        {
            fail("expected the insufficient-margin ensures failure");
        }

        const std::string slack =
            "fn t(v : F64) -> F64\n"
            "  [ requires v >= 0.0 && v <= 9.0;\n"
            "    ensures result <= 10.001; ]\n"
            "{\n"
            "  return v + 1.0;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto slack_res = verify_program(slack, "float ordering with a margin");
        if (!std::holds_alternative<curlee::verification::Verified>(slack_res))
        {
            fail("expected the margin-carrying contract to verify");
        }
    }

    {
        // Issue #305 phase F3 soundness fix — strict float comparisons need a
        // STRICT `prove` margin. Executed false proof #1: `v == 0.0` exactly,
        // yet the non-strict prove margin discharged `result > 0.0` (and the
        // `<` mirror) at HEAD f654fee.
        const std::string gt_source =
            "fn f(v : F64) -> F64\n"
            "  [ requires v >= 0.0 && v <= 0.0;\n"
            "    ensures result > 0.0; ]\n"
            "{\n"
            "  return v;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto gt_res = verify_program(gt_source, "strict float prove margin (>)");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(gt_res))
        {
            fail("a strict `>` clause with no margin must NOT discharge");
        }
        if (!has_message_substr(std::get<std::vector<curlee::diag::Diagnostic>>(gt_res),
                                "ensures clause not satisfied"))
        {
            fail("expected the strict `>` clause to fail its ensures");
        }

        const std::string lt_source =
            "fn f(v : F64) -> F64\n"
            "  [ requires v >= 0.0 && v <= 0.0;\n"
            "    ensures result < 0.0; ]\n"
            "{\n"
            "  return v;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto lt_res = verify_program(lt_source, "strict float prove margin (<)");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(lt_res))
        {
            fail("a strict `<` clause with no margin must NOT discharge");
        }
        if (!has_message_substr(std::get<std::vector<curlee::diag::Diagnostic>>(lt_res),
                                "ensures clause not satisfied"))
        {
            fail("expected the strict `<` clause to fail its ensures");
        }
    }

    {
        // Executed false proof #2: the `deny` side of a strict `>` must be
        // NON-strict. With `a == b == 1.0` the else branch runs and returns
        // 5.0; the strict deny `<` (`1 < 1`) was a contradiction that let the
        // else branch prove `result <= 0.0`.
        const std::string source =
            "fn branch(a : F64, b : F64) -> F64\n"
            "  [ requires a >= 1.0 && a <= 1.0;\n"
            "    requires b >= 1.0 && b <= 1.0;\n"
            "    ensures result <= 0.0; ]\n"
            "{\n"
            "  if (a > b)\n"
            "  {\n"
            "    return 0.0;\n"
            "  }\n"
            "  else\n"
            "  {\n"
            "    return 5.0;\n"
            "  }\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "strict float deny margin (else leak)");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("the else branch of a strict `>` must not prove an impossible clause");
        }
        if (!has_message_substr(std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                                "ensures clause not satisfied"))
        {
            fail("expected the else-branch clause to fail its ensures");
        }

        // The same deny fact is installed on the `while` exit path (the
        // reviewer could not construct this case): with `a == b == 1.0` the
        // condition is false, the body never runs, and the post-loop state must
        // stay consistent so `return 5.0` cannot prove `result <= 0.0`.
        const std::string while_source =
            "fn w(a : F64, b : F64) -> F64\n"
            "  [ requires a >= 1.0 && a <= 1.0;\n"
            "    requires b >= 1.0 && b <= 1.0;\n"
            "    ensures result <= 0.0; ]\n"
            "{\n"
            "  let x : F64 = a;\n"
            "  while (x > b)\n"
            "    [ invariant x >= 1.0 && x <= 1.0; ]\n"
            "  {\n"
            "    x = b;\n"
            "  }\n"
            "  return 5.0;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto while_res = verify_program(while_source, "strict float deny margin (while)");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(while_res))
        {
            fail("a `while` exit must not install a contradictory strict deny fact");
        }
        if (!has_message_substr(std::get<std::vector<curlee::diag::Diagnostic>>(while_res),
                                "ensures clause not satisfied"))
        {
            fail("expected the while-deny case to fail its ensures");
        }
    }

    {
        // Positive controls: the strictness correction must not reject a
        // legitimately provable strict clause, and must leave the non-strict
        // `>=`/`<=` fragment exactly as provable as before.
        const std::string strict_source =
            "fn gt(v : F64) -> F64\n"
            "  [ requires v >= 5.0 && v <= 6.0;\n"
            "    ensures result > 0.0; ]\n"
            "{\n"
            "  return v;\n"
            "}\n"
            "fn lt(v : F64) -> F64\n"
            "  [ requires v >= 5.0 && v <= 6.0;\n"
            "    ensures result < 10.0; ]\n"
            "{\n"
            "  return v;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto strict_res = verify_program(strict_source, "strict float margin positive");
        if (!std::holds_alternative<curlee::verification::Verified>(strict_res))
        {
            fail("a strict clause with a genuine margin must still verify");
        }

        const std::string nonstrict_source =
            "fn ge(v : F64) -> F64\n"
            "  [ requires v >= 5.0 && v <= 6.0;\n"
            "    ensures result >= 0.0; ]\n"
            "{\n"
            "  return v;\n"
            "}\n"
            "fn le(v : F64) -> F64\n"
            "  [ requires v >= 5.0 && v <= 6.0;\n"
            "    ensures result <= 10.0; ]\n"
            "{\n"
            "  return v;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto nonstrict_res = verify_program(nonstrict_source, "non-strict float margin");
        if (!std::holds_alternative<curlee::verification::Verified>(nonstrict_res))
        {
            fail("the non-strict `>=`/`<=` fragment must not be weakened");
        }
    }

    {
        // Issue #305 phase F3 fix — buffered obligations are discharged on every
        // function exit path, and each obligation carries its own message.
        //
        // (a) The §4.3 step-3 divisor floor of a division in an Int-returning
        // function: dropped at HEAD f654fee (rc 0), now a verification failure
        // reported with the divisor-floor message.
        const std::string floor_source =
            "fn f(a : F64) -> Int\n"
            "  [ requires true;\n"
            "    ensures result >= 0; ]\n"
            "{\n"
            "  let t : F64 = a / 0.0;\n"
            "  return 0;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto floor_res = verify_program(floor_source, "buffered divisor floor");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(floor_res))
        {
            fail("the buffered divisor-floor obligation must be discharged");
        }
        const auto& floor_diags = std::get<std::vector<curlee::diag::Diagnostic>>(floor_res);
        if (!has_message_substr(floor_diags, "floating-point division requires a positive divisor"))
        {
            fail("expected the divisor-floor message");
        }

        // (b) The §5.2 Int -> float exactness limit of `f64(n)` in an
        // Int-returning function: also dropped at HEAD, now a failure reported
        // with its OWN message (never the divisor-floor wording).
        const std::string exact_source =
            "fn f(n : Int) -> Int\n"
            "  [ requires true;\n"
            "    ensures result >= 0; ]\n"
            "{\n"
            "  let t : F64 = f64(n) + 0.0;\n"
            "  return 0;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto exact_res = verify_program(exact_source, "buffered int-to-float exactness");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(exact_res))
        {
            fail("the buffered Int -> float exactness obligation must be discharged");
        }
        const auto& exact_diags = std::get<std::vector<curlee::diag::Diagnostic>>(exact_res);
        if (!has_message_substr(exact_diags, "Int -> floating-point conversion is exact only"))
        {
            fail("expected the Int -> float exactness message");
        }
        if (has_message_substr(exact_diags, "positive divisor floor"))
        {
            fail("the Int -> float exactness obligation must not be mislabelled as a "
                 "divisor floor");
        }
    }

    {
        // A `while` loop with no invariant, whose condition (`i < 100`)
        // outruns the array's length (8): `check` accepts it (the
        // single-pass check only sees the loop-entry state `i == 0`), but
        // the write is not proven sound for every iteration.
        const std::string source = "fn main() -> Int {\n"
                                   "  let q: [Int; 8] = [0; 8];\n"
                                   "  let i: Int = 0;\n"
                                   "  while (i < 100) { q[i] = 1; "
                                   "i = i + 1; }\n"
                                   "  return 0;\n"
                                   "}\n";
        std::vector<curlee::source::Span> unproven;
        const auto verified = verify_program_accesses(
            source, "unguarded single-pass write", unproven);
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected plain verification to succeed for the unguarded "
                "write loop");
        }
        if (unproven.size() != 1)
        {
            fail("expected exactly one unproven array access for the "
                "unguarded write loop, got " +
                std::to_string(unproven.size()));
        }
    }

    {
        // The same loop rewritten with a correct, bounded invariant: the
        // write is proven sound for every iteration and needs no guard.
        const std::string source = "fn main() -> Int {\n"
                                   "  let q: [Int; 8] = [0; 8];\n"
                                   "  let i: Int = 0;\n"
                                   "  while (i < 8)\n"
                                   "    [ invariant i >= 0 && i <= 8;\n"
                                   "      decreases 8 - i; ]\n"
                                   "  {\n"
                                   "    q[i] = 1;\n"
                                   "    i = i + 1;\n"
                                   "  }\n"
                                   "  return 0;\n"
                                   "}\n";
        std::vector<curlee::source::Span> unproven;
        const auto verified = verify_program_accesses(
            source, "invariant-covered write", unproven);
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected verification to succeed for the "
                "invariant-covered loop");
        }
        if (!unproven.empty())
        {
            fail("expected no unproven array accesses for the "
                "invariant-covered loop");
        }
    }

    {
        // A correctly-bounded inner loop nested inside an outer loop with no
        // contract: the inner access is still unproven, because the outer
        // single-pass check only ever entered the inner loop once.
        const std::string source = "fn main() -> Int {\n"
                                   "  let q: [Int; 8] = [0; 8];\n"
                                   "  let i: Int = 0;\n"
                                   "  while (i < 100) {\n"
                                   "    let j: Int = 0;\n"
                                   "    while (j < 8)\n"
                                   "      [ invariant j >= 0 && j <= 8;\n"
                                   "        decreases 8 - j; ]\n"
                                   "    {\n"
                                   "      q[j] = j;\n"
                                   "      j = j + 1;\n"
                                   "    }\n"
                                   "    i = i + 1;\n"
                                   "  }\n"
                                   "  return 0;\n"
                                   "}\n";
        std::vector<curlee::source::Span> unproven;
        const auto verified =
            verify_program_accesses(source, "nested loop", unproven);
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected plain verification to succeed for the nested loop");
        }
        if (unproven.size() != 1)
        {
            fail("expected exactly one unproven array access for the "
                "nested loop, got " +
                std::to_string(unproven.size()));
        }
    }

    {
        // A constant, in-range index inside the same unsound loop shape is
        // always proven, regardless of loop context.
        const std::string source = "fn main() -> Int {\n"
                                   "  let q: [Int; 8] = [0; 8];\n"
                                   "  let i: Int = 0;\n"
                                   "  while (i < 100) { q[3] = 1; "
                                   "i = i + 1; }\n"
                                   "  return 0;\n"
                                   "}\n";
        std::vector<curlee::source::Span> unproven;
        const auto verified = verify_program_accesses(
            source, "constant in-range index", unproven);
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected plain verification to succeed for the "
                "constant-index loop");
        }
        if (!unproven.empty())
        {
            fail("expected no unproven array accesses for a constant "
                "in-range index");
        }
    }

    {
        // A contract-less loop's CONDITION is re-evaluated every
        // iteration, exactly like its body: `q[i]` reads past the array's
        // length (8) once `i` grows past it, so this access must be
        // unproven too, not just accesses inside the body.
        const std::string source = "fn main() -> Int {\n"
                                   "  let q: [Int; 8] = [0; 8];\n"
                                   "  let i: Int = 0;\n"
                                   "  while (q[i] == 0) { i = i + 1; }\n"
                                   "  return i;\n"
                                   "}\n";
        std::vector<curlee::source::Span> unproven;
        const auto verified = verify_program_accesses(
            source, "unguarded condition access", unproven);
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected plain verification to succeed for the "
                "unguarded condition-access loop");
        }
        if (unproven.size() != 1)
        {
            fail("expected exactly one unproven array access for the "
                "condition-access loop, got " +
                std::to_string(unproven.size()));
        }
    }

    {
        // The same shape, but the array access is inside a CALL argument
        // the condition makes (`is_zero(q[i])`), not the condition's own
        // top-level comparison. Call arguments are walked by a separate
        // obligation path (walk_call_args_for_obligations); it must be
        // covered by the same single-pass tracking.
        const std::string source = "fn is_zero(x: Int) -> Bool {\n"
                                   "  return x == 0;\n"
                                   "}\n"
                                   "fn main() -> Int {\n"
                                   "  let q: [Int; 8] = [0; 8];\n"
                                   "  let i: Int = 0;\n"
                                   "  while (is_zero(q[i])) { i = i + 1; }\n"
                                   "  return i;\n"
                                   "}\n";
        std::vector<curlee::source::Span> unproven;
        const auto verified = verify_program_accesses(
            source, "condition call-argument access", unproven);
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected plain verification to succeed for the "
                "condition call-argument loop");
        }
        if (unproven.size() != 1)
        {
            fail("expected exactly one unproven array access for the "
                "condition call-argument loop, got " +
                std::to_string(unproven.size()));
        }
    }

    {
        // A loop with no contract, nested inside another loop with no
        // contract, whose CONDITION (not body) has the array access: the
        // outer loop's single-pass window must cover the inner loop's
        // condition too.
        const std::string source = "fn main() -> Int {\n"
                                   "  let q: [Int; 8] = [0; 8];\n"
                                   "  let i: Int = 0;\n"
                                   "  while (i < 100) {\n"
                                   "    let j: Int = 0;\n"
                                   "    while (q[j] == 0) { j = j + 1; }\n"
                                   "    i = i + 1;\n"
                                   "  }\n"
                                   "  return 0;\n"
                                   "}\n";
        std::vector<curlee::source::Span> unproven;
        const auto verified = verify_program_accesses(
            source, "nested condition access", unproven);
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected plain verification to succeed for the nested "
                "condition-access loop");
        }
        if (unproven.size() != 1)
        {
            fail("expected exactly one unproven array access for the "
                "nested condition-access loop, got " +
                std::to_string(unproven.size()));
        }
    }

    {
        // A contract loop's own condition check is unaffected by the
        // single-pass window: it must still fail plain `check` (not just
        // --strict-loops) exactly as before this change, because the
        // invariant `i <= 8` does not itself bound the CONDITION's read of
        // `q[i]` (evaluated even when i == 8, one past the last valid
        // index) — a genuine contract bug, unrelated to single-pass
        // tracking.
        const std::string source = "fn main() -> Int {\n"
                                   "  let q: [Int; 8] = [0; 8];\n"
                                   "  let i: Int = 0;\n"
                                   "  while (q[i] == 0)\n"
                                   "    [ invariant i >= 0 && i <= 8;\n"
                                   "      decreases 8 - i; ]\n"
                                   "  {\n"
                                   "    i = i + 1;\n"
                                   "  }\n"
                                   "  return i;\n"
                                   "}\n";
        const auto verified =
            verify_program(source, "contract loop condition access");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected the contract loop's condition access to still "
                "fail plain verification");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "array index out of bounds for 'q'"))
        {
            fail("expected the contract loop's condition access to fail "
                "with the plain out-of-bounds diagnostic, not a "
                "single-pass one");
        }
    }

    {
        // Array-bounds obligation inside a callee via a ref-array
        // parameter: a `&mut [U8; N]` parameter's bounds obligation uses
        // its declared N exactly like a local array, once bound via
        // declare_array_var — a properly invariant-covered loop needs no
        // guard.
        const std::string source =
            "fn fill(buf: &mut [U8; 8], v: U8) -> Unit\n"
            "{\n"
            "  let i: Int = 0;\n"
            "  while (i < 8)\n"
            "    [ invariant 0 <= i && i <= 8;\n"
            "      decreases 8 - i; ]\n"
            "  {\n"
            "    buf[i] = v;\n"
            "    i = i + 1;\n"
            "  }\n"
            "  return;\n"
            "}\n"
            "static SEED: [U8; 1] = [5; 1];\n"
            "static ARR: [U8; 8] = [0; 8];\n"
            "fn main() -> Int {\n"
            "  let v: U8 = SEED[0];\n"
            "  fill(&mut ARR, v);\n"
            "  return 0;\n"
            "}\n";
        std::vector<curlee::source::Span> unproven;
        const auto verified = verify_program_accesses(
            source, "ref-array bounds via &mut param", unproven);
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected verification to succeed for the invariant-covered "
                "&mut ref-array param loop");
        }
        if (!unproven.empty())
        {
            fail("expected no unproven array access for the invariant-covered "
                "&mut ref-array param loop, got " +
                std::to_string(unproven.size()));
        }
    }

    {
        // Negative control for the test above: the same shape with NO
        // invariant, so the loop condition (`i < 100`) outruns the
        // parameter's declared length (8) — one unproven access, exactly
        // like the pre-existing local-array case above, confirming the
        // obligation is really keyed off the parameter's own N and not
        // silently skipped or silently always-proven for a ref parameter.
        const std::string source =
            "fn fill(buf: &mut [U8; 8], v: U8) -> Unit\n"
            "{\n"
            "  let i: Int = 0;\n"
            "  while (i < 100) { buf[i] = v; i = i + 1; }\n"
            "  return;\n"
            "}\n"
            "static SEED: [U8; 1] = [5; 1];\n"
            "static ARR: [U8; 8] = [0; 8];\n"
            "fn main() -> Int {\n"
            "  let v: U8 = SEED[0];\n"
            "  fill(&mut ARR, v);\n"
            "  return 0;\n"
            "}\n";
        std::vector<curlee::source::Span> unproven;
        const auto verified = verify_program_accesses(
            source, "unguarded &mut ref-array param loop", unproven);
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected plain verification to succeed for the unguarded "
                "&mut ref-array param loop");
        }
        if (unproven.size() != 1)
        {
            fail("expected exactly one unproven array access for the "
                "unguarded &mut ref-array param loop, got " +
                std::to_string(unproven.size()));
        }
    }

    {
        // Narrowing-store obligation inside a callee via a ref-array
        // parameter: an unconstrained Int stored into a `&mut [U8; N]`
        // element's own width is a proof obligation exactly like a local
        // `[U8; N]` array's own narrowing-store check
        // (cli_check_narrowing_tests.cpp) — this is verified once, per
        // the callee's own body, independent of any particular call
        // site's argument.
        const std::string source =
            "fn store_unchecked(buf: &mut [U8; 4], v: Int) -> Unit\n"
            "{\n"
            "  buf[0] = v;\n"
            "  return;\n"
            "}\n"
            "static ARR: [U8; 4] = [0; 4];\n"
            "fn main() -> Int { store_unchecked(&mut ARR, 300); "
            "return 0; }\n";
        const auto verified =
            verify_program(source, "unconstrained store through &mut param");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for an unconstrained store "
                "through a &mut ref-array parameter");
        }
        const auto& diags =
            std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(
                diags, "narrowing store out of range for 'buf' (U8, max 255)"))
        {
            fail("expected the ref-array param narrowing diagnostic to name "
                "'buf' exactly like a local array would");
        }
    }

    {
        // Width-based range fact inside a callee via a `&`-read-only
        // ref-array parameter: a U8 element read through `&[U8; N]`
        // carries its width's range fact (0 <= x < 256) the same way a
        // local/static U8 array's read already does — proving t[x]'s own
        // bounds obligation with no explicit contract, purely from the
        // read value's declared width.
        const std::string source = "fn probe(buf: &[U8; 4]) -> Int\n"
                                   "{\n"
                                   "  let x: U8 = buf[0];\n"
                                   "  let t: [U8; 256] = [0; 256];\n"
                                   "  return t[x] + 0;\n"
                                   "}\n"
                                   "static ARR: [U8; 4] = [0; 4];\n"
                                   "fn main() -> Int { return probe(&ARR); }\n";
        std::vector<curlee::source::Span> unproven;
        const auto verified = verify_program_accesses(
            source, "width fact through & ref-array param", unproven);
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected verification to succeed for a width fact read "
                "through a & ref-array param");
        }
        if (!unproven.empty())
        {
            fail("expected no unproven array access when indexing by a "
                "value read through a & ref-array param, got " +
                std::to_string(unproven.size()));
        }
    }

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
        const auto verified = verify_program(source, "float negation junction");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected float negation program to verify");
        }
    }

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

    {
        const auto verified = verify_program(
            "fn main() -> Int {\n  break;\n  return 0;\n}\n", "break outside loop");
        if (std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected break outside a loop to fail");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified), "break"))
        {
            fail("expected break diagnostic to mention break");
        }
    }

    {
        const auto verified = verify_program(
            "fn main() -> Int {\n  continue;\n  return 0;\n}\n", "continue outside loop");
        if (std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected continue outside a loop to fail");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified), "continue"))
        {
            fail("expected continue diagnostic to mention continue");
        }
    }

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

    // A non-finite F32 literal fails at emission once the F32 type is known.
    {
        const std::string source = "fn main() -> F32 { return 1e40; }\n";
        const auto program = parse_program_or_fail(source, "non-finite F32 literal");
        const auto typed = curlee::types::type_check(program);
        if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(typed))
        {
            fail("expected type checking to succeed for non-finite F32 literal");
        }
        const auto emitted = curlee::compiler::emit_bytecode(
            program, &std::get<curlee::types::TypeInfo>(typed));
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(emitted))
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
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for port-read refinement test");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(
                diags, "cannot prove refinement on opaque port I/O read value"))
        {
            fail("expected port-I/O refinement diagnostic");
        }
        if (!any_note_has_substr(diags, "port I/O read is opaque"))
        {
            fail("expected port-I/O opaque note");
        }
    }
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
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for MMIO-read refinement test");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "cannot prove refinement on opaque MMIO read value"))
        {
            fail("expected MMIO refinement diagnostic");
        }
        if (!any_note_has_substr(diags, "MMIO read is opaque"))
        {
            fail("expected MMIO opaque note");
        }
    }
    // A refinement mentioning a module-level static names the global kind.
    {
        const std::string source = "static g: Int = 5;\n"
                                   "fn main() -> Int {\n"
                                   "  let v: Int where v == g = 1;\n"
                                   "  return v;\n"
                                   "}\n";
        const auto verified = verify_program(source, "global refinement test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for global refinement test");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(
                diags,
                "cannot prove contract on module-level mutable state (opaque to the "
                "verifier)"))
        {
            fail("expected module-state refinement diagnostic");
        }
        if (!any_note_has_substr(diags, "module-level mutable state is opaque"))
        {
            fail("expected module-state opaque note");
        }
    }
    // Unsigned element-kind parameters are opaque: a `requires` on one is
    // rejected rather than assumed.
    {
        const std::string source = "fn f(v: U16) -> U16 [ requires v > 0; ] {\n"
                                   "  return v;\n"
                                   "}\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "opaque param requires test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for opaque param requires test");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "cannot prove contract on opaque MMIO read value"))
        {
            fail("expected opaque param requires diagnostic");
        }
    }
    // A `where` refinement on an unsigned element-kind parameter is rejected.
    {
        const std::string source = "fn f(v: U16 where v > 0) -> U16 {\n"
                                   "  return v;\n"
                                   "}\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "opaque param refinement test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for opaque param refinement test");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "cannot prove contract on opaque MMIO read value"))
        {
            fail("expected opaque param refinement diagnostic");
        }
    }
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
        const auto verified = verify_program(source, "port return ensures test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for port return ensures test");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(diags, "cannot prove ensures on opaque port I/O read result"))
        {
            fail("expected port return ensures diagnostic");
        }
        if (!any_note_has_substr(diags, "port I/O read is opaque"))
        {
            fail("expected port return opaque note");
        }
    }
    // A callee whose `ensures` mentions a module static fails both at its own
    // exit and where the clause is inherited at the call site.
    {
        const std::string source = "static g: Int = 5;\n"
                                   "fn get() -> Int [ ensures result == g; ] {\n"
                                   "  return g;\n"
                                   "}\n"
                                   "fn main() -> Int { return get(); }\n";
        const auto verified = verify_program(source, "global ensures test");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for global ensures test");
        }
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        if (!has_message_substr(
                diags,
                "cannot prove ensures on module-level mutable state (opaque to the "
                "verifier)"))
        {
            fail("expected module-state ensures diagnostic");
        }
        if (!any_note_has_substr(diags, "module-level mutable state is opaque"))
        {
            fail("expected module-state ensures note");
        }
    }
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
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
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
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for global invariant test");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "cannot prove contract on module-level mutable state (opaque to the "
                "verifier)"))
        {
            fail("expected module-state invariant diagnostic");
        }
    }

    // --- Float, literal and array edge diagnostics ---

    // A non-finite F32 literal in a verified return is rejected once the
    // function carries a contract (which forces lowering of the return).
    {
        const std::string source = "fn f() -> F32 [ ensures result > 0.0; ] {\n"
                                   "  return 1e40;\n"
                                   "}\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "non-finite F32 return");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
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
    // Non-linear Int multiplication is rejected in contracts.
    {
        const std::string source =
            "fn f(x: Int, y: Int) -> Int [ ensures result == x * y; ] {\n"
            "  return x * y;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "non-linear mult");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for non-linear multiplication");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "non-linear multiplication is not supported"))
        {
            fail("expected non-linear diagnostic for Int multiplication");
        }
    }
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
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for lowercase hex port return");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "cannot prove ensures on opaque port I/O read result"))
        {
            fail("expected opaque diagnostic for lowercase hex port return");
        }
    }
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
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for out-of-range narrowing store");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "narrowing store out of range"))
        {
            fail("expected range diagnostic for narrowing store");
        }
    }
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
    // Static invariants: a good initializer verifies, a bad one fails.
    {
        const std::string good = "static level: [Int; 4] = [0; 4]\n"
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
    {
        const std::string bad = "static level: [Int; 4] = [200; 4]\n"
                                "  invariant forall i in 0..4: 0 <= level[i] && "
                                "level[i] <= 100;\n"
                                "fn main() -> Int {\n"
                                "  return 0;\n"
                                "}\n";
        const auto verified = verify_program(bad, "static invariant bad");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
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
    // Int -> F32 conversion lowers (the magnitude obligation fires after).
    {
        const std::string source =
            "fn f(x: Int) -> F32 [ ensures result > 0.0; ] {\n"
            "  return f32(x);\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "int to f32 conversion");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for Int to F32 conversion");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "exact only for a value within the format's exact-integer limit"))
        {
            fail("expected exactness diagnostic for Int to F32 conversion");
        }
    }
    // F32 -> F64 widening lowers (the magnitude obligation fires after).
    {
        const std::string source =
            "fn f(y: F32) -> F64 [ ensures result > 0.0; ] {\n"
            "  return f64(y);\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "f32 to f64 widening");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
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
    // F64 -> F32 narrowing lowers with rounding (magnitude fires after).
    {
        const std::string source =
            "fn f(y: F64) -> F32 [ ensures result > 0.0; ] {\n"
            "  return f32(y);\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "f64 to f32 narrowing");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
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
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for symbolic out-of-bounds read");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "array index out of bounds for 'a'"))
        {
            fail("expected bounds diagnostic for symbolic out-of-bounds read");
        }
    }
    // A negative narrowing store to a U64 array names the non-negativity
    // rule (the U8 "max 255" variant is covered by the narrowing test).
    {
        const std::string source = "fn main() -> Int {\n"
                                   "  let a: [U64; 2] = [0; 2];\n"
                                   "  a[0] = 0 - 5;\n"
                                   "  return 0;\n"
                                   "}\n";
        const auto verified = verify_program(source, "negative u64 store");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for negative U64 store");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "narrowing store out of range for 'a' (U64, must be non-negative)"))
        {
            fail("expected non-negativity diagnostic for negative U64 store");
        }
    }
    // A struct parameter with an untracked (String) field verifies: the
    // field is skipped when binding per-field symbols.
    {
        const std::string source = "struct S { x: String; }\n"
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
    // A ghost function with an unsupported parameter type is rejected. (The
    // CLI filters "verification does not support type '...'" diagnostics as
    // non-fatal, so this is asserted via verify_program, not the CLI.)
    {
        const std::string source = "ghost fn g(x: String) -> Int { return 0; }\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "ghost string param");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for ghost String param");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "verification does not support type 'String'"))
        {
            fail("expected unsupported-type diagnostic for ghost String param");
        }
    }
    // Calling that ghost function fails the same way: the rejection fires
    // at registration, so the call site never matters.
    {
        const std::string source = "ghost fn g(x: String) -> Int { return 0; }\n"
                                   "fn main() -> Int { return g(\"hi\"); }\n";
        const auto verified = verify_program(source, "ghost string param call");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected verification to fail for ghost String param call");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "verification does not support type 'String'"))
        {
            fail("expected unsupported-type diagnostic for ghost String param call");
        }
    }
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
        const auto verified = verify_program(source, "ghost bool param snapshot");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected ghost Bool param call to verify");
        }
    }
    // A struct literal passed as a call argument binds per-field call-arg
    // symbols for the callee.
    {
        const std::string source = "struct Pt { x: Int; }\n"
                                   "fn f(p: Pt) -> Int { return p.x; }\n"
                                   "fn main() -> Int { return f(Pt{ x: 3 }); }\n";
        const auto verified = verify_program(source, "struct literal call arg");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected struct literal call argument to verify");
        }
    }
    // A member access passed to a float-signature callee walks the member
    // for obligations without treating it as a struct-array read. (A
    // mixed String/Int callee would also walk, but the String parameter
    // itself is an unsupported-type diagnostic, so the float callee keeps
    // this shape verifiable.)
    {
        const std::string source = "struct Pt { x: Int; }\n"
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
    // A symbolic index that is unbounded at the call site fails the
    // bounds obligation discharged while walking the call argument. (A
    // float-signature callee walks its arguments without introducing an
    // unsupported-type diagnostic of its own.)
    {
        const std::string source = "fn h(n: Int, y: F32) -> Int { return n; }\n"
                                   "fn main(i: Int) -> Int {\n"
                                   "  let a: [Int; 2] = [1, 2];\n"
                                   "  let f: F32 = 1.0;\n"
                                   "  return h(a[i], f);\n"
                                   "}\n";
        const auto verified = verify_program(source, "walked symbolic oob");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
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
    // A mixed scalar plus `&mut`-array call verifies: the scalar parameter
    // exercises the forget-mut-facts scan's skip for non-array parameters.
    {
        const std::string source = "fn f(x: Int, a: &mut [Int; 2]) -> Int { return x; }\n"
                                   "fn main() -> Int {\n"
                                   "  let m: [Int; 2] = [1, 2];\n"
                                   "  return f(1, &mut m);\n"
                                   "}\n";
        const auto verified = verify_program(source, "mixed scalar mut-array call");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected mixed scalar mut-array call to verify");
        }
    }
    // A valid static array invariant verifies against its literal
    // initializer.
    {
        const std::string source = "static a: [Int; 2] = [0; 2] invariant a[0] >= 0;\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "valid static invariant");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected valid static invariant to verify");
        }
    }
    // A violated static array invariant fails against its initializer.
    {
        const std::string source = "static a: [Int; 2] = [0; 2] invariant a[0] > 5;\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "violated static invariant");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected violated static invariant to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "does not hold for its initial value"))
        {
            fail("expected initial-value diagnostic for violated static invariant");
        }
    }
    // A list initializer that reads module state is not modelable, so the
    // static invariant cannot be checked against it.
    {
        const std::string source = "static b: Int = 3;\n"
                                   "static a: [Int; 2] = [b, 0] invariant a[0] >= 0;\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "static list init reads global");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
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
    // A repeat initializer that reads module state is likewise unmodelable.
    {
        const std::string source = "static b: Int = 3;\n"
                                   "static a: [Int; 2] = [b; 2] invariant a[0] >= 0;\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "static repeat init reads global");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected unmodelable static repeat init to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "cannot check the invariant of 'a' against this initializer"))
        {
            fail("expected initializer diagnostic for static repeat init");
        }
    }
    // An invariant on a struct-element static is rejected: only arrays of
    // Int or unsigned elements are supported.
    {
        const std::string source = "struct Pt { x: Int; }\n"
                                   "static a: [Pt; 2] = [Pt{ x: 1 }; 2] "
                                   "invariant a[0].x >= 0;\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "struct static invariant");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected struct static invariant to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "an invariant is supported on arrays of Int or unsigned elements only"))
        {
            fail("expected element-kind diagnostic for struct static invariant");
        }
    }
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
        const auto verified = verify_program(source, "port read guarded unsigned call");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected port read guarded call to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "cannot prove contract on opaque MMIO read value"))
        {
            fail("expected opaque-contract diagnostic for port read guarded call");
        }
    }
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
        const auto verified = verify_program(source, "port read guarded call site");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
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
        const auto verified = verify_program(source, "port read guarded int call");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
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
    // A module-array read passed to a requires-guarded unsigned parameter
    // is the same callee-side hard error: module contents are opaque to
    // the solver, so the contract on the unsigned parameter cannot be
    // proved.
    {
        const std::string source = "static g: [U8; 2] = [0; 2];\n"
                                   "fn consume(x: U8) -> Int [ requires x <= 10; ] "
                                   "{ return 0; }\n"
                                   "fn main() -> Int { return consume(g[0]); }\n";
        const auto verified = verify_program(source, "global array read guarded call");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected global array read guarded call to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "cannot prove contract on opaque MMIO read value"))
        {
            fail("expected opaque-contract diagnostic for global array read call");
        }
    }
    // A list initializer with a non-literal element verifies: elements
    // that do not lower to literal Ints simply get no per-slot fact.
    {
        const std::string source = "fn main(x: Int) -> Int {\n"
                                   "  let a: [Int; 3] = [x, 0, 1];\n"
                                   "  return a[1];\n"
                                   "}\n";
        const auto verified = verify_program(source, "non-literal list element");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected non-literal list element to verify");
        }
    }
    // A repeat initializer longer than the per-slot bound verifies
    // without per-slot facts.
    {
        const std::string source = "fn main() -> Int {\n"
                                   "  let a: [Int; 65] = [0; 65];\n"
                                   "  return a[3];\n"
                                   "}\n";
        const auto verified = verify_program(source, "long repeat initializer");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected long repeat initializer to verify");
        }
    }
    // A ghost snapshot of a String expression is rejected: strings have
    // no solver carrier. (The message prefix differs from the filtered
    // "does not support type '...'" family, so this is CLI-faithful.)
    {
        const std::string source = "fn main() -> Int {\n"
                                   "  ghost let s = \"hi\";\n"
                                   "  return 0;\n"
                                   "}\n";
        const auto verified = verify_program(source, "ghost let string");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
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
    // A ghost snapshot of a struct literal is rejected: only scalar
    // snapshots are modelable.
    {
        const std::string source = "struct Pt { x: Int; }\n"
                                   "fn main() -> Int {\n"
                                   "  ghost let g = Pt{ x: 1 };\n"
                                   "  return 0;\n"
                                   "}\n";
        const auto verified = verify_program(source, "ghost let struct");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected ghost struct snapshot to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "unsupported expression in verification"))
        {
            fail("expected unsupported-expression diagnostic for ghost struct let");
        }
    }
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
        const auto verified = verify_program(source, "contract ghost let bool");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected contract Bool snapshot to verify");
        }
    }
    // A contract float literal that underflows to zero is rejected.
    {
        const std::string source = "fn f(x: F32) -> F32 [ requires x > 1e-999; ] "
                                   "{ return x; }\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "underflowing float literal");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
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
    // A contract float literal in the subnormal range is rejected: the
    // error model does not cover subnormals.
    {
        const std::string source = "fn f(x: F64) -> F64 [ requires x > 1e-310; ] "
                                   "{ return x; }\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "subnormal float literal");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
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
    // A contract float literal outside the representable range is
    // rejected.
    {
        const std::string source =
            "fn f(x: F64) -> F64 [ requires x < 99999999999999999999999e999999999; ] "
            "{ return x; }\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "unrepresentable float literal");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected unrepresentable float literal to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "outside the representable range of F64"))
        {
            fail("expected range diagnostic for float literal");
        }
    }
    // Arithmetic mixing a float with an Int is rejected in a predicate.
    {
        const std::string source = "fn f(x: F32) -> F32 [ requires x + 1 > 0.0; ] "
                                   "{ return x; }\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "float-int arithmetic mix");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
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
    // Comparing a float with an Int is rejected in a predicate.
    {
        const std::string source = "fn f(x: F32) -> F32 [ requires x > 1; ] "
                                   "{ return x; }\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "float-int comparison mix");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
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
    // The float remainder operator is rejected in a predicate.
    {
        const std::string source = "fn f(x: F32) -> F32 [ requires x % 2.0 > 0.0; ] "
                                   "{ return x; }\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "float remainder");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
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
    // Bitwise operators reject float operands in a predicate.
    {
        const std::string source = "fn f(x: F32) -> F32 [ requires (x << 1) > 0.0; ] "
                                   "{ return x; }\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "float shift");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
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
    // A struct member access through a parenthesized base is rejected:
    // predicates require a plain name base.
    {
        const std::string source = "struct Pt { x: Int; }\n"
                                   "fn f(p: Pt) -> Int [ requires (p).x > 0; ] "
                                   "{ return p.x; }\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "grouped member contract");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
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
    // A member contract on a non-struct value is rejected.
    {
        const std::string source = "fn f(a: Int) -> Int [ requires a.x > 0; ] "
                                   "{ return a; }\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "non-struct member contract");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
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
    // An unknown struct field in a contract is rejected.
    {
        const std::string source = "struct Pt { x: Int; }\n"
                                   "fn f(p: Pt) -> Int [ requires p.zzz > 0; ] "
                                   "{ return p.x; }\n"
                                   "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "unknown field contract");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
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
    // A parenthesized expression in a fuel function costs its inner
    // expression.
    {
        const std::string source = "fn main(x: Int) -> Int [ fuel 50; ] {\n"
                                   "  let y: Int = (x + 1);\n"
                                   "  return y;\n"
                                   "}\n";
        const auto verified = verify_program(source, "grouped expression fuel");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected grouped expression fuel program to verify");
        }
    }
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
    // A decreases variant that mentions a ghost call (with canceling
    // terms, so entry and preservation still prove) exercises the cost
    // scan's call-argument walk without tripping it: the shadowed body
    // name is never mentioned.
    {
        const std::string source =
            "ghost fn gid(x: Int) -> Int { return x; }\n"
            "fn main(n: Int) -> Int [ requires n >= 0; requires n <= 5; fuel 500; ] {\n"
            "  let i: Int = 0;\n"
            "  while (i < n)\n"
            "    [ decreases (n - i) + gid(n) - gid(n); ]\n"
            "  {\n"
            "    let q: Int = 1;\n"
            "    i = i + 1;\n"
            "  }\n"
            "  return i;\n"
            "}\n";
        const auto verified = verify_program(source, "ghost call decreases no shadow");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected unmentioned-shadow decreases to verify");
        }
    }
    // A decreases variant mentioning a parameter shadowed by a body let
    // is rejected before any bound is accepted.
    {
        const std::string source =
            "fn main(n: Int, q: Int) -> Int [ requires n >= 0; requires q > 0; fuel 500; ] {\n"
            "  let i: Int = 0;\n"
            "  while (i < n)\n"
            "    [ decreases n - i + q; ]\n"
            "  {\n"
            "    let q: Int = 1;\n"
            "    i = i + 1;\n"
            "  }\n"
            "  return i;\n"
            "}\n";
        const auto verified = verify_program(source, "shadowed decreases variant");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected shadowed decreases variant to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "references a name shadowed in the loop body"))
        {
            fail("expected shadowing diagnostic for decreases variant");
        }
    }
    // The same shadowing rejection fires when the shadowed name reaches
    // the variant through a ghost call argument: the call terms cancel,
    // so the entry and preservation proofs pass and the cost scan runs.
    {
        const std::string source =
            "ghost fn gid(x: Int) -> Int { return x; }\n"
            "fn main(n: Int, q: Int) -> Int [ requires n >= 0; fuel 500; ] {\n"
            "  let i: Int = 0;\n"
            "  while (i < n)\n"
            "    [ decreases (n - i) + gid(q) - gid(q); ]\n"
            "  {\n"
            "    let q: Int = 1;\n"
            "    i = i + 1;\n"
            "  }\n"
            "  return i;\n"
            "}\n";
        const auto verified = verify_program(source, "shadowed decreases call argument");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected shadowed call-argument variant to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "references a name shadowed in the loop body"))
        {
            fail("expected shadowing diagnostic for call-argument variant");
        }
    }

    // A symbolic index into a struct array fails the bounds obligation
    // discharged while resolving the field access.
    {
        const std::string source = "struct Pt { x: Int; }\n"
                                   "fn main(i: Int) -> Int {\n"
                                   "  let pts: [Pt; 2] = [Pt{ x: 1 }; 2];\n"
                                   "  return pts[i].x;\n"
                                   "}\n";
        const auto verified = verify_program(source, "struct array symbolic read");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected struct array symbolic read to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "array index out of bounds for 'pts'"))
        {
            fail("expected bounds diagnostic for struct array symbolic read");
        }
    }
    // A symbolic store index with no bounding facts fails the store's
    // bounds obligation.
    {
        const std::string source = "fn main(i: Int) -> Int {\n"
                                   "  let a: [Int; 2] = [1, 2];\n"
                                   "  a[i] = 5;\n"
                                   "  return 0;\n"
                                   "}\n";
        const auto verified = verify_program(source, "symbolic store index");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected symbolic store index to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "array index out of bounds for 'a'"))
        {
            fail("expected bounds diagnostic for symbolic store index");
        }
    }
    // A symbolic index into a struct array fails the write path's bounds
    // obligation as well.
    {
        const std::string source = "struct Pt { x: Int; }\n"
                                   "fn main(i: Int) -> Int {\n"
                                   "  let pts: [Pt; 2] = [Pt{ x: 1 }; 2];\n"
                                   "  pts[i].x = 5;\n"
                                   "  return 0;\n"
                                   "}\n";
        const auto verified = verify_program(source, "struct array symbolic write");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected struct array symbolic write to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "array index out of bounds for 'pts'"))
        {
            fail("expected bounds diagnostic for struct array symbolic write");
        }
    }
    // A struct literal field that reads out of bounds fails while the
    // literal's fields are lowered.
    {
        const std::string source = "struct Pt { x: Int; }\n"
                                   "fn main(i: Int) -> Int {\n"
                                   "  let a: [Int; 2] = [1, 2];\n"
                                   "  let p: Pt = Pt{ x: a[i] };\n"
                                   "  return 0;\n"
                                   "}\n";
        const auto verified = verify_program(source, "struct literal oob field");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected struct literal oob field to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "array index out of bounds for 'a'"))
        {
            fail("expected bounds diagnostic for struct literal oob field");
        }
    }
    // A struct-array member read in a walked call argument fails the
    // walk's bounds obligation.
    {
        const std::string source = "struct Pt { x: Int; }\n"
                                   "fn h(n: Int, y: F32) -> Int { return n; }\n"
                                   "fn main(i: Int) -> Int {\n"
                                   "  let pts: [Pt; 2] = [Pt{ x: 1 }; 2];\n"
                                   "  let f: F32 = 1.0;\n"
                                   "  return h(pts[i].x, f);\n"
                                   "}\n";
        const auto verified = verify_program(source, "walked struct member oob");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected walked struct member oob to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "array index out of bounds for 'pts'"))
        {
            fail("expected bounds diagnostic for walked struct member oob");
        }
    }
    // A ghost snapshot of a float literal is rejected: floats have no
    // solver carrier.
    {
        const std::string source = "fn main() -> Int {\n"
                                   "  ghost let g = 1.5;\n"
                                   "  return 0;\n"
                                   "}\n";
        const auto verified = verify_program(source, "ghost let float");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected ghost float snapshot to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "ghost snapshots of floating-point values are not supported"))
        {
            fail("expected float diagnostic for ghost float let");
        }
    }
    // Float subtraction discharges the magnitude obligation path.
    {
        const std::string source =
            "fn f(x: F32, y: F32) -> F32 [ ensures result > 0.0; ] { return x - y; }\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "float subtraction");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected float subtraction to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "floating-point magnitude obligation not discharged"))
        {
            fail("expected magnitude diagnostic for float subtraction");
        }
    }
    // Float multiplication of two symbolic terms is rejected.
    {
        const std::string source =
            "fn f(x: F32, y: F32) -> F32 [ ensures result > 0.0; ] { return x * y; }\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "float multiplication");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected float multiplication to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "non-linear multiplication of two floating-point terms is not supported"))
        {
            fail("expected non-linear diagnostic for float multiplication");
        }
    }
    // Float division by a symbolic divisor is rejected.
    {
        const std::string source =
            "fn f(x: F32, y: F32) -> F32 [ ensures result > 0.0; ] { return x / y; }\n"
            "fn main() -> Int { return 0; }\n";
        const auto verified = verify_program(source, "float division");
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(verified))
        {
            fail("expected float division to fail verification");
        }
        if (!has_message_substr(
                std::get<std::vector<curlee::diag::Diagnostic>>(verified),
                "division by a non-constant floating-point divisor is not supported"))
        {
            fail("expected divisor diagnostic for float division");
        }
    }
    // Bitwise xor and logical shift on variables verify.
    {
        const std::string source = "fn main(x: Int, y: Int) -> Int {\n"
                                   "  let a: Int = x ^ y;\n"
                                   "  let b: Int = x >> 1;\n"
                                   "  return a + b;\n"
                                   "}\n";
        const auto verified = verify_program(source, "bitwise xor and shift");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected bitwise xor and shift to verify");
        }
    }

    std::cout << "OK\n";
    return 0;
}
