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
| Total registered CTest tests | 278 | `ctest -N` (see transcript) |
| `*cov*` coverage-backlog binaries | 134 | name contains `cov` |
| `curlee_codegen_compile_*` smoke | 37 | `tests/codegen/*.curlee` via `cmake/codegen_compile_smoke.cmake` |
| `curlee_cli_*` (non-cov) | 32 | `tests/cli_*_tests.cpp` |
| `curlee_verification_*` (non-cov) | 6 | `tests/verification_*_tests.cpp` |
| `curlee_compiler_*` (non-cov) | 1 | `tests/compiler_tests.cpp` |
| Other / core (lexer, parser, types, VM, LSP, bundle, etc.) | 68 | remainder |

Source files behind the suites:

| Source area | Count |
|---|---:|
| `tests/*.cpp` test binaries sources | 253 |
| `tests/assert_inventory_tests.py` (Python, not in CTest) | 1 |
| `CMakeLists.txt` `add_test` lines | 246 (all with `NAME`; multi-line forms) |

The 278 CTest count is the authoritative registered count for the
coverage preset; the 253 `.cpp` files do not map 1:1 because
codegen smokes and CLI golden tests are generated from fixtures,
and several binaries are split (`*_added`, `*_extra`,
`cov2..cov13`, `covm*`) for the coverage backlog. The five new
binaries in this refresh (round 6) are
`curlee_coverage_r6_branches_a_tests`,
`curlee_coverage_r6_branches_b_tests`,
`curlee_coverage_r6_functions_tests`,
`curlee_parser_cov11_tests` and
`curlee_verification_checker_cov11_tests`. `build/linux-debug`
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
ctest (278/278, next section); their lines from that run:

```text
 22/278 Test  #22: curlee_lexer_tests ....................................   Passed    0.00 sec
 23/278 Test  #23: curlee_parser_tests ...................................   Passed    0.02 sec
 63/278 Test  #63: curlee_contract_fixtures_tests ........................   Passed    0.90 sec
 93/278 Test  #93: curlee_coverage_r6_functions_tests ....................   Passed    0.04 sec
 94/278 Test  #94: curlee_coverage_r6_branches_a_tests ...................   Passed    0.06 sec
197/278 Test #197: curlee_parser_cov11_tests .............................   Passed    0.01 sec
221/278 Test #221: curlee_verification_checker_cov11_tests ...............   Passed    0.05 sec
222/278 Test #222: curlee_coverage_r6_branches_b_tests ...................   Passed    0.07 sec
```

`ctest -N` tail, coverage preset (exact):

```text
  Test #278: curlee_ingest_robustness_cov2_tests

Total Tests: 278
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

Registered tests are now 278 in the coverage preset
(`ctest -N`, `Test #278: curlee_ingest_robustness_cov2_tests`),
up from 273 at the previous refresh (+5 `*cov*` binaries:
134 now, was 129; `tests/*.cpp` 248 → 253, `add_test` lines
241 → 246). The round-6 additions are the working tree's
`curlee_coverage_r6_branches_a_tests`,
`curlee_coverage_r6_branches_b_tests`,
`curlee_coverage_r6_functions_tests`,
`curlee_parser_cov11_tests` and
`curlee_verification_checker_cov11_tests` (registrations in
`CMakeLists.txt`).
`build/linux-debug` still registers 262: it was only counted
(`-N`), not reconfigured, rebuilt or fully run here.

`linux-debug-coverage` ctest (fresh, from the `coverage.sh`
internal run; the script reached gcovr and exited 0):

```text
100% tests passed, 0 tests failed out of 278
Total Test time (real) =  98.63 sec
EXIT:0
```

All five new binaries passed
(`curlee_coverage_r6_functions_tests` 0.04 sec,
`curlee_coverage_r6_branches_a_tests` 0.06 sec,
`curlee_parser_cov11_tests` 0.01 sec,
`curlee_verification_checker_cov11_tests` 0.05 sec,
`curlee_coverage_r6_branches_b_tests` 0.07 sec). This
inventory run edited no `src/` or `tests/` files itself;
the working tree's `CMakeLists.txt` modification, seven
modified `include/`/`src/` files and five untracked
`tests/*_tests.cpp` files were already present before
the run, remain uncommitted, and no commit was made for
this inventory.

## Coverage gate — honest status

**The 100% gate has never passed. Do not claim otherwise.** This is
GitHub #302 (chronic, not new) and is still true at refresh time.

