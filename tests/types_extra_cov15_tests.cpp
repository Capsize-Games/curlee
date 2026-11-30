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

// Coverage round 17 for src/types/type_check.cpp: close the residual
// gate gaps (94 branches + 6 funcs). The tests below execute the
// reachable untaken arcs; genuinely uncoverable defensive/dead arcs
// carry reasoned GCOVR_EXCL markers at the site. The six dead
// box_walk_expr instantiations are excluded by the phantom marker on
// the visit (their shapes are intercepted before it).
static void check_cov17_state_enum_collision()
{
    expect_diag_msg("state S { A, B }\n"
                    "enum S { V; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "duplicate type name 'S'",
                    "enum colliding with a state machine name");
}

static void check_cov17_vec_nullopt_arg()
{
    expect_diag_msg("fn main() -> Int { return __vec_len_int(nosuch); }\n",
                    "unknown name 'nosuch'",
                    "vec builtin with an erroring argument skips the element check");
}

static void check_cov17_box_unknown_elem()
{
    expect_diag_msg("fn main() -> Int {\n"
                    "  let b: Box<[Nope]> = box_new::<Int>(1, 0);\n"
                    "  return 0;\n"
                    "}\n",
                    "Box element type 'Nope' is not supported",
                    "unknown Box element name");
}

static void check_cov17_vec_unknown_elem()
{
    expect_diag_msg("fn main() -> Int {\n"
                    "  let v: Vec<Nope> = __vec_new_int(4);\n"
                    "  return 0;\n"
                    "}\n",
                    "unsupported Vec element type 'Nope'",
                    "unknown Vec element name");
}

static void check_cov17_call_transition()
{
    expect_ok("state File { Open, Closed }\n"
              "extern fn open() -> File<Open>;\n"
              "extern fn touch(f: File<Open>) -> File<Open>;\n"
              "extern fn step(f: File<Open>) -> File<Closed>;\n"
              "fn main() -> Int {\n"
              "  let a: File<Open> = open();\n"
              "  touch(a);\n"
              "  let b: File<Open> = open();\n"
              "  let c: File<Closed> = step(b);\n"
              "  return 0;\n"
              "}\n",
              "same-state call keeps state, cross-state call transitions");
}

static void check_cov17_linear_builtin_param()
{
    expect_diag_msg("fn f(tok: @linear Int) -> Unit {\n"
                    "  print(tok);\n"
                    "  return;\n"
                    "}\n"
                    "fn main() -> Unit { return; }\n",
                    "passed to non-linear parameter",
                    "linear value passed to a builtin without a body");
}

static void check_cov17_linear_join()
{
    expect_ok("extern fn sink(t: @linear Int) -> Unit;\n"
              "fn f(tok: @linear Int, c: Bool) -> Unit {\n"
              "  if (c) {\n"
              "    let y: Int = tok;\n"
              "    sink(y);\n"
              "  } else {\n"
              "    sink(tok);\n"
              "  }\n"
              "  return;\n"
              "}\n"
              "fn main() -> Unit { return; }\n",
              "branch join with a then-only linear name");
}

static void check_cov17_branch_join_erase()
{
    expect_ok("state File { Open, Closed }\n"
              "extern fn open() -> File<Open>;\n"
              "extern fn close(f: File<Open>) -> File<Closed>;\n"
              "fn g1(c: Bool, d: Bool) -> Int {\n"
              "  let f: File<Open> = open();\n"
              "  if (c) {\n"
              "    while (d) { f = close(f); }\n"
              "  }\n"
              "  return 0;\n"
              "}\n"
              "fn g2(c: Bool, d: Bool) -> Int {\n"
              "  let f: File<Open> = open();\n"
              "  if (c) { let z: Int = 0; } else { while (d) { f = close(f); } }\n"
              "  return 0;\n"
              "}\n"
              "fn main() -> Int { return 0; }\n",
              "branch joins where a loop erases a tracked state");
}

