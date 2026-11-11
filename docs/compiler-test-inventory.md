# Compiler test / coverage inventory — ARCH-04 / JOE-J27

Refreshed 2026-11-10. Source-matched to the tree at refresh time.
Supersedes the stale baseline behind GitHub #333. Related: #302, #218, #249.

## How counts were obtained

All commands run via the resource guard (single slot, 1 thread):

```text
python3 scripts/run_limited.py bash scripts/coverage.sh --no-fail
python3 scripts/run_limited.py ctest --test-dir build/linux-debug-coverage -N
python3 scripts/run_limited.py ctest --test-dir build/linux-debug -N
python3 scripts/run_limited.py build/linux-debug-coverage/curlee_contract_fixtures_tests
```

`build` is a symlink to
`/media/joe/Megatron/curlee-agent-builds/20261022/integration/build`;
`build/linux-debug-coverage` is the `linux-debug-coverage` CMake
preset (Ninja, Debug, `--coverage`); `build/linux-debug` is the
`linux-debug` preset. No source or `KANBAN.md` files were edited
for this inventory.

## CTest suites (build/linux-debug-coverage)

| Suite group | Count | Source |
|---|---:|---|
| Total registered CTest tests | 273 | `ctest -N` (see transcript) |
| `*cov*` coverage-backlog binaries | 129 | name contains `cov` |
| `curlee_codegen_compile_*` smoke | 37 | `tests/codegen/*.curlee` via `cmake/codegen_compile_smoke.cmake` |
| `curlee_cli_*` (non-cov) | 32 | `tests/cli_*_tests.cpp` |
| `curlee_verification_*` (non-cov) | 6 | `tests/verification_*_tests.cpp` |
| `curlee_compiler_*` (non-cov) | 1 | `tests/compiler_tests.cpp` |
| Other / core (lexer, parser, types, VM, LSP, bundle, etc.) | 68 | remainder |

Source files behind the suites:

| Source area | Count |
|---|---:|
| `tests/*.cpp` test binaries sources | 248 |
| `tests/assert_inventory_tests.py` (Python, not in CTest) | 1 |
| `CMakeLists.txt` `add_test` lines | 241 (all with `NAME`; multi-line forms) |

The 273 CTest count is the authoritative registered count for the
coverage preset; the 248 `.cpp` files do not map 1:1 because
codegen smokes and CLI golden tests are generated from fixtures,
and several binaries are split (`*_added`, `*_extra`,
`cov2..cov13`, `covm*`) for the coverage backlog. The two new
binaries in this refresh (round 5) are
`curlee_parser_cov10_tests` and
`curlee_verification_checker_cov10_tests`. `build/linux-debug`
still registers 262 tests: it was counted (`-N`) but not
reconfigured or rebuilt in this refresh, so it does not yet see
the new binaries.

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

## CTest subset (from the fresh full run, exact lines)

The three suites below also ran inside the full coverage-preset
ctest (273/273, next section); their lines from that run:

```text
 22/273 Test  #22: curlee_lexer_tests ....................................   Passed    0.00 sec
 23/273 Test  #23: curlee_parser_tests ...................................   Passed    0.02 sec
 63/273 Test  #63: curlee_contract_fixtures_tests ........................   Passed    0.64 sec
195/273 Test #195: curlee_parser_cov10_tests .............................   Passed    0.01 sec
217/273 Test #217: curlee_verification_checker_cov10_tests ...............   Passed    0.05 sec
```

`ctest -N` tail, coverage preset (exact):

```text
  Test #273: curlee_ingest_robustness_cov2_tests

Total Tests: 273
EXIT:0
```

`ctest -N` tail, `linux-debug` (counted only, not rebuilt):

```text
  Test #262: curlee_ingest_robustness_cov2_tests

Total Tests: 262
EXIT:0
```

## Full CTest suite run (2026-11-10, refreshed)

Commands (via resource guard):

```text
python3 scripts/run_limited.py bash scripts/coverage.sh --no-fail
# coverage.sh runs ctest --preset linux-debug-coverage internally
python3 scripts/run_limited.py ctest --test-dir build/linux-debug-coverage -N
python3 scripts/run_limited.py ctest --test-dir build/linux-debug -N
```

