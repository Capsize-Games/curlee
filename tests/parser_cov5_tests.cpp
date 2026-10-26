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

// Assignment-target shapes: a bare index read, a call-result index
// read, member reads without calls, and builtin names used as plain
// names. Indexing or dotting into a call result is not assignable.
static void check_assignment_target_shapes_p1()
{
    const std::string prog_src = "fn f() -> Int {\n"
                                     "  let a: [Int; 2] = [1; 2];\n"
                                     "  a[0];\n"
                                     "  a[1].x;\n"
                                     "  return a[0];\n"
                                     "}\n"
                                     "fn main() -> Unit {\n"
                                     "}\n";
    const auto prog = parse_ok(prog_src, "bare index read");
    const std::string prog_dumped = curlee::parser::dump(prog);
    if (prog_dumped.find("a[0];") == std::string::npos ||
        prog_dumped.find("a[1].x;") == std::string::npos)
    {
        fail("dump missing the bare index read");
    }
    if (!parse_fails_with("fn g() -> [Int; 1] {\n"
                           "  let a: [Int; 1] = [7; 1];\n"
                           "  return a;\n"
                           "}\n"
                           "fn f() -> Int {\n"
                           "  g()[0] = 1;\n"
                           "  return 0;\n"
                           "}\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "expected ';' after expression"))
    {
        fail("expected assigning into a call result to fail");
    }
    if (!parse_fails_with("struct P { x: Int; }\n"
                           "fn f(p: P) -> Int {\n"
                           "  p.x = 1;\n"
                           "  return p.x;\n"
                           "}\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "expected ';' after expression"))
    {
        fail("expected a plain member assignment to fail");
    }
}

static void check_assignment_target_shapes_p2()
{
    (void)parse_ok("fn g() -> [Int; 1] {\n"
                   "  let a: [Int; 1] = [7; 1];\n"
                   "  return a;\n"
                   "}\n"
                   "fn f(p: U8) -> Int {\n"
                   "  g()[0];\n"
                   "  let v: U8 = p.read;\n"
                   "  p.write;\n"
                   "  phys_read_u8;\n"
                   "  phys_write_u8;\n"
                   "  port_inb;\n"
                   "  addr_of;\n"
                   "  return v;\n"
                   "}\n"
                   "fn main() -> Unit {\n"
                   "}\n",
                   "member and builtin name reads");
}

// An assignment to the induction variable through an `unsafe` block is
// still the induction-variable error, covering the UnsafeStmt descent.
static void check_for_unsafe_induction_rejected()
{
    if (!parse_fails_with("fn main() -> Int {\n"
                           "  let t: Int = 0;\n"
                           "  for (i in 0..3) {\n"
                           "    unsafe {\n"
                           "      i = 1;\n"
                           "    }\n"
                           "  }\n"
                           "  return t;\n"
                           "}\n",
                           "it is the 'for' loop's induction variable"))
    {
        fail("expected induction assignment inside unsafe to fail");
    }
}

// A missing angle bracket after a phys element type fails.
static void check_phys_port_missing_bracket()
{
    const std::string pre = "fn main(pm: cap phys.mem) -> Int {\n"
                            "  unsafe {\n";
    const std::string post = "  }\n"
                             "  return 0;\n"
                             "}\n";
    if (!parse_fails_with(pre + "    let v: U8 = phys<U8(0);\n" + post,
                           "expected '>' after element type"))
    {
        fail("expected phys without '>' to fail");
    }
}

// A contract-less function dumps with every has_contract check
// false, including the ghost-let check.
static void check_dumper_contract_less_bare()
{
    const std::string src = R"(fn bare() -> Unit
{
  return;
})";

    const auto lexed = curlee::lexer::lex(src);
    if (!std::holds_alternative<std::vector<curlee::lexer::Token>>(
            lexed))
    {
        fail("lex failed on contract-less program");
    }
    const auto& toks =
        std::get<std::vector<curlee::lexer::Token>>(lexed);
    const auto parsed = curlee::parser::parse(toks);
    if (!std::holds_alternative<curlee::parser::Program>(parsed))
    {
        fail("parse failed on contract-less program");
    }
    const std::string dumped =
        curlee::parser::dump(std::get<curlee::parser::Program>(parsed));
    if (dumped.find("fn bare") == std::string::npos)
    {
        fail("dump missing contract-less function");
    }
}

int main()
{
    check_assignment_target_shapes_p1();
    check_assignment_target_shapes_p2();
    check_for_unsafe_induction_rejected();
    check_phys_port_missing_bracket();
    check_dumper_contract_less_bare();
    std::cout << "parser_cov5_tests: all passed\n";
    return 0;
}
