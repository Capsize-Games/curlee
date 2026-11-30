// SPDX-License-Identifier: Apache-2.0
// Coverage round 15 for src/types/type_check.cpp: #263 M4 typestate
// and @linear flow gaps (loop-body name collection, call shapes,
// branch/loop joins, state bindings, operand shapes, equiv tails),
// plus #351 Box ownership gaps (stored owners, box_new validation,
// root positions, copies, builtin args, match/if joins, ghost Box)
// and vec/len builtin argument gaps. Round 3 follow-up: unannotated
// ghost snapshots of Box owners (live copy / use-after-move) and
// dead code after return inside nested blocks.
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
static void expect_diag_msg(const std::string& src, const std::string& substr, const char* what)
{
    const auto res = run_tc(src);
    if (!std::holds_alternative<Diags>(res))
        fail(std::string("expected diagnostic for ") + what);
    for (const auto& d : std::get<Diags>(res))
    {
        if (d.message.find(substr) != std::string::npos)
            return;
    }
    std::cerr << "FAIL: no diagnostic containing '" << substr << "' for " << what << "\n";
    for (const auto& d : std::get<Diags>(res))
        std::cerr << "  diag: " << d.message << "\n";
    std::exit(1);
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

// Box ownership gaps (issue #351): stored-owner rejections for enum
// payloads and module-level bindings.
static void check_box_stored_owners()
{
    expect_diag("enum E { A(Box<[Int]>); }\n"
                "fn main() -> Int { return 0; }\n",
                "Box<[T]> cannot be stored in an enum payload");
    expect_diag("static b: Box<[Int]> = box_new::<Int>(1, 0);\n"
                "fn main() -> Int { return 0; }\n",
                "Box<[T]> cannot be stored in a global or static");
}

// box_new validation: element kind, length shape, initializer match.
static void check_box_new_validation()
{
    expect_diag("fn main() -> Int {\n"
                "  let b: Box<[Int]> = box_new::<Bool>(1, true);\n"
                "  return 0;\n"
                "}\n",
                "is not supported (expected Int, U8, U16, U32, or U64)");
    expect_diag("fn main() -> Int {\n"
                "  let b: Box<[Int]> = box_new::<Int>(true, 0);\n"
                "  return 0;\n"
                "}\n",
                "box_new length must be an Int expression");
    expect_diag("fn main() -> Int {\n"
                "  let b: Box<[Int]> = box_new::<Int>(4, true);\n"
                "  return 0;\n"
                "}\n",
                "box_new initial value type mismatch");
}

// Owning calls must appear as a whole statement, binding initializer,
// or return: nested box_free, a nested owning user call, and a
// non-name by-value Box argument.
static void check_box_root_positions()
{
    expect_diag("fn main() -> Int {\n"
                "  let b: Box<[Int]> = box_new::<Int>(2, 5);\n"
                "  let u: Unit = box_free(b);\n"
                "  return 0;\n"
                "}\n",
                "must appear as a whole statement");
    expect_diag("fn f(x: Box<[Int]>) -> Int { box_free(x); return 0; }\n"
                "fn main() -> Int {\n"
                "  let b: Box<[Int]> = box_new::<Int>(2, 5);\n"
                "  let y: Int = f(b) + 1;\n"
                "  return y;\n"
                "}\n",
                "must appear as a whole statement");
    expect_diag("fn f(x: Box<[Int]>) -> Int { box_free(x); return 0; }\n"
                "fn main() -> Int {\n"
                "  let y: Int = f(box_new::<Int>(2, 5));\n"
                "  return y;\n"
                "}\n",
                "by-value Box arguments must be live binding names");
}

// Copying a live owner, and touching a consumed one outside a move,
// are box-pass errors (the main pass treats Box as a value type).
static void check_box_copy_and_use()
{
    expect_diag("fn main() -> Int {\n"
                "  let b: Box<[Int]> = box_new::<Int>(2, 5);\n"
                "  let x: Bool = (b == b);\n"
                "  box_free(b);\n"
                "  return 0;\n"
                "}\n",
                "an owner cannot be copied");
    expect_diag("fn main() -> Int {\n"
                "  let b: Box<[Int]> = box_new::<Int>(2, 5);\n"
                "  box_free(b);\n"
                "  let x: Bool = (b == b);\n"
                "  return 0;\n"
                "}\n",
                "after it has been moved or freed");
    expect_diag("fn main() -> Int {\n"
                "  let b: Box<[Int]> = box_new::<Int>(2, 5);\n"
                "  b;\n"
                "  box_free(b);\n"
                "  return 0;\n"
                "}\n",
                "discarded Box value");
}

// len on an unknown name (the main pass resolves the binding first).
static void check_len_unknown()
{
    expect_diag("fn main() -> Int { return len(nosuch); }\n",
                "unknown name 'nosuch'");
}

// box_ok/box_free argument validation in the main pass.
static void check_box_builtin_args()
{
    expect_diag("fn main() -> Int {\n"
                "  let b: Box<[Int]> = box_new::<Int>(2, 5);\n"
                "  let v: Bool = box_ok(b, b);\n"
                "  return 0;\n"
                "}\n",
                "box_ok expects exactly one argument");
    expect_diag("fn main() -> Int {\n"
                "  let v: Bool = box_ok(5);\n"
                "  return 0;\n"
                "}\n",
                "box_ok expects a Box binding name");
    expect_diag("fn main() -> Int {\n"
                "  let x: Int = 1;\n"
                "  let v: Bool = box_ok(x);\n"
                "  return 0;\n"
                "}\n",
                "box_ok expects a Box<[T]> binding");
}

// Vec builtins with a non-vector first argument (the per-builtin
// nullopt returns after a failed check_vec_argument).
static void check_vec_bad_first_arg()
{
    expect_diag("fn main() -> Int { return __vec_len_int(5); }\n",
                "vec argument must be Vec<Int>");
    expect_diag("fn main() -> Unit { __vec_set_int(5, 0, 1); return; }\n",
                "vec argument must be Vec<Int>");
    expect_diag("fn main() -> Bool { return __vec_get_bool(5, 0); }\n",
                "vec argument must be Vec<Bool>");
    expect_diag("fn main() -> Unit { __vec_set_bool(5, 0, true); return; }\n",
                "vec argument must be Vec<Bool>");
}

// Mutable borrows of a Box owner are deferred (&mut [T] only).
static void check_box_mut_borrow()
{
    expect_diag("fn take(a: &mut [U8; 4]) -> Int { return 0; }\n"
                "fn main() -> Int {\n"
                "  let b: Box<[U8]> = box_new::<U8>(4, 0);\n"
                "  return take(&mut b);\n"
                "}\n",
                "'&mut' borrows of a Box<[T]> are not supported");
}

// Match arms that leave a Box in different states disagree at the join.
static void check_box_match_join_differ()
{
    expect_diag("enum E { A; B; }\n"
                "fn f(e: E) -> Int {\n"
                "  let b: Box<[Int]> = box_new::<Int>(2, 5);\n"
                "  match (e) {\n"
                "    E::A => { box_free(b); }\n"
                "    E::B => { let y: Int = 3; }\n"
                "  }\n"
                "  return 0;\n"
                "}\n"
                "fn main() -> Int { return 0; }\n",
                "differs at branch join");
}

// A diverging match arm stops the arm walk (statements after the
// return are skipped); the surviving path still checks clean.
static void check_box_match_arm_break()
{
    expect_ok("enum E { A; B; }\n"
              "fn f(e: E) -> Int {\n"
              "  let b: Box<[Int]> = box_new::<Int>(2, 5);\n"
              "  match (e) {\n"
              "    E::A => { box_free(b); return 1; let z: Int = 2; }\n"
              "    E::B => { let y: Int = 3; }\n"
              "  }\n"
              "  box_free(b);\n"
              "  return 0;\n"
              "}\n"
              "fn main() -> Int { return 0; }\n",
              "match arm break");
}

// An if/else whose else diverges restores the then-state and continues.
static void check_box_else_diverge()
{
    expect_ok("fn f(c: Bool) -> Int {\n"
              "  let b: Box<[Int]> = box_new::<Int>(2, 5);\n"
              "  box_free(b);\n"
              "  if (c) { let x: Int = 1; } else { return 0; }\n"
              "  return 0;\n"
              "}\n"
              "fn main() -> Int { return 0; }\n",
              "else diverge restores");
}

// Statements after a diverging statement are skipped by the block walk.
static void check_box_dead_after_return()
{
    expect_ok("fn f() -> Int {\n"
              "  return 1;\n"
              "  let x: Int = 2;\n"
              "  return x;\n"
              "}\n"
              "fn main() -> Int { return 0; }\n",
              "dead after return");
}

// Ghost snapshots cannot hold a Box owner.
static void check_ghost_box_snapshot()
{
    expect_diag("fn main() -> Int {\n"
                "  let b: Box<[Int]> = box_new::<Int>(2, 5);\n"
                "  ghost let g: Box<[Int]> = b;\n"
                "  box_free(b);\n"
                "  return 0;\n"
                "}\n",
                "Box<[T]> is not supported as a ghost snapshot");
}

// An unannotated ghost snapshot of a live Box owner copies it through a
// non-move walk (the Box-let/box-assign/return positions all move), so the
// ownership walk reports the copy instead of silently aliasing it.
static void check_box_ghost_copy_live()
{
    expect_diag_msg("fn main() -> Int {\n"
                    "  let b: Box<[Int]> = box_new::<Int>(2, 5);\n"
                    "  ghost let g = b;\n"
                    "  box_free(b);\n"
                    "  return 0;\n"
                    "}\n",
                    "an owner cannot be copied",
                    "ghost snapshot copies live Box owner");
}

// Same shape after the owner is gone: the non-move walk sees a dead state
// and reports use-after-move instead of the copy error.
static void check_box_ghost_copy_moved()
{
    expect_diag_msg("fn main() -> Int {\n"
                    "  let b: Box<[Int]> = box_new::<Int>(2, 5);\n"
                    "  box_free(b);\n"
                    "  ghost let g = b;\n"
                    "  return 0;\n"
                    "}\n",
                    "after it has been moved or freed",
                    "ghost snapshot of moved Box owner");
}

// A parenthesised owner still unwraps to the same non-move NameExpr walk.
static void check_box_ghost_copy_grouped()
{
    expect_diag_msg("fn main() -> Int {\n"
                    "  let b: Box<[Int]> = box_new::<Int>(2, 5);\n"
                    "  ghost let g = (b);\n"
                    "  box_free(b);\n"
                    "  return 0;\n"
                    "}\n",
                    "an owner cannot be copied",
                    "grouped ghost snapshot copies live Box owner");
}

// Dead statements after a diverging one inside a nested block: the main
// pass accepts them and the ownership walk stops at the first divergence.
static void check_box_nested_dead_after_return()
{
    expect_ok("fn f() -> Int {\n"
              "  { return 1; let x: Int = 2; }\n"
              "  return 0;\n"
              "}\n"
              "fn main() -> Int { return 0; }\n",
              "dead code after return in nested block");
}

// Control: an unannotated ghost snapshot of a plain scalar stays clean.
static void check_box_ghost_scalar_ok()
{
    expect_ok("fn main() -> Int {\n"
              "  ghost let g = 1;\n"
              "  return g;\n"
              "}\n",
              "unannotated ghost snapshot of scalar");
}

// Malformed input that still parses: a snapshot of an unknown name fails
// in the main pass before the ownership walk runs.
static void check_box_ghost_unknown_name()
{
    expect_diag_msg("fn main() -> Int {\n"
                    "  ghost let g = nope;\n"
                    "  return 0;\n"
                    "}\n",
                    "unknown name",
                    "ghost snapshot of unknown name");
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
    check_box_stored_owners();
    check_box_new_validation();
    check_box_root_positions();
    check_box_copy_and_use();
    check_len_unknown();
    check_box_builtin_args();
    check_vec_bad_first_arg();
    check_box_mut_borrow();
    check_box_match_join_differ();
    check_box_match_arm_break();
    check_box_else_diverge();
    check_box_dead_after_return();
    check_ghost_box_snapshot();
    check_box_ghost_copy_live();
    check_box_ghost_copy_moved();
    check_box_ghost_copy_grouped();
    check_box_nested_dead_after_return();
    check_box_ghost_scalar_ok();
    check_box_ghost_unknown_name();
    std::cout << "types_extra_cov15_tests: all passed\n";
    return 0;
}