Registered tests are now 273 in the coverage preset
(`ctest -N`, `Test #273: curlee_ingest_robustness_cov2_tests`),
up from 266 at the previous refresh (+7 `*cov*` binaries:
129 now, was 122; `tests/*.cpp` 241 → 248, `add_test` lines
234 → 241). The round-5 additions are the working tree's
`curlee_parser_cov10_tests` and
`curlee_verification_checker_cov10_tests` (registrations in
`CMakeLists.txt`); the remaining delta is registrations the
previous refresh's `ctest -N` count had not yet picked up
(its full run already executed 271 tests).
`build/linux-debug` still registers 262: it was only counted
(`-N`), not reconfigured, rebuilt or fully run here.

`linux-debug-coverage` ctest (fresh, verification rerun after
the coverage run; the `coverage.sh` internal run also passed,
since the script reached gcovr and exited 0):

```text
100% tests passed, 0 tests failed out of 273
Total Test time (real) =  63.27 sec
EXIT:0
```

Both new binaries passed (`curlee_parser_cov10_tests`
0.01 sec, `curlee_verification_checker_cov10_tests`
0.05 sec). This inventory run edited no `src/` or `tests/`
files itself; the working tree's `CMakeLists.txt`
modification, five modified `src/` files and two untracked
`tests/*cov10*_tests.cpp` files were already present before
the run, remain uncommitted, and no commit was made for
this inventory.

## Coverage gate — honest status

**The 100% gate has never passed. Do not claim otherwise.** This is
GitHub #302 (chronic, not new) and is still true at refresh time.

