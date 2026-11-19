// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "verification_checker_test_support.h"
#include <curlee/verification/contract_table_milestones.h>
#include <curlee/verification/solver.h>
using namespace checker_test_support;

// Zero-external-test epic, issues #263-#265: typestates, relational
// equivalence, and cross-module contract composition. Each case drives the
// full parse -> type-check -> verify pipeline for one acceptance behavior.

static void added_case_501()
{
    // #263 M4: `state(f) == Open` proves against the entry-state fact of a
    // state-tracked parameter binding.
    {
        const std::string source = R"(
state File { Open, Closed }
extern fn open_raw() -> File<Open>;
extern fn is_open(f: File<Open>) -> Bool [ requires state(f) == Open; ensures result == true; ];
fn main() -> Int {
  let f: File<Open> = open_raw();
  let ok: Bool = is_open(f);
  if (ok) { return 1; }
  return 0;
}
)";
        const auto verified = verify_program(source, "state predicate proves");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected state(f) == Open to verify");
        }
    }
}

static void added_case_502()
{
    // #263 M4: a requires clause demanding the wrong state fails with a
    // span-precise diagnostic (the program type-checks: the argument IS a
    // File<Open>, but the contract demands Closed).
    {
        const std::string source = R"(
state File { Open, Closed }
extern fn open_raw() -> File<Open>;
extern fn is_closed(f: File<Open>) -> Bool [ requires state(f) == Closed; ];
fn main() -> Int {
  let f: File<Open> = open_raw();
  let b: Bool = is_closed(f);
  if (b) { return 1; }
  return 0;
}
)";
        const auto verified = verify_program(source, "wrong-state requires fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr)
        {
            fail("expected verification to fail for an unsatisfied state requires");
        }
        if (!has_message_substr(*diags, "requires clause not satisfied"))
        {
            fail("expected a requires-not-satisfied diagnostic for the wrong state");
        }
    }
}

static void added_case_503()
{
    // #263 M4: `close` moves the binding Open -> Closed, both through a
    // rebinding assignment and into a fresh let; the later Closed-requires
    // then proves.
    {
        const std::string source = R"(
state File { Open, Closed }
extern fn open_raw() -> File<Open>;
extern fn close(f: File<Open>) -> File<Closed>;
extern fn is_closed(f: File<Closed>) -> Bool [ requires state(f) == Closed; ensures result == true; ];
fn main() -> Int {
  let f: File<Open> = open_raw();
  f = close(f);
  let b: Bool = is_closed(f);
  if (b) { return 1; }
  return 0;
}
)";
        const auto verified = verify_program(source, "transition then requires proves");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected the post-transition state requires to verify");
        }
    }
}

static void added_case_504()
{
    // #264 M5: equivalent straight-line bodies verify relationally.
    {
        const std::string source = R"(
fn new_sum(v: Int) -> Int {
  return v + 0;
}
fn old_sum(v: Int) -> Int {
  return v;
}
equiv new_sum == old_sum forall v: Int;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "equivalent bodies verify");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected equivalent straight-line bodies to verify");
        }
    }
    // Sides may name their parameters differently from each other and
    // from the bound variables; positions reunite them.
    {
        const std::string source = R"(
fn new_sum(a: Int) -> Int {
  return a + 0;
}
fn old_sum(b: Int) -> Int {
  return b;
}
equiv new_sum == old_sum forall v: Int;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "renamed params verify");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected renamed-parameter bodies to verify");
        }
    }
}

static void added_case_505()
{
    // #264 M5: a planted behavioral difference fails with a counterexample
    // model (the compile-time regression-test replacement).
    {
        const std::string source = R"(
fn new_sum(v: Int) -> Int {
  return v + 1;
}
fn old_sum(v: Int) -> Int {
  return v;
}
equiv new_sum == old_sum forall v: Int;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "inequivalent bodies fail");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr)
        {
            fail("expected verification to fail for inequivalent bodies");
        }
        if (!has_message_substr(*diags, "does not hold"))
        {
            fail("expected an equivalence-does-not-hold diagnostic");
        }
        if (!any_note_has_prefix(*diags, "model:"))
        {
            fail("expected a counterexample model note for the inequivalence");
        }
    }
}

