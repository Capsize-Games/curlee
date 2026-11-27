// SPDX-License-Identifier: Apache-2.0
#include "verification_checker_test_support.h"
using namespace checker_test_support;

// Zero-external-test epic, issues #263/#264/#265: second coverage wave
// for src/verification/checker.cpp. Each case drives the full parse ->
// type-check -> verify pipeline for one acceptance behavior, pairing
// proving and failing shapes so both outcomes of the touched checker
// branches execute. Only diagnostic substrings with precedent in the
// earlier checker suites are asserted.

static void added_case_517()
{
    // #263/#264: `old(...)` in a failing ensures renders through the
    // PredOld formatter and the Old collect/walk arms, then fails.
    {
        const std::string source = R"(
fn bump(x: Int) -> Int [ ensures result == old(x) + 1; ] {
  return x;
}
fn main() -> Int {
  return bump(3);
}
)";
        const auto verified = verify_program(source, "old ensures fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr)
        {
            fail("expected verification to fail for old ensures");
        }
        if (!has_message_substr(*diags, "ensures clause not satisfied"))
        {
            fail("expected an ensures failure for old ensures");
        }
    }
}

static void added_case_518()
{
    // Partner: the same `old(...)` ensures proves, covering the
    // satisfied branch of the Old lowering/discharge region.
    {
        const std::string source = R"(
fn bump(x: Int) -> Int [ ensures result == old(x) + 1; ] {
  return x + 1;
}
fn main() -> Int {
  return bump(3);
}
)";
        const auto verified = verify_program(source, "old ensures proves");
        if (!std::holds_alternative<curlee::verification::Verified>(
                verified))
        {
            fail("expected old ensures to verify");
        }
    }
}

static void added_case_519()
{
    // A failing struct-member ensures renders `p.x` through the
    // PredMember formatter and the Member collect/walk arms.
    {
        const std::string source = R"(
struct Pt { x: Int; }
fn next(p: Pt) -> Int [
  requires p.x >= 0;
  ensures result == p.x + 1;
] {
  return p.x;
}
fn main() -> Int {
  return next(Pt{x: 1});
}
)";
        const auto verified =
            verify_program(source, "member ensures fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr)
        {
            fail("expected verification to fail for member ensures");
        }
        if (!has_message_substr(*diags, "ensures clause not satisfied"))
        {
            fail("expected an ensures failure for member ensures");
        }
    }
}

static void added_case_520()
{
    // Partner: the member ensures proves.
    {
        const std::string source = R"(
struct Pt { x: Int; }
fn next(p: Pt) -> Int [
  requires p.x >= 0;
  ensures result == p.x + 1;
] {
  return p.x + 1;
}
fn main() -> Int {
  return next(Pt{x: 1});
}
)";
        const auto verified =
            verify_program(source, "member ensures proves");
        if (!std::holds_alternative<curlee::verification::Verified>(
                verified))
        {
            fail("expected member ensures to verify");
        }
    }
}

static void added_case_521()
{
    // A failing ghost-call requires walks the Call collect/multi arms
    // and reports the model-built diagnostic.
    {
        const std::string source = R"(
ghost fn pos(x: Int) -> Bool {
  return x >= 0;
}
fn f(x: Int) -> Int [ requires pos(x); ensures result == x; ] {
  return x;
}
fn main() -> Int {
  return f(0 - 1);
}
)";
        const auto verified =
            verify_program(source, "ghost call requires fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr)
        {
            fail("expected verification to fail for ghost requires");
        }
        if (!has_message_substr(*diags, "requires clause not satisfied"))
        {
            fail("expected a requires failure for ghost requires");
        }
    }
}

static void added_case_522()
{
    // Partner: the ghost-call requires proves at a good call site.
    {
        const std::string source = R"(
ghost fn pos(x: Int) -> Bool {
  return x >= 0;
}
fn f(x: Int) -> Int [ requires pos(x); ensures result == x; ] {
  return x;
}
fn main() -> Int {
  return f(3);
}
)";
        const auto verified =
            verify_program(source, "ghost call requires proves");
        if (!std::holds_alternative<curlee::verification::Verified>(
                verified))
        {
            fail("expected ghost call requires to verify");
        }
    }
}

