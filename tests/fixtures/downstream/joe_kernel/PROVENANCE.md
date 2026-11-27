# IRQ SNN guard proof corpus provenance

These two fixtures are byte-for-byte copies of Curlee sources from the same
owner's sibling repository at commit
`27216828917df9858e03dbc5d59a82101df2a61a`:

- `kernel/irq_snn_guard.curlee`
- `kernel/irq_snn_guard_test.curlee`

Both files retain their original
`SPDX-License-Identifier: LicenseRef-Capsize-Proprietary` notices, because
any edit would break the SHA-256 pins below. License disposition: these are
Capsize-owned sources, and this repository's Apache-2.0 terms apply to them
regardless of the retained header line (see the carve-out in
`LICENSE_SCOPE.md`); the retained line is a provenance record, not a
separate license grant. This is same-owner downstream integration; it does
not claim independent authorship or third-party provenance. The source comments identify the fixed-point
weights as provisional calibration constants, not trained production weights.

SHA-256 checksums:

(The `state` parameter was renamed to `st` when `state` became a reserved
word for typestate declarations; behavior is unchanged.)
- `irq_snn_guard.curlee`: `a10930dc6e10bccc89512c1a38267542aca980125fab2c23a5eaec6462e9d045`
- `irq_snn_guard_test.curlee`: `5843575c95c7e04875c840f3480cc534db4c258bd9dfc2ad3eb249e0d297a279`

The registered `curlee_verify_irq_snn_guard` CTest reuses the normal `curlee`
target. Expected outcomes are:

- `curlee check --strict-loops irq_snn_guard_test.curlee` succeeds.
- `curlee run --fuel 3000000 irq_snn_guard_test.curlee` exits successfully
  with result `0`; the fixture exhausts the 8192-row logic-unit table.
- A clearly labeled temporary caller mutation changes the logic-step
  membrane argument to `32`. Strict checking rejects that mutated caller with
  a `requires clause not satisfied` diagnostic. The pinned upstream fixtures
  remain unchanged by this negative case.
