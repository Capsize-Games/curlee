// SPDX-License-Identifier: Apache-2.0
#include <cstdlib>
#include <curlee/diag/diagnostic.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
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

static std::variant<curlee::verification::Verified, std::vector<curlee::diag::Diagnostic>>
verify_program(std::string_view source, const std::string& what)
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
    auto program = std::get<curlee::parser::Program>(std::move(parsed));
    const auto typed = curlee::types::type_check(program);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(typed))
    {
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(typed);
        fail("expected type checking to succeed for " + what + ": " +
             (diags.empty() ? std::string("<none>") : diags.front().message));
    }
    const auto& type_info = std::get<curlee::types::TypeInfo>(typed);
    return curlee::verification::verify(program, type_info);
}

static void expect_verified(std::string_view source, const std::string& what)
{
    const auto result = verify_program(source, what);
    if (!std::holds_alternative<curlee::verification::Verified>(result))
    {
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(result);
        fail("expected verification to succeed for " + what + ": " +
             (diags.empty() ? std::string("<none>") : diags.front().message));
    }
}

static void expect_rejected(std::string_view source, const std::string& what,
                            std::string_view needle)
{
    const auto result = verify_program(source, what);
    if (std::holds_alternative<curlee::verification::Verified>(result))
    {
        fail("expected verification to fail for " + what);
    }
    const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(result);
    for (const auto& d : diags)
    {
        if (d.message.find(needle) != std::string::npos)
        {
            return;
        }
    }
    fail("expected diagnostic containing '" + std::string(needle) + "' for " + what +
         ", got: " + (diags.empty() ? std::string("<none>") : diags.front().message));
}

int main()
{
    // Happy: string equality on a parameter proves the return equality.
    expect_verified("fn id(s: String) -> String\n"
                    "  [ ensures result == s; ]\n"
                    "{ return s; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "string identity ensures");

    // Happy: equality with a literal proves its length.
    expect_verified("fn hi(s: String) -> String\n"
                    "  [ requires s == \"hi\"; ensures len(result) == 2; ]\n"
                    "{ return s; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "string literal equality proves length");

    // Happy: length in requires carries through the identity return.
    expect_verified("fn three(s: String) -> String\n"
                    "  [ requires len(s) == 3; ensures len(result) == 3; ]\n"
                    "{ return s; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "string length requires/ensures");

    // Happy: inequality is modelled, not assumed away.
    expect_verified("fn ne(s: String) -> String\n"
                    "  [ requires s != \"\"; ensures result != \"\"; ]\n"
                    "{ return s; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "string inequality ensures");

    // Happy: String return literal proves equality/length ensures.
    expect_verified("fn greet() -> String\n"
                    "  [ ensures result == \"hey\" && len(result) == 3; ]\n"
                    "{ return \"hey\"; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "string literal return ensures");

    // Happy: call site discharges a string requires from a literal argument.
    expect_verified("fn need(s: String) -> String\n"
                    "  [ requires s == \"hi\"; ensures result == s; ]\n"
                    "{ return s; }\n"
                    "fn main() -> Int { let x: String = need(\"hi\"); return 0; }\n",
                    "call site string requires satisfied");

    // Happy: clause-free String bodies stay outside the verifier, as before.
    expect_verified("fn cat(s: String) -> String { return s + \"x\"; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "clause-free string concatenation body");

    // Sad: an unproven length ensures must fail, not be assumed.
    expect_rejected("fn f(s: String) -> String\n"
                    "  [ ensures len(result) == 3; ]\n"
                    "{ return s; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "unproven string length ensures", "ensures clause not satisfied");

    // Sad: a contradictory equality ensures must fail.
    expect_rejected("fn f(s: String) -> String\n"
                    "  [ requires s == \"a\"; ensures result == \"b\"; ]\n"
                    "{ return s; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "contradictory string ensures", "ensures clause not satisfied");

    // Sad: call site that violates the callee requires must fail.
    expect_rejected("fn need(s: String) -> String\n"
                    "  [ requires s == \"hi\"; ensures result == s; ]\n"
                    "{ return s; }\n"
                    "fn main() -> Int { let x: String = need(\"bye\"); return 0; }\n",
                    "call site string requires violated", "requires clause not satisfied");

    // Bad: ordering on strings is outside the slice and fails closed.
    expect_rejected("fn f(s: String) -> String\n"
                    "  [ requires s < \"b\"; ensures result == s; ]\n"
                    "{ return s; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "string ordering predicate", "String");

    // Bad: concatenation in a predicate is outside the slice and fails closed.
    expect_rejected("fn f(s: String) -> String\n"
                    "  [ ensures result == s + \"x\"; ]\n"
                    "{ return s; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "string concatenation predicate", "String");

    // Bad: comparing a String with an Int fails closed.
    expect_rejected("fn f(s: String) -> String\n"
                    "  [ requires s == 1; ensures result == s; ]\n"
                    "{ return s; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "string/int equality predicate", "equality");

    // Bad: len() on a non-string, non-array name fails closed.
    expect_rejected("fn f(x: Int) -> Int\n"
                    "  [ requires len(x) == 1; ensures result == x; ]\n"
                    "{ return x; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "len of Int predicate", "len expects");

    return 0;
}
