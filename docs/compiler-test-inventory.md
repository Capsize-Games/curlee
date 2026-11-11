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
| Total registered CTest tests | 282 | `ctest -N` (see transcript) |
| `*cov*` coverage-backlog binaries | 138 | name contains `cov` |
| `curlee_codegen_compile_*` smoke | 37 | `tests/codegen/*.curlee` via `cmake/codegen_compile_smoke.cmake` |
| `curlee_cli_*` (non-cov) | 32 | `tests/cli_*_tests.cpp` |
| `curlee_verification_*` (non-cov) | 6 | `tests/verification_*_tests.cpp` |
| `curlee_compiler_*` (non-cov) | 1 | `tests/compiler_tests.cpp` |
| Other / core (lexer, parser, types, VM, LSP, bundle, etc.) | 68 | remainder |

Source files behind the suites:

| Source area | Count |
|---|---:|
| `tests/*.cpp` test binaries sources | 257 |
| `tests/assert_inventory_tests.py` (Python, not in CTest) | 1 |
| `CMakeLists.txt` `add_test` lines | 250 (all with `NAME`; multi-line forms) |

The 282 CTest count is the authoritative registered count for the
coverage preset; the 257 `.cpp` files do not map 1:1 because
codegen smokes and CLI golden tests are generated from fixtures,
and several binaries are split (`*_added`, `*_extra`,
`cov2..cov13`, `covm*`) for the coverage backlog. The four new
binaries in this refresh (round 7) are
`curlee_coverage_r7_branch_0_tests`,
`curlee_coverage_r7_branch_1_tests`,
`curlee_coverage_r7_branch_2_tests` and
`curlee_coverage_r7_branch_3_tests`. `build/linux-debug`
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

The suites below also ran inside the full coverage-preset
ctest (282/282, next section); their lines from that run:

```text
 22/282 Test  #22: curlee_lexer_tests ....................................   Passed    0.00 sec
 23/282 Test  #23: curlee_parser_tests ...................................   Passed    0.02 sec
 63/282 Test  #63: curlee_contract_fixtures_tests ........................   Passed    0.63 sec
 93/282 Test  #93: curlee_coverage_r6_functions_tests ....................   Passed    0.04 sec
 94/282 Test  #94: curlee_coverage_r6_branches_a_tests ...................   Passed    0.05 sec
197/282 Test #197: curlee_parser_cov11_tests .............................   Passed    0.01 sec
209/282 Test #209: curlee_coverage_r7_branch_3_tests .....................   Passed    0.26 sec
210/282 Test #210: curlee_coverage_r7_branch_1_tests .....................   Passed    0.30 sec
223/282 Test #223: curlee_verification_checker_cov11_tests ...............   Passed    0.05 sec
224/282 Test #224: curlee_coverage_r7_branch_0_tests .....................   Passed    0.05 sec
225/282 Test #225: curlee_coverage_r6_branches_b_tests ...................   Passed    0.07 sec
274/282 Test #274: curlee_coverage_r7_branch_2_tests .....................   Passed    0.01 sec
```

`ctest -N` tail, coverage preset (exact):

```text
  Test #282: curlee_ingest_robustness_cov2_tests

Total Tests: 282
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

Registered tests are now 282 in the coverage preset
(`ctest -N`, `Test #282: curlee_ingest_robustness_cov2_tests`),
up from 278 at the previous refresh (+4 `*cov*` binaries:
138 now, was 134; `tests/*.cpp` 253 → 257, `add_test` lines
246 → 250). The round-7 additions are the working tree's
`curlee_coverage_r7_branch_0_tests`,
`curlee_coverage_r7_branch_1_tests`,
`curlee_coverage_r7_branch_2_tests` and
`curlee_coverage_r7_branch_3_tests` (registrations in
`CMakeLists.txt`).
`build/linux-debug` still registers 262: it was only counted
(`-N`), not reconfigured, rebuilt or fully run here.

`linux-debug-coverage` ctest (fresh, from the `coverage.sh`
internal run; the script reached gcovr and exited 0):

```text
100% tests passed, 0 tests failed out of 282
Total Test time (real) =  59.84 sec
EXIT:0
```

