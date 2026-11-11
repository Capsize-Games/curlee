# Compiler test / coverage inventory — ARCH-04 / JOE-J27

Refreshed 2026-11-11 (round 12). Source-matched to the tree at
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
real gate, not the informational ratchet mode). The single
recorded gate run ran end-to-end under the guard: build
(235 targets), ctest 302/302, then gcovr (exit 22).

`build` is a symlink to
`/media/joe/Megatron/curlee-agent-builds/20261022/integration/build`;
`build/linux-debug-coverage` is the `linux-debug-coverage` CMake
preset (Ninja, Debug, `--coverage`); `build/linux-debug` is the
`linux-debug` preset. No source or `KANBAN.md` files were edited
for this inventory.

## CTest suites (build/linux-debug-coverage)

| Suite group | Count | Source |
|---|---:|---|
| Total registered CTest tests | 302 | `ctest -N` (see transcript) |
| `*cov*` coverage-backlog binaries | 158 | name contains `cov` |
| `curlee_codegen_compile_*` smoke | 37 | `tests/codegen/*.curlee` via `cmake/codegen_compile_smoke.cmake` |
| `curlee_cli_*` (non-cov) | 32 | `tests/cli_*_tests.cpp` |
| `curlee_verification_*` (non-cov) | 6 | `tests/verification_*_tests.cpp` |
| `curlee_compiler_*` (non-cov) | 1 | `tests/compiler_tests.cpp` |
| Other / core (lexer, parser, types, VM, LSP, bundle, etc.) | 68 | remainder |

Source files behind the suites:

| Source area | Count |
|---|---:|
| `tests/*.cpp` test binaries sources | 277 |
| `tests/assert_inventory_tests.py` (Python, not in CTest) | 1 |
| `CMakeLists.txt` `add_test` lines | 270 (all with `NAME`; multi-line forms) |

The 302 CTest count is the authoritative registered count for
the coverage preset; the 277 `.cpp` files do not map 1:1 because
codegen smokes and CLI golden tests are generated from fixtures,
and several binaries are split (`*_added`, `*_extra`,
`cov2..cov13`, `covm*`) for the coverage backlog. The three new
binaries in this refresh (round 12) are
`curlee_coverage_r12_checker_tests`,
`curlee_coverage_r12_bottom_tests` and
`curlee_coverage_r12_branches_tests`.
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

The suites below also ran inside the gate run (302/302, next
section); their lines from that run:

```text
 22/302 Test  #22: curlee_lexer_tests ....................................   Passed    0.00 sec
 23/302 Test  #23: curlee_parser_tests ...................................   Passed    0.38 sec
 63/302 Test  #63: curlee_contract_fixtures_tests ........................   Passed    0.65 sec
232/302 Test #232: curlee_coverage_r12_checker_tests .....................   Passed    0.81 sec
233/302 Test #233: curlee_coverage_r12_bottom_tests ......................   Passed    0.08 sec
302/302 Test #302: curlee_coverage_r12_branches_tests ....................   Passed    3.53 sec
```

`ctest -N` tail, coverage preset (exact):

```text
  Test #302: curlee_coverage_r12_branches_tests

Total Tests: 302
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
python3 scripts/run_limited.py bash scripts/coverage.sh   (this refresh, single run)
```

Registered tests are now 302 in the coverage preset
(`ctest -N`, `Test #302: curlee_coverage_r12_branches_tests`), up
from 299 at the previous refresh (+3 `*cov*` binaries: 158
now, was 155; `tests/*.cpp` 274 → 277, `add_test` lines
267 → 270). The round-12 additions are the working tree's
`curlee_coverage_r12_checker_tests`,
`curlee_coverage_r12_bottom_tests` and
`curlee_coverage_r12_branches_tests`
(registrations in `CMakeLists.txt`). `build/linux-debug`
still registers 262: it was only counted (`-N`), not
reconfigured, rebuilt or fully run here.

Gate run (`EXIT:22`, see “Coverage gate”): the command
passed the full suite and reached gcovr:

```text
100% tests passed, 0 tests failed out of 302
```

All three new binaries passed
(`curlee_coverage_r12_checker_tests` 0.81 sec,
`curlee_coverage_r12_bottom_tests` 0.08 sec,
`curlee_coverage_r12_branches_tests` 3.53 sec). This
inventory run edited no `src/` or `tests/` files itself;
the working tree's `CMakeLists.txt` modification, modified
`src/verification/checker.cpp` and three untracked
`tests/coverage_r12_*_tests.cpp` files were already present
before the run, remain uncommitted, and no commit was made
for this inventory.

## Coverage gate — honest status

**The 100% gate has never passed. Do not claim otherwise.**
This is GitHub #302 (chronic, not new) and is still true at
refresh time. The gate run in this refresh omitted
`--no-fail`, so this verdict is the real gate, not the
informational ratchet mode.