static void added_case_523()
{
    // A failing `forall` requires walks the Forall collect/multi arms.
    {
        const std::string source = R"(
fn f(x: Int) -> Int [
  requires forall v in 0..3: v > 1;
  ensures result == x;
] {
  return x;
}
fn main() -> Int {
  return f(0);
}
)";
        const auto verified =
            verify_program(source, "forall requires fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr)
        {
            fail("expected verification to fail for forall requires");
        }
        if (!has_message_substr(*diags, "requires clause not satisfied"))
        {
            fail("expected a requires failure for forall requires");
        }
    }
}

static void added_case_524()
{
    // #263 M4: the reversed `Open == state(f)` order proves through the
    // right-hand state-call arm.
    {
        const std::string source = R"(
state File { Open, Closed }
extern fn open_raw() -> File<Open>;
extern fn is_open2(f: File<Open>) -> Bool [
  requires Open == state(f);
  ensures result == true;
];
fn main() -> Int {
  let f: File<Open> = open_raw();
  let b: Bool = is_open2(f);
  if (b) { return 1; }
  return 0;
}
)";
        const auto verified =
            verify_program(source, "reversed state predicate proves");
        if (!std::holds_alternative<curlee::verification::Verified>(
                verified))
        {
            fail("expected reversed state predicate to verify");
        }
    }
}

static void added_case_525()
{
    // The negated reversed order `Closed != state(f)` proves for an
    // Open binding, covering the negated comparison arms.
    {
        const std::string source = R"(
state File { Open, Closed }
extern fn open_raw() -> File<Open>;
extern fn is_open3(f: File<Open>) -> Bool [
  requires Closed != state(f);
  ensures result == true;
];
fn main() -> Int {
  let f: File<Open> = open_raw();
  let b: Bool = is_open3(f);
  if (b) { return 1; }
  return 0;
}
)";
        const auto verified =
            verify_program(source, "negated state predicate proves");
        if (!std::holds_alternative<curlee::verification::Verified>(
                verified))
        {
            fail("expected negated state predicate to verify");
        }
    }
}

static void added_case_526()
{
    // The negated order fails with the state-of diagnostic when the
    // binding is in the excluded state.
    {
        const std::string source = R"(
state File { Open, Closed }
extern fn open_raw() -> File<Open>;
extern fn is_closed2(f: File<Open>) -> Bool [
  requires state(f) != Open;
  ensures result == true;
];
fn main() -> Int {
  let f: File<Open> = open_raw();
  let b: Bool = is_closed2(f);
  if (b) { return 1; }
  return 0;
}
)";
        const auto verified =
            verify_program(source, "negated state predicate fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr)
        {
            fail("expected verification to fail for negated state");
        }
        if (!has_message_substr(*diags, "clause not satisfied (state of"))
        {
            fail("expected a state-of diagnostic for negated state");
        }
    }
}

static void added_case_527()
{
    // Call-site transition with a mixed signature: the Int parameter
    // takes the non-stateful continue arm while the nested call result
    // takes the non-name-argument continue arm, and the Closed result
    // proves the later requires.
    {
        const std::string source = R"(
state File { Open, Closed }
extern fn open_raw() -> File<Open>;
extern fn close2(f: File<Open>, n: Int) -> File<Closed>;
extern fn is_closed(f: File<Closed>) -> Bool [
  requires state(f) == Closed;
  ensures result == true;
];
fn main() -> Int {
  let g: File<Closed> = close2(open_raw(), 0);
  let b: Bool = is_closed(g);
  if (b) { return 1; }
  return 0;
}
)";
        const auto verified =
            verify_program(source, "mixed transition verifies");
        if (!std::holds_alternative<curlee::verification::Verified>(
                verified))
        {
            fail("expected mixed transition to verify");
        }
    }
}

static void added_case_528()
{
    // Float branch conditions lower through the float-condition facts
    // on both the taken and the denied side; the Int branches cover
    // the non-float outcome of the same dispatch.
    {
        const std::string source = R"(
fn f(x: F32, y: F32) -> Int {
  if (x < y) {
    return 1;
  }
  return 0;
}
fn g(x: Int) -> Int {
  if (x > 0) {
    return 1;
  }
  return 0;
}
fn main() -> Int {
  return f(1.5, 2.5) + f(2.5, 1.5) + g(1) + g(0 - 1);
}
)";
        const auto verified =
            verify_program(source, "float and int branches verify");
        if (!std::holds_alternative<curlee::verification::Verified>(
                verified))
        {
            fail("expected float and int branches to verify");
        }
    }
}