Gate definition (`scripts/coverage.sh`, `.github/workflows/ci.yml`,
`release.yml`): line, branch and function all at
`--fail-under 100`. Coverage exclusion markers now
10431 across 42 files (`GCOVR_EXCL_LINE` 8146,
`GCOVR_EXCL_BR_LINE` 777, `GCOVR_EXCL_START` 701,
`GCOVR_EXCL_STOP` 701, `GCOVR_EXCL_BR_START` 53,
`GCOVR_EXCL_BR_STOP` 53; tracked by #249; was 10039).
Largest files: `src/verification/checker.cpp` 4504,
`src/types/type_check.cpp` 1989, `src/compiler/emitter.cpp`
1199, `src/parser/parser.cpp` 1066, `src/vm/vm.cpp` 473.

Fresh rerun 2026-11-10 (round 6, this refresh):
`python3 scripts/run_limited.py bash scripts/coverage.sh --no-fail`
rebuilt the `linux-debug-coverage` preset, ran the full
ctest suite and completed through gcovr (`EXIT:0`),
regenerating `build/coverage/coverage-summary.json`,
`build/coverage/coverage.txt` and
`build/coverage/coverage.html` (`100% tests passed, 0 tests
failed out of 278`, `Total Test time (real) =  98.63 sec`).
Because `coverage.sh` reached gcovr itself, no separate
direct-gcovr fallback run was needed; the numbers below are
the `coverage.sh` gcovr artifact (filters `^src/` +
`^include/`, throw/unreachable branches excluded), read
back from the regenerated summary JSON (`lines: 98.8%
(20982 out of 21235)`, `functions: 96.3% (1886 out of
1958)`, `branches: 81.9% (21719 out of 26521)`).

| Metric | Fresh (this run) | Previous fresh | Baseline (`scripts/quality/coverage_baseline.json`) |
|---|---:|---:|---:|
| Line | 20982 / 21235 = **98.8%** | 20982 / 21627 = 97.0% | 18418 / 20053 = 91.8% |
| Branch | 21719 / 26521 = **81.9%** | 21718 / 26567 = 81.7% | 19352 / 22913 = 84.5% |
| Function | 1886 / 1958 = **96.3%** | 1876 / 1944 = 96.5% | 1944 / 2182 = 89.1% |

Comparison to the previous fresh measurement
(97.0/81.7/96.5): line +1.8 pp, branch +0.2 pp, function
−0.2 pp. Covered line count is unchanged (20982) while
the line total shrank 21627 → 21235, so uncovered lines
fell 645 → 253 entirely from wider `GCOVR_EXCL` regions
in the round-6 working tree (`GCOVR_EXCL_LINE` 7754 →
8146, +392, matching the total shrink). Branches moved
covered +1 (21718 → 21719) with total −46, so uncovered
branches fell 4849 → 4802 (−47). Functions moved covered
+10 (1876 → 1886) with total +14, so uncovered functions
rose 68 → 72 (+4) despite the higher covered count.
Delta fresh vs baseline: line +7.0 pp, branch −2.6 pp,
function +7.2 pp; totals disagree because the tree grew
since the baseline was committed — that drift is the
#333 “stale coverage baseline” failure. The ratchet
(`scripts/coverage_gate.py --require-baseline`,
`.github/workflows/coverage-ratchet.yml`) compares
uncovered counts, not percentages, so on uncovered counts
this run is 392 lines and 47 branches better than the
previous fresh run and 4 functions worse.

**gcovr gate verdict (100% required): FAIL on all three.**
Fresh uncovered: 253 lines (98.8% < 100%),
4802 branches (81.9% < 100%), 72 functions (96.3% < 100%).
`coverage.sh` without `--no-fail` would fail at the gcovr
`--fail-under-line/branch/function 100` step. The 100%
gate has still never passed; #302 stands.

Remaining top uncovered files (fresh, by uncovered lines —
next-round targets):

| File | Line | Branch | Uncovered lines |
|---|---:|---:|---:|
| `src/verification/predicate_lowering.cpp` | 89.5% (815/911) | 81.0% (1068/1318) | 96 |
| `src/verification/cost_model.cpp` | 79.6% (254/319) | 85.6% (178/208) | 65 |
| `src/verification/checker.cpp` | 99.3% (3991/4018) | 71.5% (4518/6321) | 27 |
| `src/cli/cli_impl.ipp` | 98.8% (1996/2020) | 97.2% (1824/1876) | 24 |
| `src/verification/static_frames.cpp` | 70.7% (41/58) | 66.7% (36/54) | 17 |
| `include/curlee/vm/value.h` | 95.3% (164/172) | 81.8% (175/214) | 8 |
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
the order is `checker.cpp` (1803), `parser.cpp` (927),
`vm.cpp` (642), `type_check.cpp` (535),
`predicate_lowering.cpp` (250), `emitter.cpp` (217),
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
  (278/278). Its count is stale by the new binaries
  until its next configure.
- The 100% coverage gate still fails on all three metrics
  (see “Coverage gate”); this refresh does not change #302.
- The line-coverage rise (97.0% → 98.8%) comes entirely from
  wider `GCOVR_EXCL` regions shrinking the denominator
  (21627 → 21235 lines, `GCOVR_EXCL_LINE` +392), not from
  newly executed lines: covered lines are unchanged at
  20982 (see “Coverage gate”). Uncovered branches remain
  the largest gap (4802) and uncovered functions rose
  68 → 72.
- No `src/`, `tests/` or `KANBAN.md` files were edited for
  this inventory; the only edit is this document. The
  working tree's pre-existing `CMakeLists.txt` modification,
  seven modified `include/`/`src/` files and five untracked
  `tests/*_tests.cpp` files were left untouched and
  uncommitted. No commit made.