static void added_case_506()
{
    // #264 M5: loop-bearing bodies stay fail-closed (the M5 restriction),
    // while a guarded straight-line equivalence verifies.
    {
        const std::string guarded = R"(
fn inc(v: Int) -> Int {
  return v + 1;
}
fn plus_one(v: Int) -> Int {
  return v + 1;
}
equiv inc == plus_one forall v: Int where v >= 0;
fn main() -> Int {
  return 0;
}
)";
        const auto ok = verify_program(guarded, "guarded equivalence verifies");
        if (!std::holds_alternative<curlee::verification::Verified>(ok))
        {
            fail("expected a guarded straight-line equivalence to verify");
        }

        const std::string loopy = R"(
fn loop_sum(n: Int) -> Int {
  let t: Int = 0;
  let i: Int = 0;
  while (i < n) [ invariant 0 <= i; decreases n - i; ] {
    t = t + i;
    i = i + 1;
  }
  return t;
}
fn old_sum(n: Int) -> Int {
  return n;
}
equiv loop_sum == old_sum forall n: Int;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(loopy, "loop-bearing equivalence fails closed");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr)
        {
            fail("expected verification to fail closed for loop-bearing equivalence");
        }
        if (!has_message_substr(*diags, "straight-line single-return bodies"))
        {
            fail("expected a straight-line-bodies diagnostic for loop-bearing equivalence");
        }
    }
}

static void added_case_506b()
{
    // #264 M5 form B: `ensures result == old_sum(v)` proves when a ghost
    // reference implementation agrees, and fails with a model when it
    // differs (this reuses the M1 ghost-call machinery).
    {
        const std::string source = R"(
ghost fn old_sum(v: Int) -> Int {
  return v;
}
fn new_sum(v: Int) -> Int
  [ requires v >= 0;
    ensures result == old_sum(v); ] {
  return v;
}
fn main() -> Int {
  return new_sum(3);
}
)";
        const auto verified = verify_program(source, "relational ensures proves");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected ensures result == old_sum(v) to verify");
        }
    }
    {
        const std::string source = R"(
ghost fn old_sum(v: Int) -> Int {
  return v;
}
fn new_sum(v: Int) -> Int
  [ requires v >= 0;
    ensures result == old_sum(v); ] {
  return v + 1;
}
fn main() -> Int {
  return new_sum(3);
}
)";
        const auto verified = verify_program(source, "relational ensures fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr)
        {
            fail("expected verification to fail for a differing implementation");
        }
        if (!has_message_substr(*diags, "ensures clause not satisfied"))
        {
            fail("expected an ensures failure diagnostic for the differing implementation");
        }
    }
}

static void added_case_507()
{
    // #265 M6: an explicit interface seam enforces requires and inherits
    // ensures exactly like a local contract.
    {
        const std::string source = R"(
interface math.seam {
fn double_it(v: Int) -> Int [ requires v >= 0; ensures result == v + v; ];
}
fn main() -> Int {
  let y: Int = double_it(21);
  return y;
}
)";
        // Trusted seam without a merged implementation: interface
        // conformance is not enforced here (see verify_program_unenforced);
        // the call still proves against the seam's own contracts.
        const auto verified =
            verify_program_unenforced(source, "interface seam verifies");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected the interface seam call to verify");
        }
    }
    {
        const std::string source = R"(
interface math.seam {
fn double_it(v: Int) -> Int [ requires v >= 0; ensures result == v + v; ];
}
fn main() -> Int {
  let y: Int = double_it(0 - 1);
  return y;
}
)";
        const auto verified = verify_program_unenforced(
            source, "interface seam requires fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr)
        {
            fail("expected verification to fail for a violated seam requires");
        }
        if (!has_message_substr(*diags, "requires clause not satisfied"))
        {
            fail("expected a requires-not-satisfied diagnostic for the seam");
        }
    }
}

