// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage round 15 for src/types/type_check.cpp: #263 M4 typestate
// and @linear flow gaps (loop-body name collection, call shapes,
// branch/loop joins, state bindings, operand shapes, equiv tails).
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include <iostream>
#include <string>
#include <vector>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}
static curlee::types::TypeCheckResult run_tc(const std::string& src)
{
    const auto lexed = curlee::lexer::lex(src);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
        fail("lex failed");
    using Toks = std::vector<curlee::lexer::Token>;
    const auto toks = std::get<Toks>(lexed);
    const auto parsed = curlee::parser::parse(toks);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(parsed))
        fail("parse failed");
    using Prog = curlee::parser::Program;
    return curlee::types::type_check(std::get<Prog>(parsed));
}
using Diags = std::vector<curlee::diag::Diagnostic>;
static void expect_ok(const std::string& src, const char* what)
{
    const auto res = run_tc(src);
    if (std::holds_alternative<Diags>(res))
    {
        for (const auto& d : std::get<Diags>(res))
            std::cerr << "  diag: " << d.message << "\n";
        fail(std::string("expected ok for ") + what);
    }
}
static void expect_diag(const std::string& src, const char* what)
{
    if (!std::holds_alternative<Diags>(run_tc(src)))
        fail(std::string("expected diagnostic for ") + what);
}

static void check_iface_bad_sig()
{
    expect_diag("interface m {\n"
                "  fn foo(x: Foo) -> Int;\n"
                "}\n"
                "fn main() -> Int { return 0; }\n",
                "bad interface method type");
}

static void check_loop_blocks()
{
    expect_diag("extern fn sink(t: @linear Int) -> Unit;\n"
                "extern fn probe(v: Int) -> Unit;\n"
                "fn f(t: @linear Int, c: Bool, v: Int) -> Int {\n"
                "  while (c) {\n"
                "    let u: Int = v;\n"
                "    u = u + 1;\n"
                "    probe(u);\n"
                "    { u = u + 2; }\n"
                "    unsafe { u = u + 3; }\n"
                "    while (u < 3) { u = u + 1; }\n"
                "    for (i in 0..2) { u = u + i; }\n"
                "    if (c) { return t; } else { return u; }\n"
                "  }\n"
                "  sink(t);\n"
                "  return 0;\n"
                "}\n"
                "fn main() -> Int { return 0; }\n",
                "loop collects block shapes");
}

static void check_loop_tails()
{
    expect_diag("extern fn sink(t: @linear Int) -> Unit;\n"
                "enum E { A; B; }\n"
                "fn f(t: @linear Int, c: Bool, v: Int, e: E) -> Int {\n"
                "  let q: [Int; 2] = [0; 2];\n"
                "  while (c) {\n"
                "    match (e) {\n"
                "      E::A => { v = v + 1; }\n"
                "      E::B => { v = v + 2; }\n"
                "    }\n"
                "    q[0] = v;\n"
                "    ghost let g: Int = v;\n"
                "    if (v > 100) { break; }\n"
                "    if (c) { return t; } else { return v; }\n"
                "  }\n"
                "  sink(t);\n"
                "  return 0;\n"
                "}\n"
                "fn main() -> Int { return 0; }\n",
                "loop collects tail shapes");
}

static void check_loop_bare_return()
{
    expect_diag("extern fn sink(t: @linear Int) -> Unit;\n"
                "fn g(t: @linear Int, c: Bool) -> Unit {\n"
                "  while (c) {\n"
                "    if (c) { return; }\n"
                "    sink(t);\n"
                "  }\n"
                "  sink(t);\n"
                "  return;\n"
                "}\n"
                "fn main() -> Int { return 0; }\n",
                "bare return and missing else in loop");
}

static void check_group_state()
{
    expect_diag("state File { Open, Closed }\n"
                "extern fn open() -> File<Open>;\n"
                "fn main() -> Int {\n"
                "  let f: File<Open> = (open)();\n"
                "  return 0;\n"
                "}\n",
                "grouped callee has no provable state");
    expect_diag("state File { Open, Closed }\n"
                "fn main() -> Int {\n"
                "  let g: File<Closed> = nosuch();\n"
                "  return 0;\n"
                "}\n",
                "unknown callee has no provable state");
}

static void check_group_args()
{
    expect_diag("extern fn sink(t: @linear Int) -> Unit;\n"
                "fn f(tok: @linear Int) -> Unit {\n"
                "  (nosuch)(1);\n"
                "  (sink)(tok);\n"
                "  return;\n"
                "}\n"
                "fn main() -> Int { return 0; }\n",
                "grouped callee walks every arg shape");
}

static void check_branch_join()
{
    expect_ok("state File { Open, Closed }\n"
              "extern fn open() -> File<Open>;\n"
              "fn main(c: Bool) -> Int {\n"
              "  let f: File<Open> = open();\n"
              "  if (c) {\n"
              "    let a: Int = 1;\n"
              "  } else {\n"
              "    let g: File<Open> = open();\n"
              "  }\n"
              "  return 0;\n"
              "}\n",
              "branch keeps shared state, drops one-sided let");
}

static void check_linear_diverge()
{
    expect_diag("extern fn sink(t: @linear Int) -> Unit;\n"
                "fn f(t: @linear Int, c: Bool) -> Unit {\n"
                "  if (c) { sink(t); }\n"
                "  return;\n"
                "}\n"
                "fn main() -> Int { return 0; }\n",
                "linear consumed on only one path");
}

