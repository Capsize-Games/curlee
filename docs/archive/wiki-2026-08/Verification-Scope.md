> Historical wiki snapshot from 2026-08-26. See [current documentation](../../README.md).

# Curlee Verification Scope (MVP)

This document pins down what **Curlee proves** (and what it does *not* prove) in the first verification milestone.

Curlee’s long-term goal (per GEMINI_CONVERSATION.md) is “verification-first” development: code should not run unless it satisfies its *declared contracts*.

The MVP is intentionally conservative: we only support a **small, decidable** logic fragment and clear rules for when verification succeeds/fails.

---

## 0) Goals

MVP verification should:

- Reject obvious unsafe/invalid calls (e.g. `divide(10, 0)` when `divide` requires `denominator != 0`).
- Support **function contracts** (`requires` / `ensures`) and **refinements** (`where`) as machine-checkable facts (see [[Glossary]]).
- Produce actionable diagnostics (point to contract, show model / counterexample when available).
- Be deterministic and fast enough to run on every edit.
- Never guess: if a contract/refinement cannot be interpreted within scope, compilation fails with a clear diagnostic.

---

## 1) Non-goals (MVP)

MVP does *not* attempt:

- Whole-program termination proofs.
- Full memory safety proofs.
- Linear/ownership types.
- Temporal logic constraints (e.g., `eventually(...)`, `never(...)`).
- Quantifiers (`forall`, `exists`), induction, or higher-order reasoning.
- Rich string theory (beyond “opaque String type” and equality, if even that).
- Producing a portable cryptographic proof certificate (Proof-Carrying Code) that is independent of the verifier.

(We can evolve toward these later, but they dramatically increase complexity.)

---

## 2) Threat model / meaning of “proven”

In MVP, “proven” means:

- Curlee translates contracts/refinements into Z3 constraints.
- Curlee uses Z3 to decide whether a call/return obligation holds.
- If Z3 says the obligation can be violated, Curlee rejects the program.

This is a **trust-the-solver** model (common in practice). For multi-agent sovereignty we will later define how to ship and verify bundles; MVP focuses on the *local* correctness gate.

---

## 3) Contract surface syntax (MVP)

### 3.1 Function contracts

Contracts attach to functions:

```curlee
fn divide(numerator: Int, denominator: Int) -> Int
  [ requires denominator != 0;
    ensures result * denominator == numerator; ]
{
  return numerator / denominator;
}
```

Rules:

- `requires <pred>`: 0+ clauses allowed.
- `ensures <pred>`: 0+ clauses allowed.
- `result` is a reserved identifier in `ensures` and refers to the returned value.

### 3.2 Refinements

Refinements can appear on:

- variable bindings
- function parameters

Examples:

```curlee
let x: Int where x > 0 = 5;

fn takes_pos(x: Int where x > 0) -> Int {
  return x;
}
```

---

## 4) Logic fragment (MVP)

MVP supports **quantifier-free linear integer arithmetic + booleans** (roughly: QF_LIA) plus equality.

### 4.1 Types in logic

- `Int` maps to Z3 Int.
- `Bool` maps to Z3 Bool.
- `String` is *not* part of the logic initially (either unsupported in contracts or only equality).
- `Vec` is treated as a non-scalar/uninterpreted signature type in MVP; predicate reasoning over
  vector contents/indices is out of scope.