static void added_case_508()
{
    // #265 M6: the uniform contract table indexes entry functions by flat
    // name and seam methods by qualified and flat name.
    {
        const std::string source = R"(
interface math.seam {
fn double_it(v: Int) -> Int [ requires v >= 0; ];
}
fn local_fn(v: Int) -> Int {
  return v;
}
fn main() -> Int {
  return local_fn(1);
}
)";
        auto program = parse_program_or_fail(source, "contract table program");
        const auto table = curlee::verification::build_milestone_contract_table(program);
        const auto local = table.find("local_fn");
        if (local == table.end() || local->second.decl == nullptr ||
            local->second.module != "<entry>")
        {
            fail("expected local_fn in the contract table as <entry>");
        }
        const auto qualified = table.find("math.seam.double_it");
        if (qualified == table.end() || qualified->second.decl == nullptr ||
            qualified->second.module != "math.seam")
        {
            fail("expected math.seam.double_it in the contract table");
        }
        const auto flat = table.find("double_it");
        if (flat == table.end() || flat->second.decl != qualified->second.decl)
        {
            fail("expected the seam method's flat name to alias its qualified entry");
        }
    }
}

static void added_case_509()
{
    // #264 M5 / #247: the solver timeout and unsat-core surface is
    // available and inert by default (no timeout set, no core recorded).
    // Cores come from tracked assumptions only: Z3 4.13.3 reports no core
    // once asserted inequalities participate, so this case keeps exactly
    // one asserted equality and drives the conflict through assumptions.
    {
        curlee::verification::Solver solver;
        if (!solver.unsat_core().empty())
        {
            fail("expected no unsat core before any check");
        }
        solver.set_timeout_ms(5000);
        solver.clear_timeout();
        z3::expr x = solver.context().int_const("x");
        // A plain asserted conflict with the opt-in still off records
        // nothing: the gate is the flag, so no solver core is read.
        solver.add(x == 2);
        solver.add(x == 3);
        if (solver.check() != curlee::verification::CheckResult::Unsat)
        {
            fail("expected x == 2 && x == 3 to be unsat");
        }
        if (!solver.unsat_core().empty())
        {
            fail("expected no unsat core without enable_unsat_core");
        }
    }
    // The opt-in surfaces tracked conflicts. This runs on a fresh solver:
    // Z3 4.13.3 reports no core once asserted inequalities participate,
    // so the tracked conflict stands alone here.
    {
        curlee::verification::Solver solver;
        z3::expr x = solver.context().int_const("x");
        solver.enable_unsat_core();
        solver.assume(x == 1);
        solver.assume(x == 2);
        if (solver.check_with_assumptions() !=
            curlee::verification::CheckResult::Unsat)
        {
            fail("expected the tracked conflict to be unsat");
        }
        if (solver.unsat_core().empty())
        {
            fail("expected a non-empty unsat core once enabled");
        }
        solver.clear_assumptions();
    }
}

static void added_case_510()
{
    // The const unsat_core() overload reports the same gate as the
    // non-const one: empty with no result, empty for an untracked Unsat,
    // and the tracked core otherwise.
    curlee::verification::Solver solver;
    const curlee::verification::Solver& view = solver;
    if (!view.unsat_core().empty())
    {
        fail("expected no core before any check (const)");
    }
    z3::expr x = solver.context().int_const("x");
    solver.assume(x == 1);
    solver.assume(x == 2);
    if (solver.check_with_assumptions() !=
        curlee::verification::CheckResult::Unsat)
    {
        fail("expected the tracked conflict to be unsat (const)");
    }
    if (view.unsat_core().empty())
    {
        fail("expected the tracked core through const access");
    }
    solver.clear_assumptions();
    solver.add(x == 1);
    solver.add(x == 2);
    if (solver.check() != curlee::verification::CheckResult::Unsat)
    {
        fail("expected the asserted conflict to be unsat (const)");
    }
    if (!view.unsat_core().empty())
    {
        fail("expected no core for an untracked Unsat (const)");
    }
}

