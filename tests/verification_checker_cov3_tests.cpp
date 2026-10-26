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
#include <variant>
#include <vector>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static curlee::parser::Program parse_program_or_fail(
    std::string_view source, const std::string& what)
{
    const auto lexed = curlee::lexer::lex(source);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        fail("expected lexing to succeed for " + what);
    }
    const auto& tokens =
        std::get<std::vector<curlee::lexer::Token>>(lexed);
    auto parsed = curlee::parser::parse(tokens);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            parsed))
    {
        fail("expected parsing to succeed for " + what);
    }
    return std::get<curlee::parser::Program>(std::move(parsed));
}

static std::variant<curlee::verification::Verified,
                    std::vector<curlee::diag::Diagnostic>>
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

static bool has_message_substr(
    const std::vector<curlee::diag::Diagnostic>& diags,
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

static bool any_note_has_prefix(
    const std::vector<curlee::diag::Diagnostic>& diags,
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

static void check_cov3_12()
{
// A non-unfoldable ghost call is uninterpreted and unprovable.
{
    const std::string source =
        "fn id(x: Int) -> Int { return x; }\n"
        "ghost fn g(x: Int) -> Int { return id(x) + 1; }\n"
        "fn f(i: Int) -> Int [\n"
        "  requires g(i) > 0;\n"
        "] {\n"
        "  return i;\n"
        "}\n"
        "fn main() -> Int { return f(5); }\n";
    const auto verified = verify_program(source, "ghost application");
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            verified))
    {
        fail("expected uninterpreted ghost call to fail verification");
    }
    if (!has_message_substr(
            std::get<std::vector<curlee::diag::Diagnostic>>(verified),
            "requires clause not satisfied"))
    {
        fail("expected unsatisfied diagnostic for ghost application");
    }
}
// A non-total ghost body (symbolic multiplication) stays uninterpreted,
// so the call site cannot prove the clause.
{
    const std::string source =
        "ghost fn g(x: Int) -> Int { return x * x; }\n"
        "fn f(i: Int) -> Int [\n"
        "  requires g(i) > 0;\n"
        "] {\n"
        "  return i;\n"
        "}\n"
        "fn main() -> Int { return f(0); }\n";
    const auto verified = verify_program(source, "ghost nonlinear");
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            verified))
    {
        fail("expected nonlinear ghost body to fail verification");
    }
    if (!has_message_substr(
            std::get<std::vector<curlee::diag::Diagnostic>>(verified),
            "requires clause not satisfied"))
    {
        fail("expected unsatisfied diagnostic for nonlinear ghost");
    }
}
}

static void check_cov3_14()
{
// A member read on a call result in an ensures-return is rejected:
// expression lowering needs a plain name base.
{
    const std::string source = "struct Pt { x: Int; }\n"
                               "fn get_p() -> Pt { return Pt{ x: 1 }; }\n"
                               "fn f() -> Int [\n"
                               "  ensures result == 1;\n"
                               "] { return get_p().x; }\n"
                               "fn main() -> Int { return 0; }\n";
    const auto verified = verify_program(source, "call member return");
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            verified))
    {
        fail("expected call-result member return to fail");
    }
    if (!has_message_substr(
            std::get<std::vector<curlee::diag::Diagnostic>>(verified),
            "struct field access requires a plain name base"))
    {
        fail("expected plain-base diagnostic for call member");
    }
}
// A member read through a grouped base in an ensures-return is
// rejected for the same reason: predicates need a plain name base.
{
    const std::string source = "struct Pt { x: Int; }\n"
                               "fn f(p: Pt) -> Int [\n"
                               "  ensures result == 1;\n"
                               "] { return (p).x; }\n"
                               "fn main() -> Int { return 0; }\n";
    const auto verified = verify_program(source, "group member return");
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            verified))
    {
        fail("expected grouped member return to fail");
    }
    if (!has_message_substr(
            std::get<std::vector<curlee::diag::Diagnostic>>(verified),
            "struct field access requires a plain name base"))
    {
        fail("expected plain-base diagnostic for grouped member");
    }
}
}

