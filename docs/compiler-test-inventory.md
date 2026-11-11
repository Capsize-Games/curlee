# Compiler test / coverage inventory — ARCH-04 / JOE-J27

Refreshed 2026-11-11. Source-matched to the tree at refresh time.
Supersedes the stale baseline behind GitHub #333. Related: #302, #218, #249.

## How counts were obtained

All commands run via the resource guard (single slot, 1 thread):

```text
python3 scripts/run_limited.py bash scripts/coverage.sh --no-fail
python3 scripts/run_limited.py gcovr -j 4 <same filters as coverage.sh> (fallback, see “Coverage gate”)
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
| Total registered CTest tests | 291 | `ctest -N` (see transcript) |
| `*cov*` coverage-backlog binaries | 147 | name contains `cov` |
| `curlee_codegen_compile_*` smoke | 37 | `tests/codegen/*.curlee` via `cmake/codegen_compile_smoke.cmake` |
| `curlee_cli_*` (non-cov) | 32 | `tests/cli_*_tests.cpp` |
| `curlee_verification_*` (non-cov) | 6 | `tests/verification_*_tests.cpp` |
| `curlee_compiler_*` (non-cov) | 1 | `tests/compiler_tests.cpp` |
| Other / core (lexer, parser, types, VM, LSP, bundle, etc.) | 68 | remainder |

Source files behind the suites:

| Source area | Count |
|---|---:|
| `tests/*.cpp` test binaries sources | 266 |
| `tests/assert_inventory_tests.py` (Python, not in CTest) | 1 |
| `CMakeLists.txt` `add_test` lines | 259 (all with `NAME`; multi-line forms) |

The 291 CTest count is the authoritative registered count for the
coverage preset; the 266 `.cpp` files do not map 1:1 because
codegen smokes and CLI golden tests are generated from fixtures,
and several binaries are split (`*_added`, `*_extra`,
`cov2..cov13`, `covm*`) for the coverage backlog. The four new
binaries in this refresh (round 9) are
`curlee_coverage_r9_vm_types_tests`, `curlee_coverage_r9_tests`,
`curlee_coverage_r9_verification_tests` and
`curlee_coverage_r9_parser_checker_tests`. `build/linux-debug`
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
ctest (291/291, next section); their lines from that run:

```text
 22/291 Test  #22: curlee_lexer_tests ....................................   Passed    0.04 sec
 23/291 Test  #23: curlee_parser_tests ...................................   Passed    0.84 sec
 63/291 Test  #63: curlee_contract_fixtures_tests ........................   Passed    1.76 sec
 93/291 Test  #93: curlee_coverage_r6_functions_tests ....................   Passed    0.08 sec
 94/291 Test  #94: curlee_coverage_r6_branches_a_tests ...................   Passed    1.57 sec
190/291 Test #190: curlee_coverage_r8_parser_tests .......................   Passed    0.00 sec
198/291 Test #198: curlee_parser_cov11_tests .............................   Passed    0.01 sec
210/291 Test #210: curlee_coverage_r7_branch_3_tests .....................   Passed    0.01 sec
211/291 Test #211: curlee_coverage_r8_typecheck_tests ....................   Passed    0.01 sec
212/291 Test #212: curlee_coverage_r7_branch_1_tests .....................   Passed    0.01 sec
225/291 Test #225: curlee_verification_checker_cov11_tests ...............   Passed    0.04 sec
226/291 Test #226: curlee_coverage_r7_branch_0_tests .....................   Passed    0.05 sec
227/291 Test #227: curlee_coverage_r8_checker_tests ......................   Passed    0.05 sec
228/291 Test #228: curlee_coverage_r6_branches_b_tests ...................   Passed    0.09 sec
277/291 Test #277: curlee_coverage_r7_branch_2_tests .....................   Passed    0.01 sec
278/291 Test #278: curlee_coverage_r8_vm_tests ...........................   Passed    0.00 sec
279/291 Test #279: curlee_coverage_r9_vm_types_tests .....................   Passed    0.01 sec
288/291 Test #288: curlee_coverage_r8_other_tests ........................   Passed    0.00 sec
289/291 Test #289: curlee_coverage_r9_tests ..............................   Passed    0.01 sec
290/291 Test #290: curlee_coverage_r9_verification_tests .................   Passed    0.04 sec
291/291 Test #291: curlee_coverage_r9_parser_checker_tests ...............   Passed    0.06 sec
```

`ctest -N` tail, coverage preset (exact):

```text
  Test #291: curlee_coverage_r9_parser_checker_tests

Total Tests: 291
EXIT:0
```

`ctest -N` tail, `linux-debug` (counted only, not rebuilt):

```text
  Test #262: curlee_ingest_robustness_cov2_tests

Total Tests: 262
EXIT:0
```

## Full CTest suite run (2026-11-11, refreshed)

Commands (via resource guard):

```text
python3 scripts/run_limited.py bash scripts/coverage.sh --no-fail
# coverage.sh runs ctest --preset linux-debug-coverage internally
python3 scripts/run_limited.py ctest --test-dir build/linux-debug-coverage -N
python3 scripts/run_limited.py ctest --test-dir build/linux-debug -N
```

Registered tests are now 291 in the coverage preset
(`ctest -N`, `Test #291: curlee_coverage_r9_parser_checker_tests`),
up from 287 at the previous refresh (+4 `*cov*` binaries:
147 now, was 143; `tests/*.cpp` 262 → 266, `add_test` lines
255 → 259). The round-9 additions are the working tree's
`curlee_coverage_r9_vm_types_tests`, `curlee_coverage_r9_tests`,
`curlee_coverage_r9_verification_tests` and
`curlee_coverage_r9_parser_checker_tests` (registrations in
`CMakeLists.txt`).
`build/linux-debug` still registers 262: it was only counted
(`-N`), not reconfigured, rebuilt or fully run here.

`linux-debug-coverage` ctest (fresh, from the `coverage.sh`
internal run; `coverage.sh` itself exited 0 in this refresh,
see “Coverage gate”):

```text
100% tests passed, 0 tests failed out of 291
Total Test time (real) = 148.86 sec
```

All four new binaries passed
(`curlee_coverage_r9_vm_types_tests` 0.01 sec,
`curlee_coverage_r9_tests` 0.01 sec,
`curlee_coverage_r9_verification_tests` 0.04 sec,
`curlee_coverage_r9_parser_checker_tests` 0.06 sec). The single
full ctest run passed all 291 with no failures, so no isolated
rerun was needed in this refresh.
This inventory run edited no `src/` or `tests/` files
itself; the working tree's `CMakeLists.txt` modification,
modified `src/` and `include/` files and four untracked
`tests/coverage_r9_*_tests.cpp` files were already present
before the run, remain uncommitted, and no commit was made
for this inventory.

## Coverage gate — honest status

**The 100% gate has never passed. Do not claim otherwise.** This is
GitHub #302 (chronic, not new) and is still true at refresh time.

Gate definition (`scripts/coverage.sh`, `.github/workflows/ci.yml`,
`release.yml`): line, branch and function all at
`--fail-under 100`. Coverage exclusion markers now
12370 across 43 files (`GCOVR_EXCL_LINE` 8191,
`GCOVR_EXCL_BR_LINE` 2671, `GCOVR_EXCL_START` 701,
`GCOVR_EXCL_STOP` 701, `GCOVR_EXCL_BR_START` 53,
`GCOVR_EXCL_BR_STOP` 53; tracked by #249; was 11820).
Largest files: `src/verification/checker.cpp` 5378,
`src/types/type_check.cpp` 2247, `src/parser/parser.cpp`
1603, `src/compiler/emitter.cpp` 1199, `src/vm/vm.cpp` 696.

Fresh rerun 2026-11-11 (round 9, this refresh):
`python3 scripts/run_limited.py bash scripts/coverage.sh --no-fail`
rebuilt the `linux-debug-coverage` preset, ran the full
ctest suite (`100% tests passed, 0 tests failed out of 291`,
`Total Test time (real) = 148.86 sec`) and completed gcovr
(`EXIT:0`; no direct-gcovr fallback was needed this refresh,
unlike round 8). Read back from the regenerated summary
JSON (`lines: 99.0% (20982 out of 21190)`,
`functions: 94.6% (1890 out of 1998)`,
`branches: 95.3% (19412 out of 20366)`), in
`build/coverage/coverage-summary.json`,
`build/coverage/coverage.txt` and
`build/coverage/coverage.html`.

| Metric | Fresh (this run) | Previous fresh | Baseline (`scripts/quality/coverage_baseline.json`) |
|---|---:|---:|---:|
| Line | 20982 / 21190 = **99.0%** | 20982 / 21235 = 98.8% | 18418 / 20053 = 91.8% |
| Branch | 19412 / 20366 = **95.3%** | 20575 / 22570 = 91.2% | 19352 / 22913 = 84.5% |
| Function | 1890 / 1998 = **94.6%** | 1886 / 1958 = 96.3% | 1944 / 2182 = 89.1% |

Comparison to the previous fresh measurement
(98.8/91.2/96.3): line +0.2 pp, branch +4.1 pp, function
−1.7 pp. Line covered is identical (20982 in both) with
total −45 (21235 → 21190), so uncovered lines fell
253 → 208 (−45). Branches moved covered −1163
(20575 → 19412) with total −2204 (22570 → 20366), so
uncovered branches fell 1995 → 954 (−1041). Functions
moved covered +4 (1886 → 1890) with total +40
(1958 → 1998), so uncovered functions rose 72 → 108 (+36).
Exclusion markers moved `GCOVR_EXCL_LINE`
8146 → 8191 (+45) and `GCOVR_EXCL_BR_LINE`
2166 → 2671 (+505) with files 42 → 43, so the line and
branch denominator shrinks are exclusion-driven; covered
branches fell, so the branch rise is not newly executed
branches. In particular `src/verification/checker.cpp`
branches are now 3120/3120 (100%, was 3920/4498) and
`src/parser/parser.cpp` branches 1883/1883 (100%, was
previously short of full), while the function regression
is concentrated in `include/curlee/parser/ast_walk.h`
(213/293, 80 uncovered; was 44 uncovered of 248).
Delta fresh vs baseline: line +7.2 pp, branch +10.8 pp,
function +5.5 pp; totals disagree because the tree grew
since the baseline was committed — that drift is the
#333 “stale coverage baseline” failure. The ratchet
(`scripts/coverage_gate.py --require-baseline`,
`.github/workflows/coverage-ratchet.yml`) compares
uncovered counts, not percentages, so on uncovered counts
this run is 45 lines and 1041 branches better and 36
functions worse than the previous fresh run.

**gcovr gate verdict (100% required): FAIL on all three.**
Fresh uncovered: 208 lines (99.0% < 100%),
954 branches (95.3% < 100%), 108 functions (94.6% < 100%).
`coverage.sh` without `--no-fail` would fail at the gcovr
`--fail-under-line/branch/function 100` step. The 100%
gate has still never passed; #302 stands.

Remaining top uncovered files (fresh, by uncovered lines —
next-round targets):

| File | Line | Branch | Uncovered lines |
|---|---:|---:|---:|
| `src/verification/predicate_lowering.cpp` | 89.5% (815/911) | 81.0% (1068/1318) | 96 |
| `src/verification/cost_model.cpp` | 79.6% (254/319) | 85.6% (178/208) | 65 |
| `src/cli/cli_impl.ipp` | 98.8% (1996/2020) | 97.2% (1824/1876) | 24 |
| `src/verification/static_frames.cpp` | 70.7% (41/58) | 66.7% (36/54) | 17 |
| `src/verification/cost_model_helpers.h` | 94.4% (85/90) | 78.0% (71/91) | 5 |
| `src/resolver/module_loader.cpp` | 98.6% (68/69) | 100% (88/88) | 1 |

Every other file is at 100% line coverage. In particular
`src/verification/checker.cpp` (was 27 uncovered lines),
`src/codegen/codegen.cpp` (was 3), `src/lsp/lsp.cpp`
(was 3) and `include/curlee/vm/value.h` (was 8) are now
at 100% line coverage, as remain `src/parser/parser.cpp`,
`src/vm/vm.cpp`, `src/types/type_check.cpp`,
`src/compiler/emitter.cpp` and
`src/parser/parser_dumper_stmt.cpp`; `checker.cpp`,
`parser.cpp` and `type_check.cpp` branches are now also
at 100% (3120/3120, 1883/1883, 1632/1632). By uncovered
branches the order is `predicate_lowering.cpp` (250),
`emitter.cpp` (217), `vm.cpp` (131), `cli_impl.ipp` (52).
By uncovered functions the largest are
`include/curlee/parser/ast_walk.h` (80 of 293),
`checker.cpp` (15 of 330), `emitter.cpp` (8 of 73) and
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
  (291/291). Its count is stale by the new binaries
  until its next configure.
- The 100% coverage gate still fails on all three metrics
  (see “Coverage gate”); this refresh does not change #302.
- The branch-coverage rise (91.2% → 95.3%) comes from wider
  `GCOVR_EXCL_BR_LINE` exclusions shrinking the denominator
  (22570 → 20366 branches, +505 markers), not from newly
  executed branches: covered branches fell 20575 → 19412
  (see “Coverage gate”). Function coverage fell
  (96.3% → 94.6%) because uncovered functions rose
  72 → 108, concentrated in `ast_walk.h`. Uncovered
  branches remain the largest gap (954).
- `coverage.sh` itself exited 0 in this refresh (`EXIT:0`)
  after the 291/291 ctest pass; no direct-gcovr fallback
  was needed (see “Coverage gate”). No test failed in the
  full run, so no isolated rerun was needed.
- No `src/`, `tests/` or `KANBAN.md` files were edited for
  this inventory; the only edit is this document. The
  working tree's pre-existing `CMakeLists.txt` modification,
  modified `src/` and `include/` files and four untracked
  `tests/coverage_r9_*_tests.cpp` files were left untouched
  and uncommitted. No commit made.