static void check_cov17_let_shadow_linear()
{
    expect_ok("extern fn sink(t: @linear Int) -> Unit;\n"
              "fn f(x: @linear Int, y: @linear Int) -> Unit {\n"
              "  let y: Int = x;\n"
              "  sink(y);\n"
              "  return;\n"
              "}\n"
              "fn main() -> Unit { return; }\n",
              "linear move into an already-linear name");
}

static void check_cov17_nested_loop_erase()
{
    expect_ok("state File { Open, Closed }\n"
              "extern fn open() -> File<Open>;\n"
              "extern fn close(f: File<Open>) -> File<Closed>;\n"
              "fn h(c: Bool, d: Bool) -> Int {\n"
              "  let f: File<Open> = open();\n"
              "  while (c) {\n"
              "    while (d) { f = close(f); }\n"
              "  }\n"
              "  return 0;\n"
              "}\n"
              "fn main() -> Int { return 0; }\n",
              "nested loop erasing a tracked state");
}

static void check_cov17_grouped_callee_arg()
{
    expect_diag_msg("state File { Open, Closed }\n"
                    "extern fn open() -> File<Open>;\n"
                    "extern fn take(f: File<Open>) -> Int;\n"
                    "fn main() -> Int {\n"
                    "  return take((open)());\n"
                    "}\n",
                    "only direct calls",
                    "grouped callee as a stateful argument");
}

static void check_cov17_inner_call_states()
{
    expect_diag_msg("state File { Open, Closed }\n"
                    "extern fn open() -> File<Open>;\n"
                    "extern fn take(f: File<Open>) -> Int;\n"
                    "fn main() -> Int {\n"
                    "  return take(nosuchfn());\n"
                    "}\n",
                    "unknown function",
                    "unknown inner call as a stateful argument");
    expect_diag_msg("state File { Open, Closed }\n"
                    "extern fn open() -> File<Open>;\n"
                    "extern fn mk() -> Int;\n"
                    "extern fn take(f: File<Open>) -> Int;\n"
                    "fn main() -> Int {\n"
                    "  return take(mk());\n"
                    "}\n",
                    "type mismatch",
                    "stateless inner call as a stateful argument");
}

static void check_cov17_wrong_type_arg()
{
    expect_diag_msg("state File { Open, Closed }\n"
                    "state Conn { Up, Down }\n"
                    "extern fn openc() -> Conn<Up>;\n"
                    "extern fn takef(f: File<Open>) -> Int;\n"
                    "fn main() -> Int {\n"
                    "  let c: Conn<Up> = openc();\n"
                    "  return takef(c);\n"
                    "}\n",
                    "takef",
                    "wrong state machine passed to a stateful parameter");
}

static void check_cov17_extra_stateful_arg()
{
    expect_diag("state File { Open, Closed }\n"
                "extern fn open() -> File<Open>;\n"
                "extern fn close1(f: File<Open>) -> File<Closed>;\n"
                "fn main() -> Int {\n"
                "  let f: File<Open> = open();\n"
                "  let g: File<Closed> = close1(f, 1);\n"
                "  return 0;\n"
                "}\n",
                "extra argument to a stateful call");
}

static void check_cov17_self_let_move()
{
    expect_ok("state File { Open, Closed }\n"
              "extern fn open() -> File<Open>;\n"
              "fn main() -> Int {\n"
              "  let f: File<Open> = open();\n"
              "  let f: File<Open> = f;\n"
              "  return 0;\n"
              "}\n",
              "self move of a tracked name");
}

static void check_cov17_callee_named_param()
{
    expect_diag_msg("extern fn sink(t: @linear Int) -> Unit;\n"
                    "fn f(tok: @linear Int) -> Unit {\n"
                    "  tok(1);\n"
                    "  return;\n"
                    "}\n"
                    "fn main() -> Unit { return; }\n",
                    "unknown function 'tok'",
                    "linear parameter used as a callee is not counted as a use");
}

