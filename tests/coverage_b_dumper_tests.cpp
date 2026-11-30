// SPDX-License-Identifier: Apache-2.0
// Worker B (ranks 6-10): parser_dumper_stmt.cpp via parser::dump.
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <iostream>
#include <string>
#include <vector>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static std::string dump_or_fail(const std::string& src, const char* what)
{
    const auto lexed = curlee::lexer::lex(src);
    if (!std::holds_alternative<std::vector<curlee::lexer::Token>>(lexed))
    {
        fail(std::string("lex failed: ") + what);
    }
    const auto& toks = std::get<std::vector<curlee::lexer::Token>>(lexed);
    auto parsed = curlee::parser::parse(toks);
    if (!std::holds_alternative<curlee::parser::Program>(parsed))
    {
        fail(std::string("parse failed: ") + what);
    }
    return curlee::parser::dump(std::get<curlee::parser::Program>(parsed));
}

static void expect_contains(const std::string& text, const char* needle,
                            const char* what)
{
    if (text.find(needle) == std::string::npos)
    {
        std::cerr << "FAIL: " << what << ": missing '" << needle
                  << "' in:\n" << text << "\n";
        std::exit(1);
    }
}

static void check_decls()
{
    const std::string out = dump_or_fail(
        "import foo.bar;\n"
        "import baz as qux;\n"
        "struct P { x: Int; ys: Vec<Int>; }\n"
        "enum Opt { None; Some(Int); }\n"
        "extern static counter: Int = 0;\n"
        "static table: [U8; 4] = [0; 4];\n"
        "fn main() -> Unit { return; }\n",
        "decls");
    expect_contains(out, "import foo.bar;", "dotted import");
    expect_contains(out, "import baz as qux;", "aliased import");
    expect_contains(out, "struct P", "struct decl");
    expect_contains(out, "Vec<Int>", "type argument");
    expect_contains(out, "enum Opt", "enum decl");
    expect_contains(out, "Some(", "enum payload");
    expect_contains(out, "extern static counter", "extern static");
    expect_contains(out, "[U8; 4]", "array type in static");
}

static void check_functions()
{
    const std::string out = dump_or_fail(
        "extern fn host_read(addr: Int) -> Int;\n"
        "ghost fn double_it(x: Int) -> Int { return x * 2; }\n"
        "fn plain(a: Int, b: Bool) { return; }\n"
        "fn main() -> Unit { return; }\n",
        "functions");
    expect_contains(out, "extern fn host_read(", "extern fn header");
    expect_contains(out, "ghost fn double_it(", "ghost fn header");
    expect_contains(out, "fn plain(a: Int, b: Bool)", "plain params");
    expect_contains(out, "-> Int", "return type");
    // Sad path: an empty program dumps to empty text.
    if (!dump_or_fail("", "empty").empty())
    {
        fail("empty program must dump empty");
    }
}

static void check_contracts()
{
    const std::string out = dump_or_fail(
        "static g: Int = 0;\n"
        "fn f(x: Int where x > 0) -> Int\n"
        "  [ ghost let old_x: Int = x; ghost let copy = x;\n"
        "    requires x > 0; ensures result >= 0; fuel 10;\n"
        "    modifies g; strict_overflow; ]\n"
        "{ return x; }\n"
        "fn g2() -> Unit [ ensures true; ] { return; }\n",
        "contracts");
    expect_contains(out, "ghost let old_x: Int = x;", "typed ghost let");
    expect_contains(out, "ghost let copy = x;", "untyped ghost let");
    expect_contains(out, "requires", "requires clause");
    expect_contains(out, "ensures", "ensures clause");
    expect_contains(out, "fuel", "fuel clause");
    expect_contains(out, "modifies g;", "modifies clause");
    expect_contains(out, "strict_overflow;", "strict overflow");
    expect_contains(out, "where", "param refinement");
}

static void check_statements()
{
    const std::string out = dump_or_fail(
        "fn main() -> Int {\n"
        "  let x: Int where x >= 0 = 1;\n"
        "  ghost let snap: Int = x;\n"
        "  ghost let snap2 = x;\n"
        "  x = x + 1;\n"
        "  { let y: Int = 2; }\n"
        "  unsafe { x = 3; }\n"
        "  if (x > 0) { x = 4; } else { x = 5; }\n"
        "  if (x > 10) { x = 6; }\n"
        "  return x;\n"
        "}\n"
        "fn bare() -> Unit { return; }\n",
        "statements");
    expect_contains(out, "let x: Int where", "let refinement");
    expect_contains(out, "ghost let snap: Int = x;", "stmt ghost typed");
    expect_contains(out, "ghost let snap2 = x;", "stmt ghost untyped");
    expect_contains(out, "x = (x plus 1);", "assign stmt");
    expect_contains(out, "unsafe", "unsafe stmt");
    expect_contains(out, "else", "if else");
    expect_contains(out, "return x;", "return value");
    expect_contains(out, "return;", "bare return");
}