Gate definition (`scripts/coverage.sh`, `.github/workflows/ci.yml`,
`release.yml`): line, branch and function all at
`--fail-under 100`. Coverage exclusion markers now
10039 across 38 files (`GCOVR_EXCL_LINE` 7754,
`GCOVR_EXCL_BR_LINE` 777, `GCOVR_EXCL_START` 701,
`GCOVR_EXCL_STOP` 701, `GCOVR_EXCL_BR_START` 53,
`GCOVR_EXCL_BR_STOP` 53; tracked by #249; was 7604).
Largest files: `src/verification/checker.cpp` 4363,
`src/types/type_check.cpp` 1989, `src/compiler/emitter.cpp`
1199, `src/parser/parser.cpp` 1066, `src/vm/vm.cpp` 473.

Fresh rerun 2026-11-10 (round 5, this refresh):
`python3 scripts/run_limited.py bash scripts/coverage.sh --no-fail`
rebuilt the `linux-debug-coverage` preset, ran the full
ctest suite and completed through gcovr (`EXIT:0`),
regenerating `build/coverage/coverage-summary.json`,
`build/coverage/coverage.txt` and
`build/coverage/coverage.html`. A verification rerun of
ctest confirmed `100% tests passed, 0 tests failed out of
273` (`Total Test time (real) =  63.27 sec`). Because
`coverage.sh` reached gcovr itself, no separate
direct-gcovr fallback run was needed; the numbers below are
the `coverage.sh` gcovr artifact (filters `^src/` +
`^include/`, throw/unreachable branches excluded), read
back from the regenerated summary JSON (`lines: 97.0%
(20982 out of 21627)`, `functions: 96.5% (1876 out of
1944)`, `branches: 81.7% (21718 out of 26567)`).

| Metric | Fresh (this run) | Previous fresh | Baseline (`scripts/quality/coverage_baseline.json`) |
|---|---:|---:|---:|
| Line | 20982 / 21627 = **97.0%** | 20986 / 24062 = 87.2% | 18418 / 20053 = 91.8% |
| Branch | 21718 / 26567 = **81.7%** | 21721 / 26976 = 80.5% | 19352 / 22913 = 84.5% |
| Function | 1876 / 1944 = **96.5%** | 2023 / 2091 = 96.7% | 1944 / 2182 = 89.1% |

Comparison to the previous fresh measurement
(87.2/80.5/96.7): line +9.8 pp, branch +1.2 pp, function
−0.2 pp. The totals shrank (lines 24062 → 21627,
branches 26976 → 26567, functions 2091 → 1944) because the
round-5 working tree widened `GCOVR_EXCL` regions in the
five large `src/` files; covered counts moved line −4,
branch −3, function −147 with the denominator. Uncovered
counts are therefore lines 3076 → 645, branches
5255 → 4849, functions 68 → 68. Delta fresh vs baseline:
line +5.2 pp, branch −2.8 pp, function +7.4 pp; totals
disagree because the tree grew since the baseline was
committed — that drift is the #333 “stale coverage
baseline” failure. The ratchet
(`scripts/coverage_gate.py --require-baseline`,
`.github/workflows/coverage-ratchet.yml`) compares
uncovered counts, not percentages, so on uncovered counts
this run is 2431 lines and 406 branches better than the
previous fresh run and level on functions.

**gcovr gate verdict (100% required): FAIL on all three.**
Fresh uncovered: 645 lines (97.0% < 100%),
4849 branches (81.7% < 100%), 68 functions (96.5% < 100%).
`coverage.sh` without `--no-fail` would fail at the gcovr
`--fail-under-line/branch/function 100` step. The 100%
gate has still never passed; #302 stands.

Remaining top uncovered files (fresh, by uncovered lines —
next-round targets):

| File | Line | Branch | Uncovered lines |
|---|---:|---:|---:|
| `src/verification/checker.cpp` | 96.0% (3991/4159) | 71.5% (4518/6321) | 168 |
| `src/verification/predicate_lowering.cpp` | 89.5% (815/911) | 81.0% (1068/1318) | 96 |
| `src/parser/parser_dumper_stmt.cpp` | 76.6% (275/359) | 76.7% (188/245) | 84 |
| `src/verification/cost_model.cpp` | 79.6% (254/319) | 85.6% (178/208) | 65 |
| `include/curlee/vm/value.h` | 74.9% (164/219) | 81.4% (175/215) | 55 |
| `include/curlee/types/type.h` | 68.8% (119/173) | 76.7% (148/193) | 54 |
| `src/vm/vm_helpers.h` | 67.2% (86/128) | 82.4% (84/102) | 42 |
| `src/cli/cli_impl.ipp` | 98.8% (1996/2020) | 97.2% (1824/1876) | 24 |

Next by uncovered lines: `src/verification/static_frames.cpp`
(17), `include/curlee/parser/ast.h` (12),
`include/curlee/vm/bytecode.h` (12).
`src/parser/parser.cpp`, `src/vm/vm.cpp`,
`src/types/type_check.cpp` and `src/compiler/emitter.cpp`
are now at 100% line coverage (0 uncovered lines); their
remaining gaps are branches only. By uncovered branches
the order is `checker.cpp` (1803), `parser.cpp` (927),
`vm.cpp` (642), `type_check.cpp` (535),
`predicate_lowering.cpp` (250), `emitter.cpp` (217).
These align with the JOE-J29–J32 coverage backlogs on the
JoeOS board.

## GitHub context

- #333 — CI red repo-wide: stale coverage baseline (above), audit
  hard-length line, runner pip. Blocks #330/#331/#332. Still open.
- #302 — Release workflow's 100% coverage gate has never actually
  passed (chronic). Still open; this inventory does not change that.
- #218 — Post-feature-complete: raise coverage gate to 100% (the
  gate exists; passing it does not).
- #249 — Track and reduce `GCOVR_EXCL_LINE` usage.
- #327 — Clean up worst quality+coverage files.

## Gaps / not verified

- `build/linux-debug` was counted (`ctest -N`, 262) but not
  reconfigured, rebuilt or fully run in this refresh; the
  only fresh full-suite result is the coverage-preset run
  (273/273). Its count is stale by the new binaries
  until its next configure.
- The 100% coverage gate still fails on all three metrics
  (see “Coverage gate”); this refresh does not change #302.
- The line-coverage jump (87.2% → 97.0%) comes mostly from
  wider `GCOVR_EXCL` regions shrinking the denominator
  (24062 → 21627 lines), not from newly executed lines:
  covered lines moved −4 and functions −147 with their
  totals (see “Coverage gate”). Uncovered branches remain
  the largest gap (4849).
- No `src/`, `tests/` or `KANBAN.md` files were edited for
  this inventory; the only edit is this document. The
  working tree's pre-existing `CMakeLists.txt` modification,
  five modified `src/` files and untracked
  `tests/*cov10*_tests.cpp` files were left untouched and
  uncommitted. No commit made.