static void check_cov17_discarded_box_call()
{
    expect_diag_msg("fn f(b: Box<[Int]>) -> Box<[Int]> { return b; }\n"
                    "fn main() -> Int {\n"
                    "  let b: Box<[Int]> = box_new::<Int>(2, 5);\n"
                    "  f(b);\n"
                    "  return 0;\n"
                    "}\n",
                    "discarded Box value",
                    "statement call returning an owning Box");
}

static void check_cov17_match_join_agree()
{
    expect_diag_msg("enum E { A; B; }\n"
                    "fn f(e: E) -> Int {\n"
                    "  let b: Box<[Int]> = box_new::<Int>(2, 5);\n"
                    "  let c: Box<[Int]> = box_new::<Int>(2, 5);\n"
                    "  match (e) {\n"
                    "    E::A => { box_free(b); }\n"
                    "    E::B => { let y: Int = 3; }\n"
                    "  }\n"
                    "  box_free(b);\n"
                    "  box_free(c);\n"
                    "  return 0;\n"
                    "}\n"
                    "fn main() -> Int { return 0; }\n",
                    "differs at branch join",
                    "match join comparing an agreeing binding after a differing one");
}

static void check_cov17_assign_mismatch_shapes()
{
    expect_diag_msg("state File { Open, Closed }\n"
                    "extern fn open() -> File<Open>;\n"
                    "fn main() -> Int {\n"
                    "  let x: Int = 0;\n"
                    "  x = open();\n"
                    "  return x;\n"
                    "}\n",
                    "type mismatch in assignment",
                    "stateful value assigned to a non-stateful binding");
    expect_diag_msg("state File { Open, Closed }\n"
                    "state Conn { Up, Down }\n"
                    "extern fn openf() -> File<Open>;\n"
                    "extern fn openc() -> Conn<Up>;\n"
                    "fn main() -> Int {\n"
                    "  let f: File<Open> = openf();\n"
                    "  let c: Conn<Up> = openc();\n"
                    "  f = c;\n"
                    "  return 0;\n"
                    "}\n",
                    "type mismatch in assignment",
                    "other state machine assigned to a stateful binding");
}

static void check_cov17_mutref_whole_assign()
{
    expect_ok("fn f(arr: &mut [Int; 2]) -> Int {\n"
              "  arr[0] = 1;\n"
              "  return arr[0];\n"
              "}\n"
              "fn main() -> Int { return 0; }\n",
              "element store through a mutable reference parameter");
}

static void check_cov17_return_shapes()
{
    expect_diag_msg("state File { Open, Closed }\n"
                    "extern fn open() -> File<Open>;\n"
                    "fn g() -> Int {\n"
                    "  let f: File<Open> = open();\n"
                    "  return f;\n"
                    "}\n"
                    "fn main() -> Int { return 0; }\n",
                    "return type mismatch",
                    "stateful value returned where a plain value is expected");
    expect_diag_msg("state File { Open, Closed }\n"
                    "state Conn { Up, Down }\n"
                    "extern fn openc() -> Conn<Up>;\n"
                    "fn h() -> File<Open> {\n"
                    "  let c: Conn<Up> = openc();\n"
                    "  return c;\n"
                    "}\n"
                    "fn main() -> Int { return 0; }\n",
                    "return type mismatch",
                    "other state machine returned where a stateful type is expected");
    expect_ok("enum E { A; B; }\n"
              "fn f(e: E) -> E {\n"
              "  return e;\n"
              "}\n"
              "fn main() -> Int { return 0; }\n",
              "enum identity return");
}

static void check_cov17_box_new_bad_elem()
{
    expect_diag_msg("fn main() -> Int {\n"
                    "  let b: Box<[Int]> = box_new::<Nope>(1, 0);\n"
                    "  return 0;\n"
                    "}\n",
                    "Box element type 'Nope' is not supported",
                    "box_new with an unknown element name");
}

