// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Capability confinement, issue #345 phase 1: the isolation unit is a
// source module and authority crosses a unit boundary only through an
// explicit `cap` parameter or return type. Stored capabilities (struct
// fields, enum payloads, statics) would smuggle authority through a
// value whose type does not declare it, so the type checker rejects
// them here, before the verifier. Wrapping a carrier in another
// nominal does not launder it. Malformed `cap` names never reach this
// pass; the parser rejects them at the use site.
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include <iostream>
#include <string>
#include <variant>
#include <vector>

using namespace curlee;

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static void expect_diag(const types::TypeCheckResult& res,
                        const std::string& substr)
{
    if (!std::holds_alternative<std::vector<diag::Diagnostic>>(res))
    {
        fail("expected diagnostics containing: " + substr);
    }
    const auto& diags = std::get<std::vector<diag::Diagnostic>>(res);
    for (const auto& d : diags)
    {
        if (d.message.find(substr) != std::string::npos)
        {
            return;
        }
    }
    fail("did not find diagnostic containing: " + substr);
}

static void expect_ok(const types::TypeCheckResult& res)
{
    if (std::holds_alternative<std::vector<diag::Diagnostic>>(res))
    {
        fail("expected type checking to succeed");
    }
}

static types::TypeCheckResult run_confine(const std::string& src)
{
    const auto lexed = lexer::lex(src);
    if (std::holds_alternative<diag::Diagnostic>(lexed))
    {
        fail("lex failed");
    }
    const auto parsed =
        parser::parse(std::get<std::vector<lexer::Token>>(lexed));
    if (std::holds_alternative<std::vector<diag::Diagnostic>>(parsed))
    {
        fail("parse failed");
    }
    return types::type_check(std::get<parser::Program>(parsed));
}

static void run_parse(const std::string& src, const std::string& substr)
{
    const auto lexed = lexer::lex(src);
    if (std::holds_alternative<diag::Diagnostic>(lexed))
    {
        fail("lex failed");
    }
    const auto parsed =
        parser::parse(std::get<std::vector<lexer::Token>>(lexed));
    if (!std::holds_alternative<std::vector<diag::Diagnostic>>(parsed))
    {
        fail("expected parse diagnostics containing: " + substr);
    }
    const auto& diags = std::get<std::vector<diag::Diagnostic>>(parsed);
    for (const auto& d : diags)
    {
        if (d.message.find(substr) != std::string::npos)
        {
            return;
        }
    }
    fail("did not find parse diagnostic containing: " + substr);
}

// Declared transfers stay legal: same-unit threading through an
// explicit `cap` parameter, and a declared `cap` return. Clean
// nesting stores no authority and stays legal too.
static void check_declared_transfers()
{
    expect_ok(run_confine(
        "fn use2(c: cap io.stdout) -> Unit { print(1); return; }\n"
        "fn main(p: cap io.stdout) -> Unit { use2(p); return; }\n"));
    expect_ok(run_confine(
        "fn fwd(c: cap io.stdout) -> cap io.stdout { return c; }\n"
        "fn main(p: cap io.stdout) -> Unit { print(1); return; }\n"));
    expect_ok(run_confine(
        "struct B { x: Int; }\n"
        "struct A { b: B; }\n"
        "fn main(a: A) -> Unit { return; }\n"));
    expect_ok(run_confine(
        "struct H { x: Int; }\n"
        "enum F { W(H); V; }\n"
        "fn main() -> Unit { return; }\n"));
}

static void check_struct_fields()
{
    expect_diag(
        run_confine("struct Handle { out: cap io.stdout; }\n"
                    "fn main(p: cap io.stdout) -> Unit { return; }\n"),
        "capability types cannot appear as struct fields");
    expect_diag(
        run_confine("struct Both { x: Int; out: cap io.stdout; }\n"
                    "fn main() -> Unit { return; }\n"),
        "capability types cannot appear as struct fields");
}

static void check_enum_payloads()
{
    expect_diag(
        run_confine("enum E { V(cap io.stdout); }\n"
                    "fn main() -> Unit { return; }\n"),
        "capability types cannot appear as enum variant payloads");
    expect_diag(
        run_confine("enum E { V(Nope); }\n"
                    "fn main() -> Unit { return; }\n"),
        "unknown type");
}

static void check_statics()
{
    expect_diag(
        run_confine("static log: cap io.stdout = 0;\n"
                    "fn main() -> Unit { return; }\n"),
        "capability types cannot appear as static variables");
}

static void check_wrappers()
{
    expect_diag(
        run_confine("struct Outer { h: Inner; }\n"
                    "struct Inner { out: cap io.stdout; }\n"
                    "fn main(p: cap io.stdout) -> Unit { return; }\n"),
        "capability types cannot appear as struct fields");
    expect_diag(
        run_confine("enum E { V(cap io.stdout); }\n"
                    "struct S { e: E; }\n"
                    "fn main() -> Unit { return; }\n"),
        "'E' carries a capability");
    expect_diag(
        run_confine("struct H { out: cap io.stdout; }\n"
                    "enum F { W(H); }\n"
                    "fn main() -> Unit { return; }\n"),
        "'H' carries a capability");
    expect_diag(
        run_confine("enum A { V(cap io.stdout); }\n"
                    "enum B { W(A); }\n"
                    "fn main() -> Unit { return; }\n"),
        "'A' carries a capability");
    expect_diag(
        run_confine("struct C { out: cap io.stdout; }\n"
                    "struct B { c: C; }\n"
                    "struct A { b: B; }\n"
                    "fn main() -> Unit { return; }\n"),
        "'B' carries a capability");
}

static void check_malformed_names()
{
    run_parse("fn main(p: cap) -> Unit { return; }\n",
              "expected capability name after 'cap'");
    run_parse("fn main(p: cap io.) -> Unit { return; }\n",
              "expected identifier after '.' in capability name");
    run_parse("fn main(p: cap io .stdout) -> Unit { return; }\n",
              "whitespace is not allowed in qualified capability names");
}

int main()
{
    check_declared_transfers();
    check_struct_fields();
    check_enum_payloads();
    check_statics();
    check_wrappers();
    check_malformed_names();
    std::cout << "OK\n";
}
