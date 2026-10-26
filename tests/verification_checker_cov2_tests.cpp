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

static void check_cov2_00()
{
// Mixing F32 and F64 in one arithmetic predicate is rejected.
{
    const std::string source = "fn f(x: F32, y: F64) -> F32 [\n"
                               "  requires x + y > 0.0;\n"
                               "] {\n"
                               "  return x;\n"
                               "}\n"
                               "fn main() -> Int { return 0; }\n";
    const auto verified = verify_program(source, "float mix add");
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            verified))
    {
        fail("expected float mixing to fail verification");
    }
    if (!has_message_substr(
            std::get<std::vector<curlee::diag::Diagnostic>>(verified),
            "mixing F32 and F64 in a verification predicate"))
    {
        fail("expected mixing diagnostic for float add");
    }
}
// Mixing F32 and F64 in a comparison predicate is rejected.
{
    const std::string source = "fn f(x: F32, y: F64) -> F32 [\n"
                               "  requires x > y;\n"
                               "] {\n"
                               "  return x;\n"
                               "}\n"
                               "fn main() -> Int { return 0; }\n";
    const auto verified = verify_program(source, "float mix compare");
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            verified))
    {
        fail("expected float mixing to fail verification");
    }
    if (!has_message_substr(
            std::get<std::vector<curlee::diag::Diagnostic>>(verified),
            "mixing F32 and F64 in a verification predicate"))
    {
        fail("expected mixing diagnostic for float compare");
    }
}
}

static void check_cov2_02()
{
// Mixing F32 and F64 in an equality predicate is rejected.
{
    const std::string source = "fn f(x: F32, y: F64) -> F32 [\n"
                               "  requires x == y;\n"
                               "] {\n"
                               "  return x;\n"
                               "}\n"
                               "fn main() -> Int { return 0; }\n";
    const auto verified = verify_program(source, "float mix equality");
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            verified))
    {
        fail("expected float mixing to fail verification");
    }
    if (!has_message_substr(
            std::get<std::vector<curlee::diag::Diagnostic>>(verified),
            "mixing F32 and F64 in a verification predicate"))
    {
        fail("expected mixing diagnostic for float equality");
    }
}
// A bitwise operator on a float predicate operand is rejected.
{
    const std::string source = "fn f(x: F64) -> F64 [\n"
                               "  requires x & 1 > 0;\n"
                               "] {\n"
                               "  return x;\n"
                               "}\n"
                               "fn main() -> Int { return 0; }\n";
    const auto verified = verify_program(source, "float bitwise");
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            verified))
    {
        fail("expected float bitwise to fail verification");
    }
    if (!has_message_substr(
            std::get<std::vector<curlee::diag::Diagnostic>>(verified),
            "bitwise operators do not support floating-point operands"))
    {
        fail("expected bitwise diagnostic for float operand");
    }
}
}

static void check_cov2_04()
{
// Int bitwise operators and shifts lower in predicates.
{
    const std::string source =
        "fn f(x: Int) -> Int [\n"
        "  requires (x & 1) == (x & 1) && (x | 1) >= 1 && (x ^ x) == 0;\n"
        "  requires (x >> 2) == (x >> 2) && (x << 1) == (x * 2);\n"
        "  requires (8 >> 2) == 2 && (1 << 3) == 8;\n"
        "] {\n"
        "  return x;\n"
        "}\n"
        "fn main() -> Int { return 0; }\n";
    const auto verified = verify_program(source, "int bitwise pred");
    if (!std::holds_alternative<curlee::verification::Verified>(verified))
    {
        fail("expected int bitwise predicates to verify");
    }
}
// A bare float literal is not a Bool predicate.
{
    const std::string source = "fn f(x: F64) -> F64 [\n"
                               "  requires 1.5;\n"
                               "] {\n"
                               "  return x;\n"
                               "}\n"
                               "fn main() -> Int { return 0; }\n";
    const auto verified = verify_program(source, "float requires bool");
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            verified))
    {
        fail("expected non-Bool requires to fail verification");
    }
    if (!has_message_substr(
            std::get<std::vector<curlee::diag::Diagnostic>>(verified),
            "predicate must resolve to Bool"))
    {
        fail("expected Bool diagnostic for float requires");
    }
}
}