Gate definition (`scripts/coverage.sh`,
`.github/workflows/ci.yml`, `release.yml`): line, branch
and function all at `--fail-under 100`. Coverage exclusion
markers now 13258 across 48 files (`GCOVR_EXCL_LINE` 8627,
`GCOVR_EXCL_BR_LINE` 3115, `GCOVR_EXCL_START` 705,
`GCOVR_EXCL_STOP` 705, `GCOVR_EXCL_BR_START` 53,
`GCOVR_EXCL_BR_STOP` 53; tracked by #249; was 13085 across
48 files). Largest files: `src/verification/checker.cpp`
5557, `src/types/type_check.cpp` 2247,
`src/parser/parser.cpp` 1603,
`src/compiler/emitter.cpp` 1329, `src/vm/vm.cpp` 760.

Gate run: `python3 scripts/run_limited.py bash
scripts/coverage.sh` passed ctest (302/302) and failed
at gcovr with exit 22. Exact gcovr verdict:

```text
lines: 99.4% (20912 out of 21039)
functions: 99.8% (1611 out of 1615)
branches: 95.3% (18659 out of 19586)
(ERROR) failed minimum line coverage (got 99.4%, minimum 100.0%)
(ERROR) failed minimum branch coverage (got 95.3%, minimum 100.0%)
(ERROR) failed minimum function coverage (got 99.8%, minimum 100.0%)
EXIT:22
```

Read back from the regenerated summary JSON
(`build/coverage/coverage-summary.json`,
`build/coverage/coverage.txt`,
`build/coverage/coverage.html`; gcovr writes the reports
before enforcing `--fail-under`, so the files are fresh
despite the failing exit).

| Metric | Fresh (this run) | Previous fresh | Baseline (`scripts/quality/coverage_baseline.json`) |
|---|---:|---:|---:|
| Line | 20912 / 21039 = **99.4%** | 20930 / 21212 = 98.7% | 18418 / 20053 = 91.8% |
| Branch | 18659 / 19586 = **95.3%** | 18675 / 19637 = 95.1% | 19352 / 22913 = 84.5% |
| Function | 1611 / 1615 = **99.8%** | 1666 / 1683 = 99.0% | 1944 / 2182 = 89.1% |

Comparison to the previous fresh measurement
(98.7/95.1/99.0): line +0.7 pp, branch +0.2 pp, function
+0.8 pp. Uncovered counts fell on all three metrics:
lines 282 → 127 (−155), branches 962 → 927 (−35),
functions 17 → 4 (−13), so on the ratchet's
uncovered-count comparison
(`scripts/coverage_gate.py --require-baseline`,
`.github/workflows/coverage-ratchet.yml`) this run is
better than the previous fresh run on every metric.
Denominators shrank (line total 21212 → 21039,
branch 19637 → 19586, function 1683 → 1615) while
exclusion markers rose 13085 → 13258 (+173; files
48 → 48) and covered counts moved lines 20930 → 20912
(−18), branches 18675 → 18659 (−16), functions
1666 → 1611 (−55); the remaining uncovered is still
concentrated in `src/verification/checker.cpp`.
Delta fresh vs baseline: line +7.6 pp,
branch +10.8 pp, function +10.7 pp; totals disagree
because the tree grew since the baseline was
committed — that drift is the #333 “stale coverage
baseline” failure.

**gcovr gate verdict (100% required): FAIL on all
three.** Fresh uncovered: 127 lines (99.4% < 100%),
927 branches (95.3% < 100%), 4 functions
(99.8% < 100%). `coverage.sh` without `--no-fail`
fails at the gcovr `--fail-under-line/branch/function
100` step with exit 22 (gcovr 7.2 bitmask: line 2 |
branch 4 | function 16). The 100% gate has still never
passed; #302 stands.

Remaining uncovered (fresh; every other file is at
100% on all three metrics — only one file remains):

| File | Line | Branch | Function |
|---|---:|---:|---:|
| `src/verification/checker.cpp` | 96.9% (3952/4079) | 76.9% (3088/4015) | 98.6% (277/281) |

Uncovered counts, all in `checker.cpp`: 127 lines,
927 branches, 4 functions. Every other file is at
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
  single coverage-preset gate run (302/302). Its count
  is stale by the new binaries until its next configure.
- The 100% coverage gate still fails on all three
  metrics (see “Coverage gate”); this refresh does
  not change #302.
- No `src/`, `tests/` or `KANBAN.md` files were
  edited for this inventory; the only edit is this
  document. The working tree's pre-existing
  `CMakeLists.txt` modification, modified
  `src/verification/checker.cpp` and three untracked
  `tests/coverage_r12_*_tests.cpp` files were left
  untouched and uncommitted. No commit made.