static void added_case_529()
{
    // Call arguments and a return built from a module-level static
    // walk the group/unary/binary/index global-read arms: `(g)`,
    // `!b`, `g + 1`, `0 - g`, `a[g - 5]`, and `return g + 1`.
    {
        const std::string source = R"(
static g: Int = 5;
static b: Bool = true;
fn id(x: Int) -> Int {
  return x;
}
fn idb(x: Bool) -> Bool {
  return x;
}
fn get() -> Int {
  return g + 1;
}
fn main() -> Int {
  let a: [Int; 4] = [1, 2, 3, 4];
  let t: Int = id(g + 1) + id((g)) + id(0 - g);
  if (idb(!b)) {
    if (g == 5) {
      return t + id(a[g - 5]) + get();
    }
    return t;
  }
  return t;
}
)";
        const auto verified =
            verify_program(source, "global reads verify");
        if (!std::holds_alternative<curlee::verification::Verified>(
                verified))
        {
            fail("expected global reads to verify");
        }
    }
}

static void added_case_530()
{
    // The callee names the static only in its contract, which the
    // syntactic type-checker rule misses, so the verifier reports the
    // `&mut` aliasing diagnostic with the "names" wording.
    {
        const std::string source = R"(
static a: [Int; 2] = [0; 2];
fn r(x: &mut [Int; 2]) -> Int [ requires a[0] >= 0; ] {
  return x[0];
}
fn main() -> Int {
  return r(&mut a);
}
)";
        const auto verified =
            verify_program(source, "mut aliasing fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr)
        {
            fail("expected verification to fail for mut aliasing");
        }
        if (!has_message_substr(
                *diags, "is passed by &mut to a function that also names"))
        {
            fail("expected a names-aliasing diagnostic");
        }
    }
}

static void added_case_531()
{
    // The `&` (read-only) partner: the callee body writes the static,
    // so the verifier reports the "writes" wording.
    {
        const std::string source = R"(
static a: [Int; 2] = [0; 2];
fn w(x: &[Int; 2]) -> Int {
  a[0] = x[0];
  return a[1];
}
fn main() -> Int {
  return w(&a);
}
)";
        const auto verified =
            verify_program(source, "ref aliasing fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr)
        {
            fail("expected verification to fail for ref aliasing");
        }
        if (!has_message_substr(
                *diags, "is passed by & to a function that also writes"))
        {
            fail("expected a writes-aliasing diagnostic");
        }
    }
}

static void added_case_532()
{
    // An unprovable narrowing store fails with the range diagnostic
    // and is recorded in the out-parameter narrowing stores.
    {
        const std::string source = R"(
fn f(v: Int) -> Int {
  let t: [U8; 4] = [0; 4];
  t[0] = v;
  return t[0];
}
fn main() -> Int {
  return f(300);
}
)";
        auto program = parse_program_or_fail(source, "narrowing fail");
        const auto typed = curlee::types::type_check(program);
        if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                typed))
        {
            fail("expected type checking to succeed for narrowing fail");
        }
        const auto& type_info =
            std::get<curlee::types::TypeInfo>(typed);
        std::vector<curlee::verification::UnprovenNarrowingStore> out;
        const auto verified = curlee::verification::verify(
            program, type_info, nullptr, nullptr, &out);
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr)
        {
            fail("expected verification to fail for narrowing fail");
        }
        if (!has_message_substr(*diags, "narrowing store out of range"))
        {
            fail("expected a narrowing diagnostic for narrowing fail");
        }
        if (out.empty())
        {
            fail("expected the narrowing store to be recorded");
        }
    }
}