static void added_case_511()
{
    // #263 M4 lowering arms: a bare state literal lowers to its integer
    // code, while malformed `state(...)` shapes fail closed with
    // span-precise diagnostics instead of reaching the solver.
    {
        const std::string source = R"(
state File { Open, Closed }
fn f(x: Int) -> Int [
  requires x == Open;
] {
  return x;
}
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "bare state literal lowers");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected a bare state literal comparison to verify");
        }
    }
    {
        const std::string source = R"(
state File { Open, Closed }
fn f(g: File<Open>) -> Int [
  requires state(g, g) == Open;
] {
  return 0;
}
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "state arity fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr ||
            !has_message_substr(*diags, "state expects exactly one argument"))
        {
            fail("expected a state-arity diagnostic");
        }
    }
    {
        const std::string source = R"(
state File { Open, Closed }
fn f(g: File<Open>) -> Int [
  requires state(1) == Open;
] {
  return 0;
}
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "state non-name fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr ||
            !has_message_substr(*diags, "state expects a binding name"))
        {
            fail("expected a state-binding-name diagnostic");
        }
    }
    {
        const std::string source = R"(
state File { Open, Closed }
fn f(x: Int) -> Int [
  requires (state(x) == Open) == true;
] {
  return x;
}
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "untracked lowering fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr ||
            !has_message_substr(*diags, "not a state-tracked binding in scope"))
        {
            fail("expected an untracked-binding lowering diagnostic");
        }
    }
    {
        const std::string source = R"(
state File { Open, Closed }
fn f(x: Int) -> Int [
  requires state(x) == Open;
] {
  return x;
}
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "untracked discharge fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr ||
            !has_message_substr(*diags, "not a stateful value in scope"))
        {
            fail("expected an untracked discharge diagnostic");
        }
    }
}

static void added_case_512()
{
    // #264 M5 product arms: Bool parameters lower as Bool proofs, and
    // milestone-rejected shapes still run the product (which reports its
    // own fragment diagnostic).
    {
        const std::string source = R"(
fn a(x: Bool) -> Bool {
  return x;
}
fn b(x: Bool) -> Bool {
  return x;
}
equiv a == b forall x;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "bool equivalence verifies");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected a boolean equivalence to verify");
        }
    }
    {
        // Ghost calls in bodies are outside the milestone fragment, but
        // the product still lowers them against the ghost table.
        const std::string source = R"(
ghost fn g(x: Int) -> Int {
  return x;
}
fn a(x: Int) -> Int {
  return g(x);
}
fn b(x: Int) -> Int {
  return g(x);
}
equiv a == b forall x;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "ghost bodies fail closed");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr || !has_message_substr(*diags, "uses a function call"))
        {
            fail("expected a function-call fragment diagnostic");
        }
    }
    {
        // A guard naming a side-specific parameter lowers on its own
        // side and fails on the other (issue #264 M5).
        const std::string source = R"(
fn a(x: Int) -> Int {
  return x + 1;
}
fn b(y: Int) -> Int {
  return y + 1;
}
equiv a == b forall v where x >= 0;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "side-specific guard fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr ||
            !has_message_substr(*diags, "unknown predicate name 'x'"))
        {
            fail("expected an unknown-guard-name diagnostic");
        }
    }
    {
        // A non-Bool guard fails the sort check on both sides (issue #264).
        const std::string source = R"(
fn a(x: Int) -> Int {
  return x + 1;
}
fn b(x: Int) -> Int {
  return x + 1;
}
equiv a == b forall v where x + 1;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "non-bool guard fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr ||
            !has_message_substr(*diags, "must resolve to Bool"))
        {
            fail("expected a non-Bool guard diagnostic");
        }
    }
    {
        // Division is outside the total fragment (issue #264 M5): the
        // product reports it even though the milestone finds the diff.
        const std::string source = R"(
fn a(x: Int, y: Int) -> Int {
  return x + y;
}
fn b(x: Int, y: Int) -> Int {
  return x / y;
}
equiv a == b forall v, w;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "division is not total");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr ||
            !has_message_substr(*diags, "requires total expression bodies"))
        {
            fail("expected a total-expression diagnostic");
        }
    }
}

