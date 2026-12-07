# Verification use case and scope decisions

## Current use case

The repository's demonstrated verification target is a small freestanding
kernel/driver porting workload. Audit fixtures model state mutation, port I/O,
register operations, fixed arrays, module state, and physical-memory access
([`tests/audit/`](../tests/audit/)). The [joeOS readiness report](../plans/joeos-port-readiness.md)
records exercised patterns and remaining integration gaps. These fixtures
test isolated patterns, not a complete driver or kernel port.

Another concrete use case is the JOE OS IRQ/device anomaly guard in
[the IRQ guard](https://github.com/w4ffl35/joe/blob/27216828917df9858e03dbc5d59a82101df2a61a/kernel/irq_snn_guard.curlee) and its companion test at JOE revision
`27216828917df9858e03dbc5d59a82101df2a61a`. It uses 2-bit input
features, a 5-bit membrane state, an explicit finite-state detector, and a
bounded transition space of 8,192 states. On the inspected source revision,
`curlee check --strict-loops` succeeded; `curlee run --fuel 3000000` returned
result 0 in 0.69 seconds. These are command results for that fixture, not a
claim of trained-model accuracy or deployed interrupt handling. Preserve the
source revision and test evidence with the corresponding issue record.

The inspected Prometheus project (revision
`f33cbcf4e9d1cf403a696bfcc17d72aa1ed1df95`) is a separate C11 ANN/SNN implementation
using double arrays and scores. Its owner has not selected a Curlee product
dependency, and inspection found no integer-kernel detector there. It is not
the basis for the Curlee use-case claim. Related JOE and NIR-C work provides a
fixed-event ABI and a quantized-weight loader (NIR-C revision
`3d5a6b1142937cfd5da253857fb9eba4ed42c5b9`), but the JOE guard weights are provisional,
not trained. Training, NIR export, and an ingest path remain open work; do not
describe them as implemented or validated.

## Decision record (issue #243)

[Issue #243](https://github.com/Capsize-Games/curlee/issues/243) asks for one
concrete use case to grow the supported fragment toward, plus a published
fragment roadmap and decidable-scope rules. This section records that
decision.

Selected use case: small freestanding kernel/driver functions for the JOE OS
port. The fragment grows toward proving bounded, fixed-size, no-heap driver
logic: module-state mutation, port I/O, bitwise register handling, fixed
arrays, and physical-memory access under explicit trust assumptions. The
audit probes in [`tests/audit/`](../tests/audit/) and the IRQ guard cited
above are the conformance instances: fragment work is done when it lets more
of those patterns carry proofs, and a proposal is out of scope when those
patterns cannot exercise it.

Candidate considered and deferred: verified agent actions (small provable
functions for LLM output). No consumer has selected a Curlee dependency for
that workload, and the repository's demonstrated verification demand is the
kernel/driver port. It remains a future candidate, not the current target.
Revisiting it requires a tracked issue naming the consumer and acceptance
fixtures before any fragment growth is claimed for it.

Fragment growth serving the selected use case, in deliberate order:

1. Landed: function contracts, refinements, bounded `forall`, array reads
   with bounds obligations, static invariants and frame clauses
   ([issue #317](https://github.com/Capsize-Games/curlee/issues/317)), loop
   invariants and variants, fuel bounds, and opt-in `strict_overflow`
   arithmetic ([issue #338](https://github.com/Capsize-Games/curlee/issues/338)),
   cross-module contract composition
   ([issue #265](https://github.com/Capsize-Games/curlee/issues/265)), typestate
   for compile-time state tracking
   ([issue #263](https://github.com/Capsize-Games/curlee/issues/263)),
   straight-line relational/equivalence verification
   ([issue #264](https://github.com/Capsize-Games/curlee/issues/264)), and
   verifier-visible ingest constants
   ([issue #312](https://github.com/Capsize-Games/curlee/issues/312)).
2. Ordered candidates: none currently queued. Each future candidate lands
   only through its own tracked issue meeting the scope rules below.
3. Separate research, not use-case growth: loop-bearing
   relational/equivalence verification (straight-line bodies landed under
   [issue #264](https://github.com/Capsize-Games/curlee/issues/264); loops fail
   closed).
4. Explicitly out of scope for this use case: length-symbolic slices and
   heap/temporal reasoning ([issue #339](https://github.com/Capsize-Games/curlee/issues/339)),
   pointer provenance ([issue #340](https://github.com/Capsize-Games/curlee/issues/340)),
   phys/extern range framing ([issue #341](https://github.com/Capsize-Games/curlee/issues/341)),
   and privilege separation with tenant isolation
   ([issue #345](https://github.com/Capsize-Games/curlee/issues/345)).

The decidable-scope rules are normative in
[Verification Scope](Verification-Scope.md) ("Scope rules for future
changes"); the checklist in "Deciding whether a feature belongs in scope"
below restates them for proposal triage. No fragment extension is described
as supported until every condition there holds in the same change.

## Deciding whether a feature belongs in scope

An issue proposing verification support should identify:

1. The real source pattern and the property the user needs proved.
2. Exact syntax and semantics, including rejected cases and trust boundaries.
3. A bounded solver model, termination/resource limit, and failure behavior.
4. Positive, negative, and caller/return/loop tests that make the result
   decidable from repository evidence.
5. Whether the feature is needed for the use case or is a separate research
   direction.

The implementation must fail closed: an unsupported or unproved obligation
cannot be treated as proven or bypassed with a runtime check. Existing bounded
`forall`, frame clauses, and static-array reasoning do not imply unrestricted
quantification, general heap reasoning, or arbitrary nonlinear arithmetic.
See [Verification Scope](Verification-Scope.md) for current behavior and
limits.

## Tracked verification work

Cross-module contract composition, typestate, and straight-line
relational/equivalence verification have landed and are recorded in
[issue #265](https://github.com/Capsize-Games/curlee/issues/265),
[issue #263](https://github.com/Capsize-Games/curlee/issues/263), and
[issue #264](https://github.com/Capsize-Games/curlee/issues/264). Loop-bearing
equivalence remains separate future work; an open issue status elsewhere
does not imply implementation.