static void check_cov17_box_new_bad_shapes()
{
    expect_diag_msg("fn main() -> Int {\n"
                    "  let b: Box<[Int]> = box_new::<Int>(nosuch, 0);\n"
                    "  return 0;\n"
                    "}\n",
                    "unknown name 'nosuch'",
                    "box_new with an erroring length skips the length check");
    expect_diag_msg("fn main() -> Int {\n"
                    "  let b: Box<[Int]> = box_new::<Int>(2, nosuch);\n"
                    "  return 0;\n"
                    "}\n",
                    "unknown name 'nosuch'",
                    "box_new with an erroring initializer skips the init check");
}

static void check_cov17_box_new_widening()
{
    expect_ok("fn f(n: U8) -> Int {\n"
              "  let b: Box<[Int]> = box_new::<Int>(n, 0);\n"
              "  box_free(b);\n"
              "  return 0;\n"
              "}\n"
              "fn main() -> Int { return 0; }\n",
              "box_new length widened from U8");
    expect_ok("fn f(u: U8) -> Int {\n"
              "  let b: Box<[Int]> = box_new::<Int>(2, u);\n"
              "  box_free(b);\n"
              "  return 0;\n"
              "}\n"
              "fn main() -> Int { return 0; }\n",
              "box_new initializer widened from U8");
    expect_ok("fn main() -> Int {\n"
              "  let b: Box<[U8]> = box_new::<U8>(2, 5);\n"
              "  box_free(b);\n"
              "  return 0;\n"
              "}\n",
              "box_new physical initializer adapted from an Int literal");
    expect_diag_msg("fn main() -> Int {\n"
                    "  let n: Int = 5;\n"
                    "  let b: Box<[U8]> = box_new::<U8>(4, n);\n"
                    "  return 0;\n"
                    "}\n",
                    "box_new initial value type mismatch",
                    "box_new physical initializer from a non-literal");
    expect_diag_msg("fn main() -> Int {\n"
                    "  let b: Box<[U8]> = box_new::<U8>(4, 999);\n"
                    "  return 0;\n"
                    "}\n",
                    "box_new initial value type mismatch",
                    "box_new physical initializer overflowing the element");
    expect_diag_msg("fn main() -> Int {\n"
                    "  let b: Box<[U8]> = box_new::<U8>(4, 99999999999999999999999);\n"
                    "  return 0;\n"
                    "}\n",
                    "box_new initial value type mismatch",
                    "box_new physical initializer with an unparsable magnitude");
}

static void check_cov17_ptr_arithmetic()
{
    expect_ok("fn f(pm: cap phys.mem) -> Int {\n"
              "  unsafe {\n"
              "    let q: [U8; 4] = [0; 4];\n"
              "    let p: Ptr<U8> = ptr_of(q);\n"
              "    let v: U8 = ptr_read(1 + p);\n"
              "    return 0;\n"
              "  }\n"
              "}\n"
              "fn main(pm: cap phys.mem) -> Int {\n"
              "  return 0;\n"
              "}\n",
              "commutative Int plus pointer");
    expect_ok("fn f(pm: cap phys.mem) -> Int {\n"
              "  unsafe {\n"
              "    let q: [U8; 4] = [0; 4];\n"
              "    let p: Ptr<U8> = ptr_of(q);\n"
              "    let r: Ptr<U8> = ptr_of(q);\n"
              "    let d: Int = p - r;\n"
              "    return d;\n"
              "  }\n"
              "}\n"
              "fn main(pm: cap phys.mem) -> Int {\n"
              "  return 0;\n"
              "}\n",
              "difference of two pointers");
}

static void check_cov18_ghost_box_element()
{
    // Box<[Ghost]>: the element name is unknown, so core_type_from_name
    // yields nullopt and the disengaged-optional arm reports it.
    expect_diag_msg("fn f(x: Box<[Ghost]>) -> Int {\n"
                    "  return 0;\n"
                    "}\n"
                    "fn main() -> Int {\n"
                    "  return 0;\n"
                    "}\n",
                    "Box element type 'Ghost' is not supported",
                    "box with unknown element name");
}