static void added_case_513()
{
    // #263 M4 assignment retracking: a tracked name aliases the source
    // symbol, and self-assignment is a no-op (surface programs for the
    // verifier's name-assignment arms).
    {
        const std::string source = R"(
state File { Open, Closed }
extern fn open_raw() -> File<Open>;
extern fn close(f: File<Open>) -> File<Closed>;
fn main() -> Int {
  let f: File<Open> = open_raw();
  let h: File<Open> = open_raw();
  let k: File<Open> = open_raw();
  let n: Int = 0;
  n = n + 1;
  f = h;
  f = f;
  let g: File<Closed> = close(f);
  g = close(k);
  return n;
}
)";
        const auto verified = verify_program(source, "name retracking verifies");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected name-assignment retracking to verify");
        }
    }
    // #263 M4 stateful return of a tracked name: `result` aliases the
    // returned binding's symbol for the ensures lowering below.
    {
        const std::string source = R"(
state File { Open, Closed }
extern fn open_raw() -> File<Open>;
fn close(f: File<Open>) -> File<Closed> [
  requires state(f) == Open;
  ensures state(f) == Closed;
] {
  return f;
}
fn wrap(f: File<Open>) -> File<Closed> [
  requires state(f) == Open;
  ensures state(f) == Closed;
] {
  return close(f);
}
fn main() -> Int {
  let f: File<Open> = open_raw();
  let g: File<Closed> = wrap(f);
  return 0;
}
)";
        const auto verified = verify_program(source, "stateful returns verify");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected stateful returns to verify");
        }
    }
}

