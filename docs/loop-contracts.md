# Loop contracts (invariants and variant clauses)

Issue #261 (M2 of the Zero-External-Test roadmap) adds loop contract clauses to
`while` loops in the verifier: loop invariants and `decreases` variant
expressions.

## Syntax

A loop contract block follows the `while` condition, before the body:

```curlee
fn sum_to(n: Int) -> Int {
  let total: Int = 0;
  let i: Int = 0;
  while (i < n)
    [ invariant 0 <= i && i <= n;
      decreases n - i; ]
  {
    // ... body ...
  }
  return total;
}
```

- `invariant` clauses are Boolean predicates over in-scope variables
  (loop-carried bindings, parameters, ghost snapshots). Multiple `invariant`
  clauses are allowed.
- `decreases` is a single integer-valued expression (`D`) that must be
  well-founded (`D >= 0`) at loop entry and strictly decrease on every
  iteration (`D_after < D_before`).

## Proof obligations

For each loop with a contract block, the verifier discharges:

1. **Entry**: every invariant holds at loop entry (proved from the pre-loop
   facts; a failing invariant reports a span-precise counterexample).
2. **Preservation**: assuming `invariant && cond`, one body pass re-establishes
   every invariant (obligation-checked at body end).
3. **Variant well-foundedness**: `D >= 0` at loop entry.
4. **Variant decrease**: `D_after < D_before` under `invariant && cond`.
5. **Post-state**: after the loop, `invariant && !cond` become facts in the
   continuation, so later `requires`/`ensures` (and refinements) can use them.

All obligations reuse the standard counterexample-model diagnostic path, so a
failure reports the offending clause with a Z3 model of the violating values.

## `for` loops

`for (i in a..b) { ... }` is sugar for a `while` with a compiler-generated
contract block — a bounded counted loop needs no hand-written
`invariant`/`decreases` of its own:

```curlee
for (i in a..b)
  [ invariant <extra user invariants>; ]
{
  BODY
}
```

desugars to

```curlee
{
  let __for_lo: Int = a;
  let __for_hi: Int = b;
  if (__for_lo < __for_hi) {
    let i: Int = __for_lo;
    while (i < __for_hi)
      [ invariant __for_lo <= i;
        invariant i <= __for_hi;
        <extra user invariants, if any>
        decreases __for_hi - i; ]
    {
      BODY
      i = i + 1;
    }
  }
}
```

- `a` and `b` are evaluated exactly once, into `__for_lo`/`__for_hi`, before
  the loop is entered — a body that mutates whatever variables `a`/`b` were
  computed from does not change the already-snapshotted bounds. `i` is a
  fresh `Int` local, scoped to the `if`'s branch; assigning it in `BODY` is
  a parse error (checked against the user-written body before the
  generated `i = i + 1;` step is appended, so the induction variable
  itself can never be reassigned, though a nested `let i: Int = ...;`
  introducing the user's own distinct local is still allowed).
- The user's own contract block may add extra `invariant` clauses (checked
  and preserved exactly as for `while`, conjoined with the two generated
  ones above); it may not add a `decreases` (one is always generated,
  and a second would be a silently-ignored duplicate, so it is a parse
  error instead).
- A missing `for` loop body (`for (i in a..b) return;`, no braces) is the
  same parse error as a `for`/`while`/`if` with no block.