static void added_case_533()
{
    // Partner: a fitting constant store and a requires-proven
    // symbolic store verify with no recorded narrowing stores.
    {
        const std::string constant = R"(
fn f(v: Int) -> Int {
  let t: [U8; 4] = [0; 4];
  t[0] = 5;
  return t[0];
}
fn main() -> Int {
  return f(300);
}
)";
        auto program = parse_program_or_fail(constant, "narrowing fit");
        const auto typed = curlee::types::type_check(program);
        if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                typed))
        {
            fail("expected type checking to succeed for narrowing fit");
        }
        const auto& type_info =
            std::get<curlee::types::TypeInfo>(typed);
        std::vector<curlee::verification::UnprovenNarrowingStore> out;
        const auto first = curlee::verification::verify(
            program, type_info, nullptr, nullptr, &out);
        if (!std::holds_alternative<curlee::verification::Verified>(first))
        {
            fail("expected the fitting store to verify");
        }
        if (!out.empty())
        {
            fail("expected no recorded store for the fitting store");
        }
    }
    {
        const std::string source = R"(
fn f(v: Int) -> Int [ requires 0 <= v && v <= 255; ] {
  let t: [U8; 4] = [0; 4];
  t[0] = v;
  return t[0];
}
fn main() -> Int {
  return f(200);
}
)";
        auto program = parse_program_or_fail(source, "narrowing proven");
        const auto typed = curlee::types::type_check(program);
        if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                typed))
        {
            fail("expected type checking to succeed for narrowing proven");
        }
        const auto& type_info =
            std::get<curlee::types::TypeInfo>(typed);
        std::vector<curlee::verification::UnprovenNarrowingStore> out;
        const auto verified = curlee::verification::verify(
            program, type_info, nullptr, nullptr, &out);
        if (!std::holds_alternative<curlee::verification::Verified>(
                verified))
        {
            fail("expected the proven store to verify");
        }
        if (!out.empty())
        {
            fail("expected no recorded store for the proven store");
        }
    }
}

static void added_case_534()
{
    // A loop body with a ghost let, a nested block, and both if
    // branches recurses through the assigned/declared-name walkers
    // and the mut-ref scan, then verifies.
    {
        const std::string source = R"(
fn f(n: Int) -> Int [ requires n >= 0; ensures result >= 0; ] {
  let t: Int = 0;
  let i: Int = 0;
  while (i < n) [
    invariant 0 <= i && i <= n && t >= 0;
    decreases n - i;
  ] {
    ghost let g: Int = i;
    {
      t = t + g;
    }
    if (i == 0) {
      t = t + 1;
    } else {
      t = t + 2;
    }
    i = i + 1;
  }
  return t;
}
fn main() -> Int {
  return f(3);
}
)";
        const auto verified =
            verify_program(source, "loop shapes verify");
        if (!std::holds_alternative<curlee::verification::Verified>(
                verified))
        {
            fail("expected loop shapes to verify");
        }
    }
}

static void added_case_535()
{
    // A loop that breaks an invariant static's range reports the
    // preservation failure with the declared-here note.
    {
        const std::string source = R"(
static level: [Int; 4] = [0; 4]
  invariant forall i in 0..4: 0 <= level[i] && level[i] <= 100;
fn main() -> Int {
  let i: Int = 0;
  while (i < 4) [ invariant 0 <= i && i <= 4; decreases 4 - i; ] {
    level[i] = 200;
    i = i + 1;
  }
  return 0;
}
)";
        const auto verified =
            verify_program(source, "static invariant loop fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr)
        {
            fail("expected verification to fail for the loop");
        }
        if (!has_message_substr(*diags, "may not be kept by an iteration"))
        {
            fail("expected a preservation failure for the loop");
        }
        if (!any_note_has_substr(*diags, "is declared here"))
        {
            fail("expected a declared-here note for the loop");
        }
    }
}

static void added_case_536()
{
    // #265 M6: an interface entry requires that lowers nowhere (an
    // untracked `state(...)` shape) fails entry conformance.
    {
        const std::string source = R"(
state File { Open, Closed }
interface m {
  fn get(x: Int) -> Int [
    requires state(x) == Open;
    ensures result >= 0;
  ];
}
fn get(x: Int) -> Int [
  requires x >= 0;
  ensures result >= 0;
] {
  return x;
}
fn main() -> Int {
  return get(1);
}
)";
        const auto verified =
            verify_program(source, "entry requires lowering fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr)
        {
            fail("expected verification to fail for entry requires");
        }
        if (!has_message_substr(*diags,
                                "not a state-tracked binding in scope"))
        {
            fail("expected an untracked-state diagnostic for entry requires");
        }
    }
}

