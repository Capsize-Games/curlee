# Compiler test / coverage inventory — ARCH-04 / JOE-J27

Refreshed 2026-11-11 (round 13). Source-matched to the tree at
refresh time. Supersedes the stale baseline behind GitHub #333.
Related: #302, #218, #249.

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
real gate, not the informational ratchet mode). The recorded
gate verdict comes from the completing run under the guard:
build (269 steps full; the completing run was incremental),
ctest 305/305, then gcovr (exit 20). Two earlier invocations in
this refresh did not complete: one was killed during the build,
one was stopped by the resource guard during ctest (exit 75 at
94/305); neither produced a coverage verdict.

`build` is a symlink to
`/media/joe/Megatron/curlee-agent-builds/20261022/integration/build`;
`build/linux-debug-coverage` is the `linux-debug-coverage` CMake
preset (Ninja, Debug, `--coverage`); `build/linux-debug` is the
`linux-debug` preset. No source or `KANBAN.md` files were edited
for this inventory.

## CTest suites (build/linux-debug-coverage)

| Suite group | Count | Source |
|---|---:|---|
| Total registered CTest tests | 305 | `ctest -N` (see transcript) |
| `*cov*` coverage-backlog binaries | 161 | name contains `cov` |
| `curlee_codegen_compile_*` smoke | 37 | `tests/codegen/*.curlee` via `cmake/codegen_compile_smoke.cmake` |
| `curlee_cli_*` (non-cov) | 32 | `tests/cli_*_tests.cpp` |
| `curlee_verification_*` (non-cov) | 6 | `tests/verification_*_tests.cpp` |
| `curlee_compiler_*` (non-cov) | 1 | `tests/compiler_tests.cpp` |
| Other / core (lexer, parser, types, VM, LSP, bundle, etc.) | 68 | remainder |

Source files behind the suites:

| Source area | Count |
|---|---:|
| `tests/*.cpp` test binaries sources | 280 |
| `tests/assert_inventory_tests.py` (Python, not in CTest) | 1 |
| `CMakeLists.txt` `add_test` lines | 273 (all with `NAME`; multi-line forms) |

The 305 CTest count is the authoritative registered count for
the coverage preset; the 280 `.cpp` files do not map 1:1 because
codegen smokes and CLI golden tests are generated from fixtures,
and several binaries are split (`*_added`, `*_extra`,
`cov2..cov13`, `covm*`) for the coverage backlog. The three new
binaries in this refresh (round 13) are
`curlee_coverage_r13_bottom_tests`,
`curlee_coverage_r13_top_tests` and
`curlee_coverage_r13_middle_tests`.
`build/linux-debug` still registers 262 tests: it was counted
(`-N`) but not reconfigured or rebuilt in this refresh, so it
does not yet see the new binaries.

## Fixture harness

| Harness | Location | Fixtures | Result |
|---|---|---:|---|
| Contract fixtures | `tests/contract_fixtures_tests.cpp` → `curlee_contract_fixtures_tests` | 264 | `264 fixtures, 0 failed` |
| Contract fixture files | `tests/contracts/**/*.curlee` | 264 | matches harness count |
| Legacy fixtures | `tests/fixtures/*.curlee` (top level) | 172 | exercised via CLI/CTest |
| All `.curlee` under `tests/` | — | 1174 | includes codegen, correct_samples, fuzz_regressions |

Fixture harness transcript (exact, coverage-preset binary):

```text
$ python3 scripts/run_limited.py build/linux-debug-coverage/curlee_contract_fixtures_tests
264 fixtures, 0 failed
EXIT:0
```

## CTest subset (from the gate run, exact lines)

The suites below also ran inside the gate run (305/305, next
section); their lines from that run:

```text
 22/305 Test  #22: curlee_lexer_tests ....................................   Passed    0.00 sec
 23/305 Test  #23: curlee_parser_tests ...................................   Passed    0.02 sec
 63/305 Test  #63: curlee_contract_fixtures_tests ........................   Passed    1.26 sec
234/305 Test #234: curlee_coverage_r13_bottom_tests ......................   Passed    0.50 sec
235/305 Test #235: curlee_coverage_r13_top_tests .........................   Passed    0.23 sec
236/305 Test #236: curlee_coverage_r13_middle_tests ......................   Passed    0.02 sec
```

`ctest -N` tail, coverage preset (exact):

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

Registered tests are now 305 in the coverage preset
(`ctest -N`, `Test #305: curlee_coverage_r12_branches_tests`), up
from 302 at the previous refresh (+3 `*cov*` binaries: 161
now, was 158; `tests/*.cpp` 277 → 280, `add_test` lines
270 → 273). The round-13 additions are the working tree's
`curlee_coverage_r13_bottom_tests`,
`curlee_coverage_r13_top_tests` and
`curlee_coverage_r13_middle_tests`
(registrations in `CMakeLists.txt`). `build/linux-debug`
still registers 262: it was only counted (`-N`), not
reconfigured, rebuilt or fully run here.

Gate run (`EXIT:20`, see “Coverage gate”): the completing
run passed the full suite and reached gcovr:

```text
100% tests passed, 0 tests failed out of 305
```

All three new binaries passed
(`curlee_coverage_r13_bottom_tests` 0.50 sec,
`curlee_coverage_r13_top_tests` 0.23 sec,
`curlee_coverage_r13_middle_tests` 0.02 sec). This
inventory run edited no `src/` or `tests/` files itself;
the working tree's `CMakeLists.txt` modification, modified
`src/verification/checker.cpp` and three untracked
`tests/coverage_r13_*_tests.cpp` files were already present
before the run, remain uncommitted, and no commit was made
for this inventory.

## Coverage gate — honest status

**The 100% gate has never passed. Do not claim otherwise.**
This is GitHub #302 (chronic, not new) and is still true at
refresh time. The gate run in this refresh omitted
`--no-fail`, so this verdict is the real gate, not the
informational ratchet mode. Line coverage reaches 100% for
the first time in this inventory series; the gate as a whole
still fails on branch and function coverage.

Gate definition (`scripts/coverage.sh`,
`.github/workflows/ci.yml`, `release.yml`): line, branch
and function all at `--fail-under 100`. Coverage exclusion
markers now 13507 across 48 files (`GCOVR_EXCL_LINE` 8757,
`GCOVR_EXCL_BR_LINE` 3234, `GCOVR_EXCL_START` 705,
`GCOVR_EXCL_STOP` 705, `GCOVR_EXCL_BR_START` 53,
`GCOVR_EXCL_BR_STOP` 53; tracked by #249; was 13258 across
48 files). Largest files: `src/verification/checker.cpp`
5806, `src/types/type_check.cpp` 2247,
`src/parser/parser.cpp` 1603,
`src/compiler/emitter.cpp` 1329, `src/vm/vm.cpp` 760.

Gate run: `python3 scripts/run_limited.py bash
scripts/coverage.sh` passed ctest (305/305) and failed
at gcovr with exit 20. Exact gcovr verdict:

```text
lines: 100.0% (20910 out of 20910)
functions: 99.9% (1560 out of 1561)
branches: 96.9% (18528 out of 19130)
(ERROR) failed minimum branch coverage (got 96.9%, minimum 100.0%)
(ERROR) failed minimum function coverage (got 99.9%, minimum 100.0%)
EXIT:20
```

Read back from the regenerated summary JSON
(`build/coverage/coverage-summary.json`,
`build/coverage/coverage.txt`,
`build/coverage/coverage.html`; gcovr writes the reports
before enforcing `--fail-under`, so the files are fresh
despite the failing exit).

