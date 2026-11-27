# Memory-safety verification architecture

This is the historical language roadmap. Owner priority revision, October 28,
2026: delivery follows the [deployment plan](private deployment plan, retained outside this repository)
and [unchanged release gate](private deployment plan, retained outside this repository).
Optional compiler features are deferred from that image's critical path.
Implementation remains paused; this roadmap does not authorize resumption.
The feature-state observations below predate the current implementation work.

Target: close the gaps in `docs/Verification-Scope.md` without breaking
`no proof, no run` or the decidable fragment.

## What exists today

- Fixed-size array spatial safety: every read proves `0 <= i < N` in Z3.
- Static invariants, frame clauses, `modifies` for statics.
- `addr_of` for one owned array, opaque value, no arithmetic.
- Typestate/linear (#263), equivalence (#264), composition (#265) already
  tracked. This plan does not duplicate them.

## Gaps and solutions

### 1. Integer overflow soundness

Gap: contracts use unbounded `Int`; runtime wraps at 64 bit.
`docs/Verification-Scope.md` warns not to rely on overflow proofs.
Fix: add wrapping-strict mode. Every executed `Int` op in a marked
function body emits an overflow obligation (`min <= r <= max` for the
declared width) unless the operands are proven in range. Contracts are
specifications, not executed code, and keep the unbounded model.
Opt-in per function (`[ strict_overflow ]`) so existing code is
unaffected.
Solver: stay in `QF_LIA` with range facts; no bit-vectors by default.
Fail closed: unprovable range is an error, never a runtime check.

### 2. Dynamic arrays and heap reasoning

Gap: only `[T; N]` with constant `N`. No `Vec`, no allocator, no
general heap.
Fix in three steps: (a) length-symbolic slices `&[T]` with `len()`
obligation `0 <= i < len`; (b) a single-owner `Box<[T]>` with move
semantics from #263; (c) bounded heap regions with separation facts
(`disjoint(a, b)` assumed at allocation, checked at free).
No general aliasing, no GC, no concurrency in v1.

### 3. Pointer arithmetic and provenance

Gap: `addr_of` returns one opaque `Int`; any arithmetic loses provenance.
Fix: introduce `Ptr<T>` as an opaque Z3 pair `(base, offset)` where
`base` is the binding id. Arithmetic only on `offset`; comparison and
deref require same `base` plus `0 <= offset < len`. Casts to `Int`
erase provenance and become trusted, like `phys` today.

### 4. Temporal safety

Gap: no use-after-free or double-free model.
Fix: reuse #263 linear consumption plus a live/dead bit per heap
binding. `free` consumes the binding and flips live to false; any later
use is a type error before Z3. Z3 sees only live bindings. Double-free
is double-use.

### 5. Narrow phys/extern trust

Gap: `phys` writes and `extern fn` are assumed to write every
`extern static`; contents are opaque.
Fix: extend `modifies` to phys ranges (`modifies phys[addr..addr+len]`)
and require `extern fn` to list touched ranges. Unlisted ranges stay
known across the call. Values stay opaque; only framing improves.

## Order

1. Overflow strict mode (blocks soundness claims).
2. Length-symbolic slices (unlocks driver buffers).
3. `Ptr<T>` provenance (unlocks DMA descriptors).
4. `Box`/heap regions + temporal bits (needs #263 linear).
5. Phys/extern framing (needs 2-4 shapes stable).

Each step: syntax, fail-closed errors, Z3 model, positive/negative
fixtures, golden diagnostics, docs update in the same change.

## Second pass: what is proved, how far it extends, what is outside

Three questions a feature-complete language must answer separately.

### Q1. What is proved? Name each guarantee

Memory safety, functional correctness, privilege separation, and tenant
isolation are different claims with different models. Curlee must state
per feature which guarantee a proof carries:

- Functional correctness: `requires`/`ensures` over the supported
  fragment. Implemented for scalars, fixed arrays, statics.
- Memory safety: spatial bounds for fixed arrays (implemented);
  temporal safety (none, see sections 2 and 4).
- Privilege separation: capabilities are opaque and `unsafe`-gated,
  but no proof ties a capability to the code that may exercise it.
- Tenant isolation: no model exists. A freestanding kernel with two
  drivers in one address space has no stated isolation unit.

Fix: a guarantee taxonomy in `Verification-Scope.md` (one row per
surface: safety / correctness / privilege / isolation, proved or
explicitly out of scope) plus per-issue acceptance criteria that name
the guarantee under test.

### Q2. How far does verification extend? Trust the path to executable

A source proof covers Curlee's model of the source. The path
source -> VM bytecode -> C -> host C compiler/linker -> executable has
no validation step: C codegen is tested (smoke/ corpus), not checked
against the verified model, and the VM itself is ordinary C++.
"No proof, no run" therefore ends at the model boundary.

Fix, in order: (a) document the trust path and its exact endpoint;
(b) differential conformance between VM execution and C execution of
the same verified program (bounded corpus, fixed seeds); (c) targeted
translation validation for the codegen of verified constructs
(bounds checks present in C where the proof assumed them);
(d) no new optimization or lowering without a validation argument.
Full verified compilation is out of scope; checked correspondence
for the verified fragment is the goal.

### Q3. What remains outside the proof? Register it with owners

Hardware semantics, boot code (`crt0.S`, bootloader handoff),
C drivers beside a Curlee port, external function bodies, the Z3
solver version and result parsing, the host toolchain: each is an
assumption, not a proof. Today they are scattered notes.

Fix: an assurance registry (one file, one row per trusted component:
what is assumed, who owns it, what change invalidates it, what
re-check runs). New trust assumption without a registry row fails
review. Boot-chain entries record measurement (hash/pin) where the
artifact is fetched, not built.

### Second-pass order

6. Guarantee taxonomy (docs only, unblocks honest scope claims).
7. Trust-path endpoint documented; VM/C differential corpus.
8. Translation validation for bounds-carrying codegen.
9. Assurance registry with owners and invalidation triggers.
10. Privilege/isolation model (needs #263 vocabulary + registry).