static void added_case_537()
{
    // Partner: an implementation ensures with the same untracked
    // shape fails implementation conformance.
    {
        const std::string source = R"(
state File { Open, Closed }
interface m {
  fn get(x: Int) -> Int [
    requires x >= 0;
    ensures result >= 0;
  ];
}
fn get(x: Int) -> Int [
  requires x >= 0;
  ensures state(x) == Open;
] {
  return x;
}
fn main() -> Int {
  return get(1);
}
)";
        const auto verified =
            verify_program(source, "impl ensures lowering fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr)
        {
            fail("expected verification to fail for impl ensures");
        }
        if (!has_message_substr(*diags,
                                "not a state-tracked binding in scope"))
        {
            fail("expected an untracked-state diagnostic for impl ensures");
        }
    }
}

static void added_case_538()
{
    // Partner: an interface entry ensures with the untracked shape
    // fails entry-ensures conformance while the impl is clean.
    {
        const std::string source = R"(
state File { Open, Closed }
interface m {
  fn get(x: Int) -> Int [
    requires x >= 0;
    ensures state(x) == Open;
  ];
}
fn get(x: Int) -> Int [
  requires x >= 0;
  ensures result >= 0;
] {
  return x;
}
fn main() -> Int {
  return get(1);
}
)";
        const auto verified =
            verify_program(source, "entry ensures lowering fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr)
        {
            fail("expected verification to fail for entry ensures");
        }
        if (!has_message_substr(*diags,
                                "not a state-tracked binding in scope"))
        {
            fail("expected an untracked-state diagnostic for entry ensures");
        }
    }
}

static void added_case_539()
{
    // A struct-returning interface seam takes the non-scalar early
    // return: no conformance proof is attempted and the program
    // verifies.
    {
        const std::string source = R"(
struct Pt { x: Int; }
interface m {
  fn mk(v: Int) -> Pt;
}
fn mk(v: Int) -> Pt {
  return Pt{x: v};
}
fn main() -> Int {
  return 0;
}
)";
        const auto verified =
            verify_program(source, "struct seam verifies");
        if (!std::holds_alternative<curlee::verification::Verified>(
                verified))
        {
            fail("expected struct seam to verify");
        }
    }
}

static void added_case_540()
{
    // An unlowerable `fuel` bound (a call to a non-ghost function)
    // fails the fuel obligation with its own diagnostic.
    {
        const std::string source = R"(
fn h(x: Int) -> Int {
  return x;
}
fn f(n: Int) -> Int [ fuel h(n); ] {
  return n;
}
fn main() -> Int {
  return f(1);
}
)";
        const auto verified =
            verify_program(source, "fuel bound lowering fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr)
        {
            fail("expected verification to fail for fuel bound");
        }
        if (!has_message_substr(*diags, "unknown ghost function 'h'"))
        {
            fail("expected an unknown-ghost diagnostic for fuel bound");
        }
    }
}

static void added_case_541()
{
    // Struct-parameter equivalence fails in both checkers: the
    // milestone message and the legacy missing-signature message.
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
        const auto verified =
            verify_program(source, "struct equiv fails twice");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr)
        {
            fail("expected verification to fail for struct equiv");
        }
        if (!has_message_substr(*diags, "over this parameter type"))
        {
            fail("expected a parameter-type diagnostic");
        }
    }
    // Unsupported (non-scalar) signatures fall through the milestone
    // gate to the legacy contract-table lookup, which reports the
    // missing supported signature.
    {
        const std::string source = R"(
fn a(s: String) -> Int {
  return 0;
}
fn b(s: String) -> Int {
  return 0;
}
equiv a == b forall v;
fn main() -> Int {
  return 0;
}
)";
        const auto verified =
            verify_program(source, "unsupported signatures fail");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr)
        {
            fail("expected verification to fail for String equiv");
        }
        if (!has_message_substr(*diags, "must have supported signatures"))
        {
            fail("expected a missing-signature diagnostic");
        }
    }
}

static void added_case_542()
{
    // #264 M5: straight-line `let` bodies with a shared guard prove
    // relationally through the executor path.
    {
        const std::string source = R"(
fn a(x: Int) -> Int {
  let y: Int = x + 1;
  return y + 1;
}
fn b(x: Int) -> Int {
  let z: Int = x + 1;
  return z + 1;
}
equiv a == b forall v where v >= 0;
fn main() -> Int {
  return 0;
}
)";
        const auto verified =
            verify_program(source, "guarded let equiv verifies");
        if (!std::holds_alternative<curlee::verification::Verified>(
                verified))
        {
            fail("expected guarded let equiv to verify");
        }
    }
}

