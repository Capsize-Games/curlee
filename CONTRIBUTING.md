# Contributing to Curlee

Thanks for contributing! Curlee is a verification-first language: **if it can't
prove a contract, the program doesn't run**. Keep that principle front and
center in every change.

## Project values

- **No proof, no run.** Unsupported constructs must produce clear errors, never
  silent guessing.
- **Small, test-driven changes.** Prefer golden tests for diagnostics and
  verification failures.
- **Deterministic by default.** New runtime behavior must be reproducible
  (fixed seeds, no ambient authority, bounded fuel).
- **Explicit `unsafe` boundaries.** Any host interaction (I/O, interop) must be
  capability-gated and documented.

## Development setup

Requirements (Ubuntu/Debian):

```bash
sudo apt-get update
sudo apt-get install -y cmake ninja-build g++ libz3-dev pkg-config
```

Build and test:

```bash
cmake --preset linux-debug
cmake --build --preset linux-debug
ctest --preset linux-debug --output-on-failure
bash scripts/smoke.sh
```

If `libz3-dev` is not installed, CMake fetches and builds Z3 from source
automatically (vendored path). CI also builds this path, so it must keep
working.

Other useful scripts:

- `bash scripts/coverage.sh`: coverage report (100% lines, functions and
  branches of the counted set required: production sources under `src/` and
  `include/` after gcovr exclusions, namely `GCOVR_EXCL_*` markers plus
  throw/unreachable-branch exclusions; this is not 100% of all production
  lines or branches, see below).
- `bash scripts/tidy.sh`: clang-tidy over the build's `compile_commands.json`.
- `bash scripts/format.sh`: clang-format over tracked sources.
- `bash scripts/rc_validation.sh`: release-candidate soak campaign.
- `python3 scripts/quality_audit.py --format json --out build/report.json`: quality gate.

## Code style

- C++23, `-Wall -Wextra -Wpedantic`, `.clang-format` + `.clang-tidy` enforced.
- Prefer `std::expected`/`std::optional` over exceptions for control flow in
  the front end (see `include/curlee/base/expected.h`).
- Keep functions small (quality gate: max 60 LOC / complexity 15).
- No `using namespace std;`.

### Asserts in production code

Production C++ assertions are reserved for internal producer/consumer
invariants, and compile out under `NDEBUG`. Their reviewed conditions and
justifications are recorded in [`scripts/assert_inventory.json`](scripts/assert_inventory.json).
CI scans both `src/` and `include/` and rejects unlisted assertions, changed
conditions and stale inventory entries. Run `python3 scripts/assert_inventory.py`
and `python3 tests/assert_inventory_tests.py` to check that policy.

A new assertion needs a preceding `ASSERT_INVARIANT` ID and a review of its
callers and producers. Input validation must return a diagnostic or a defined
failure in release builds; an assertion is not an input-validation mechanism.
If an internal invariant becomes falsifiable through source or an LSP request,
replace that boundary with a release-enabled check and add a regression test.

## Tests

- Every change should come with tests. Prefer golden tests for diagnostics,
  verification failures, and CLI output (see `tests/diagnostics/`,
  `tests/cli_diagnostics/`, `tests/lsp_hover/`).
- Deterministic unit tests live next to their subsystem (e.g.,
  `tests/resolver_tests.cpp`, `tests/vm_tests.cpp`).
- The `tests/correct_samples/` corpus is generated deterministically
  (`scripts/generate_correct_samples.py --seed 1337`). If you change the
  generator or language scope, bump `DATASET_VERSION` and regenerate.
- Curlee source (`.curlee` files under `stdlib/`, `examples/` and `tests/`)
  is held to three checks: every function has a contract that says something,
  numeric literals other than 0, 1 and 2 are named constants, and functions
  stay within 20 lines and files within 150 lines of at most 79 characters.
  Run `python3 scripts/curlee_quality/check.py all`. Each check has a ledger
  of what is over today that may only shrink; never add to it to make new
  code pass. `scripts/install-hooks.sh` runs the checks before each commit.
  See `docs/quality-checks.md`.
- Keep the coverage gate green (CI enforces 100% over the counted set:
  production sources under `src/` and `include/` after gcovr exclusions,
  namely all `GCOVR_EXCL_*` markers plus throw/unreachable-branch exclusions).
  Avoid `GCOVR_EXCL_LINE` markers where a real test is possible.
  The marker total is ratcheted (`exclusion_total` in
  `scripts/quality/coverage_baseline.json`) and must not grow;
  `scripts/coverage.sh` records the count in
  `build/coverage/exclusion-markers.json`. Never describe the gate as
  "100% coverage" without naming the counted set and its exclusions.

## Commit and PR process

- PRs against `master` are the default for collaborative work.
- The owner's explicit delivery order (commit, push, tag, release, direct
  integration) is authorization for those writes; do not gate an
  owner-ordered delivery on a PR or a review the owner told you to skip.
  Where GitHub branch protections enforce checks or reviews, those still
  apply: report the blocker instead of bypassing it.
- Conventional-style commit subjects (`feat:`, `fix:`, `tests:`, `docs:`, ...)
  match the existing history.
- CI must pass: debug+release build/test, coverage gate, quality audit,
  golden/orphan checks and the Curlee quality checks. Report real results;
  never present an unrun check as passing.
- For agent-driven changes: follow the code style, tests and coverage
  rules in this file; agent-specific instruction files are not published.

## License and contributions (DCO)

Curlee is licensed under the Apache License, Version 2.0; see `LICENSE`,
`NOTICE`, and `LICENSE_SCOPE.md`. Contributions are accepted under the
Developer Certificate of Origin (DCO): by submitting a contribution you
certify the DCO and license it on the same Apache-2.0 terms as the project
(inbound = outbound). No separate contributor license agreement (CLA) or
written agreement is required.

Sign off every commit with `git commit -s`, which adds a line like:

    Signed-off-by: Your Name <you@example.com>

Commits without a `Signed-off-by` line may be asked to be resent with one.

## Repository administration

- If this repository is transferred to a different owner/organization, update:
  - the in-repository documentation links in `README.md` and `docs/README.md`;
  - the anchors in `tests/readme_claims_tests.cpp`;
  - the `SECURITY.md` reporting URL.