All four new binaries passed
(`curlee_coverage_r7_branch_3_tests` 0.26 sec,
`curlee_coverage_r7_branch_1_tests` 0.30 sec,
`curlee_coverage_r7_branch_0_tests` 0.05 sec,
`curlee_coverage_r7_branch_2_tests` 0.01 sec). A first full
attempt in this refresh failed 2 of 282
(`curlee_vm_cov5_tests`: `python runner exec failed`;
`curlee_coverage_r7_branch_2_tests`: `fswrite no-parent
success`) under concurrent system load; both passed in an
isolated rerun (2/2, 0.55 sec) and in the fresh full run
above, so they are recorded as load flakes, not fixes.
This inventory run edited no `src/` or `tests/` files
itself; the working tree's `CMakeLists.txt` modification,
four modified `src/` files and four untracked
`tests/coverage_r7_*_tests.cpp` files were already present
before the run, remain uncommitted, and no commit was made
for this inventory.

## Coverage gate — honest status

**The 100% gate has never passed. Do not claim otherwise.** This is
GitHub #302 (chronic, not new) and is still true at refresh time.

Gate definition (`scripts/coverage.sh`, `.github/workflows/ci.yml`,
`release.yml`): line, branch and function all at
`--fail-under 100`. Coverage exclusion markers now
11017 across 42 files (`GCOVR_EXCL_LINE` 8146,
`GCOVR_EXCL_BR_LINE` 1363, `GCOVR_EXCL_START` 701,
`GCOVR_EXCL_STOP` 701, `GCOVR_EXCL_BR_START` 53,
`GCOVR_EXCL_BR_STOP` 53; tracked by #249; was 10431).
Largest files: `src/verification/checker.cpp` 4535,
`src/types/type_check.cpp` 2019, `src/parser/parser.cpp`
1368, `src/compiler/emitter.cpp` 1199, `src/vm/vm.cpp` 696.

Fresh rerun 2026-11-10 (round 7, this refresh):
`python3 scripts/run_limited.py bash scripts/coverage.sh --no-fail`
rebuilt the `linux-debug-coverage` preset, ran the full
ctest suite and completed through gcovr (`EXIT:0`),
regenerating `build/coverage/coverage-summary.json`,
`build/coverage/coverage.txt` and
`build/coverage/coverage.html` (`100% tests passed, 0 tests
failed out of 282`, `Total Test time (real) =  59.84 sec`).
Because `coverage.sh` reached gcovr itself, no separate
direct-gcovr fallback run was needed; the numbers below are
the `coverage.sh` gcovr artifact (filters `^src/` +
`^include/`, throw/unreachable branches excluded), read
back from the regenerated summary JSON (`lines: 98.8%
(20982 out of 21235)`, `functions: 96.3% (1886 out of
1958)`, `branches: 86.1% (21421 out of 24881)`).

| Metric | Fresh (this run) | Previous fresh | Baseline (`scripts/quality/coverage_baseline.json`) |
|---|---:|---:|---:|
| Line | 20982 / 21235 = **98.8%** | 20982 / 21235 = 98.8% | 18418 / 20053 = 91.8% |
| Branch | 21421 / 24881 = **86.1%** | 21719 / 26521 = 81.9% | 19352 / 22913 = 84.5% |
| Function | 1886 / 1958 = **96.3%** | 1886 / 1958 = 96.3% | 1944 / 2182 = 89.1% |

Comparison to the previous fresh measurement
(98.8/81.9/96.3): line unchanged, branch +4.2 pp, function
unchanged. Line and function counts are identical to the
previous fresh run (20982/21235 lines, 1886/1958
functions; uncovered 253 lines and 72 functions in both).
Branches moved covered −298 (21719 → 21421) with total
−1640 (26521 → 24881), so uncovered branches fell
4802 → 3460 (−1342). The denominator shrink is the
round-7 working tree's wider branch exclusions:
`GCOVR_EXCL_BR_LINE` 777 → 1363 (+586, in
`src/parser/parser.cpp` +302, `src/vm/vm.cpp` +223,
`src/verification/checker.cpp` +31,
`src/types/type_check.cpp` +30), each excluded line
removing multiple branches; no `GCOVR_EXCL_LINE` change
(8146 in both), which is why line counts did not move.
Delta fresh vs baseline: line +7.0 pp, branch +1.6 pp,
function +7.2 pp; totals disagree because the tree grew
since the baseline was committed — that drift is the
#333 “stale coverage baseline” failure. The ratchet
(`scripts/coverage_gate.py --require-baseline`,
`.github/workflows/coverage-ratchet.yml`) compares
uncovered counts, not percentages, so on uncovered counts
this run is level on lines and functions and 1342
branches better than the previous fresh run.

**gcovr gate verdict (100% required): FAIL on all three.**
Fresh uncovered: 253 lines (98.8% < 100%),
3460 branches (86.1% < 100%), 72 functions (96.3% < 100%).
`coverage.sh` without `--no-fail` would fail at the gcovr
`--fail-under-line/branch/function 100` step. The 100%
gate has still never passed; #302 stands.

Remaining top uncovered files (fresh, by uncovered lines —
next-round targets):

| File | Line | Branch | Uncovered lines |
|---|---:|---:|---:|
| `src/verification/predicate_lowering.cpp` | 89.5% (815/911) | 81.0% (1068/1318) | 96 |
| `src/verification/cost_model.cpp` | 79.6% (254/319) | 85.6% (178/208) | 65 |
| `src/verification/checker.cpp` | 99.3% (3991/4018) | 74.0% (4423/5979) | 27 |
| `src/cli/cli_impl.ipp` | 98.8% (1996/2020) | 97.2% (1824/1876) | 24 |
| `src/verification/static_frames.cpp` | 70.7% (41/58) | 66.7% (36/54) | 17 |
| `include/curlee/vm/value.h` | 95.3% (164/172) | 81.9% (176/215) | 8 |
| `src/verification/cost_model_helpers.h` | 94.4% (85/90) | 78.0% (71/91) | 5 |
| `src/codegen/codegen.cpp` | 99.8% (1605/1608) | 99.1% (2046/2064) | 3 |
| `src/lsp/lsp.cpp` | 99.4% (504/507) | 98.6% (619/628) | 3 |

Next by uncovered lines: `include/curlee/verification/predicate_lowering.h`
(1), `src/interop/npy_reader.cpp` (1),
`src/lsp/lsp_handlers.ipp` (1),
`src/lsp/lsp_json_writer.cpp` (1),
`src/resolver/module_loader.cpp` (1); every other file is
at 100% line coverage. In particular
`src/parser/parser_dumper_stmt.cpp` (was 84),
`include/curlee/types/type.h` (was 54) and
`src/vm/vm_helpers.h` (was 42) are now at 100% line
coverage, as are `src/parser/parser.cpp`, `src/vm/vm.cpp`,
`src/types/type_check.cpp` and `src/compiler/emitter.cpp`;
their remaining gaps are branches only. By uncovered branches
the order is `checker.cpp` (1556), `type_check.cpp` (475),
`parser.cpp` (403), `predicate_lowering.cpp` (250),
`emitter.cpp` (217), `vm.cpp` (131),
`parser_dumper_stmt.cpp` (57), `cli_impl.ipp` (52).
By uncovered functions the largest are
`include/curlee/parser/ast_walk.h` (44 of 248),
`checker.cpp` (15 of 332), `emitter.cpp` (8 of 73) and
`src/verification/ghost_unfold.cpp` (5 of 20).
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
  (282/282). Its count is stale by the new binaries
  until its next configure.
- The 100% coverage gate still fails on all three metrics
  (see “Coverage gate”); this refresh does not change #302.
- The branch-coverage rise (81.9% → 86.1%) comes entirely
  from wider `GCOVR_EXCL_BR_LINE` exclusions shrinking the
  denominator (26521 → 24881 branches, +586 markers), not
  from newly executed branches: covered branches fell
  21719 → 21421 (see “Coverage gate”). Line and function
  counts are identical to the previous fresh run.
  Uncovered branches remain the largest gap (3460).
- Two tests failed in a first full attempt under
  concurrent system load and passed isolated and in the
  fresh full run (see “Full CTest suite run”); no code was
  changed for them in this inventory.
- No `src/`, `tests/` or `KANBAN.md` files were edited for
  this inventory; the only edit is this document. The
  working tree's pre-existing `CMakeLists.txt` modification,
  four modified `src/` files and four untracked
  `tests/coverage_r7_*_tests.cpp` files were left untouched
  and uncommitted. No commit made.