static void check_stateful_lets()
{
    expect_diag("state File { Open, Closed }\n"
                "fn main() -> Int {\n"
                "  let f: File<Open> = 1;\n"
                "  return 0;\n"
                "}\n",
                "stateful let from untrackable initializer");
    expect_diag("state File { Open, Closed }\n"
                "extern fn open() -> File<Open>;\n"
                "fn getn() -> Int { return 1; }\n"
                "fn main() -> Int {\n"
                "  let h: File<Open> = getn();\n"
                "  return 0;\n"
                "}\n",
                "stateful let from stateless call");
}

static void check_assign_untracked()
{
    expect_diag("state File { Open, Closed }\n"
                "extern fn open() -> File<Open>;\n"
                "fn getn() -> Int { return 1; }\n"
                "fn a() -> Int {\n"
                "  let f: File<Open> = open();\n"
                "  let x: Int = 1;\n"
                "  f = x;\n"
                "  return 0;\n"
                "}\n"
                "fn b() -> Int {\n"
                "  let f: File<Open> = open();\n"
                "  f = getn();\n"
                "  return 0;\n"
                "}\n"
                "fn c() -> Int {\n"
                "  let f: File<Open> = open();\n"
                "  f = 1;\n"
                "  return 0;\n"
                "}\n"
                "fn main() -> Int { return 0; }\n",
                "assign clears state from untracked shapes");
}

static void check_assign_tracked()
{
    expect_ok("state File { Open, Closed }\n"
              "extern fn open() -> File<Open>;\n"
              "fn main() -> Int {\n"
              "  let f: File<Open> = open();\n"
              "  let g: File<Open> = open();\n"
              "  f = g;\n"
              "  return 0;\n"
              "}\n",
              "assign copies tracked state from a name");
}

static void check_while_transitions()
{
    expect_ok("state File { Open, Closed }\n"
              "extern fn open() -> File<Open>;\n"
              "extern fn close(f: File<Open>) -> File<Closed>;\n"
              "fn step(c: Bool) -> Int {\n"
              "  let f: File<Open> = open();\n"
              "  while (c) {\n"
              "    f = close(f);\n"
              "  }\n"
              "  return 0;\n"
              "}\n"
              "fn keep(c: Bool) -> Int {\n"
              "  let f: File<Open> = open();\n"
              "  let x: Int = 0;\n"
              "  while (c) {\n"
              "    x = x + 1;\n"
              "  }\n"
              "  return x;\n"
              "}\n"
              "fn main() -> Int { return 0; }\n",
              "loop drops diverged state, keeps agreeing state");
}

static void check_state_arg_unknown()
{
    expect_diag("state File { Open, Closed }\n"
                "extern fn open() -> File<Open>;\n"
                "fn h() -> Int {\n"
                "  let f: File<Ready> = open();\n"
                "  return 0;\n"
                "}\n"
                "fn main() -> Int { return 0; }\n",
                "unknown state argument matches nothing");
}

static void check_operand_name_group()
{
    expect_diag("state File { Open, Closed }\n"
                "fn read(f: File<Open>) -> Int { return 0; }\n"
                "fn a(x: Int) -> Int { return read(x); }\n"
                "fn main() -> Int { return 0; }\n",
                "untracked name operand proves nothing");
    expect_diag("state File { Open, Closed }\n"
                "extern fn open() -> File<Open>;\n"
                "fn read(f: File<Open>) -> Int { return 0; }\n"
                "fn b() -> Int {\n"
                "  let f: File<Open> = open();\n"
                "  return read((f)) + nosuch;\n"
                "}\n"
                "fn main() -> Int { return 0; }\n",
                "grouped operand recurses into the name");
}

static void check_operand_literal()
{
    expect_diag("state File { Open, Closed }\n"
                "fn read(f: File<Open>) -> Int { return 0; }\n"
                "fn c() -> Int { return read(1); }\n"
                "fn main() -> Int { return 0; }\n",
                "literal operand carries no state");
}

static void check_moved_skip()
{
    expect_ok("state File { Open, Closed }\n"
              "extern fn open() -> File<Open>;\n"
              "extern fn bump(f: File<Open>, n: Int) -> File<Closed>;\n"
              "fn main() -> Int {\n"
              "  let f: File<Open> = open();\n"
              "  let g: File<Closed> = bump(f, 1);\n"
              "  return 0;\n"
              "}\n",
              "stateless params skip the move set");
}

static void check_equiv_nullary_forall()
{
    expect_diag("fn a() -> Int { return 1; }\n"
                "fn b() -> Int { return 2; }\n"
                "equiv a == b forall x;\n"
                "fn main() -> Int { return 0; }\n",
                "nullary equiv takes no bound vars");
}

int main()
{
    check_iface_bad_sig();
    check_loop_blocks();
    check_loop_tails();
    check_loop_bare_return();
    check_group_state();
    check_group_args();
    check_branch_join();
    check_linear_diverge();
    check_stateful_lets();
    check_assign_untracked();
    check_assign_tracked();
    check_while_transitions();
    check_state_arg_unknown();
    check_operand_name_group();
    check_operand_literal();
    check_moved_skip();
    check_equiv_nullary_forall();
    std::cout << "types_extra_cov15_tests: all passed\n";
    return 0;
}