static void added_case_514()
{
    // #266 milestone shapes: extern, float, struct and slice signatures
    // are rejected with their own diagnostics; fixed arrays, &mut
    // arrays, U8 and refined parameters verify through the executor.
    {
        const std::string source = R"(
extern fn a(x: Int) -> Int;
extern fn b(x: Int) -> Int;
equiv a == b forall x;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "extern equiv fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr ||
            !has_message_substr(*diags, "an extern function body is assumed"))
        {
            fail("expected an extern equiv diagnostic");
        }
    }
    {
        const std::string source = R"(
fn a(x: F32) -> F32 {
  return x;
}
fn b(x: F32) -> F32 {
  return x;
}
equiv a == b forall x;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "float equiv fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr ||
            !has_message_substr(*diags, "floating-point signatures"))
        {
            fail("expected a float equiv diagnostic");
        }
    }
    {
        const std::string source = R"(
struct P { x: Int; }
fn a(s: P) -> Int {
  return 0;
}
fn b(s: P) -> Int {
  return 0;
}
equiv a == b forall v;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "struct param equiv fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr ||
            !has_message_substr(*diags, "over this parameter type"))
        {
            fail("expected a struct-param equiv diagnostic");
        }
    }
    {
        const std::string source = R"(
fn a(x: &[Int]) -> Int {
  return 0;
}
fn b(x: &[Int]) -> Int {
  return 0;
}
equiv a == b forall v;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "slice param equiv fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr ||
            !has_message_substr(*diags, "over this array parameter type"))
        {
            fail("expected a slice-param equiv diagnostic");
        }
    }
    {
        const std::string source = R"(
struct P { x: Int; }
fn a() -> P {
  return P{x: 0};
}
fn b() -> P {
  return P{x: 0};
}
equiv a == b;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "struct return equiv fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr ||
            !has_message_substr(*diags, "over this return type"))
        {
            fail("expected a struct-return equiv diagnostic");
        }
    }
    {
        const std::string source = R"(
fn asum(a: &[Int; 4]) -> Int {
  return a[0] + a[1] + a[2] + a[3];
}
fn bsum(a: &[Int; 4]) -> Int {
  return a[0] + a[1] + a[2] + a[3];
}
equiv asum == bsum forall v;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "array param equiv verifies");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected a fixed-array equivalence to verify");
        }
    }
    {
        const std::string source = R"(
fn azero(a: &mut [Int; 4]) -> Unit {
  a[0] = 0;
  a[1] = 0;
  a[2] = 0;
  a[3] = 0;
  return;
}
fn bzero(a: &mut [Int; 4]) -> Unit {
  a[0] = 0;
  a[1] = 0;
  a[2] = 0;
  a[3] = 0;
  return;
}
equiv azero == bzero forall v;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "mut array equiv verifies");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected a &mut-array equivalence to verify");
        }
    }
    {
        const std::string source = R"(
fn a(x: U8) -> U8 {
  return x;
}
fn b(x: U8) -> U8 {
  return x;
}
equiv a == b forall v;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "u8 equiv verifies");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected a U8 equivalence to verify");
        }
    }
    {
        const std::string source = R"(
fn a(x: Int where x >= 0) -> Int {
  return x + 1;
}
fn b(x: Int where x >= 0) -> Int {
  return x + 1;
}
equiv a == b forall v;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "refined param equiv verifies");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected a refined-parameter equivalence to verify");
        }
    }
    {
        const std::string source = R"(
fn a() -> Unit {
  return;
}
fn b() -> Unit {
  return;
}
equiv a == b;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "unit equiv fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr ||
            !has_message_substr(*diags, "no observable output to compare"))
        {
            fail("expected a no-observable-output diagnostic");
        }
    }
}