static void check_cov3_16()
{
// A member read on a plain name base in an ensures-return lowers
// fine: the clause itself is unprovable here (the field is
// unconstrained), so the failure names the ensures clause.
{
    const std::string source = "struct Pt { x: Int; }\n"
                               "fn f(p: Pt) -> Int [\n"
                               "  ensures result == 1;\n"
                               "] { return p.x; }\n"
                               "fn main() -> Int { return 0; }\n";
    const auto verified = verify_program(source, "plain member return");
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            verified))
    {
        fail("expected plain member return to fail");
    }
    if (!has_message_substr(
            std::get<std::vector<curlee::diag::Diagnostic>>(verified),
            "ensures clause not satisfied"))
    {
        fail("expected ensures diagnostic for plain member");
    }
}
// A float comparison as a branch condition verifies: the condition
// lowers through the section 4.3 step-6 branch facts.
{
    const std::string source = "fn f(x: F32, y: F32) -> F32 {\n"
                               "  if (x > y) {\n"
                               "    return x;\n"
                               "  }\n"
                               "  return y;\n"
                               "}\n"
                               "fn main() -> Int { return 0; }\n";
    const auto verified = verify_program(source, "float condition");
    if (!std::holds_alternative<curlee::verification::Verified>(verified))
    {
        fail("expected float branch condition to verify");
    }
}
}

static void check_cov3_18()
{
// A contract-less loop that reassigns a Bool, skips an
// iteration, and shadows a name verifies: the single-pass
// fallback rebinds each carried name, including Bool.
{
    const std::string source = "fn main() -> Int {\n"
                               "  let c: Bool = true;\n"
                               "  let x: Int = 0;\n"
                               "  while (c) {\n"
                               "    x = x + 1;\n"
                               "    if (x > 100) {\n"
                               "      continue;\n"
                               "    }\n"
                               "    c = x < 10;\n"
                               "    let x: Int = 5;\n"
                               "  }\n"
                               "  return x;\n"
                               "}\n";
    const auto verified = verify_program(source, "plain loop");
    if (!std::holds_alternative<curlee::verification::Verified>(
            verified))
    {
        fail("expected plain loop to verify");
    }
}
// A contract loop that also flips a Bool flag verifies:
// the post-body snapshot carries Bool bindings too.
{
    const std::string source = "fn f(n: Int) -> Int [\n"
                               "  requires n >= 0;\n"
                               "] {\n"
                               "  let i: Int = 0;\n"
                               "  let done: Bool = false;\n"
                               "  while (i < n)\n"
                               "    [ invariant 0 <= i && i <= n;\n"
                               "      decreases n - i; ]\n"
                               "  {\n"
                               "    i = i + 1;\n"
                               "    done = i >= n;\n"
                               "  }\n"
                               "  return i;\n"
                               "}\n"
                               "fn main() -> Int {\n"
                               "  return f(3);\n"
                               "}\n";
    const auto verified = verify_program(source, "bool loop");
    if (!std::holds_alternative<curlee::verification::Verified>(
            verified))
    {
        fail("expected bool loop to verify");
    }
}
}

static void check_cov3_20()
{
// An if/else whose arms both return verifies: code after
// the join is unreachable and the checker stops there.
{
    const std::string source = "fn f(c: Bool) -> Int {\n"
                               "  if (c) {\n"
                               "    return 1;\n"
                               "  } else {\n"
                               "    return 2;\n"
                               "  }\n"
                               "}\n"
                               "fn main() -> Int {\n"
                               "  return f(true);\n"
                               "}\n";
    const auto verified = verify_program(source, "both return");
    if (!std::holds_alternative<curlee::verification::Verified>(
            verified))
    {
        fail("expected both-return if to verify");
    }
}

{
    // A constant out-of-bounds read in a contract reports the
    // index model: the Sat const-index arm attaches the
    // counterexample model note.
    const std::string source = "fn f(a: &[Int; 4]) -> Int [\n"
                               "  requires a[9] > 0;\n"
                               "] {\n"
                               "  return 0;\n"
                               "}\n"
                               "fn main() -> Int {\n"
                               "  return 0;\n"
                               "}\n";

    const auto verified =
        verify_program(source, "const contract OOB model test");
    if (!std::holds_alternative<
            std::vector<curlee::diag::Diagnostic>>(verified))
    {
        fail("expected verification to fail for const OOB read");
    }
    const auto& diags =
        std::get<std::vector<curlee::diag::Diagnostic>>(verified);
    if (!has_message_substr(
            diags, "array index out of bounds for 'a' in a "
                   "contract (array length 4)"))
    {
        fail("expected contract OOB diagnostic");
    }
    if (!any_note_has_prefix(diags, "model:"))
    {
        fail("expected model note for const OOB read");
    }
}
}

int main()
{
    check_cov3_12();
    check_cov3_14();
    check_cov3_16();
    check_cov3_18();
    check_cov3_20();
    std::cout << "verification_checker_cov3_tests: all passed\n";
    return 0;
}
