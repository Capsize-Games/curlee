// SPDX-License-Identifier: Apache-2.0
//
// Coverage round 2 for src/parser/parser_dumper_stmt.cpp: kitchen-sink
// programs exercising separator arms (structs/enums/states/statics,
// functions/equivs), aliases and multi-segment paths, state/enum/struct
// declarations, statics with several invariants, contracts (ghost with
// types, requires/ensures, fuel, modifies, @linear, where), extern
// functions, Box/cap/ref/slice types, equivs with forall/where, and
// every statement form (valued return, if/else, while with decreases,
// match, break/continue, unsafe, index assign, ghost let).
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <iostream>
#include <string>
#include <vector>

namespace
{

[[noreturn]] void fail(const std::string& message)
{
    std::cerr << "FAIL: " << message << "\n";
    std::exit(1);
}

std::string dump_or_fail(const std::string& src, const char* what)
{
    const auto lexed = curlee::lexer::lex(src);
    if (!std::holds_alternative<std::vector<curlee::lexer::Token>>(lexed))
    {
        fail(std::string("lex failed: ") + what);
    }
    auto parsed = curlee::parser::parse(
        std::get<std::vector<curlee::lexer::Token>>(lexed));
    if (!std::holds_alternative<curlee::parser::Program>(parsed))
    {
        const auto& ds =
            std::get<std::vector<curlee::diag::Diagnostic>>(parsed);
        fail(std::string("parse failed: ") + what + ": " +
             (ds.empty() ? std::string("?") : ds.front().message));
    }
    return curlee::parser::dump(std::get<curlee::parser::Program>(parsed));
}

void expect_contains(const std::string& text, const char* needle,
                     const char* what)
{
    if (text.find(needle) == std::string::npos)
    {
        fail(std::string(what) + ": missing '" + needle + "' in:\n" + text);
    }
}

void check_declarations()
{
    const std::string out = dump_or_fail(
        "import a.b.c;\n"
        "import x.y as zed;\n"
        "\n"
        "interface a.b {\n"
        "  fn get(v: Int) -> Int;\n"
        "  fn put(v: Int, w: Int) -> Unit;\n"
        "}\n"
        "\n"
        "struct Pair {\n"
        "  x: Int;\n"
        "  y: Int;\n"
        "}\n"
        "\n"
        "enum Color {\n"
        "  Red;\n"
        "  Green;\n"
        "}\n"
        "\n"
        "enum Option {\n"
        "  Some(Int);\n"
        "  None;\n"
        "}\n"
        "\n"
        "state File { Open, Closed }\n"
        "\n"
        "static level: [Int; 4] = [0; 4]\n"
        "  invariant forall i in 0..4: 0 <= level[i];\n"
        "\n"
        "static other: [Int; 2] = [1, 2]\n"
        "  invariant other[0] >= 0;\n"
        "\n"
        "fn f() -> Int { return 1; }\n"
        "fn main() -> Int { return f(); }\n"
        "equiv f == main;\n"
        "equiv f == main forall x: Int, y: Bool where x >= 0;\n",
        "declarations");
    expect_contains(out, "import a.b.c;", "dotted import");
    expect_contains(out, "import x.y as zed;", "aliased import");
    expect_contains(out, "interface a.b {", "interface");
    expect_contains(out, "fn get(", "interface entry");
    expect_contains(out, "fn put(", "second entry");
    expect_contains(out, "struct Pair {", "struct");
    expect_contains(out, "enum Color {", "enum");
    expect_contains(out, "Some(Int);", "payload variant");
    expect_contains(out, "state File { Open, Closed }", "state");
    expect_contains(out, "static level: [Int; 4]", "static");
    expect_contains(out, "equiv f == main;", "equiv");
    expect_contains(out, "forall x: Int", "equiv forall");
    expect_contains(out, "where (x greater_equal 0);", "equiv where");
}

void check_contracts()
{
    const std::string out = dump_or_fail(
        "extern fn ext(a: Int) -> Int;\n"
        "\n"
        "fn lin(tok: @linear Int, plain: Int) -> Int {\n"
        "  return tok;\n"
        "}\n"
        "\n"
        "fn bounded(n: Int where n >= 0) -> Int [\n"
        "  ghost let snap: Int = n;\n"
        "  ghost let bare = 0;\n"
        "  requires n >= 0;\n"
        "  requires snap >= 0;\n"
        "  ensures result >= 0;\n"
        "  fuel 20 * n + 20;\n"
        "  modifies g;\n"
        "] {\n"
        "  return n;\n"
        "}\n"
        "\n"
        "static g: Int = 0;\n"
        "fn main() -> Int { return bounded(3); }\n",
        "contracts");
    expect_contains(out, "extern fn ext(", "extern fn");
    expect_contains(out, "tok: @linear Int", "linear param");
    expect_contains(out, "where (n greater_equal 0)", "param refinement");
    expect_contains(out, "ghost let snap: Int = n;", "typed ghost");
    expect_contains(out, "ghost let bare = 0;", "untyped ghost");
    expect_contains(out, "requires (n greater_equal 0);", "requires");
    expect_contains(out, "ensures (result greater_equal 0);", "ensures");
    expect_contains(out, "fuel ((20 star n) plus 20);", "fuel");
    expect_contains(out, "modifies g;", "modifies");
}

void check_types()
{
    const std::string out = dump_or_fail(
        "fn refs(a: &[Int; 2], b: &mut [Int; 2], c: &[Int]) -> Int {\n"
        "  return a[0];\n"
        "}\n"
        "fn caps(pm: cap phys.mem) -> Unit {\n"
        "  return;\n"
        "}\n"
        "fn boxes(b: Box<[Int]>) -> Int {\n"
        "  return 0;\n"
        "}\n"
        "fn main() -> Int {\n"
        "  let m: [Int; 2] = [1, 2];\n"
        "  return refs(&m, &mut m, &m);\n"
        "}\n",
        "types");
    expect_contains(out, "a: &[Int; 2]", "shared ref");
    expect_contains(out, "&mut [Int; 2]", "mut ref");
    expect_contains(out, "&[Int]", "slice");
    expect_contains(out, "cap phys.mem", "capability");
    expect_contains(out, "Box<[Int]>", "box type");
    expect_contains(out, "&mut m", "mut ref arg");
}

void check_statements()
{
    const std::string out = dump_or_fail(
        "enum Option {\n"
        "  Some(Int);\n"
        "  None;\n"
        "}\n"
        "fn main() -> Int {\n"
        "  let v: Option = Option::Some(1);\n"
        "  let x: Int where x >= 0 = 3;\n"
        "  ghost let snap = x;\n"
        "  x = x + 1;\n"
        "  let arr: [Int; 2] = [1, 2];\n"
        "  arr[0] = 9;\n"
        "  x;\n"
        "  if (x > 0) {\n"
        "    x = x - 1;\n"
        "  } else {\n"
        "    x = 0;\n"
        "  }\n"
        "  while (x > 0)\n"
        "    [ invariant x >= 0;\n"
        "      decreases x; ]\n"
        "  {\n"
        "    x = x - 1;\n"
        "    if (x == 1) {\n"
        "      continue;\n"
        "    }\n"
        "    if (x == 0) {\n"
        "      break;\n"
        "    }\n"
        "  }\n"
        "  for (i in 0..4) {\n"
        "    x = x + i;\n"
        "  }\n"
        "  unsafe {\n"
        "    x = x + 1;\n"
        "  }\n"
        "  {\n"
        "    x = x + 2;\n"
        "  }\n"
        "  match (v) {\n"
        "    Option::Some(y) => {\n"
        "      return y;\n"
        "    }\n"
        "    Option::None => {\n"
        "      return 0;\n"
        "    }\n"
        "  }\n"
        "}\n",
        "statements");
    expect_contains(out, "let x: Int where (x greater_equal 0) = 3;",
                    "let refinement");
    expect_contains(out, "ghost let snap = x;", "ghost let stmt");
    expect_contains(out, "arr[0] = 9;", "index assign");
    expect_contains(out, "} else {", "else");
    expect_contains(out, "decreases x;", "decreases");
    expect_contains(out, "continue;", "continue");
    expect_contains(out, "break;", "break");
    expect_contains(out, "__for_lo", "desugared for loop");
    expect_contains(out, "unsafe {", "unsafe");
    expect_contains(out, "return 0;", "valued return");
}

} // namespace

int main()
{
    check_declarations();
    check_contracts();
    check_types();
    check_statements();
    std::cout << "dumper_stmt_cov2_tests: all passed\n";
    return 0;
}
