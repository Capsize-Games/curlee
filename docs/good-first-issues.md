# Good first issues

Starter tasks for new contributors. Every task below is a bounded slice
of a real, still-open tracked item — no task here is invented. Sources:
the tracked backlog (imported from the GitHub tracker) and commit `49ae560` (v1.7.0), which records #292, #334,
#327, #320 and #294 as left open for follow-up, plus the FIN-02 card for
#249. When a slice lands, link this page from the issue and follow the
triage rules in [governance-plan.md](governance-plan.md): a task earns
`good first issue` only while it stays independently reproducible and
small, and an issue keeps exactly one `area:*` label plus `status:ready`
once the maintainer has reproduced it.

Each task lists a reproducer you can run today, the bounded scope, the
acceptance check a reviewer will apply, and the files involved. Build
and test commands are in [CONTRIBUTING.md](../CONTRIBUTING.md); the
coverage gate is 100% of the counted set, so any production-code change
needs its tests in the same pull request.

## 1. Give the bare coverage exclusions in `value.h` a reason or a test (#249)

- **Source:** tracked backlog #249 ("Track and reduce GCOVR_EXCL_LINE
  usage in the 100% coverage gate"); FIN-02 requires a marker triage
  list; v1.7.0 (#249) added a ratchet that fails on marker-count growth.
- **Reproducer:** `python3 scripts/coverage_exclusions.py` lists the
  `GCOVR_EXCL_LINE` markers in `include/curlee/vm/value.h` (11 at the
  time of writing, all already reasoned `GCOVR_EXCL_LINE: <why>`; the
  bare-marker problem this task originally targeted is already fixed).
- **Scope:** Only `include/curlee/vm/value.h`. Pick one reasoned marker
  whose excluded line can be covered by a real test, add that covering
  case to the VM value tests, and remove the marker. Do not touch other
  files' allowlist counts, and do not grow the total marker count.
- **Acceptance check:** `python3 scripts/coverage_exclusions.py` passes
  with the `include/curlee/vm/value.h` marker count reduced; the coverage
  ratchet does not grow; the relevant VM test binary passes under
  `ctest --preset linux-debug`.
- **Files:** `include/curlee/vm/value.h`, `scripts/coverage_exclusions.py`
  (allowlist entry only), `tests/vm_tests.cpp`.

## 2. Measure the 32-bit cost of `Int` lowering to `int64_t` (#292)

- **Source:** tracked backlog #292 ("measure before optimizing");
  explicitly left open in `49ae560`.
- **Reproducer:** `include/curlee/codegen/codegen.h` documents that
  `main` is emitted as `int64_t curlee_main(void)` — Curlee `Int` always
  lowers to `int64_t`, including for the i386 freestanding target named
  in [platform-support.md](platform-support.md). Generate C for a small
  integer-heavy sample (for example `tests/run/addition.curlee`) for
  both x86-64 and i386 targets and compare the emitted code.
- **Scope:** Measurement only — no codegen change. Produce the size /
  instruction-count comparison and record it in the issue (or a short
  note under `docs/` if the maintainer asks). If the cost is negligible,
  recording that with numbers closes the investigation half of #292.
- **Acceptance check:** The report names the exact samples, compiler
  flags, and target flags used, is reproducible from commands pasted in
  the report, and reaches an explicit conclusion (cost found / not
  found) instead of proposing an optimization.
- **Files:** `include/curlee/codegen/codegen.h`, `src/codegen/codegen.cpp`,
  `scripts/benchmark.py`, `docs/platform-support.md`, `tests/run/`.

## 3. Split the oversized functions in `chunk_codec.cpp` (#327)

- **Source:** tracked backlog #327 ("[quality-refactor] Clean up worst
  quality+coverage files"); v1.7.1 did the same job for the checker
  string family (#327, commit `a5b2c37`, extracting
  `checker_pred_text.h` with a new internal test group) — this is the
  same pattern at smaller scale.
- **Reproducer:** `python3 scripts/quality_audit.py --format json
  --out /tmp/qa.json` reports function-length / complexity violations in
  `src/vm/chunk_codec.cpp` (494 lines), below the project's 80-LOC /
  complexity-15 limits in CONTRIBUTING.md.
- **Scope:** Extract one self-contained helper family from
  `src/vm/chunk_codec.cpp` into an existing or new internal header,
  following the `checker_pred_text.h` extraction pattern. No behavior
  change: bundle bytes in and out stay identical.
- **Acceptance check:** The audit shows fewer violations for
  `src/vm/chunk_codec.cpp` and no new violations elsewhere;
  `tests/fuzz_regression_tests.cpp` fixtures under
  `tests/fuzz_regressions/chunk_codec/` still pass, plus the chunk-codec
  unit tests under `ctest --preset linux-debug`; happy, expected-error
  (truncated/corrupt chunk), and hostile-input cases are all exercised.
- **Files:** `src/vm/chunk_codec.cpp`, `src/vm/` (new internal header if
  needed), `tests/fuzz_regressions/chunk_codec/`,
  `tests/fuzz_regression_tests.cpp`.

## 4. Finish one build-once acceptance item for non-LSP targets (#334)

- **Source:** tracked backlog #334; `49ae560` says "#334 stays open
  for its remaining acceptance formalities" after the object-library
  work, and v1.7.1 (`74ded4a`) added `build_once_per_config_tests` for
  the LSP family.
- **Reproducer:** Read `tests/build_once_per_config_tests.cpp`: it pins
  the LSP JSON/frontend object libraries. Repeat its target scan over
  `CMakeLists.txt` for non-LSP executable targets to find any target
  still compiling the shared frontend sources directly instead of
  linking an object library.
- **Scope:** One target family only. Either rewire it to the existing
  object libraries and extend `build_once_per_config_tests` to pin it,
  or, if none remains, extend the test to assert that explicitly and
  record in the issue which formalities remain open.
- **Acceptance check:** `build_once_per_config_tests` passes and fails
  if the rewired target regresses to direct compilation (show this by
  temporarily reverting the wiring locally, not in the PR); build time
  for the touched configuration does not regress; full `ctest --preset
  linux-debug` stays green.
- **Files:** `CMakeLists.txt`, `tests/build_once_per_config_tests.cpp`.

## 5. Audit one README claim section against the stability docs (#294)

- **Source:** tracked backlog #294 ("docs: verify and clean up README
  (badges, stale capability claims, tone)"); v1.7.0 cleaned the README
  (#294 in `49ae560`) but left the issue open for follow-up.
- **Reproducer:** pick one capability-claim section of `README.md` and check every claim
  in it against [Stability-and-Supported-Fragment.md](Stability-and-Supported-Fragment.md)
  and [Verification-Scope.md](Verification-Scope.md).
- **Scope:** One README section. Report each claim as
  confirmed / corrected / removed with its source page; do not rewrite
  tone or sections outside the chosen one. Note: README edits are
  coordinated with the launch work — confirm the section with the
  maintainer before starting so this does not collide with it.
- **Acceptance check:** Every claim in the audited section cites an
  in-repo page or test that backs it; corrected claims match the cited
  page verbatim in substance; no new claim is introduced without a
  source; relative links in the edited section resolve to files in this
  repository.
- **Files:** `README.md` (one section), `docs/Stability-and-Supported-Fragment.md`,
  `docs/Verification-Scope.md`, `docs/platform-support.md`.

## Claiming a task

Comment on the issue first. The maintainer confirms the task is still
unclaimed and in scope, applies `status:ready` (and removes
`good first issue` once claimed, per the pipeline in
[governance-plan.md](governance-plan.md)), and your pull request links
the issue and follows the PR template's test-evidence and DCO sections.
