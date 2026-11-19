# Compiler test / coverage inventory — ARCH-04 / JOE-J27

Refreshed 2026-11-11 (round 15). Source-matched to the tree at
refresh time. Supersedes the stale baseline behind GitHub #333.
Related: #302, #218, #249.

**GATE PASSES** — real gate run (no `--no-fail`) exited 0 with
ctest 308/308 and line/branch/function 100.0%/100.0%/100.0%
(see “Coverage gate”).

## How counts were obtained

All test/coverage commands run via the resource guard (single
slot, 1 thread):

```text
python3 scripts/run_limited.py bash scripts/coverage.sh        (real gate, this refresh)
python3 scripts/run_limited.py ctest --test-dir build/linux-debug-coverage -N
python3 scripts/run_limited.py build/linux-debug-coverage/curlee_contract_fixtures_tests
```

`scripts/coverage.sh` supports `--no-fail`; the gate run above
omits it, so the 100% line/branch/function gate is enforced (the
real gate, not the informational ratchet mode) — 100% of the counted set,
as defined in the FIN-02 wording below (2026-11-16). The recorded
gate verdict comes from the completing run under the guard:
ctest 308/308, then gcovr at 100.0%/100.0%/100.0%
(line/function/branch), exit 0 (see “Full CTest suite run”).

`build` is a symlink to
`/media/joe/Megatron/curlee-agent-builds/20261022/integration/build`;
`build/linux-debug-coverage` is the `linux-debug-coverage` CMake
preset (Ninja, Debug, `--coverage`); `build/linux-debug` is the
`linux-debug` preset. No source or `KANBAN.md` files were edited
for this inventory.

## CTest suites (build/linux-debug-coverage)

| Suite group | Count | Source |
|---|---:|---|
| Total registered CTest tests | 308 | gate-run ctest (308 passed, 0 failed) |
| `*cov*` coverage-backlog binaries | 161 | name contains `cov` (round 13 count; not recounted) |
| `curlee_codegen_compile_*` smoke | 37 | `tests/codegen/*.curlee` via `cmake/codegen_compile_smoke.cmake` |
| `curlee_cli_*` (non-cov) | 32 | `tests/cli_*_tests.cpp` |
| `curlee_verification_*` (non-cov) | 6 | `tests/verification_*_tests.cpp` |
| `curlee_compiler_*` (non-cov) | 1 | `tests/compiler_tests.cpp` |
| Other / core (lexer, parser, types, VM, LSP, bundle, etc.) | 68 | remainder |

Source files behind the suites:

| Source area | Count |
|---|---:|
| `tests/*.cpp` test binaries sources | 283 |
| `tests/assert_inventory_tests.py` (Python, not in CTest) | 1 |
| `CMakeLists.txt` `add_test` lines | 276 (all with `NAME`; multi-line forms) |

The 308 CTest count is the authoritative registered count for
the coverage preset; the 283 `.cpp` files do not map 1:1 because
codegen smokes and CLI golden tests are generated from fixtures,
and several binaries are split (`*_added`, `*_extra`,
`cov2..cov13`, `covm*`) for the coverage backlog. The new
binary in this refresh (round 15) is
`curlee_coverage_r15_tests` (passed in the gate run); the
round-14 binaries `curlee_coverage_r14_top_tests` and
`curlee_coverage_r14b_b_tests` also passed.
`build/linux-debug` still registers 262 tests: it was counted
(`-N`) in round 13 but not reconfigured or rebuilt since, so it
does not yet see the new binaries.

## Fixture harness

| Harness | Location | Fixtures | Result |
|---|---|---:|---|
| Contract fixtures | `tests/contract_fixtures_tests.cpp` → `curlee_contract_fixtures_tests` | 264 | `264 fixtures, 0 failed` |
| Contract fixture files | `tests/contracts/**/*.curlee` | 264 | matches harness count |
| External proofs | `tests/external_proofs_tests.cpp` → `curlee_external_proofs_tests` | 9 | `tests/external_proofs/*.curlee`, issue #244 |
| Legacy fixtures | `tests/fixtures/*.curlee` (top level) | 172 | exercised via CLI/CTest |
| All `.curlee` under `tests/` | — | 1183 | includes codegen, correct_samples, external_proofs, fuzz_regressions |

