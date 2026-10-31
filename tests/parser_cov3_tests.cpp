// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <iostream>
#include <string>
#include <variant>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

using TokenVec = std::vector<curlee::lexer::Token>;

// Lex `src` (the tokens view into it) or fail the test naming `what`.
static TokenVec lex_ok(const std::string& src, const char* what)
{
    auto lexed = curlee::lexer::lex(src);
    if (!std::holds_alternative<TokenVec>(lexed))
    {
        fail(std::string("lex failed on ") + what);
    }
    return std::get<TokenVec>(std::move(lexed));
}

// Lex and parse `src` (the AST views into it) or fail naming `what`.
static curlee::parser::Program parse_ok(const std::string& src,
                                        const char* what)
{
    const TokenVec toks = lex_ok(src, what);
    auto parsed = curlee::parser::parse(toks);
    if (!std::holds_alternative<curlee::parser::Program>(parsed))
    {
        fail(std::string("parse failed on ") + what);
    }
    return std::move(std::get<curlee::parser::Program>(parsed));
}

// True when parsing `src` fails with a diagnostic containing `needle`.
static bool parse_fails_with(const std::string& src,
                             const std::string& needle)
{
    const TokenVec toks = lex_ok(src, "the program under test");
    const auto parsed = curlee::parser::parse(toks);
    const auto* diags =
        std::get_if<std::vector<curlee::diag::Diagnostic>>(&parsed);
    if (diags == nullptr)
    {
        return false;
    }
    for (const auto& d : *diags)
    {
        if (d.message.find(needle) != std::string::npos)
        {
            return true;
        }
    }
    return false;
}

// Array-length edge cases: a zero factor skips the overflow check, an
// unknown name and a Bool const are rejected, and a declared Int const
// folds in both the type and the repeat count.
static void check_length_edge_cases()
{
    (void)parse_ok("fn main() -> Int {\n"
                   "  let a: [U8; 5 * 0] = [0; 3];\n"
                   "  return 0;\n"
                   "}\n",
                   "zero array length factor");
    if (!parse_fails_with("fn main() -> Int {\n"
                           "  let a: [U8; NOPE] = [0; 3];\n"
                           "  return 0;\n"
                           "}\n",
                           "array length must be an integer literal"))
    {
        fail("expected an unknown length name to fail");
    }
    if (!parse_fails_with("const B: Bool = true;\n"
                           "fn main() -> Int {\n"
                           "  let a: [U8; B] = [0; 3];\n"
                           "  return 0;\n"
                           "}\n",
                           "array length must be an integer literal"))
    {
        fail("expected a Bool const length to fail");
    }
    const std::string src = "const N: Int = 3;\n"
                            "static a: [U8; N] = [0; N];\n"
                            "fn main() -> Unit {\n"
                            "}\n";
    const auto prog = parse_ok(src, "Int const as array length");
    if (curlee::parser::dump(prog).find("[U8; 3]") == std::string::npos)
    {
        fail("expected the const length to fold to 3");
    }
}