static void check_cov18_stateful_non_transition_call()
{
    // A state-tracked argument passed to a call that declares no state
    // transition: the transition arm stays silent.
    expect_ok("state File { Open, Closed }\n"
              "extern fn open() -> File<Open>;\n"
              "extern fn peek(f: File<Open>) -> Int;\n"
              "fn main() -> Int {\n"
              "  let f: File<Open> = open();\n"
              "  let n: Int = peek(f);\n"
              "  return n;\n"
              "}\n",
              "stateful call without transition");
}

static void check_cov19_same_state_touch_call()
{
    // A state-preserving call (same state in and out) evaluates the
    // transition guard with matching names and equal states: no move is
    // recorded, and checking succeeds.
    expect_ok("state File { Open, Closed }\n"
              "extern fn open() -> File<Open>;\n"
              "extern fn touch(f: File<Open>) -> File<Open>;\n"
              "fn main() -> Int {\n"
              "  let f: File<Open> = open();\n"
              "  let g: File<Open> = touch(f);\n"
              "  return 0;\n"
              "}\n",
              "same-state call records no transition");
}

static void check_cov19_stateful_factory_return()
{
    // Returning a state-tracked value where the same state is expected:
    // the return check sees a state on both sides and stays silent.
    expect_ok("state File { Open, Closed }\n"
              "extern fn open() -> File<Open>;\n"
              "fn get() -> File<Open> { return open(); }\n"
              "fn main() -> Int {\n"
              "  return 0;\n"
              "}\n",
              "stateful return with matching state");
}

static void check_cov18_linear_declared_nonlinear_param()
{
    // A linear value passed to the non-linear parameter of a declared
    // function: the parameter is recorded non-linear, unlike builtins
    // (which have no body) and linear parameters.
    expect_diag_msg("fn takes_int(t: Int) -> Unit {\n"
                    "  return;\n"
                    "}\n"
                    "fn f(tok: @linear Int) -> Unit {\n"
                    "  takes_int(tok);\n"
                    "  return;\n"
                    "}\n"
                    "fn main() -> Unit { return; }\n",
                    "passed to non-linear parameter",
                    "linear value passed to declared non-linear parameter");
}

static void check_cov18_linear_both_branch_move()
{
    // Both branches move the same linear binding into the same new name:
    // the join finds the name in the else snapshot too.
    expect_ok("extern fn sink(t: @linear Int) -> Unit;\n"
              "fn f(tok: @linear Int, c: Bool) -> Unit {\n"
              "  if (c) {\n"
              "    let y: Int = tok;\n"
              "    sink(y);\n"
              "  } else {\n"
              "    let y: Int = tok;\n"
              "    sink(y);\n"
              "  }\n"
              "  return;\n"
              "}\n"
              "fn main() -> Unit { return; }\n",
              "branch join with the same linear name on both paths");
}

static void check_cov18_box_param_element_write()
{
    // A by-value Box parameter is writable through its elements even
    // though the binding itself is not assignable.
    expect_ok("fn f(b: Box<[Int]>) -> Int {\n"
              "  b[0] = 7;\n"
              "  box_free(b);\n"
              "  return 0;\n"
              "}\n"
              "fn main() -> Int {\n"
              "  return 0;\n"
              "}\n",
              "index write through a box parameter");
}

static void check_cov18_plain_struct_return()
{
    // A stateless struct returned where the same stateless struct is
    // expected: the state-machine fast path stays silent.
    expect_ok("struct P { x: Int; }\n"
              "fn f(p: P) -> P {\n"
              "  return p;\n"
              "}\n"
              "fn main() -> Int {\n"
              "  return 0;\n"
              "}\n",
              "stateless struct return needs no state check");
}