Fixture harness transcript (exact, coverage-preset binary):

```text
$ python3 scripts/run_limited.py build/linux-debug-coverage/curlee_contract_fixtures_tests
264 fixtures, 0 failed
EXIT:0
```

## CTest subset (round 13 gate run, exact lines)

The suites below ran inside the round 13 gate run (305/305);
kept as a prior all-pass transcript. Round 15's run had
308 tests and no failures (next section):

```text
 22/305 Test  #22: curlee_lexer_tests ....................................   Passed    0.00 sec
 23/305 Test  #23: curlee_parser_tests ...................................   Passed    0.02 sec
 63/305 Test  #63: curlee_contract_fixtures_tests ........................   Passed    1.26 sec
234/305 Test #234: curlee_coverage_r13_bottom_tests ......................   Passed    0.50 sec
235/305 Test #235: curlee_coverage_r13_top_tests .........................   Passed    0.23 sec
236/305 Test #236: curlee_coverage_r13_middle_tests ......................   Passed    0.02 sec
```

`ctest -N` tail, coverage preset (round 13, exact):

```text
  Test #305: curlee_coverage_r12_branches_tests

Total Tests: 305
EXIT:0
```

`ctest -N` tail, `linux-debug` (counted only, not rebuilt):

```text
  Test #262: curlee_ingest_robustness_cov2_tests

Total Tests: 262
EXIT:0
```

## Full CTest suite run (2026-11-11, refreshed)

Commands (via resource guard, real gate, no `--no-fail`):

```text
python3 scripts/run_limited.py bash scripts/coverage.sh   (this refresh, completing run)
```

Registered tests are now 308 in the coverage preset
(up from 307 at the previous refresh; `tests/*.cpp`
282 → 283, `add_test` lines 275 → 276). The round-15
addition is the working tree's
`curlee_coverage_r15_tests`
(registration in `CMakeLists.txt`). `build/linux-debug`
still registers 262: it was only counted (`-N`) in round 13,
not reconfigured, rebuilt or fully run since.

Gate run (`EXIT:0`, see “Coverage gate”):

```text
100% tests passed, 0 tests failed out of 308
lines: 100.0% (20904 out of 20904)
functions: 100.0% (2145 out of 2145)
branches: 100.0% (18307 out of 18307)
EXIT:0
```

This inventory run edited no `src/` or `tests/` files itself;
the working tree's `CMakeLists.txt` modification, modified
`src/verification/checker.cpp` / `src/verification/cost_model.cpp`
and untracked `tests/coverage_r14*_tests.cpp` /
`tests/coverage_r15_tests.cpp` files were already present
before the run, remain uncommitted, and no commit was made
for this inventory.

## Coverage gate — honest status