static void added_case_515()
{
    // #266 milestone executor arms: global reads, block bodies,
    // guards over array bounds, ghost snapshots, and side failures.
    {
        const std::string source = R"(
static c: Int = 5;
fn a(x: Int) -> Int {
  return x + c;
}
fn b(x: Int) -> Int {
  return x + c;
}
equiv a == b forall v;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "global read equiv fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr ||
            !has_message_substr(*diags, "reads module-level state"))
        {
            fail("expected a module-state equiv diagnostic");
        }
    }
    {
        const std::string source = R"(
fn a(x: Int) -> Int {
  return x + 1;
}
fn b(x: Int) -> Int {
  let y: Int = x;
  while (true) {
    y = y + 1;
  }
  return y;
}
equiv a == b forall v;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "rhs loop equiv fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr || !has_message_substr(*diags, "'b' uses a loop"))
        {
            fail("expected a rhs-loop equiv diagnostic");
        }
    }
    {
        const std::string source = R"(
fn asum(a: &[Int; 4]) -> Int {
  return a[0];
}
fn bsum(a: &[Int; 4]) -> Int {
  return a[0];
}
equiv asum == bsum forall v where v >= 0;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "array guard equiv fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr ||
            !has_message_substr(*diags, "unknown predicate name 'v'"))
        {
            fail("expected an array-guard equiv diagnostic");
        }
    }
    {
        // Contract snapshots lower in the milestone executor (which proves
        // this), but the narrower M5 product only models ghost-function
        // calls and fails closed here.
        const std::string source = R"(
fn a(x: Int) -> Int [
  ghost let g: Int = x;
] {
  return x + g;
}
fn b(x: Int) -> Int {
  return x + x;
}
equiv a == b forall v;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "snapshot equiv fails closed");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr ||
            !has_message_substr(*diags, "requires total expression bodies"))
        {
            fail("expected a total-expression diagnostic for snapshots");
        }
    }
    {
        const std::string source = R"(
fn a(x: Int) -> Int [
  requires x >= 0;
] {
  return x + 1;
}
fn b(x: Int) -> Int [
  requires x >= 0;
] {
  return x + 1;
}
equiv a == b forall v;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "requires equiv verifies");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected a requires-carrying equivalence to verify");
        }
    }
    {
        const std::string source = R"(
fn a(x: Int) -> Int {
  {
    return x + 1;
  }
}
fn b(x: Int) -> Int {
  return x + 1;
}
equiv a == b forall v;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "block body equiv fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr || !has_message_substr(*diags, "nested block"))
        {
            fail("expected a nested-block equiv diagnostic");
        }
    }
    {
        const std::string source = R"(
fn a(x: Int) -> Int {
  let y: Int = x;
}
fn b(x: Int) -> Int {
  return x;
}
equiv a == b forall v;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "return-less equiv fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr ||
            !has_message_substr(*diags, "could not determine a return value"))
        {
            fail("expected a missing-return equiv diagnostic");
        }
    }
    {
        const std::string source = R"(
fn a(x: Bool) -> Bool {
  return x;
}
fn b(x: Bool) -> Bool {
  return x;
}
equiv a == b forall v where v;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "bool guard equiv verifies");
        if (!std::holds_alternative<curlee::verification::Verified>(verified))
        {
            fail("expected a bool-guard equivalence to verify");
        }
    }
    {
        // Two violating ghost snapshots: the second takes the
        // already-found early exit (issue #264).
        const std::string source = R"(
fn h(x: Int) -> Int {
  return x;
}
fn k(x: Int) -> Int {
  return x;
}
fn a(x: Int) -> Int [
  ghost let g: Int = h(x);
  ghost let q: Int = k(x);
] {
  return x + g + q;
}
fn b(x: Int) -> Int {
  return x + x + x;
}
equiv a == b forall v;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "snapshot calls fail");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr || !has_message_substr(*diags, "uses a function call"))
        {
            fail("expected a function-call diagnostic for snapshots");
        }
    }
}

static void added_case_516()
{
    // #266 executor statement arms: body ghost snapshots, assignments
    // and bare expressions run through the executor (the narrower M5
    // product still fails closed on them).
    {
        const std::string source = R"(
fn a(x: Int) -> Int {
  ghost let g: Int = x;
  return x + g;
}
fn b(x: Int) -> Int {
  return x + x;
}
equiv a == b forall v;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "body snapshot fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr ||
            !has_message_substr(*diags, "requires straight-line single-return bodies"))
        {
            fail("expected a straight-line diagnostic for body snapshots");
        }
    }
    {
        const std::string source = R"(
fn a(x: Int) -> Int {
  let y: Int = x;
  y = y + 1;
  return y;
}
fn b(x: Int) -> Int {
  return x + 1;
}
equiv a == b forall v;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "assign body fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr ||
            !has_message_substr(*diags, "requires straight-line single-return bodies"))
        {
            fail("expected a straight-line diagnostic for assignments");
        }
    }
    {
        const std::string source = R"(
fn a(x: Int) -> Int {
  x + 1;
  return x + 1;
}
fn b(x: Int) -> Int {
  return x + 1;
}
equiv a == b forall v;
fn main() -> Int {
  return 0;
}
)";
        const auto verified = verify_program(source, "expr body fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr ||
            !has_message_substr(*diags, "requires straight-line single-return bodies"))
        {
            fail("expected a straight-line diagnostic for bare expressions");
        }
    }
}

void run_added_verification_checker_cases_6()
{
    added_case_501();
    added_case_502();
    added_case_503();
    added_case_504();
    added_case_505();
    added_case_506();
    added_case_506b();
    added_case_507();
    added_case_508();
    added_case_509();
    added_case_510();
    added_case_511();
    added_case_512();
    added_case_513();
    added_case_514();
    added_case_515();
    added_case_516();
}