static void check_cov2_06()
{
// A Bool decreases clause is rejected.
{
    const std::string source = "fn main() -> Int {\n"
                               "  let i: Int = 0;\n"
                               "  while (i < 8)\n"
                               "    [ invariant i >= 0 && i <= 8;\n"
                               "      decreases (i == i); ]\n"
                               "  {\n"
                               "    i = i + 1;\n"
                               "  }\n"
                               "  return 0;\n"
                               "}\n";
    const auto verified = verify_program(source, "bool decreases");
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            verified))
    {
        fail("expected Bool decreases to fail verification");
    }
    if (!has_message_substr(
            std::get<std::vector<curlee::diag::Diagnostic>>(verified),
            "decreases clause must resolve to Int"))
    {
        fail("expected Int diagnostic for Bool decreases");
    }
}
// A call to a non-ghost function in a predicate is rejected.
{
    const std::string source =
        "fn helper(i: Int) -> Bool { return i >= 0; }\n"
        "fn f(i: Int) -> Int [\n"
        "  requires helper(i);\n"
        "] {\n"
        "  return i;\n"
        "}\n"
        "fn main() -> Int { return 0; }\n";
    const auto verified = verify_program(source, "unknown ghost");
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            verified))
    {
        fail("expected unknown ghost call to fail verification");
    }
    if (!has_message_substr(
            std::get<std::vector<curlee::diag::Diagnostic>>(verified),
            "unknown ghost function 'helper'"))
    {
        fail("expected unknown ghost diagnostic");
    }
}
}

static void check_cov2_08()
{
// A ghost call with the wrong arity is rejected.
{
    const std::string source =
        "ghost fn g(x: Int) -> Int { return x + 1; }\n"
        "fn f(i: Int) -> Int [\n"
        "  requires g(i, i) > 0;\n"
        "] {\n"
        "  return i;\n"
        "}\n"
        "fn main() -> Int { return 0; }\n";
    const auto verified = verify_program(source, "ghost arity");
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            verified))
    {
        fail("expected ghost arity mismatch to fail verification");
    }
    if (!has_message_substr(
            std::get<std::vector<curlee::diag::Diagnostic>>(verified),
            "ghost function 'g' expects 1 argument(s), got 2"))
    {
        fail("expected arity diagnostic for ghost call");
    }
}
// A ghost function returning Unit cannot be used in a predicate.
{
    const std::string source =
        "ghost fn nothing() -> Unit { return; }\n"
        "fn f() -> Int [\n"
        "  requires nothing();\n"
        "] {\n"
        "  return 0;\n"
        "}\n"
        "fn main() -> Int { return 0; }\n";
    const auto verified = verify_program(source, "unit ghost");
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            verified))
    {
        fail("expected Unit ghost call to fail verification");
    }
    if (!has_message_substr(
            std::get<std::vector<curlee::diag::Diagnostic>>(verified),
            "ghost function 'nothing' must return Int or Bool"))
    {
        fail("expected result-type diagnostic for Unit ghost");
    }
}
}

static void check_cov2_10()
{
// A ghost call with a mistyped argument is rejected.
{
    const std::string source =
        "ghost fn g(x: Int) -> Int { return x + 1; }\n"
        "fn f(i: Int) -> Int [\n"
        "  requires g(i > 0) > 0;\n"
        "] {\n"
        "  return i;\n"
        "}\n"
        "fn main() -> Int { return 0; }\n";
    const auto verified = verify_program(source, "ghost arg type");
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            verified))
    {
        fail("expected ghost arg mismatch to fail verification");
    }
    if (!has_message_substr(
            std::get<std::vector<curlee::diag::Diagnostic>>(verified),
            "ghost function argument type mismatch"))
    {
        fail("expected arg-type diagnostic for ghost call");
    }
}
// An unfoldable ghost call proves at the call site.
{
    const std::string source =
        "ghost fn g(x: Int) -> Int { return x + 1; }\n"
        "fn f(i: Int) -> Int [\n"
        "  requires g(i) == 6;\n"
        "] {\n"
        "  return i;\n"
        "}\n"
        "fn main() -> Int { return f(5); }\n";
    const auto verified = verify_program(source, "ghost unfold proves");
    if (!std::holds_alternative<curlee::verification::Verified>(verified))
    {
        fail("expected unfolded ghost call to verify");
    }
}
}

int main()
{
    check_cov2_00();
    check_cov2_02();
    check_cov2_04();
    check_cov2_06();
    check_cov2_08();
    check_cov2_10();
    std::cout << "verification_checker_cov2_tests: all passed\n";
    return 0;
}
