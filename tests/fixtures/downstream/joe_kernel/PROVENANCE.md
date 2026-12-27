# IRQ SNN guard proof corpus provenance

These two fixtures derive from Curlee sources in the same owner's sibling
repository at commit `27216828917df9858e03dbc5d59a82101df2a61a`.
`irq_snn_guard_test.curlee` is a byte-for-byte copy. `irq_snn_guard.curlee`
carries one deliberate local deviation: four comment words mangled by the
`state` -> `st` rename (`stateep`, `stateorm`, `stateates` x2) are restored
to `step`, `storm`, `states` for readability. No code, literal, or contract
bytes changed; the SHA-256 pin below was updated accordingly:

- `kernel/irq_snn_guard.curlee`
- `kernel/irq_snn_guard_test.curlee`

Both files retain their original
`SPDX-License-Identifier: LicenseRef-Capsize-Proprietary` notices. License disposition: these are
Capsize-owned sources, and this repository's Apache-2.0 terms apply to them
regardless of the retained header line (see the carve-out in
`LICENSE_SCOPE.md`); the retained line is a provenance record, not a
separate license grant. This is same-owner downstream integration; it does
not claim independent authorship or third-party provenance. The source comments identify the fixed-point
weights as provisional calibration constants, not trained production weights.

SHA-256 checksums:

(The `state` parameter was renamed to `st` when `state` became a reserved
word for typestate declarations; behavior is unchanged.)
- `irq_snn_guard.curlee`: `c98d4dd6ad0f4ae734aecb0b38a860c0e245cc335bf486e4aeec6a51587a3ff7`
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