| Metric | Fresh (this run) | Previous fresh | Baseline (`scripts/quality/coverage_baseline.json`) |
|---|---:|---:|---:|
| Line | 20910 / 20910 = **100.0%** | 20912 / 21039 = 99.4% | 18418 / 20053 = 91.8% |
| Branch | 18528 / 19130 = **96.9%** | 18659 / 19586 = 95.3% | 19352 / 22913 = 84.5% |
| Function | 1560 / 1561 = **99.9%** | 1611 / 1615 = 99.8% | 1944 / 2182 = 89.1% |

Comparison to the previous fresh measurement
(99.4/95.3/99.8): line +0.6 pp, branch +1.6 pp, function
+0.1 pp. Uncovered counts fell on all three metrics:
lines 127 → 0 (−127), branches 927 → 602 (−325),
functions 4 → 1 (−3), so on the ratchet's
uncovered-count comparison
(`scripts/coverage_gate.py --require-baseline`,
`.github/workflows/coverage-ratchet.yml`) this run is
better than the previous fresh run on every metric.
Denominators shrank (line total 21039 → 20910,
branch 19586 → 19130, function 1615 → 1561) while
exclusion markers rose 13258 → 13507 (+249; files
48 → 48) and covered counts moved lines 20912 → 20910
(−2), branches 18659 → 18528 (−131), functions
1611 → 1560 (−51); the remaining uncovered is still
concentrated in `src/verification/checker.cpp`.
Delta fresh vs baseline: line +8.2 pp,
branch +12.4 pp, function +10.8 pp; totals disagree
because the tree grew since the baseline was
committed — that drift is the #333 “stale coverage
baseline” failure.

**gcovr gate verdict (100% required): FAIL on branch
and function; line passes.** Fresh uncovered: 0 lines
(100.0%), 602 branches (96.9% < 100%), 1 function
(99.9% < 100%). `coverage.sh` without `--no-fail`
fails at the gcovr `--fail-under-branch/function
100` step with exit 20 (gcovr 7.2 bitmask: branch 4 |
function 16). The 100% gate has still never
passed; #302 stands.

Remaining uncovered (fresh; every other file is at
100% on all three metrics — only one file remains,
and its line coverage is now also 100%):

| File | Line | Branch | Function |
|---|---:|---:|---:|
| `src/verification/checker.cpp` | 100.0% (3950/3950) | 83.1% (2957/3559) | 99.6% (226/227) |

Uncovered counts, all in `checker.cpp`: 0 lines,
602 branches, 1 function. Every other file is at
100% line, branch and function coverage, including
`src/compiler/emitter.cpp` (1095/1095, 765/765,
49/49) and `src/verification/ghost_unfold.cpp`
(78/78, 65/65, 10/10). These align with the JOE-J29–J32 coverage
backlogs on the JoeOS board.

## GitHub context

- #333 — CI red repo-wide: stale coverage baseline
  (above), audit hard-length line, runner pip. Blocks
  #330/#331/#332. Still open.
- #302 — Release workflow's 100% coverage gate has
  never actually passed (chronic). Still open; this
  inventory does not change that.
- #218 — Post-feature-complete: raise coverage gate
  to 100% (the gate exists; passing it does not).
- #249 — Track and reduce `GCOVR_EXCL_LINE` usage.
- #327 — Clean up worst quality+coverage files.

## Gaps / not verified

- `build/linux-debug` was counted (`ctest -N`, 262)
  but not reconfigured, rebuilt or fully run in this
  refresh; the only fresh full-suite result is the
  single completing coverage-preset gate run (305/305). Its count
  is stale by the new binaries until its next configure.
- The 100% coverage gate still fails on branch and
  function coverage (see “Coverage gate”); this refresh
  does not change #302.
- No `src/`, `tests/` or `KANBAN.md` files were
  edited for this inventory; the only edit is this
  document. The working tree's pre-existing
  `CMakeLists.txt` modification, modified
  `src/verification/checker.cpp` and three untracked
  `tests/coverage_r13_*_tests.cpp` files were left
  untouched and uncommitted. No commit made.