**GATE PASSES.** The gate run in this refresh omitted
`--no-fail`, so this verdict is the real gate, not the
informational ratchet mode. Exit 0, ctest 308/308, and
gcovr line/function/branch all at 100.0%. This supersedes
the prior “never passed” status (GitHub #302) for this
working tree; #302 should be re-checked against CI.

Gate definition (`scripts/coverage.sh`,
`.github/workflows/ci.yml`, `release.yml`): line, branch
and function all at `--fail-under 100`. Coverage exclusion
markers now 13748 across 48 files (`GCOVR_EXCL_LINE` 8757,
`GCOVR_EXCL_BR_LINE` 3473, `GCOVR_EXCL_START` 706,
`GCOVR_EXCL_STOP` 706, `GCOVR_EXCL_BR_START` 53,
`GCOVR_EXCL_BR_STOP` 53; tracked by #249; was 13746 across
48 files). Largest files: `src/verification/checker.cpp`
5841, `src/types/type_check.cpp` 2216,
`src/parser/parser.cpp` 1603,
`src/compiler/emitter.cpp` 1287, `src/vm/vm.cpp` 760.

Gate run: `python3 scripts/run_limited.py bash
scripts/coverage.sh` (no `--no-fail`) completed with:

```text
100% tests passed, 0 tests failed out of 308
lines: 100.0% (20904 out of 20904)
functions: 100.0% (2145 out of 2145)
branches: 100.0% (18307 out of 18307)
EXIT:0
```

Fresh reports are on disk at
`build/coverage/coverage-summary.json` (with
`coverage.txt` / `coverage.html`, regenerated this run).
Round 13's gcovr verdict, for reference:

```text
lines: 100.0% (20910 out of 20910)
functions: 99.9% (1560 out of 1561)
branches: 96.9% (18528 out of 19130)
(EXIT:20)
```

| Metric | Fresh (round 15) | Last fresh (round 13) | Baseline (`scripts/quality/coverage_baseline.json`) |
|---|---:|---:|---:|
| Line | 20904 / 20904 = **100.0%** | 20910 / 20910 = 100.0% | 18418 / 20053 = 91.8% |
| Branch | 18307 / 18307 = **100.0%** | 18528 / 19130 = 96.9% | 19352 / 22913 = 84.5% |
| Function | 2145 / 2145 = **100.0%** | 1560 / 1561 = 99.9% | 1944 / 2182 = 89.1% |

Comparison to round 13: branch +3.1 pp, function
+0.1 pp, line unchanged. Uncovered counts are now
0 on all three metrics (was 0 lines, 602 branches,
1 function).

**Gate verdict (100% required): GATE PASSES.**
`coverage.sh` without `--no-fail` this refresh exits 0
with ctest 308/308 and 100.0%/100.0%/100.0%
(line/function/branch).

FIN-02 wording (2026-11-16): 100% line, branch and function coverage **of the counted set**:
production sources under `src/` and `include/` after gcovr
exclusions — all `GCOVR_EXCL_*` markers (13,748 markers in 48
files at curlee `2a922ee`, including 759 START/STOP range spans
covering ~3,078 lines) plus `--exclude-throw-branches` and
`--exclude-unreachable-branches` (defaults in
`scripts/coverage.sh`). Counted totals: 20,904 lines, 18,307
branches, 2,145 functions (`scripts/quality/coverage_baseline.json`).
This is not 100% of all production lines or branches.

Remaining uncovered in the counted set: none. Every counted file is at 100% line,
branch and function coverage, including
`src/verification/checker.cpp` (3950/3950, 2737/2737,
525/525), `src/compiler/emitter.cpp` (1095/1095,
765/765, 103/103) and
`src/verification/ghost_unfold.cpp` (78/78, 65/65,
12/12).

## GitHub context

- #333 — CI red repo-wide: stale coverage baseline
  (above), audit hard-length line, runner pip. Blocks
  #330/#331/#332. Still open.
- #302 — Release workflow's 100% coverage gate:
  this local real-gate run now passes (exit 0,
  100/100/100); CI status still to be confirmed.
- #218 — Post-feature-complete: raise coverage gate
  to 100% (the gate exists; this run passes it).
- #249 — Track and reduce `GCOVR_EXCL_LINE` usage.
- #327 — Clean up worst quality+coverage files.

## Gaps / not verified

- `build/linux-debug` was counted (`ctest -N`, 262)
  in round 13 but not reconfigured, rebuilt or fully
  run since; the only fresh full-suite result is the
  round-15 gate run (308/308). Its count is stale by
  the new binaries until its next configure.
- CI confirmation of the gate pass is not verified
  here; only the local real-gate run was executed.
- No `src/`, `tests/` or `KANBAN.md` files were
  edited for this inventory; the only edit is this
  document. The working tree's pre-existing
  `CMakeLists.txt` modification, modified
  `src/verification/checker.cpp` /
  `src/verification/cost_model.cpp` and untracked
  `tests/coverage_r14*_tests.cpp` /
  `tests/coverage_r15_tests.cpp` files were left
  untouched and uncommitted. No commit made.