static void added_case_543()
{
    // Taking the same address twice hits the cached `addr_of` arm on
    // the second call.
    {
        const std::string source = R"(
fn id(x: Int) -> Int {
  return x;
}
fn main(pm: cap phys.mem) -> Int {
  let buf: [Int; 4] = [1, 2, 3, 4];
  unsafe {
    return id(addr_of(buf)) + id(addr_of(buf));
  }
}
)";
        const auto verified =
            verify_program(source, "double addr_of verifies");
        if (!std::holds_alternative<curlee::verification::Verified>(
                verified))
        {
            fail("expected double addr_of to verify");
        }
    }
}

static void added_case_544()
{
    // A guard naming a side-specific parameter fails on the other
    // side with the unknown-predicate diagnostic.
    {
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
        const auto verified =
            verify_program(source, "side-specific guard fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr)
        {
            fail("expected verification to fail for the guard");
        }
        if (!has_message_substr(*diags, "unknown predicate name 'x'"))
        {
            fail("expected an unknown-guard-name diagnostic");
        }
    }
}

static void added_case_545()
{
    // A non-Bool guard fails the sort check.
    {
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
        const auto verified =
            verify_program(source, "non-bool guard fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr)
        {
            fail("expected verification to fail for non-bool guard");
        }
        if (!has_message_substr(*diags, "must resolve to Bool"))
        {
            fail("expected a non-Bool guard diagnostic");
        }
    }
}

static void added_case_546()
{
    // A stateful return with no stateful parameters takes the early
    // return in the return-point transition, so the `result` state
    // never binds and the ensures discharge fails closed.
    {
        const std::string source = R"(
state File { Open, Closed }
extern fn open_raw() -> File<Open>;
extern fn close(f: File<Open>) -> File<Closed>;
fn mk() -> File<Closed> [
  requires true;
  ensures state(result) == Closed;
] {
  return close(open_raw());
}
fn main() -> Int {
  let g: File<Closed> = mk();
  return 0;
}
)";
        const auto verified =
            verify_program(source, "stateless return transition fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr)
        {
            fail("expected verification to fail for the transition");
        }
        if (!has_message_substr(*diags, "not a stateful value in scope"))
        {
            fail("expected an untracked-state diagnostic");
        }
    }
}

static void added_case_547()
{
    // A Unit function with a trivial ensures takes the no-return-type
    // early return in the return-point transition and verifies.
    {
        const std::string source = R"(
fn u() -> Unit [ ensures true; ] {
  return;
}
fn main() -> Int {
  u();
  return 0;
}
)";
        const auto verified =
            verify_program(source, "unit transition verifies");
        if (!std::holds_alternative<curlee::verification::Verified>(
                verified))
        {
            fail("expected unit transition to verify");
        }
    }
}

static void added_case_548()
{
    // A store whose value lowers nowhere diagnostic: an unmodelled
    // call result stored into an array element reports the call
    // diagnostic at the store.
    {
        const std::string source = R"(
fn f(x: Int) -> Int {
  return x;
}
fn main() -> Int {
  let a: [Int; 2] = [1, 2];
  a[0] = f(1);
  return a[0];
}
)";
        const auto verified =
            verify_program(source, "call store fails");
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&verified);
        if (diags == nullptr)
        {
            fail("expected verification to fail for call store");
        }
        if (!has_message_substr(*diags, "calls are not supported"))
        {
            fail("expected a calls diagnostic for call store");
        }
    }
}

void run_added_verification_checker_cases_7()
{
    added_case_517();
    added_case_518();
    added_case_519();
    added_case_520();
    added_case_521();
    added_case_522();
    added_case_523();
    added_case_524();
    added_case_525();
    added_case_526();
    added_case_527();
    added_case_528();
    added_case_529();
    added_case_530();
    added_case_531();
    added_case_532();
    added_case_533();
    added_case_534();
    added_case_535();
    added_case_536();
    added_case_537();
    added_case_538();
    added_case_539();
    added_case_540();
    added_case_541();
    added_case_542();
    added_case_543();
    added_case_544();
    added_case_545();
    added_case_546();
    added_case_547();
    added_case_548();
}

int main()
{
    run_added_verification_checker_cases_7();
    std::cout << "verification_checker_cases_7: all passed\n";
    return 0;
}