// The `modifies` frame clause: named and empty lists parse and dump,
// and bad separators, non-names, and duplicates fail precisely.
static void check_modifies_clause_p1()
{
    const std::string src = "static s: Int = 0;\n"
                            "static t: Int = 0;\n"
                            "fn f() -> Unit [ modifies s, t; "
                            "requires s >= 0; ] {\n"
                            "  s = 1;\n"
                            "}\n"
                            "fn g() -> Unit [ modifies; ] {\n"
                            "}\n"
                            "fn main() -> Unit {\n"
                            "}\n";
    const auto prog = parse_ok(src, "modifies clauses");
    if (!prog.functions[0].modifies.has_value() ||
        prog.functions[0].modifies->size() != 2)
    {
        fail("expected two modifies names");
    }
    if (!prog.functions[1].modifies.has_value() ||
        !prog.functions[1].modifies->empty())
    {
        fail("expected an empty modifies list");
    }
    const std::string dumped = curlee::parser::dump(prog);
    if (dumped.find("modifies s, t;") == std::string::npos ||
        dumped.find("modifies;") == std::string::npos)
    {
        fail("dump missing the modifies clauses");
    }
    if (!parse_fails_with("fn f() -> Unit [ modifies a b; ] {\n"
                           "}\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "expected ',' or ';' in 'modifies'"))
    {
        fail("expected a bad modifies separator to fail");
    }
    if (!parse_fails_with("fn f() -> Unit [ modifies 5; ] {\n"
                           "}\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "expected a static name in 'modifies'"))
    {
        fail("expected a non-name modifies entry to fail");
    }
}

static void check_modifies_clause_p2()
{
    if (!parse_fails_with("static s: Int = 0;\n"
                           "fn f() -> Unit [ modifies s; modifies s; ] {\n"
                           "}\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "duplicate 'modifies' clause in contract block"))
    {
        fail("expected duplicate modifies clauses to fail");
    }
    if (!parse_fails_with("fn f() -> Unit [ blah; ] {\n"
                           "}\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "expected 'requires', 'ensures', 'ghost let', "
                           "'modifies', 'fuel', or 'strict_overflow' in "
                           "contract block"))
    {
        fail("expected an unknown contract clause to fail");
    }
    if (!parse_fails_with("fn f() -> Unit [ 5; ] {\n"
                           "}\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "expected 'requires', 'ensures', 'ghost let', "
                           "'modifies', 'fuel', or 'strict_overflow' in "
                           "contract block"))
    {
        fail("expected a non-name contract clause to fail");
    }
    if (!parse_fails_with("fn f() -> Unit [ strict_overflow; "
                           "strict_overflow; ] {\n"
                           "}\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "duplicate 'strict_overflow' clause in "
                           "contract block"))
    {
        fail("expected duplicate strict_overflow clauses to fail");
    }
}

// `old(...)` and `forall` in contracts: success shapes dump back, and
// broken ranges, bodies, and argument lists fail precisely. Bare
// `old`, `forall(...)`, and a `forall` without `in` parse as ordinary
// names or calls.
static void check_pred_old_and_forall_p1()
{
    const std::string src = "static s: Int = 0;\n"
                            "fn f(n: Int) -> Int "
                            "[ ensures old(s) >= 0; "
                            "requires forall i in 0..n: i >= 0; ] {\n"
                            "  return s;\n"
                            "}\n"
                            "fn main() -> Unit {\n"
                            "}\n";
    const auto prog = parse_ok(src, "old and forall in contracts");
    const std::string dumped = curlee::parser::dump(prog);
    if (dumped.find("old(s)") == std::string::npos ||
        dumped.find("forall i in 0..n") == std::string::npos)
    {
        fail("dump missing old/forall");
    }
    if (!parse_fails_with("static s: Int = 0;\n"
                           "fn f() -> Int [ ensures old(s >= 0; ] {\n"
                           "  return s;\n"
                           "}\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "expected ')' after old(...)"))
    {
        fail("expected an unclosed old(...) to fail");
    }
    if (!parse_fails_with("static s: Int = 0;\n"
                           "fn f() -> Int [ ensures old(;) >= 0; ] {\n"
                           "  return s;\n"
                           "}\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "expected predicate"))
    {
        fail("expected an empty old(...) to fail");
    }
    if (!parse_fails_with("fn f(n: Int) -> Int "
                           "[ requires forall i in 0..n; ] {\n"
                           "  return n;\n"
                           "}\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "expected ':' after forall range"))
    {
        fail("expected a forall without ':' to fail");
    }
}

static void check_pred_old_and_forall_p2()
{
    if (!parse_fails_with("fn f(n: Int) -> Int "
                           "[ requires forall i in ..3: i >= 0; ] {\n"
                           "  return n;\n"
                           "}\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "expected predicate"))
    {
        fail("expected a forall with a bad bound to fail");
    }
    if (!parse_fails_with("fn f(n: Int) -> Int "
                           "[ requires forall i in 0..3: ; ] {\n"
                           "  return n;\n"
                           "}\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "expected predicate"))
    {
        fail("expected a forall with an empty body to fail");
    }
    if (!parse_fails_with("fn f(n: Int) -> Int [ requires forall x; ] {\n"
                           "  return n;\n"
                           "}\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "expected ';' after contract clause"))
    {
        fail("expected a forall without 'in' to fail");
    }
    if (!parse_fails_with("fn f(a: [Int; 2]) -> Int "
                           "[ requires a[;] >= 0; ] {\n"
                           "  return a[0];\n"
                           "}\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "expected predicate"))
    {
        fail("expected an empty index predicate to fail");
    }
    (void)parse_ok("fn f(n: Int) -> Int [ requires forall(n); ] {\n"
                   "  return n;\n"
                   "}\n"
                   "fn main() -> Unit {\n"
                   "}\n",
                   "forall as a predicate call");
}

static void check_pred_old_and_forall_p3()
{
    const std::string long_var_src =
        "fn f(n: Int) -> Int "
        "[ requires forall induction_variable in 0..n: "
        "induction_variable >= 0; ] {\n"
        "  return n;\n"
        "}\n"
        "fn main() -> Unit {\n"
        "}\n";
    (void)parse_ok("fn f(old: Int) -> Int [ requires old >= 0; ] {\n"
                   "  return old;\n"
                   "}\n"
                   "fn main() -> Unit {\n"
                   "}\n",
                   "old as a plain name");
    const auto long_var = parse_ok(long_var_src, "long forall variable");
    if (curlee::parser::dump(long_var).find("forall induction_variable") ==
        std::string::npos)
    {
        fail("dump missing the long forall variable");
    }
}

// Predicate arithmetic and calls: `/` and `%` fold into the factor
// chain, and multi-argument and zero-argument calls parse and dump.
static void check_pred_calls_and_division()
{
    const std::string src = "fn f(n: Int) -> Int "
                            "[ requires n / 2 == 0; "
                            "requires n % 2 == 0; "
                            "requires f(n, n); requires f(); ] {\n"
                            "  return n;\n"
                            "}\n"
                            "fn main() -> Unit {\n"
                            "}\n";
    const auto prog = parse_ok(src, "predicate division and calls");
    const std::string dumped = curlee::parser::dump(prog);
    if (dumped.find("f(n, n)") == std::string::npos ||
        dumped.find("f()") == std::string::npos)
    {
        fail("dump missing the predicate calls");
    }
}

static void check_slice_type_dump()
{
    // The tokens and AST view into the source buffer, so it must outlive
    // the dump (a temporary would dangle past the parse_ok call).
    const std::string src =
        "fn fixed(a: &[Int; 2]) -> Int { return a[0]; }\n"
        "fn dynamic(a: &[Int]) -> Int { return 0; }\n"
        "fn mutable(a: &mut [Int]) -> Int { return 0; }\n";
    auto prog = parse_ok(src, "slice parameter type dump");
    const std::string dumped = curlee::parser::dump(prog);
    if (dumped.find("&[Int; 2]") == std::string::npos ||
        dumped.find("&[Int]") == std::string::npos ||
        dumped.find("&mut [Int]") == std::string::npos)
    {
        fail("dump did not preserve fixed, read-only slice, and mutable slice spellings");
    }
}

// The `strict_overflow` marker (issue #338): parses, sets the flag, and
// dumps back; a duplicate marker fails precisely.
static void check_strict_overflow_clause_p1()
{
    const std::string src = "fn f(x: Int) -> Int [ strict_overflow; ] {\n"
                            "  return x;\n"
                            "}\n"
                            "fn g() -> Unit {\n"
                            "}\n"
                            "fn main() -> Unit {\n"
                            "}\n";
    const auto prog = parse_ok(src, "strict_overflow clauses");
    if (!prog.functions[0].strict_overflow)
    {
        fail("expected the strict_overflow flag to be set");
    }
    if (prog.functions[1].strict_overflow)
    {
        fail("expected strict_overflow to default to false");
    }
    const std::string dumped = curlee::parser::dump(prog);
    if (dumped.find("strict_overflow;") == std::string::npos)
    {
        fail("dump missing the strict_overflow clause");
    }
}

int main()
{
    check_length_edge_cases();
    check_modifies_clause_p1();
    check_modifies_clause_p2();
    check_strict_overflow_clause_p1();
    check_pred_old_and_forall_p1();
    check_pred_old_and_forall_p2();
    check_pred_old_and_forall_p3();
    check_pred_calls_and_division();
    check_slice_type_dump();
    std::cout << "parser_cov3_tests: all passed\n";
    return 0;
}