- Fixed-size array bindings `[T; N]` (freestanding locals, issue #278) are modeled in the solver
  with Z3's array theory: element reads lower to `select`, element writes to `store`, so
  read-over-write coherence is exact. **Every element access carries a per-access index-bounds
  obligation** (`0 <= i < N`) discharged against the current facts — constant out-of-bounds
  (including negative) indices are rejected by the type checker first; symbolic indices must be
  provably in bounds (the loop-invariant machinery discharges this for bounded ring indices), and
  an unprovable index fails verification with a model note. Predicates themselves cannot reference
  array elements (out of scope; see §4.5).

### 4.2 Struct field references in verification expressions (MVP)

The verifier supports **in-scope struct field references** (for example `p.x`) in expression-level obligations (call-site checks, return/ensures checks), with these limits:

- Only fields with scalar logical types (`Int`, `Bool`) are lowered.
- The base value must be an in-scope struct binding (parameter or local `let`).
- Non-scalar fields (for example nested non-`Int`/`Bool` payloads) are out of scope for expression lowering and are rejected with a hard error.

For locals initialized by a struct literal, scalar field initializers are reflected into verification facts for that binding (e.g., `let p: Point = Point{ x: 1 }` contributes `p.x == 1` in scope).

### 4.3 Predicate grammar (informal)

Allowed in `requires` / `ensures` / `where`:

- boolean connectives: `&&`, `||`, `!`
- comparisons: `==`, `!=`, `<`, `<=`, `>`, `>=`
- integer ops: `+`, `-`, `*` (restricted), `/`, `%`, and numeric literals
- bitwise: `&`, `|`, `^`, `~`, `<<`, `>>` (bit-precise 64-bit two's-complement model via Z3's bit-vector theory; right shift is arithmetic)

Restrictions (MVP):

- Division/mod are supported for the non-negative subset where the division-remainder
  identity `a % b == a - (a / b) * b` holds; predicates must constrain operands
  accordingly (for example `0 <= a && 0 < b`).
- By default, no non-linear arithmetic (`x * y` where both operands are symbolic).
  A product whose left or right factor is a division/modulo term is linear in Z3's
  Int theory and is accepted (e.g. `(a / b) * b` in the modulo identity).

### 4.4 Higher-power mode (explicit opt-in)

Curlee supports a documented higher-power verification mode behind explicit opt-in:

- Enable with environment variable: `CURLEE_VERIFY_HIGHER_POWER=1` (also accepts `true` / `on`).
- Scope change in this mode:
  - non-linear integer multiplication (`x * y` with two symbolic operands) is permitted in predicate/expression lowering.
- Default remains conservative:
  - without opt-in, the verifier emits `non-linear multiplication is not supported`.
- Determinism and safety behavior:
  - unsupported/out-of-scope constructs still produce hard diagnostics;
  - solver `unknown` remains a verification failure path.

### 4.5 Enum matching and path sensitivity

Enum values are supported for type checking, including `match` exhaustiveness checks.

Verifier behavior for `match`:

- If the scrutinee variant is syntactically known (for example `match (E::A(...))`), verifier checking is path-sensitive and visits only the reachable arm.
- For payload arms (`E::A(v)`), the payload binder is introduced in arm scope; when a concrete scrutinee payload expression is available and lowerable, that binder is constrained to the matched payload value.
- Full symbolic case-splitting over unknown enum values is still out of scope.

This keeps defaults decidable while improving practical path-sensitive checking for common enum patterns.

We can support **`k * x`** where `k` is a literal integer and `x` is an Int expression (linear), but we should reject `x * y` when both are symbolic.

### 4.5 Out-of-scope constructs (hard errors)

If a `requires` / `ensures` / `where` predicate uses features outside this scope, Curlee must:

- Emit a diagnostic pointing at the unsupported construct.
- Refuse to run/verify (do not silently drop or weaken the predicate).

Examples that are out of scope in MVP:

- Refinements/predicates over `Vec` values.
- Quantified/vector-global properties (e.g. "all elements are >= 0").
- Predicates over fixed-size array elements (`q[i]` inside a contract): the
  bounds obligation on body accesses is verified, but array contents are not
  part of the contract language (issue #278 MVP).

---

## 4.6 Freestanding exceptions (trusted deref, opaque MMIO, extern-assumed)

The freestanding target (see [[Running Programs]]) introduces three documented exceptions to the
verification surface. All are **freestanding-only** (the VM rejects them) and are modeled
conservatively — no fact is invented that the solver cannot support.

### 4.6.1 Trusted deref for `Phys<T>` addresses

`phys<U>(literal)` is a **trusted deref**: the compiler believes the literal address points at
the declared element type, without proof. This is the explicit contract of the `unsafe` +
`cap phys.mem` surface:

- The address must be a **compile-time literal** (constant-address rule).
- The compiler emits a volatile `uintN_t*` deref of the literal address.
- No memory-safety obligation is generated for the deref itself (that is the "unsafe" part).
- The caller is responsible for the address being valid in the target environment.

### 4.6.2 Opaque MMIO reads cannot be contracted

A `Phys<T>.read()` result (and anything derived from it) is **opaque** to the solver:

- `phys_read : Phys<T> -> T` is an uninterpreted function with **no axioms**.
- Contracts that reference an opaque read value **cannot be proven** and are rejected with a
  hard diagnostic (e.g. `cannot prove contract on opaque MMIO read value`, `cannot prove
  requires on opaque MMIO read value`, `cannot prove ensures on opaque MMIO read result`),
  each carrying the note `MMIO read is opaque; cannot prove this contract`.
- This is the conservative choice: the verifier never guesses a fact about hardware state.

### 4.6.3 Extern boundary: contracts assumed, not verified

For `extern fn` declarations, the contract on the extern is **assumed, not verified**:

- At a call site, the caller trusts the extern's declared signature (parameter types, return
  type, and any `requires`/`ensures` written on the declaration).
- The verifier emits a **Note** (never an error) at the extern boundary:
  `extern boundary: contract assumed, not verified`.
- The extern body (none exists) is never checked; the runtime/host must provide a symbol whose
  behavior matches the declared contract.

---

## 5) Verification semantics (MVP)

Curlee performs checks as *proof obligations*.

### 5.1 Facts / assumptions

At any program point we maintain a set of logical facts (assumptions), derived from:

- parameter refinements (`where`) in the current function
- local `let` refinements
- active function `requires` assumptions for the current function
- control-flow conditions (optional MVP+; see below)

### 5.2 Call-site rule (requires)

When calling `f(args...)`, Curlee must prove:

- current facts imply `f.requires` with parameters substituted

Formally, if current facts are $F$ and callee requires is $R$, we check:

$$ F \Rightarrow R $$

Implementation check:

- Ask Z3 if $F \wedge \neg R$ is satisfiable.
  - If SAT: there exists a model / counterexample → reject with diagnostic + model.
  - If UNSAT: obligation holds → call allowed.

### 5.3 Return rule (ensures)

For each `return e;` inside `f`, Curlee must prove:

$$ F \Rightarrow E[result := e] $$

(where $E$ is the conjunction of `ensures` clauses).

### 5.4 Refinement rule (where)

`x: Int where P(x)` means: after `x` is in scope, we assume $P(x)$.

If `where` references identifiers other than the refined variable, those must be in scope and well-typed.

---

## 6) Control flow facts (MVP vs next)

### MVP+

- Path sensitivity for `if` and `while` conditions:
  - `if (cond) { ... } else { ... }`: then-branch assumes `cond`, else-branch assumes `!cond` when `cond` can be lowered to a Bool fact.
  - `while (cond) { ... }`: the loop body assumes `cond` when `cond` can be lowered to a Bool fact.

- Loop invariants are supported with explicit syntax on `while`:

  ```curlee
  while (cond) [
    invariant P;
    invariant Q;
  ] {
    ...
  }
  ```

  Verifier obligations:
  - each invariant must hold at loop entry (`loop invariant not established` on failure),
  - each invariant is available as a fact inside the loop body,
  - each invariant is re-checked after body traversal (`loop invariant not preserved` on failure).

- `decreases D;` variants are supported: `D` must be non-negative at loop entry
  and strictly decrease each iteration (`decreases expression does not strictly
  decrease each iteration` on failure), giving real termination proofs for
  bounded loops.
- **Assignment** (`x = expr;`, see [[Language Syntax]] §2.3) mutates local
  `let` bindings and is how loop-carried variables change. Each declaration and
  each assignment rebinds the name to a **fresh solver symbol** constrained to
  the RHS value, so pre- and post-mutation values are distinct constants: a
  `decreases` variant is checked against the pre-iteration value and
  invariants are re-proven against the post-mutation state (parameters and
  `ghost let` snapshots are read-only and cannot be assigned).

- Loop limits retained:
  - no automatic invariant inference,
  - facts learned inside the body do not automatically flow out unless represented by declared invariants.

This is enough for early contract demos but will reject many provable programs.

### Next (recommended)

- Broaden symbolic `match` reasoning to unknown scrutinees (sound case-splitting with payload constraints).
- Consider bounded/controlled quantification behind explicit opt-in with clear diagnostics and tests.
- Add richer loop exit reasoning while preserving deterministic defaults.

---

## 7) Diagnostic requirements

When a proof obligation fails, diagnostics should include:

- Primary span (see [[Glossary]]): the call site or return expression.
- Note span: the contract clause (`requires` / `ensures`) that failed.
- Optional: a small model / counterexample rendered in terms of Curlee variables.

---

## 8) Multi-agent sovereignty notes (future)

For “proof-carrying tasks”, we eventually want to ship:

- a bundle: bytecode + manifest + declared capabilities + build hash (see [[Glossary]])
- verification metadata sufficient for a remote agent to re-check

MVP does not require Z3 proof certificates; it requires the receiver to re-run verification deterministically.

---

## 9) Acceptance tests (MVP)

Add tests that demonstrate:

- Call-site requires failure with a model / counterexample:
  - `divide(10, 0)` rejected.
- Simple refinement propagation:
  - `x: Int where x > 0` allows a call requiring `x != 0`.
- Ensures checking at return:
  - `ensures result >= 0` fails for `return -1`.
