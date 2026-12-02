# Verification scope

This page records the verification behavior present in the repository. It is
the scope reference for changes to predicates, contracts, loop proofs, or
static-state reasoning. The scope is intentionally limited. Unsupported
constructs should fail with a diagnostic rather than be ignored or treated as
proven, but the current verifier has known gaps described below; this page is
not a soundness guarantee.

## Current use case

The concrete target is verifying small freestanding functions for the JOE OS
kernel and driver port. Linux is the host used to build and test Curlee; it is
not the target kernel. The repository contains Curlee probes modeled on
joeOS driver patterns for mutation, x86 port I/O, bitwise register handling,
fixed arrays, module state, physical-memory access, and array addresses. The
probes are in [`tests/audit/`](../tests/audit/); the audit report records which
patterns were exercised and where further integration evidence is still
needed in [`plans/joeos-port-readiness.md`](../plans/joeos-port-readiness.md).
This is a porting target, not a claim that a complete driver migration or
production integration has shipped.

## Implemented reasoning surface

| Surface | Current rule | Detail |
| --- | --- | --- |
| Function contracts | `requires` are proved at calls; `ensures` are checked at returns. | [Contract language](contract-language.md) |
| String contracts | On contracted `String` parameters/returns, `==`/`!=` and `len()` are proved in `requires`/`ensures`; other String predicate operators fail closed. | This page (Current limits, Decidable fragment) |
| Struct scalar field projection | `p.x` in `requires`/`ensures` for `Int`/`Bool` fields of struct-typed parameters and `result`; one solver symbol per field, call arguments traced from lets/literals. Nested structs, enum payloads, arrays of structs, unsigned and Float fields fail closed. | [Contract language](contract-language.md), `tests/contracts/struct_fields/` |
| Refinements | `where` predicates are checked against the declared type or binding. | [Syntax](Language-Syntax.md) |
| Integer and Boolean predicates | Supported operators and type limits are listed in the syntax reference. | [Syntax](Language-Syntax.md) |
| Bounded universal predicates | `forall v in lo..hi: p` ranges over the half-open interval; it is bounded, not unrestricted first-order quantification. | [Contract language](contract-language.md) |
| Array reads | Reads in contracts require a proof of `0 <= index < length`. Static-array invariants and frame clauses provide the documented state reasoning. | [Contract language](contract-language.md) |
| Slices and `len()` | A `&[T]` or `&mut [T]` parameter binds a fresh symbolic length; a fixed `[T; N]` argument adds `len(param) == N` (a `&mut [T]` parameter needs a `&mut` argument). Reads — and, for `&mut [T]`, writes — require `0 <= i < len(a)` proved in Z3, and `len(x)` in contracts is that same symbol. After a call that takes a `&mut` view, the caller's array is rebound to a fresh symbol with the same length, so later bounds still prove while stale element facts are forgotten. Stored slices and slicing expressions are rejected. | [Slices design](../plans/slices-heap-design.md), `tests/contracts/array_reads/slice_*.curlee` |
| Single-owner `Box<[T]>` (issue #351) | Scalar `Box<[Int]>`/`U8`/`U16`/`U32`/`U64` owners from `box_new::<T>(len, init)`: a pre-Z3 ownership pass in the type checker makes use-after-move/free, double move/free, discarded owners, branch-join mismatches, loop back-edge changes, and live owners at scope exit type errors before Z3 runs. The verifier models each live owner with a length that is the requested length when `box_ok` holds and zero otherwise; element reads/writes carry the slice bounds obligation against that length, and `len`/`box_ok` are usable in `requires`/`ensures`: the flag is assumed in the body and discharged at calls, so a fresh owner from a Box-returning call cannot satisfy `requires box_ok` until guarded. Runs on the VM and in freestanding C (issues #353/#354): both use bounded allocation, failed allocations are consumable owners with `box_ok == false` and length 0, and the generated C lowers owners to descriptors over a 1 MiB / 64-slot first-fit arena whose accesses validate slot, generation and bounds at runtime. Stored/nested/extern/ghost Box, `&mut` Box borrows, and Box contract inheritance into a caller's fresh owner are rejected or unmodelled (fail closed). | [Heap temporal design](../plans/heap-temporal-design.md), `tests/contracts/box/*.curlee` |
| Immutable `ingest` constants | An `ingest`-initialised `static` array no construct can write contributes its exact per-element values at constant indices; all other statics keep the #287 opacity. | [Contract language](contract-language.md) |
| Ghost functions | A limited single-return expression can be expanded in contracts; other ghost calls do not reveal their body to callers. | [Contract language](contract-language.md) |
| Relational equivalence | `equiv f == g forall xs [where w];` is discharged by product construction over both bodies; a satisfying assignment is reported as a counterexample input. The fragment is straight-line only and loops fail closed. | [Contract language](contract-language.md) |
| Loop reasoning | Declared invariants and decreasing variants are checked; uncontracted loops have the single-pass limits described in the loop guide. | [Loop contracts](loop-contracts.md) |
| Static fuel | A declared `fuel` bound is checked against the implemented cost model; constructs without computable bounds fail closed. | [Fuel contracts](fuel-contracts.md) |
| Typestate predicates | `state(f) == Open` in `requires`/`ensures` is discharged against the flow-sensitive tracked state at entries, call sites and returns; contradictions are hard errors. | [Syntax](Language-Syntax.md) |
| Cross-module composition | Imported calls discharge preconditions, inherit post-state, and chain `Post => Pre` across nesting; modules verify bottom-up after their dependencies. | [Modules](modules.md), `tests/fixtures/import_contracts/` |
| Explicit module interfaces | `interface` entries are proved against the merged implementation: requires contravariant, ensures covariant (scalar clauses). | [Modules](modules.md) |
| Typestates | `state` declarations make `File<Open>` and `File<Closed>` distinct types; use-in-wrong-state is a type error and `state(f)` predicates prove against the tracked lattice. | [Syntax](Language-Syntax.md) |
| Linear consumption | `@linear` parameters must be consumed exactly once on every path; double-use, non-consumption, and path-divergent consumption are type errors. | [Syntax](Language-Syntax.md) |
| Hosted containers (issue #390) | General `Vec<T>`, `Option<T>`, `Result<T>` and string-keyed `Map<V>` are opaque to verification (like `Vec` before them and capability values): no predicate may mention a handle or a wrapped value, and a contract that tries fails closed instead of verifying silently. Container-typed bindings stay untracked; unwrapped scalars (`let x: Int = o?;`, `x = r?;`) bind fresh unconstrained symbols exactly like unmodelled call results. Any other lowered use of `?` (call argument, return value, condition, index) is a hard error telling the user to bind with `let` first. | [Structured data](Structured-Data-(Future).md), `tests/cli_diagnostics/check_issue390_*.golden` |
| Relational equivalence | `equiv f == g forall xs where w` proves two straight-line bodies agree on all admitted inputs; differences fail with a counterexample model. | [Syntax](Language-Syntax.md) |
| Cross-module composition | Imported contracts merge into one program (dependency-ordered, cycle-checked); callee `ensures` enable later `requires` across module boundaries, and explicit `interface` seams enforce trusted contracts. | [modules](modules.md) |
| Trusted boundaries | Physical-memory operations and extern calls have explicit trust assumptions; hardware values remain opaque to ordinary proofs. | [Running programs](Running-Programs.md) |

## Guarantee taxonomy

Each surface carries exactly one kind of guarantee. A proof never
implies a guarantee from another column.

| Surface | Guarantee | Status |
| --- | --- | --- |
| `requires` / `ensures` on scalars and fixed arrays | Functional correctness | Proved within the model |
| `requires` / `ensures` on `String` equality and `len()` | Functional correctness | Proved within the model (Z3 sequence equality/length) |
| `requires` / `ensures` on struct `Int`/`Bool` fields | Functional correctness | Proved within the model (one Z3 symbol per field; issue #349) |
| Refinements, bounded `forall`, loop invariants | Functional correctness | Proved within the model |
| Fixed-array index obligations | Spatial memory safety | Proved within the model |
| Slice (`&[T]`) index obligations against symbolic `len()` | Spatial memory safety | Proved within the model (borrowed view only; no ownership or temporal guarantee) |
| Static invariants and frame clauses | Functional correctness of shared state | Proved within the model |
| Fuel bounds | Resource exhaustion is bounded | Proved against the cost model |
| `addr_of` values used as plain `Int`s, `phys` / port I/O, extern results | None (trusted input) | Explicitly out of scope |
| Dereferences of `addr_of`-derived addresses | Spatial memory safety | Proved within the model: a `phys_read_u8` / `phys_write_u8` (and the other widths) over `addr_of(q)` with `+` / `-` offsets must prove the access `[addr, addr + width)` inside the same binding's `[base, base + len * elem_size)` ([issue #340](https://github.com/w4ffl35/curlee/issues/340), slice 1). Any other operation (including `&`, `>>`, `*`, comparisons, calls, and ghost snapshots) erases provenance and the address stays trusted, as before; a `U64` copy keeps it (same value, same base). The `Ptr<T>` fragment below checks the same shapes with element-unit offsets and a distinct pointer type |
| Integer overflow behavior | None, or 64-bit range when marked | Opt-in per function via `strict_overflow` ([issue #338](https://github.com/w4ffl35/curlee/issues/338)); project-level report via `curlee check --strict-overflow=<warn\|error>` ([issue #355](https://github.com/w4ffl35/curlee/issues/355)) |
| Heap use-after-free / double-free | Temporal memory safety | Proved within the model for the scalar `Box<[T]>` fragment (issue #351, wave 2 of [issue #339](https://github.com/w4ffl35/curlee/issues/339)): ownership errors are pre-Z3 type errors and Z3 only sees live owners. The VM bounds-checks every element access, so a failed allocation has no accessible elements. Freestanding C (issues #353/#354) validates descriptor slot/generation and bounds on every access over its bounded arena. Stored or nested owners and general heap reasoning remain a gap in #339. |
| General `Ptr<T>` provenance (pointer comparison/difference, loans, escape, stored and returned pointers) | Spatial memory safety | Proved within the model for the first fragment ([issue #340](https://github.com/w4ffl35/curlee/issues/340)): same-function `Ptr<T>` over fixed-size arrays with checked offset formation (`0 <= off <= len`), checked reads (`0 <= off < len`), same-object comparison/difference, an explicit trusted `Int` conversion with no way back, noescape (no stored, returned, or parameter pointers), and scope-exit expiry. Loans into `Box`, cross-function borrows, and stored/escaped pointers remain a gap |
| Stored capabilities (struct fields, enum payloads, statics, wrappers) | Privilege separation | Rejected at type check: authority flows only through explicit `cap` parameters and returns ([issue #345](https://github.com/w4ffl35/curlee/issues/345), phase 1) |
| Capabilities on extern/ghost signatures | Privilege separation | Rejected at type check: no `cap` parameter or return on `extern fn`, `ghost fn`, or interface entries, so unchecked code can neither mint nor receive authority ([issue #345](https://github.com/w4ffl35/curlee/issues/345), phase 2) |
| Capability confinement across units | Privilege separation | Proved within the model: stored, wrapped, extern/ghost, and unheld capabilities are type errors, and the verifier re-validates every call transfer (each callee `cap` must be a caller `cap`, [issue #345](https://github.com/w4ffl35/curlee/issues/345) phase 3) |
| Multi-driver address-space sharing | Tenant isolation | Gap in [issue #345](https://github.com/w4ffl35/curlee/issues/345) (per-unit allowlists, target manifest, default-deny transfers; the isolation unit, tenant, and address-region model is stated in [Stdlib and Capabilities](Stdlib-and-Capabilities.md)) |
| Executable behavior of verified source | Correspondence, not proof | Gap in [issue #343](https://github.com/w4ffl35/curlee/issues/343) |
| Hardware, boot, drivers, solver, toolchain | Assurance, not proof | Gap in [issue #344](https://github.com/w4ffl35/curlee/issues/344) |
| Typestate and linear consumption | State safety | Implemented in [issue #263](https://github.com/w4ffl35/curlee/issues/263): `state` machines, flow-sensitive transitions, exactly-once `@linear` use; `state(f)` predicates discharge against the tracked states, never in the solver |
| Relational equivalence of straight-line bodies | Behavioral equivalence on shared inputs | Proved within the model ([issue #264](https://github.com/w4ffl35/curlee/issues/264)); loops fail closed until [issue #261](https://github.com/w4ffl35/curlee/issues/261) |
| Typestate and linear consumption | State safety | Proved within the model ([issue #263](https://github.com/w4ffl35/curlee/issues/263)) |
| Hosted containers (`Vec<T>` / `Option<T>` / `Result<T>` / `Map<V>`, `?`) (issue #390) | Functional correctness | Gap by design: containers are opaque, so no postcondition over a handle or wrapped value is provable; unwrapped scalars verify as unconstrained symbols (requires still discharge, so callers keep their proofs). `?` costs its operand plus 7 instructions against `fuel` bounds. Runtime behavior (capacity, bounds, missing keys, empty unwraps, budget) is enforced by the VM, not the proof. |

Floating-point contracts have a separate model and limits documented in the
[float verification decision and implementation record](../plans/issues/10-float-type-verification.md).
Constant-array ingestion is documented as an explicit boundary in the
[ingestion design record](../plans/issues/11-constant-array-ingestion.md):
the bytes are loaded and checked for their declared representation.

Module-level mutable state is opaque to the verifier (issue #287): each
function sees a fresh uninterpreted symbol per scalar global, so a contract
mentioning one is rejected rather than proved. Issue #312 narrows that rule
without weakening it: an `ingest`-initialised module-level `static` array is
verifier-visible constant data, because every construct that could make it
non-constant is rejected — element stores by the type checker and the
verifier, `&mut` passing and whole-array reassignment by the type checker —
so its decoded payload never changes after ingestion. A read of such an
array at a compile-time-constant index carries the exact ingested value; at
a variable index only the payload's min/max range is known, as before. Every
other static keeps the #287 opacity: scalar globals are still rejected in
contracts, and mutable arrays still prove only their width (never exact
contents). Only integer element kinds qualify; float weights additionally
need the float phases of issue #305, and symbolic weight-times-state
products stay outside the fragment either way.

This carve-out is necessary but not sufficient for a verified SNN weighted
sum: even with verifier-visible constants, `Σ wᵢ·xᵢ` is a symbolic weight ×
state product unless the sum is unrolled with literal weights, and only the
literal-weighted linear form is admitted by #305 §4.3.

## Opt-in verification modes

### Exact float equality (`CURLEE_VERIFY_FP=1`)

This mode ([issue #309](https://github.com/w4ffl35/curlee/issues/309),
phase F4 of the float plan) relaxes exactly one rule of the float model:

- Enable with environment variable: `CURLEE_VERIFY_FP=1` (also accepts
  `true` / `on`), for that invocation only.
- Scope change in this mode: `==` / `!=` on a computed float is discharged
  as an exact, margin-free obligation over the Real carrier instead of the
  F3 hard error. The obligation carries the same per-term magnitude and
  divisor-floor side conditions as any other float proof.
- Default remains conservative: with the variable unset, behaviour is
  byte-for-byte the F3 default path — the same diagnostics, the same
  obligation bytes, and computed-float equality stays a hard error.
- Determinism and safety behavior: every other F3 hard error still fires
  unchanged, and solver `unknown` remains a verification failure.
- Solver timeout: each check is bounded to 5000 ms on this path only. The
  default path configures no logic and no timeout at all.

This mode discharges equality exactly within the Real-carrier model; it is
not a bit-precise IEEE-754 decision procedure. Full floating-point-theory
(QF_FP) lowering remains future work, pending the time-boxed edit-time
benchmark recorded as open question U3 in issue #309.

## Scope rules for future changes

An extension to the reasoning surface must meet all of these conditions before
it is described as supported:

1. A tracked issue states the exact syntax, semantics, hard-error cases, and
   acceptance tests.
2. The lowering has a defined solver model and does not replace a failed proof
   with a runtime check, an assumption, or a best-effort result.
3. The supported fragment remains bounded and has a documented termination or
   resource limit. New unrestricted quantifiers, general heap reasoning, or
   nonlinear arithmetic are not implied by bounded `forall` or existing
   opt-in behavior.
4. Tests cover a valid proof, a counterexample or rejected construct, and the
   relevant caller/return/loop behavior. Golden diagnostics are preferred
   where wording and spans are part of the contract.
5. This page and the corresponding syntax/support pages are updated with the
   implementation in the same change.

The current language uses bounded `forall` predicates for array-state
invariants. This does not authorize unbounded `forall`, `exists`, induction,
or arbitrary quantifier nesting. Nonlinear integer reasoning remains opt-in
where the implementation explicitly allows it; no default-scope expansion is
implied.

## Current limits

- A proof covers the declared contract under Curlee's implemented model. It is
  not a proof of the host operating system, hardware, linker, C compiler, or
  external function body.
- Physical-memory reads, port reads, and extern results are trusted inputs or
  opaque values. Their numeric values are not inferred by contracts.
  Constant-address physical writes are frame-checked against the listed
  `modifies phys[START..END]` ranges (issue #341). Values stay opaque and
  only framing improves: an `extern fn` that lists only physical ranges is
  trusted to write no statics, so facts outside the listed ranges stay
  known across the call.
- Dynamically sized arrays, general pointer arithmetic, and unrestricted heap reasoning
  are outside the documented fragment. Fixed-size arrays have per-access
  bounds obligations. `&[T]` and `&mut [T]` slice parameters are the one
  length-symbolic exception: they borrow a fixed array, never allocate, and
  carry no ownership or temporal guarantee. The one checked-pointer
  exception is a dereference of an `addr_of`-derived address through the
  runtime phys builtins (issue #340, slice 1): the access must prove inside
  the addressed array object — same binding (shadowing a name does not
  conflate objects), byte range `[base, base + len * elem_size)`. Offsets
  stay in the `+` / `-` family; anything else erases provenance and the
  resulting `Int` is trusted exactly as before, as is every address the
  verifier cannot trace to `addr_of`.
- Checked `Ptr<T>` pointers (issue #340, first fragment) are the second
  checked-pointer exception: `ptr_of(arr)` builds a `Ptr<T>` for a fixed
  array binding (`U8`/`U16`/`U32`/`U64`/`Int` elements) inside `unsafe`
  with `cap phys.mem`; `p + k` / `p - k` / `k + p` form offsets in element
  units (formation proves `0 <= off <= len`, so one-past is a valid pointer
  but never a valid read); `ptr_read(p)` proves `0 <= off < len` and emits
  the same volatile-sized load the runtime phys reads use; `p - q` and
  `p == q` / `p != q` require the same object; `ptr_addr(p)` is the explicit
  trusted conversion to `Int` (no `Int`-to-`Ptr` conversion exists, so
  provenance can never be reconstructed). Pointers never escape: no struct
  fields, enum payloads, statics, globals, parameters, returns, or ghost
  snapshots, and a use after the owner's scope has exited (including a
  block-local owner, propagated through the single-post-state block join)
  is rejected. Joins and loop back-edges erase provenance (re-derive the
  pointer below them); loop bodies re-derive from the owner each iteration.
  Loans into `Box`, cross-function borrows, stored pointers, pointer
  writes, and arbitrary native import remain future work.
- `Box<[T]>` (issue #351) is the single-owner heap exception, scalar
  elements only (`Int`/`U8`/`U16`/`U32`/`U64`). Owners live only as
  `let` bindings, by-value parameters, assignment targets, and returns;
  allocation, `box_free`, and owning calls must be a whole statement,
  initializer, or return, and by-value Box arguments must be live
  binding names. Loop bodies must preserve outer ownership state.
  A caller's fresh owner from a Box-returning call carries no inherited
  element/length facts from the callee's `ensures` in this slice, so
  reads after such a call must re-establish bounds (e.g. with `len`), and
  a `requires box_ok` callee cannot take it unguarded (`box_contract_unproved`).
  Box runs on the VM and in freestanding C over the bounded arena (issues #353/#354); stored, nested and extern Box remain rejected.
- Cross-module contracts compose by induction over the import graph
  ([issue #265](https://github.com/w4ffl35/curlee/issues/265)): the resolver
  retains imported signatures with their full contracts, each module verifies
  bottom-up after its dependencies, and qualified calls discharge
  preconditions, inherit post-state, and chain `Post => Pre` through nesting.
  Explicit `interface` declarations are proved against the merged
  implementation (requires contravariant, ensures covariant); clause
  implication covers scalar contracts, while richer state relies on the
  signature match. Cycles still error. Remaining gaps are dynamic dispatch
  across module boundaries and package distribution.
- Imported source bodies are verified after module merging (dependency-ordered,
  cycle-checked). Direct qualified calls discharge the callee's preconditions
  and track its static effects; supported let-bound call results can
  contribute postconditions to later obligations, so a callee's `ensures`
  can prove a later callee's `requires` across a module boundary. Explicit
  `interface` seams declare the same contracts as a trusted boundary
  ([issue #265](https://github.com/w4ffl35/curlee/issues/265)).
- Struct values are modelled only field by field, and only for `Int`/
  `Bool` fields (issue #349): a struct has no single solver term, so a
  predicate that mentions the whole value (`p == p`, a whole-struct
  `where` refinement) fails closed. Unsigned and Float fields, nested
  structs, enum payloads and arrays of structs stay outside the contract
  fragment with diagnostics, and struct mutation framing (what a call
  or a reassignment does to a struct's fields, beyond retracking a
  literal or tracked name) is not modeled.
- `String` parameters and returns are modelled only for contracted
  functions, and only through equality (`==`/`!=`, against another String
  value or a string literal) and `len(...)` (the byte length) in
  `requires`/`ensures`. String ordering, concatenation, indexing and other
  operators in predicates fail closed with a diagnostic. Clause-free hosted
  String functions remain accepted by the typechecker and supported runtime
  paths, and are not registered with the verifier.
- Capability values flow only through explicit `cap` parameters and
  returns between checked functions: struct fields, enum payloads and
  statics cannot store them, and `extern fn` / `ghost fn` signatures
  (including interface entries) cannot declare them, so unchecked code
  can neither mint nor receive authority
  ([issue #345](https://github.com/w4ffl35/curlee/issues/345)). What a
  capability authorizes past the checked source (native bodies, MMIO,
  hardware) is trusted, not proved, and per-unit allowlists with a
  target manifest and default-deny transfers remain future work.
- Contract integer arithmetic is unbounded despite fixed-width runtime
  arithmetic. This known gap was reproduced during review and remains in
  [issue #338](https://github.com/w4ffl35/curlee/issues/338) for functions
  without the marker below. Do not rely on an accepted proof involving
  integer overflow as evidence of the corresponding runtime property.
  A function marked `strict_overflow;` closes the gap for its own body:
  every executed `+`, `-`, `*`, `/`, `%`, unary `-`, and `<<` must prove
  its result stays in the signed 64-bit range, or checking fails with
  `possible integer overflow in 'strict_overflow' function`. Right
  shifts and the other bitwise operators cannot leave the range, so
  they carry no obligation. The marker is opt-in per function; making
  it the default is not part of the current scope. `curlee check
  --strict-overflow=warn` reports the same unprovable operations in
  unmarked functions without failing (one warning per span), and
  `--strict-overflow=error` fails the check on them instead
  ([issue #355](https://github.com/w4ffl35/curlee/issues/355)); the
  default output is byte-identical with the flag absent.
- Relational equivalence is limited to straight-line total bodies over
  Int/Bool ([issue #264](https://github.com/w4ffl35/curlee/issues/264)).
  Loop-bearing and non-total bodies fail closed; relational queries run
  under a bounded solver timeout and report `Unknown` diagnosably.
- A `forall`-bound variable is not visible inside `old(...)`: a clause such
  as `ensures forall i in 0..4: a[i] == old(a[i])` is rejected with
  `unknown predicate name 'i'` instead of framing each element against its
  entry value (known gap, [issue #320](https://github.com/w4ffl35/curlee/issues/320)).
  Per-element post-state framing must be written one index at a time
  (`ensures a[0] == old(a[0]) + 1; ...`) until bound-variable capture in
  `old(...)` is implemented.
- State-tracked values (`File<Open>`) have no runtime representation in
  the MVP: they verify under `curlee check` but are not storable for
  `curlee run` / `curlee build` ([issue #263](https://github.com/w4ffl35/curlee/issues/263)).

## Decidable fragment

The predicate boundary below is enforced by
[`predicate_lowering.cpp`](../src/verification/predicate_lowering.cpp).
Anything outside it fails closed with a diagnostic; it is never assumed
proven. The independent corpus in [`tests/external_proofs/`](../tests/external_proofs/)
pins each boundary with a rejection fixture (issue #244).

- Integer arithmetic is linear: `+` and `-` are free; `*` requires a
  literal factor (a product with a `/`/`%` factor is also admitted).
  Any other product is rejected with
  "non-linear multiplication is not supported".
- `/` and `%` truncate toward zero, matching the VM and codegen.
- Boolean connectives are `!`, `&&` and `||`, with comparisons over
  integer, unsigned and Boolean operands.
- `forall v in lo..hi` ranges over the half-open interval `[lo, hi)`; it
  is bounded, not unrestricted first-order quantification.
- Calls in predicates are ghost functions only. A ghost function whose
  body is a single `return <expr>;` over integers, Booleans and literals
  is expanded in place; any other ghost call stays an uninterpreted
  function symbol that proves nothing about its arguments.
- Array reads in contracts require a proof of `0 <= index < length`
  wherever the read is evaluated; for a `&[T]` or `&mut [T]` slice the
  length is the parameter's symbolic `len()` symbol, bound to the
  argument's fixed `N` at each call. Reads are rejected in `fuel` bounds,
  `where` refinements and `ghost let`. Scalar statics cannot appear in
  contracts, enum values cannot be read, and an array-of-structs element
  (`ps[0].x` or `ps[0]`) cannot be read.
- String values in contracts are Z3 sequence values: `==`/`!=` between
  String operands (including string literals and `result`) and `len(s)`
  (an `Int`, the byte length) are supported. Every other String operator
  in a predicate — ordering, `+`/concatenation, indexing — fails closed.
- Struct scalar fields (issue #349): `p.x` in `requires`/`ensures` where
  `x` is an `Int` or `Bool` field of a struct-typed parameter, or of
  `result` when the return type is a struct. Each field
  is one Z3 symbol, lowered exactly like a scalar variable, so field
  contracts prove in the body, discharge at call sites (a struct-typed
  `let` or a struct literal passed as the argument contributes its
  traced field values), and a callee's field `ensures` is inherited by callers.
  `old(p.x)` is the parameter's entry field value (parameters cannot be
  assigned and there is no plain field mutation). A `where` refinement
  over scalar fields (`p: P where p.x > 0`) is assumed in the body like
  a scalar parameter's refinement. Everything else fails closed with a
  diagnostic: a nested projection (`p.inner.x`) or a struct-typed field
  itself, an enum payload, an array-of-structs element field
  (`ps[0].x`), an unsigned (`U8`–`U64`) field — scalar unsigned
  parameters are likewise opaque in contracts — and a Float (`F32`/`F64`)
  field, whose carrier covers scalar bindings only. Struct mutation
  framing is not modeled: a whole-struct reassignment is retracked only
  when its value is a literal or a tracked name, otherwise the binding
  becomes untracked and its fields fail closed, and a struct-returning
  callee's `ensures` is checked in its own body but not inherited at
  call sites.
- Uncontracted `while` loops verify at most one unrolled pass; proved
  loops need declared `invariant` and `decreases` clauses.

## Source and historical record

The earlier wiki snapshot is retained at
[`archive/Verification-Scope-wiki-2026-08.md`](archive/Verification-Scope-wiki-2026-08.md)
for provenance. It predates several implemented features and is not a current
scope statement. Its source revision is recorded in
[`wiki-migration-history.md`](wiki-migration-history.md).