**Soundness in the zero-iteration case (`a >= b`).** The entry obligations
(`invariant` at loop entry, `decreases >= 0` at loop entry — see "Proof
obligations" above) are checked against the real pre-loop facts, with no
assumption that the loop's condition ever holds. A loop invariant of
plain `__for_lo <= i && i <= __for_hi` would therefore need
`__for_lo <= __for_hi` to hold at entry regardless of which of `a >= b`
or `a < b` is true — false whenever `a > b` (e.g. `for (i in 5..2)`), so
that invariant alone is unsound for the general case.

The `if (__for_lo < __for_hi)` wrapper is what fixes this, not a
disjunctive invariant: inside the `if`'s true branch, `__for_lo <
__for_hi` is an assumed fact (the verifier is path-sensitive per branch —
see the "Contracts" section of `docs/llm-system-prompt.md`), so both
entry obligations — `__for_lo <= i` (trivially, since `i == __for_lo`)
and `__for_hi - i >= 0` (directly from the assumed fact) — hold trivially
there. The `a >= b` branch never contains a loop at all: zero iterations
falls out of the `if` never entering its true branch, not from an
invariant that has to be proven vacuously true. `for (i in 5..2)` runs
zero times under both the VM and compiled C, and a wrong postcondition
that depends on the loop having run is still rejected in that case (the
`if`'s false branch reaches the continuation with the loop's effects
absent, exactly as if the `for` statement were not there), the same way
any other `if`/`else` branch join is handled (see "Branch joins" below).

**Lowering, and a future `continue`.** The generated `i = i + 1;` step is
appended as the *last statement* of the desugared `while`'s body
(`AssignStmt`, after `BODY`'s own statements) — today, with no `continue`
or `break` in the language, that is exactly equivalent to any other way
of running it once per iteration. If a later `continue` statement is
added to the language, it must not treat this generated step as "the
rest of the body" to skip the way a plain `while`'s `continue` skips
straight to re-checking `cond`: a `for`-desugared loop's `continue` has
to still execute that last statement first, exactly like the third
clause of a C `for (init; cond; step)`, or the induction variable stops
advancing and the loop never terminates. Whatever adds `continue` needs
some way to tell a `for`-desugared `while` apart from a hand-written
one to implement that; nothing in the AST records that distinction
today.

## Loops without a contract block (single-pass fallback)

Loops written without an `[ invariant ...; decreases ...; ]` block keep the
legacy single-pass behavior: the body is checked exactly once with the loop
condition assumed as a fact, and everything learned inside is then discarded —
with one exception: names the body **assigns** (loop-carried) are rebound to
fresh *unconstrained* symbols in the continuation, because without an invariant
their post-loop values are unknown (letting the pre-loop `let` facts leak would
verify false postconditions vacuously). Loops that do not assign keep the
pre-loop bindings, preserving backward compatibility (kernel-style infinite
loops in `unsafe` blocks, existing fixtures) while the invariant/variant
machinery is opt-in.

The intent is that contracts in scope requiring soundness will eventually
reject unannotated loops (decide and document when that gate lands; see the
Zero-External-Test roadmap's "no proof, no run" rule).

## Array bounds soundness inside single-pass loops

The single-pass fallback above checks an obligation once, against the
loop-entry state (`i == 0` at the point a `let i: Int = 0;` loop starts, plus
whatever the loop condition contributes). For an array index obligation this
is unsound on its own: the solver call inside `check_array_index_bounds` can
find no counterexample yet still only have proven the FIRST iteration, not
every one a real run performs. For example, `curlee check` accepts

```curlee
fn main() -> Int {
  let q: [Int; 8] = [0; 8];
  let i: Int = 0;
  while (i < 100) { q[i] = 1; i = i + 1; }
  return 0;
}
```

because at loop entry `i == 0` is in bounds for `q`'s length 8 — but the loop
condition `i < 100` lets `i` reach 8..99, and the emitted C's `q[i] = 1;` was,
before the fix below, unguarded (undefined behavior in the generated C; a
`curlee run` of the same program was already catching this at the VM level
with "array index out of bounds", so the unsoundness was specific to the
freestanding C codegen path).

**Which accesses count as proven.** An array index access (read or write) is
proven in bounds only when:
- it is not inside any loop, and the solver found no counterexample; or
- it is inside a loop that HAS an `invariant`/`decreases` contract block, the
  access is not ALSO inside an enclosing single-pass loop, and the solver
  discharged the bound under that invariant during the preservation pass; or
- its index is a compile-time-constant literal already known to be in range
  (the type checker rejects an out-of-range one earlier) — proven regardless
  of any surrounding loop.

Every other access — in particular, any access directly inside a single-pass
loop's body, and any access inside a loop nested within one, EVEN when that
inner loop has its own correct contract — is unproven. The inner loop's own
proof is real, but only for entry states reachable from wherever the outer
single-pass check happened to enter it once; it does not generalize across
the outer loop's later iterations. The verifier tracks this with a nesting
counter (`single_pass_depth_` in `src/verification/checker.cpp`) incremented
for the body of every contract-less loop and left untouched by a nested
contract loop's own preservation pass, so the nested loop inherits the
surrounding unsoundness instead of resetting it.

**Codegen: a runtime guard, not a silent gap.** `curlee build` emits a
runtime bounds check before every unproven access instead of the bare C
index: `arr[curlee_bounds_guard(idx, len, msg)]` in place of `arr[idx]`,
where `curlee_bounds_guard` (emitted once per translation unit, only when
needed) calls the runtime's `curlee_panic` (`runtime/rt.h`) when the index is
out of range and otherwise returns it unchanged. `len` is computed from the
array's own C declaration (`sizeof(arr) / sizeof(arr[0])`), so the guard can
never disagree with the actual storage. This closes the soundness gap
without changing what `curlee check` accepts: JOE's ~55 loops without
invariants keep building, now with a defined runtime failure instead of
undefined behavior in place of a compile-time proof.

**`curlee check --strict-loops`** is the opt-in compile-time counterpart: it
fails (exit 1) with one diagnostic per unproven access, pointing at the exact
`file:line:col`, instead of waiting to find out at runtime. It changes
nothing about what plain `check`/`build` accept — a file that fails
`--strict-loops` still builds and runs, just with the guard(s) above doing
the enforcement that a loop invariant would otherwise do at compile time.

## Narrowing stores into unsigned array elements

`t[i] = v;` on `t: [U8; N]` (or `U16`/`U32`/`U64`) is a second proof
obligation, alongside the array-bounds one above and using exactly the same
soundness model: `check_narrowing_store` in `src/verification/checker.cpp`
requires `0 <= v && v <= 255` for `U8` (`65535`/`4294967295` for
`U16`/`U32`; `U64` is just `v >= 0` — see below), mirroring
`check_array_index_bounds`'s shape (push the current facts, negate the
obligation, check for a counterexample) and its own `single_pass_depth_`
tracking, so a store discharged only against a contract-less loop's
entry state is unproven, exactly like an array index would be. Before this
obligation existed, the type checker widened *any* `Int` into an unsigned
element — not just an in-range literal — with no check at all: `t[0] = v;`
for an unconstrained `v` passed `check` and silently truncated at runtime.

**Why an obligation, not a conversion function.** `f32(e)`/`f64(e)` are the
precedent this follows: using the conversion carries an automatic proof
obligation (the §5.2 Int-exactness limit), not a precondition the caller
writes out separately. A narrowing store works the same way — no `u8(v)`
call is required first. The alternative precedent, `U64` construction from
an `Int` (issue #277), is a compile-time-**literal**-only gate with no
solver obligation at all; that shape does not fit here, because the values
a narrowing store needs to allow (a computed palette index, for instance)
are not always literals.

**`U64` has no upper bound to check.** The verifier's `Int` is Z3's
unbounded arbitrary-precision integer, with no relation to the real 64-bit
machine range the VM and codegen actually use at runtime. An upper bound of
`2^64 - 1` is therefore never provable for an otherwise-unconstrained
value: Z3 can always pick something larger (`2^64` itself, or anything) as
a "counterexample" that no real `Int` could ever actually hold. Every value
a real `Int` can hold already fits `U64`'s range on the non-negative side,
so checking only `v >= 0` loses no real proof — it just declines to chase
an upper bound that was never real to begin with.

**Codegen and the VM.** A `U8`/`U16`/`U32` guard reuses
`curlee_bounds_guard` from the array-bounds section above — its bound
(256/65536/4294967296) fits `int64_t`, so `t[i] = curlee_bounds_guard(v,
256, msg)` in place of `t[i] = v;` needs no new runtime helper. `U64`
needs its own `curlee_nonneg_guard(v, msg)` (checking `v >= 0` only,
emitted only when a `U64` store needs it), because `U64`'s bound
(`2^64 - 1`) does not fit the `int64_t` the reused guard's `len` parameter
takes. The VM has no static proof to fall back on, so it checks every
array store's value against the array's declared element kind
unconditionally (`ArrayValue::element_name` in `include/curlee/vm/value.h`)
— the same defense-in-depth its pre-existing, unconditional array-bounds
check already applies — so an accepted-but-unproven program's runtime
behavior can never disagree between `run` and the emitted C's guard.

## Range facts and widening for U8/U16/U32

Reading a `U8`/`U16`/`U32` value used to give the verifier nothing to work
with: `t: [U8; N]` and `q: [Int; 256]`, `q[t[i]]` failed to type-check at
all (an array index had to be exactly `Int`), and even the widened form
`q[t[i] + 0]` could not prove `t[i] < 256` — the read carried no fact
bounding it, so the same width the narrowing-store obligation above
*enforces on write* was invisible on *read*.

**Widening.** `U8`/`U16`/`U32` now stand in for a plain `Int` anywhere one
is expected: a `let` initializer, an assignment, a call argument, a
return value, or an array index (`type_check.cpp`'s `widens_to_int`,
applied at each of those five sites). This is the exact same widening
`+`/`-`/comparisons already gave these widths (`is_widening_unsigned`);
it now fires without needing an operator to trigger it. `U64` is excluded
— it does not fit `Int` — so a `U64` value in any of these five
positions is still a type error, same as before.

**The range fact.** Independent of widening, every `U8`/`U16`/`U32` value
now carries `0 <= v <= 2^k - 1` as a solver fact the moment it is
produced — an array element read, a function parameter — via
`push_range_fact` in `src/verification/checker.cpp` (`U64` is excluded
here too: see "`U64` has no upper bound to check" above; the same reason
applies to a read as to a store). This is sound because the width is not
a hint, it is enforced: the narrowing-store obligation above, the runtime
guard `build` emits, and the VM's own unconditional check all already
guarantee a `U8`/`U16`/`U32` binding can never hold anything outside its
range at runtime — assuming that range on read states a fact the type
already established, and reads nothing that was not already proven true
on write. A fact is pushed into the same scoped `facts_` list every other
obligation reads (`push_scope`/`pop_scope`), so it is visible for the
rest of the current scope exactly like any other fact, including after
the value is copied into a plain `Int` binding (`let v: Int = t[i];
q[v];` needs no guard: the fact was pushed when `t[i]` was read, and
`v == t[i]` is what a `let` already asserts).

A function's own **parameter** gets this fact once, at the top of
`check_function`, because the type checker already guarantees no call can
supply anything outside its declared width — without it, a genuinely
`U8`-typed parameter stored into a `U8` array element failed the
narrowing-store obligation with an out-of-width counterexample (`p@0 =
256`) that no real call could ever produce.

An **opaque hardware read** — `phys_read_u8`/`u16`/`u32`, `port_inb`/
`inw`/`inl`, and `Phys<T>.read()` — gets the same fact for the same
reason a step further out: the read is still opaque (no axiom relates it
to anything else, and a `requires`/`ensures` mentioning it is still
rejected), but the WIDTH is a hardware guarantee regardless of what the
device returns — a 32-bit MMIO read cannot physically return a value
`phys_read_u32`'s own 32-bit width does not fit. This is what lets a
`U32` MMIO read stored into a `[U32; N]` array (the multiboot2
framebuffer-tag pattern: four opaque reads laundered through a static
scratch array before an extern call) pass the narrowing-store obligation
with no change to that code at all.

**Ingested arrays.** `ingest("weights.npy")` reads the file once, at
compile time, and the resolver never writes it again; a `weights[i] = v;`
afterward is a hard error (`type_check.cpp`'s `immutable_globals_`, and
`checker.cpp`'s own `ArrayMeta::ingest_bounds`/`const_values` check as
defense in depth), which is what makes the read side sound. Every read of
an ingested array assumes `min <= weights[j] <= max` — the actual minimum
and maximum byte in the file (`collect_globals`'s `ingest_min_max`,
decoded from the resolver's `ingest_elements` payload), not just the
declared element kind's own width. A table whose largest entry is 63
indexes a 64-element array with no guard; the identical table with one
entry changed to 64 does not — the bound is the data's, not the type's.

**`const` arrays reuse this exact mechanism.** A `const` array (a list
or repeat literal) is immutable by construction — the same
`immutable_globals_`/defense-in-depth check rejects a store into one —
so `collect_globals` seeds the identical `ArrayMeta` fields from the
literal's own elements instead of a decoded byte payload
(`const_list_values`/`min_max_of`). A `const` array goes one step
further at a *compile-time-constant* index: the read's exact value is
known (`elem_val == <the literal value>`, asserted directly), not just
its range — reading `NES[3]` from a `const` array proves the specific
value at slot 3, while `NES[i]` for a variable `i` falls back to the
same `min <= NES[j] <= max` fact an ingested array gets.

## Assignment and loop-carried mutation (issue #268)

Since issue #268, the language has **assignment statements** (`x = expr;`
reassigns an existing local `let` binding). This is the mechanism that makes
loop-carried mutation expressible:

```curlee
fn sum_to(n: Int) -> Int {
  let total: Int = 0;
  let i: Int = 0;
  while (i < n)
    [ invariant 0 <= i && i <= n && total >= 0;
      decreases n - i; ]
  {
    i = i + 1;
    total = total + i;
  }
  return total;
}
```

Here `i` (and `total`) are *loop-carried*: each iteration reassigns them, so the
`decreases n - i` variant strictly decreases every iteration and the invariant
is re-checked against the post-mutation state. Bounded sums, cursor walks
(`p += (size + 7) & ~7`), and driver state machines are all expressible this
way.

**Verifier semantics.** Each declaration *and* each assignment binds the name to
a **fresh solver symbol** (`name@N`), constrained to the RHS value
([`fresh_symbol`](src/verification/checker.cpp:559) /
[`assign_var`](src/verification/checker.cpp:588)). The pre-mutation symbol stays
in the solver's history, so facts referencing it (a loop `decreases` variant
lowered before the assignment) remain valid and the post-mutation re-check is
non-vacuous. Assignment targets are limited to local `let` bindings: parameters
and ghost snapshots are read-only (call-site `ensures` inheritance assumes
callee parameters keep their entry values; ghost snapshots freeze a pre-state
value).

**Preservation against the post-mutation state.** The preservation obligation
runs the body **once** with `invariant && cond` assumed as facts, then
obligation-checks each invariant and the variant at body end. The loop-carried
variables — the names the body *assigns*, collected by
[`collect_assigned_names`](src/verification/checker.cpp:1950) — are first
abstracted: each is rebound to a fresh *unconstrained* symbol before the
invariant/cond facts are assumed, so the proof quantifies over every reachable
iteration state (the standard partial-correctness induction hypothesis) rather
than the specific entry values. A body that mutates a loop-carried variable in a
way that breaks the invariant therefore **fails loudly** with a span-precise
counterexample model. Because every `let` also binds a fresh symbol, a shadowing
`let i: Int = -5;` inside the body is a *distinct* constant: the invariant is
re-proven against the shadowed value, so shadowing can no longer make
preservation vacuous.

**Post-state carries the loop-carried bindings.** After the loop, the
continuation sees the loop-carried names rebound to their **post-body** symbols
(the values after the final iteration), constrained by `invariant && !cond`
lowered against those same post-loop symbols. The pre-loop `let` facts do *not*
leak: `let total = 0; while (i < n) [...] { total = total + 1; } return total;`
proves `ensures result == n` but rejects `ensures result == 0` (the continuation
no longer sees the entry `total == 0`). Names shadowed by a `let` inside the
body are excluded — their assignments target the loop-local shadow, and the
outer binding is unchanged by the loop. Loops without a contract block
(legacy single-pass mode) rebind names the body assigns to fresh *unconstrained*
symbols, since there is no invariant to constrain the post-loop value.

**Branch joins.** An `if`/`else` (or `match`) that reassigns a name in a branch
joins the branch post-states into the continuation: the name is rebound to a
fresh symbol constrained to be one of the branch-end values (falling back to
the pre-branch value for a branch that leaves it untouched, or for the if's
not-taken path). The continuation therefore proves disjunctive facts
(`ensures result == 0 || result == 1` after `if (c) { x = 1; }`) but cannot
assume a specific branch value. Branch-local facts that pin the branch-end
symbols are retained; the branch condition assumption itself is not (the
continuation must not assume the branch was taken).

**Fuel.** The static cost model lowers a loop's `decreases` variant against the
PRE-loop bindings (recorded at loop entry), so the fuel formula
`(D_0 + 1) * (cost(c) + cost(B))` is tied to the real entry value of the variant
— see `docs/fuel-contracts.md`.

## Remaining limitations

- **Opaque effects.** `vec.set` / `vec.push` / `phys write` are lowered to
  uninterpreted functions, so a `decreases`/`invariant` expression referencing
  such a value is opaque to the solver. Effectful operations with real axioms
  (which would require re-checking invariants against a *post-effect* state)
  are future work.
- **No global mutable state / references.** Mutation is local to a function
  body via assignment; affine/linear typing is tracked separately (issue #263).
