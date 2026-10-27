# Memory-safety verification architecture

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
Fix: add wrapping-strict mode. Every `Int` arithmetic op in a verified
function emits an overflow obligation (`min <= r <= max` for the
declared width) unless the operands are proven in range. Opt-in per
function (`[ strict_overflow ]`) so existing code is unaffected.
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