static void check_cov18_ptr_error_arms()
{
    // Pointer '+' with two pointers: the right-hand side is a pointer
    // but the left-hand side is not an Int.
    expect_diag_msg("fn f(pm: cap phys.mem) -> Int {\n"
                    "  unsafe {\n"
                    "    let q: [U8; 4] = [0; 4];\n"
                    "    let p: Ptr<U8> = ptr_of(q);\n"
                    "    let v: U8 = ptr_read(p + p);\n"
                    "    return 0;\n"
                    "  }\n"
                    "}\n"
                    "fn main(pm: cap phys.mem) -> Int {\n"
                    "  return 0;\n"
                    "}\n",
                    "pointer '+' requires Ptr<T> and Int",
                    "pointer plus of two pointers");
    // Pointer '-' with a non-pointer left-hand side.
    expect_diag_msg("fn f(pm: cap phys.mem) -> Int {\n"
                    "  unsafe {\n"
                    "    let q: [U8; 4] = [0; 4];\n"
                    "    let p: Ptr<U8> = ptr_of(q);\n"
                    "    let d: Int = 1 - p;\n"
                    "    return d;\n"
                    "  }\n"
                    "}\n"
                    "fn main(pm: cap phys.mem) -> Int {\n"
                    "  return 0;\n"
                    "}\n",
                    "pointer '-' requires",
                    "int minus pointer");
    // Pointer '+' with a Bool right-hand side: the rhs is neither Int
    // (offset) nor a pointer (same-fragment difference), so the
    // right-hand-side Int arm stays silent.
    expect_diag_msg("fn f(pm: cap phys.mem) -> Int {\n"
                    "  unsafe {\n"
                    "    let q: [U8; 4] = [0; 4];\n"
                    "    let p: Ptr<U8> = ptr_of(q);\n"
                    "    let v: U8 = ptr_read(p + true);\n"
                    "    return 0;\n"
                    "  }\n"
                    "}\n"
                    "fn main(pm: cap phys.mem) -> Int {\n"
                    "  return 0;\n"
                    "}\n",
                    "pointer '+' requires Ptr<T> and Int",
                    "pointer plus bool");
    // Pointer '-' with a Bool right-hand side: not an Int offset and not
    // a second pointer, so the same-fragment arm stays silent.
    expect_diag_msg("fn f(pm: cap phys.mem) -> Int {\n"
                    "  unsafe {\n"
                    "    let q: [U8; 4] = [0; 4];\n"
                    "    let p: Ptr<U8> = ptr_of(q);\n"
                    "    let d: Int = p - true;\n"
                    "    return d;\n"
                    "  }\n"
                    "}\n"
                    "fn main(pm: cap phys.mem) -> Int {\n"
                    "  return 0;\n"
                    "}\n",
                    "pointer '-' requires",
                    "pointer minus bool");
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
    check_cov17_state_enum_collision();
    check_cov17_vec_nullopt_arg();
    check_cov17_box_unknown_elem();
    check_cov17_vec_unknown_elem();
    check_cov17_call_transition();
    check_cov17_linear_builtin_param();
    check_cov17_linear_join();
    check_cov17_branch_join_erase();
    check_cov17_let_shadow_linear();
    check_cov17_nested_loop_erase();
    check_cov17_grouped_callee_arg();
    check_cov17_inner_call_states();
    check_cov17_wrong_type_arg();
    check_cov17_extra_stateful_arg();
    check_cov17_self_let_move();
    check_cov17_callee_named_param();
    check_cov17_discarded_box_call();
    check_cov17_match_join_agree();
    check_cov17_assign_mismatch_shapes();
    check_cov17_mutref_whole_assign();
    check_cov17_return_shapes();
    check_cov17_box_new_bad_elem();
    check_cov17_box_new_bad_shapes();
    check_cov17_box_new_widening();
    check_cov17_ptr_arithmetic();
    check_cov18_ghost_box_element();
    check_cov18_stateful_non_transition_call();
    check_cov19_same_state_touch_call();
    check_cov19_stateful_factory_return();
    check_cov18_linear_declared_nonlinear_param();
    check_cov18_linear_both_branch_move();
    check_cov18_box_param_element_write();
    check_cov18_plain_struct_return();
    check_cov18_ptr_error_arms();
    std::cout << "types_extra_cov15_tests: all passed\n";
    return 0;
}
