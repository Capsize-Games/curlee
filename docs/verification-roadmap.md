# Verification use case and scope decisions

## Current use case

The repository's demonstrated verification target is a small freestanding
kernel/driver porting workload. Audit fixtures model state mutation, port I/O,
register operations, fixed arrays, module state, and physical-memory access
([`tests/audit/`](../tests/audit/)). The [joeOS readiness report](../plans/joeos-port-readiness.md)
records exercised patterns and remaining integration gaps. These fixtures do
not establish a complete driver or kernel port.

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

Cross-module contract composition, typestate, and relational/equivalence
verification remain separate work recorded in [issue #265](https://github.com/w4ffl35/curlee/issues/265),
[issue #263](https://github.com/w4ffl35/curlee/issues/263), and
[issue #264](https://github.com/w4ffl35/curlee/issues/264). Their open status
does not imply implementation.
