# Adoption roadmap

This page is the public adoption roadmap for Curlee. It states how the
supported fragment is intended to grow, how external users can validate
Curlee on their own workloads, and what downstream integration evidence
exists today. It is a roadmap, not a release promise: a capability is
supported only when the [supported fragment](Stability-and-Supported-Fragment.md)
and [verification scope](Verification-Scope.md) say so, with tests in the
same change.

Curlee is in production-readiness stabilization. Linux is
the only supported build and test host; the freestanding output targets
are x86-64 and i386. No package-manager distribution, Windows or macOS
host, or production-readiness claim is made here.

## 1. Supported-fragment growth

Fragment growth is driven by one selected use case (small freestanding
kernel/driver functions for the JOE OS port) recorded in the
[verification roadmap](verification-roadmap.md) (decision record for
issue #243). Fragment work is done when it lets more of that workload
carry proofs; a proposal that cannot be exercised by that workload is
out of scope for this roadmap.

Already landed, per the verification roadmap and
[Verification Scope](Verification-Scope.md):

- Function contracts, refinements, bounded `forall`, array reads with
  bounds obligations, static invariants and frame clauses, loop
  invariants and variants, fuel bounds, and opt-in `strict_overflow`
  arithmetic.
- Verifier-visible ingest constants, cross-module contract composition,
  typestate and `@linear` consumption tracking, and straight-line
  relational equivalence (`equiv`).
- Borrowed slice parameters (`&[T]` / `&mut [T]`) with symbolic `len()`,
  scalar single-owner `Box<[T]>` over a bounded arena, checked `Ptr<T>`
  array pointers (same-function fragment), `modifies phys[START..END]`
  range framing, and module-level capability confinement.

Explicitly outside the current fragment, and not promised here:

- Slicing expressions (`a[lo..hi]`), stored slices, stored or nested
  `Box<[T]>`, general heap/temporal reasoning, cross-function or stored
  pointers, multi-driver tenant isolation, and loop-bearing equivalence
  remain separate tracked gaps in the
  [verification scope guarantee taxonomy](Verification-Scope.md).
- Unbounded quantification, arbitrary nonlinear arithmetic, dynamically
  sized arrays, and general pointer arithmetic are outside the documented
  fragment.

Every extension must meet the scope rules in
[Verification Scope](Verification-Scope.md) before it is described as
supported: a tracked issue with exact syntax, semantics, hard-error
cases and acceptance tests; a bounded solver model that fails closed;
a documented termination or resource limit; happy, sad, and bad-path
tests (a valid proof, a counterexample or rejected construct, and the
relevant caller/return/loop behavior); and support-page updates in the
same change.

## 2. External validation program

External validation means a named downstream user runs Curlee on a
named workload and reports reproducible evidence. It is not a download
count, a testimonial, or a claim of production use.

A validation report that this project can act on contains:

1. The exact Curlee revision and host (Linux distribution, compiler,
   system Z3 or vendored Z3) used.
2. The source workload, or a minimal reproducer derived from it.
3. The exact commands run (`curlee check`, `curlee run`, or
   `curlee build --link` as applicable) and their observed output,
   including failures.
4. Which obligations were proved, which were rejected or remain
   unproved, and which documented limit was hit.
5. Whether the result changed a downstream decision, stated plainly.

Reports are filed through the repository's issue tracker using the
bounded-task form described in the [governance plan](governance-plan.md),
with the workload and acceptance checks recorded before work starts.
Security findings follow [SECURITY](../SECURITY.md) instead and are not
filed as public validation reports.

Initial target for review, from the governance plan's measurement
plan: one reproducible integration report, including limitations, from
a named downstream revision. No external validation report is claimed
to exist until one is filed and recorded that way.

## 3. Downstream integration story

The downstream story is deliberately narrow:

- A downstream project writes small, bounded, fixed-size, no-heap
  functions in Curlee, checks their contracts with `curlee check`, and
  either runs the supported subset on the fuel-bounded VM or emits
  freestanding C and links an x86-64 or i386 kernel image with
  `curlee build --link`, subject to the
  [target restrictions](Stability-and-Supported-Fragment.md).
- Trusted boundaries stay explicit: physical-memory operations, port
  I/O, and extern function bodies are trust assumptions, not proved
  behavior. Hardware, the host operating system, the linker, and the
  C compiler remain outside a Curlee proof.
- Compiler output is not encumbered by Curlee's Apache-2.0 license:
  Curlee programs a downstream project writes, and the code the
  compiler emits from them, do not become subject to Apache-2.0 by
  being produced with Curlee. Curlee runtime files redistributed as
  part of Curlee itself remain Apache-2.0.

### JOEOS as the first documented case

JOEOS is the first documented downstream case, to exactly the extent
the in-repository evidence supports:

- The [verification scope](Verification-Scope.md) records the concrete
  target as verifying small freestanding functions for the JOE OS
  kernel and driver port, with Curlee probes modeled on JOEOS driver
  patterns in [`tests/audit/`](../tests/audit/) for mutation, x86 port
  I/O, bitwise register handling, fixed arrays, module state,
  physical-memory access, and array addresses. That page states this
  is a porting target, not a claim that a complete driver migration or
  production integration has shipped.
- The [verification roadmap](verification-roadmap.md) cites one JOEOS
  IRQ/device anomaly guard at a pinned JOE revision, where
  `curlee check --strict-loops` succeeded and a bounded
  `curlee run` returned result 0 on the inspected revision. Those are
  command results for that fixture, not a claim of trained-model
  accuracy or deployed interrupt handling; the guard weights are
  provisional, not trained.
- The audit report in the repository records which JOEOS driver
  patterns were exercised and where integration evidence is still
  needed. Patterns recorded as failing or partial there remain gaps;
  this roadmap does not upgrade them.

No other downstream integration, deployment, contributor count, or
adoption metric is asserted. A second case study is added here only
when a named downstream revision, exercised commands, and observed
results are recorded in the repository, as required by section 2.

## 4. What would change this roadmap

- A new supported-fragment entry lands with its tests and support-page
  updates, and section 1 is revised to move it from candidate to landed.
- A filed external validation report (section 2) is recorded, with its
  limitations, and section 3 gains that case.
- A maintainer publishes a release, distribution channel, or additional
  host platform only after the corresponding CI and test evidence
  exists; until then none is promised.
