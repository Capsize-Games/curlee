// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage round 8 for src/parser/parser.cpp and
// src/parser/parser_dumper_stmt.cpp. Each case drives both arms of a
// genuine source-level branch left uncovered in the gcovr branch
// report through lex -> parse (and dump where noted). Shadowed and
// compiler-artifact arms are excluded in the sources with
// GCOVR_EXCL_BR_LINE markers, not exercised here.
#include "parser_test_support.h"

using parser_test_support::fail;
using parser_test_support::parse_fails_with;
using parser_test_support::parse_ok;

static void expect_diag(const std::string& src, const char* needle,
                        const char* what)
{
    if (!parse_fails_with(src, needle))
        fail(std::string("expected diagnostic '") + needle + "' for " + what);
}

// L974 struct name, L1012 struct field type, L1058 enum '{'.
static void check_decl_errors()
{
    expect_diag("struct { x: Int; }\n", "expected struct name", "struct name");
    expect_diag("struct S { x: ; }\n", "", "struct field type");
    expect_diag("enum E;\n", "expected '{' after enum name", "enum brace");
}

// L2372 fn '(', L2398 fn ')', L2408 return type.
static void check_function_errors()
{
    expect_diag("fn foo -> Int { return 1; }\n",
                "expected '(' after function name", "fn lparen");
    expect_diag("fn foo(a: Int -> Int { return a; }\n",
                "expected ')' after parameter list", "fn rparen");
    expect_diag("fn foo() -> ; { return 1; }\n", "", "fn return type");
}

// L2631 if condition, L2277 parenthesized predicate.
static void check_stmt_pred_errors()
{
    expect_diag("fn main() -> Int { if ( ) { return 1; } return 0; }\n",
                "", "if condition");
    expect_diag("fn f(x: Int) -> Int [ requires (x > ); ] { return x; }\n",
                "", "paren predicate");
}

// L673 array-length ')', L727 array-length '+' overflow.
static void check_array_length_errors()
{
    expect_diag("fn f(a: [Int; (3]) -> Int { return 0; }\n", "",
                "array length rparen");
    expect_diag("fn f(a: [Int; 18446744073709551615 + 1]) -> Int "
                "{ return 0; }\n",
                "array length constant overflow", "array length overflow");
    parse_ok("fn f(a: [Int; (3)]) -> Int { return 0; }\n",
             "array length paren happy");
    parse_ok("fn f(a: [Int; 1 + 2]) -> Int { return 0; }\n",
             "array length sum happy");
}

// L4707 struct-literal loop EOF exit, L4730 field value, L4761 '}'.
static void check_struct_literal_errors()
{
    expect_diag("struct S { x: Int; }\n"
                "fn f() -> Int { let s: S = S { x: }; return 0; }\n",
                "", "struct literal value");
    expect_diag("struct S { x: Int; }\n"
                "fn f() -> Int { let s: S = S { x: 1,",
                "", "struct literal eof");
}

// L516/L558: synchronize_top_level stopping at EOF and at each
// top-level keyword after a malformed function.
static void check_synchronize()
{
    expect_diag("fn foo(", "", "sync at eof");
    expect_diag("fn foo( import a.b;\n", "", "sync at import");
    expect_diag("fn foo( struct S { x: Int; }\n", "", "sync at struct");
    expect_diag("fn foo( enum E { A; }\n", "", "sync at enum");
    expect_diag("fn foo( fn bar() -> Int { return 1; }\n", "", "sync at fn");
}

// Happy arms paired with the shadowed null checks at L90/L187:
// match arms and struct-literal fields always carry a value.
static void check_happy_constructs()
{
    parse_ok("enum E { A; B(Int); }\n"
             "fn f(e: E) -> Int { match (e) { E::A => { return 1; } "
             "E::B(v) => { return v; } } }\n",
             "match arms");
    parse_ok("struct S { x: Int; }\n"
             "fn f() -> Int { let s: S = S { x: 1 }; return s.x; }\n",
             "struct literal");
}

// parser_dumper_stmt.cpp L246: has_contract '||' chain. Each clause
// alone must flip the predicate, plus the no-contract arm.
static void check_dumper_contract_arms()
{
    const auto dump_src = [](const std::string& src, const char* what) {
        const auto prog = parse_ok(src, what);
        return curlee::parser::dump(prog);
    };
    if (dump_src("fn a(x: Int) -> Int [ ghost let g = x; ] "
                 "{ return x; }\n",
                 "ghost only")
            .find("ghost let") == std::string::npos)
        fail("ghost-only contract not dumped");
    if (dump_src("fn b() -> Unit [ fuel 3; ] { return; }\n", "fuel only")
            .find("fuel") == std::string::npos)
        fail("fuel-only contract not dumped");
    if (dump_src("static g: Int = 0;\n"
                 "fn c() -> Unit [ modifies g; ] { return; }\n",
                 "modifies only")
            .find("modifies") == std::string::npos)
        fail("modifies-only contract not dumped");
    if (dump_src("fn d() -> Unit [ strict_overflow; ] { return; }\n",
                 "strict only")
            .find("strict_overflow") == std::string::npos)
        fail("strict-only contract not dumped");
    if (dump_src("fn e() -> Unit [ ensures true; ] { return; }\n",
                 "ensures only")
            .find("ensures") == std::string::npos)
        fail("ensures-only contract not dumped");
    if (dump_src("fn plain() -> Unit { return; }\n", "no contract")
            .find(" [") != std::string::npos)
        fail("contract block dumped for plain function");
}

int main()
{
    check_decl_errors();
    check_function_errors();
    check_stmt_pred_errors();
    check_array_length_errors();
    check_struct_literal_errors();
    check_synchronize();
    check_happy_constructs();
    check_dumper_contract_arms();
    return 0;
}
