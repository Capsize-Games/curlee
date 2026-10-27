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
| Refinements | `where` predicates are checked against the declared type or binding. | [Syntax](Language-Syntax.md) |
| Integer and Boolean predicates | Supported operators and type limits are listed in the syntax reference. | [Syntax](Language-Syntax.md) |
| Bounded universal predicates | `forall v in lo..hi: p` ranges over the half-open interval; it is bounded, not unrestricted first-order quantification. | [Contract language](contract-language.md) |
| Array reads | Reads in contracts require a proof of `0 <= index < length`. Static-array invariants and frame clauses provide the documented state reasoning. | [Contract language](contract-language.md) |
| Ghost functions | A limited single-return expression can be expanded in contracts; other ghost calls do not reveal their body to callers. | [Contract language](contract-language.md) |
| Loop reasoning | Declared invariants and decreasing variants are checked; uncontracted loops have the single-pass limits described in the loop guide. | [Loop contracts](loop-contracts.md) |
| Static fuel | A declared `fuel` bound is checked against the implemented cost model; constructs without computable bounds fail closed. | [Fuel contracts](fuel-contracts.md) |
| Trusted boundaries | Physical-memory operations and extern calls have explicit trust assumptions; hardware values remain opaque to ordinary proofs. | [Running programs](Running-Programs.md) |

## Guarantee taxonomy

Each surface carries exactly one kind of guarantee. A proof never
implies a guarantee from another column.

| Surface | Guarantee | Status |
| --- | --- | --- |
| `requires` / `ensures` on scalars and fixed arrays | Functional correctness | Proved within the model |
| Refinements, bounded `forall`, loop invariants | Functional correctness | Proved within the model |
| Fixed-array index obligations | Spatial memory safety | Proved within the model |
| Static invariants and frame clauses | Functional correctness of shared state | Proved within the model |
| Fuel bounds | Resource exhaustion is bounded | Proved against the cost model |
| `addr_of` values, `phys` / port I/O, extern results | None (trusted input) | Explicitly out of scope |
| Integer overflow behavior | None, or 64-bit range when marked | Opt-in per function via `strict_overflow` ([issue #338](https://github.com/w4ffl35/curlee/issues/338)) |
| Heap use-after-free / double-free | Temporal memory safety | Gap in [issue #339](https://github.com/w4ffl35/curlee/issues/339) |
| Cross-object pointer arithmetic | Spatial memory safety | Gap in [issue #340](https://github.com/w4ffl35/curlee/issues/340) |
| Capability confinement across units | Privilege separation | Gap in [issue #345](https://github.com/w4ffl35/curlee/issues/345) |
| Multi-driver address-space sharing | Tenant isolation | Gap in [issue #345](https://github.com/w4ffl35/curlee/issues/345) |
| Executable behavior of verified source | Correspondence, not proof | Gap in [issue #343](https://github.com/w4ffl35/curlee/issues/343) |
| Hardware, boot, drivers, solver, toolchain | Assurance, not proof | Gap in [issue #344](https://github.com/w4ffl35/curlee/issues/344) |
| Typestate and linear consumption | State safety | Planned in [issue #263](https://github.com/w4ffl35/curlee/issues/263) |

Floating-point contracts have a separate model and limits documented in the
[float verification decision and implementation record](../plans/issues/10-float-type-verification.md).
Constant-array ingestion is also documented as an explicit boundary in the
[ingestion design record](../plans/issues/11-constant-array-ingestion.md):
the bytes are loaded and checked for their declared representation, but their
contents are not general solver facts.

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
- Dynamically sized arrays, general pointer arithmetic, and unrestricted heap reasoning
  are outside the documented fragment. Fixed-size arrays have per-access
  bounds obligations.
- Imported source bodies are verified after module merging. Direct qualified
  calls discharge the callee's preconditions and track its static effects;
  supported let-bound call results can contribute postconditions to later
  obligations. This does not imply arbitrary nested call-expression lowering
  or optional module interfaces; further composition work remains in
  [issue #265](https://github.com/w4ffl35/curlee/issues/265).
- Functions with signatures outside the verification model, such as `String`
  parameters, reject contract annotations. Clause-free hosted String functions
  remain accepted by the typechecker and supported runtime paths.
- Contract integer arithmetic is unbounded despite fixed-width runtime
  arithmetic. This known gap was reproduced during review and remains in
  [issue #338](https://github.com/w4ffl35/curlee/issues/338). Do not rely on an
  accepted proof involving integer overflow as evidence of the corresponding
  runtime property.
- Planned typestate and relational/equivalence verification are tracked in
  [issues #263](https://github.com/w4ffl35/curlee/issues/263) and
  [#264](https://github.com/w4ffl35/curlee/issues/264). They are not current
  language features.

## Source and historical record

The earlier wiki snapshot is retained at
[`archive/Verification-Scope-wiki-2026-08.md`](archive/Verification-Scope-wiki-2026-08.md)
for provenance. It predates several implemented features and is not a current
scope statement. Its source revision is recorded in
[`wiki-migration-history.md`](wiki-migration-history.md).
