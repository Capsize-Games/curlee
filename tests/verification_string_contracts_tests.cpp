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

using Diags = std::vector<curlee::diag::Diagnostic>;
using VerifyResult =
    std::variant<curlee::verification::Verified, Diags>;

static VerifyResult verify_program(std::string_view source,
                                   const std::string& what)
{
    const auto lexed = curlee::lexer::lex(source);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        fail("expected lexing to succeed for " + what);
    }
    const auto& tokens =
        std::get<std::vector<curlee::lexer::Token>>(lexed);
    auto parsed = curlee::parser::parse(tokens);
    if (std::holds_alternative<Diags>(parsed))
    {
        fail("expected parsing to succeed for " + what);
    }
    auto program = std::get<curlee::parser::Program>(std::move(parsed));
    const auto typed = curlee::types::type_check(program);
    if (std::holds_alternative<Diags>(typed))
    {
        const auto& diags = std::get<Diags>(typed);
        fail("expected type checking to succeed for " + what + ": " +
             (diags.empty() ? std::string("<none>")
                            : diags.front().message));
    }
    const auto& type_info = std::get<curlee::types::TypeInfo>(typed);
    return curlee::verification::verify(program, type_info);
}

static void expect_verified(std::string_view source,
                            const std::string& what)
{
    const auto result = verify_program(source, what);
    if (!std::holds_alternative<curlee::verification::Verified>(result))
    {
        const auto& diags = std::get<Diags>(result);
        fail("expected verification to succeed for " + what + ": " +
             (diags.empty() ? std::string("<none>")
                            : diags.front().message));
    }
}

static void expect_rejected(std::string_view source,
                            const std::string& what,
                            std::string_view needle)
{
    const auto result = verify_program(source, what);
    if (std::holds_alternative<curlee::verification::Verified>(result))
    {
        fail("expected verification to fail for " + what);
    }
    const auto& diags = std::get<Diags>(result);
    for (const auto& d : diags)
    {
        if (d.message.find(needle) != std::string::npos)
        {
            return;
        }
    }
    fail("expected diagnostic containing '" +
         std::string(needle) + "' for " + what + ", got: " +
         (diags.empty() ? std::string("<none>")
                        : diags.front().message));
}

static void test_happy_identity()
{
    expect_verified("fn id(s: String) -> String\n"
                    "  [ ensures result == s; ]\n"
                    "{ return s; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "string identity ensures");
    expect_verified("fn hi(s: String) -> String\n"
                    "  [ requires s == \"hi\"; "
                    "ensures len(result) == 2; ]\n"
                    "{ return s; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "string literal equality proves length");
    expect_verified("fn three(s: String) -> String\n"
                    "  [ requires len(s) == 3; "
                    "ensures len(result) == 3; ]\n"
                    "{ return s; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "string length requires/ensures");
    expect_verified("fn ne(s: String) -> String\n"
                    "  [ requires s != \"\"; ensures result != \"\"; ]\n"
                    "{ return s; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "string inequality ensures");
}

static void test_happy_literal_and_call()
{
    expect_verified("fn greet() -> String\n"
                    "  [ ensures result == \"hey\" && "
                    "len(result) == 3; ]\n"
                    "{ return \"hey\"; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "string literal return ensures");
    expect_verified(
        "fn need(s: String) -> String\n"
        "  [ requires s == \"hi\"; ensures result == s; ]\n"
        "{ return s; }\n"
        "fn main() -> Int { let x: String = need(\"hi\"); "
        "return 0; }\n",
        "call site string requires satisfied");
    expect_verified("fn cat(s: String) -> String "
                    "{ return s + \"x\"; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "clause-free string concatenation body");
}

static void test_sad()
{
    expect_rejected("fn f(s: String) -> String\n"
                    "  [ ensures len(result) == 3; ]\n"
                    "{ return s; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "unproven string length ensures",
                    "ensures clause not satisfied");
    expect_rejected("fn f(s: String) -> String\n"
                    "  [ requires s == \"a\"; "
                    "ensures result == \"b\"; ]\n"
                    "{ return s; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "contradictory string ensures",
                    "ensures clause not satisfied");
    expect_rejected(
        "fn need(s: String) -> String\n"
        "  [ requires s == \"hi\"; ensures result == s; ]\n"
        "{ return s; }\n"
        "fn main() -> Int { let x: String = need(\"bye\"); "
        "return 0; }\n",
        "call site string requires violated",
        "requires clause not satisfied");
}

static void test_bad()
{
    expect_rejected("fn f(s: String) -> String\n"
                    "  [ requires s < \"b\"; ensures result == s; ]\n"
                    "{ return s; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "string ordering predicate", "String");
    expect_rejected("fn f(s: String) -> String\n"
                    "  [ ensures result == s + \"x\"; ]\n"
                    "{ return s; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "string concatenation predicate", "String");
    expect_rejected("fn f(s: String) -> String\n"
                    "  [ requires s == 1; ensures result == s; ]\n"
                    "{ return s; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "string/int equality predicate", "equality");
    expect_rejected("fn f(x: Int) -> Int\n"
                    "  [ requires len(x) == 1; "
                    "ensures result == x; ]\n"
                    "{ return x; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "len of Int predicate", "len expects");
}

int main()
{
    test_happy_identity();
    test_happy_literal_and_call();
    test_sad();
    test_bad();
    return 0;
}