static void check_loops_and_match()
{
    const std::string out = dump_or_fail(
        "enum Mode { A; B(Int); }\n"
        "fn main() -> Int {\n"
        "  let i: Int = 0;\n"
        "  let mode: Mode = Mode::B(3);\n"
        "  while (i < 3) [ invariant i >= 0; decreases 3 - i; ] {\n"
        "    i = i + 1;\n"
        "    if (i == 2) { continue; }\n"
        "    if (i == 5) { break; }\n"
        "  }\n"
        "  while (i < 10) { i = i + 1; }\n"
        "  match (mode) {\n"
        "    Mode::A => { return 1; }\n"
        "    Mode::B(payload) => { return payload; }\n"
        "  }\n"
        "  return i;\n"
        "}\n",
        "loops and match");
    expect_contains(out, "invariant", "while invariant");
    expect_contains(out, "decreases", "while decreases");
    expect_contains(out, "continue;", "continue stmt");
    expect_contains(out, "break;", "break stmt");
    expect_contains(out, "Mode::A =>", "match arm bare");
    expect_contains(out, "Mode::B(payload) =>", "match arm payload");
}

static void check_ref_types()
{
    const std::string out = dump_or_fail(
        "fn take(buf: &[U8; 16], view: &[U8], m: &mut [Int; 2],\n"
        "        cap_fd: cap Fd) -> Unit { return; }\n",
        "ref types");
    expect_contains(out, "&[U8; 16]", "ref array type");
    expect_contains(out, "&[U8]", "slice type");
    expect_contains(out, "&mut [Int; 2]", "mut ref type");
    expect_contains(out, "cap Fd", "capability type");
}

static void check_index_assign()
{
    const std::string out = dump_or_fail(
        "struct P { x: Int; }\n"
        "fn main() -> Unit {\n"
        "  let a: [Int; 3] = [0; 3];\n"
        "  a[1] = 7;\n"
        "  a[0].x = 1;\n"
        "  return;\n"
        "}\n",
        "index assign");
    // Either form may be rejected by type checking (dump is parse-only),
    // but the dumper must render the index-assignment shape if parsed.
    if (out.find("a[1] = 7;") == std::string::npos &&
        out.find("a[1]") == std::string::npos)
    {
        fail("index assignment missing from dump:\n" + out);
    }
}

static void check_program_separators()
{
    // Imports alone take the no-items separator arm: no blank line
    // follows the import block.
    {
        const std::string out = dump_or_fail("import foo.bar;\n", "imports only");
        expect_contains(out, "import foo.bar;", "imports-only dump");
    }
    // Interfaces alone take the no-items arm of the interface
    // separator: entries dump with and without a return type.
    {
        const std::string out = dump_or_fail(
            "interface vec.vec {\n"
            "  fn get_int(v: Int, i: Int) -> Int;\n"
            "  fn reset();\n"
            "}\n",
            "interfaces only");
        expect_contains(out, "fn get_int", "interface entry");
        expect_contains(out, "fn reset() ;", "return-less entry");
    }
    // Structs alone skip the enum/state separator.
    {
        const std::string out =
            dump_or_fail("struct P { x: Int; }\n", "structs only");
        expect_contains(out, "struct P", "structs-only dump");
    }
    // Enums alone skip the enum/state separator arm.
    {
        const std::string out =
            dump_or_fail("enum Opt { None; }\n", "enums only");
        expect_contains(out, "enum Opt", "enums-only dump");
    }
    // States alone skip the enums arm of the separator.
    {
        const std::string out =
            dump_or_fail("state File { Open, Closed }\n", "states only");
        expect_contains(out, "state File", "states-only dump");
    }
    // Enums plus states take the separator body between them.
    {
        const std::string out = dump_or_fail(
            "enum Opt { None; }\n"
            "state File { Open, Closed }\n",
            "enums and states");
        expect_contains(out, "enum Opt", "enums part");
        expect_contains(out, "state File", "states part");
    }
    // Structs plus states (no enums) take the structs separator through
    // the states arm rather than the enums arm.
    {
        const std::string out = dump_or_fail(
            "struct P { x: Int; }\n"
            "state File { Open, Closed }\n",
            "structs and states");
        expect_contains(out, "struct P", "structs part");
        expect_contains(out, "state File", "states part");
    }
    // Statics plus functions without any type declarations take the
    // statics arm of the code separator.
    {
        const std::string out = dump_or_fail(
            "static counter: Int = 0;\n"
            "fn main() -> Int { return 0; }\n",
            "statics and code");
        expect_contains(out, "static counter", "statics part");
        expect_contains(out, "fn main", "code part");
    }
    // Equivalences alone mark the program as having items.
    {
        const std::string out =
            dump_or_fail("equiv a == b;\n", "equivs only");
        expect_contains(out, "equiv a == b;", "bare equiv dump");
    }
    // Multiple bound variables take the comma arm; the guard dumps.
    {
        const std::string out = dump_or_fail(
            "equiv a == b forall x: Int, y: Bool where x >= 0;\n",
            "multi-bound equiv");
        expect_contains(out, "forall x: Int, y: Bool", "bound var list");
        expect_contains(out, "where", "equiv guard");
    }
}

int main()
{
    check_decls();
    check_functions();
    check_contracts();
    check_statements();
    check_loops_and_match();
    check_ref_types();
    check_index_assign();
    check_program_separators();
    std::cout << "OK\n";
    return 0;
}
