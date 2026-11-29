# AGENTS.md

Machine-readable guide for AI coding agents working in this repository.
Humans: see [CONTRIBUTING.md](CONTRIBUTING.md) for the full policy; this
file mirrors its build/test/quality gates for agent discovery.

## What this project is

Curlee is a verification-first programming language: if the verifier
cannot prove a contract, the program does not run. Follow that principle
in every change — unsupported constructs must produce clear diagnostics,
never silent guessing.

## Setup and build

Requires CMake 3.25+, Ninja, a C++23 compiler, and Z3 (system `libz3-dev`
or the vendored fallback CMake fetches automatically).

```bash
cmake --preset linux-debug
cmake --build --preset linux-debug
ctest --preset linux-debug --output-on-failure
bash scripts/smoke.sh
```

Other presets: `linux-debug-coverage` (coverage build), `linux-release`.

## Verification gates (must pass before submitting)

```bash
python3 scripts/assert_inventory.py
python3 tests/assert_inventory_tests.py
python3 scripts/curlee_quality/check.py all
bash scripts/format.sh
python3 scripts/coverage.sh --fail-under 100 --fail-under-branch 100 --fail-under-function 100
```

- C++23, `-Wall -Wextra -Wpedantic`; `.clang-format` and `.clang-tidy`
  are enforced. No `using namespace std;`. Prefer `std::expected` /
  `std::optional` over exceptions in the front end.
- Every behavior change ships tests. Prefer golden tests for diagnostics
  and verification failures (`tests/diagnostics/`, `tests/cli_diagnostics/`,
  `tests/lsp_hover/`).
- Production asserts need a preceding `ASSERT_INVARIANT` ID recorded in
  `scripts/assert_inventory.json`; never add a bare assert.
- Coverage exclusions (`GCOVR_EXCL_*`) need a paired marker and a specific
  reason. The marker total is ratcheted and must not grow.
- New runtime behavior must be deterministic (fixed seeds, bounded fuel,
  no ambient authority). Host interaction is capability-gated.

## Issue conventions for agents

- Pick up only issues that are bounded: problem + scope + acceptance
  checks present, no design decision required. `good first issue` and
  `ai-friendly` labels mark that shape; `status:needs-spec` means do not
  start.
- Keep changes small and scoped to the issue. Open a branch off
  `develop` (or the repo's current integration branch) and a PR with a
  conventional-style subject (`feat:`, `fix:`, `tests:`, `docs:`).
- Sign off commits: `git commit -s` (DCO, Apache-2.0 outbound).
- Record verification evidence in the PR: commands run, results, and any
  excluded/skipped checks. Do not claim a check passed if it did not run.
