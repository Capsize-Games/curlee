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

static void check_cov5_33()
{

{
    // An Int `>=` in a branch condition verifies and covers the
    // GreaterEqual comparison lowering arm.
    const std::string source = "fn m(a: Int, b: Int) -> Int\n"
                               "  [ requires a >= 0 && a <= 100;\n"
                               "    requires b >= 0 && b <= 100;\n"
                               "    ensures result >= 0 && result <= "
                               "100; ]\n"
                               "{\n"
                               "  if (a >= b) {\n"
                               "    return a;\n"
                               "  }\n"
                               "  return b;\n"
                               "}\n"
                               "fn main() -> Int { return 0; }\n";
    const auto verified = verify_program(source, "int ge branch");
    if (!std::holds_alternative<curlee::verification::Verified>(
            verified))
    {
        fail("expected int >= branch program to verify");
    }
}

{
    // A float `==` in a branch condition verifies and covers the
    // float equality facts arm (mirrors the float `<` case above).
    const std::string source = "fn f(x: F32, y: F32) -> Int {\n"
                               "  if (x == y) {\n"
                               "    return 1;\n"
                               "  }\n"
                               "  return 0;\n"
                               "}\n"
                               "fn main() -> Int { return 0; }\n";
    const auto verified = verify_program(source, "float equality branch");
    if (!std::holds_alternative<curlee::verification::Verified>(
            verified))
    {
        fail("expected float == branch program to verify");
    }
}

{
    // Reassignment from a call result covers the scalar-assign
    // call-result path (the let-initializer path is covered elsewhere).
    const std::string source = "fn helper() -> Int {\n"
                               "  return 1;\n"
                               "}\n"
                               "fn main() -> Int {\n"
                               "  let x: Int = 0;\n"
                               "  x = helper();\n"
                               "  return x;\n"
                               "}\n";
    const auto verified = verify_program(source, "reassign from call test");
    if (!std::holds_alternative<curlee::verification::Verified>(
            verified))
    {
        fail("expected reassign-from-call program to verify");
    }
}
}

int main()
{
    check_cov5_33();
    std::cout << "verification_checker_cov5_tests: all passed\n";
    return 0;
}
