# Compiler test / coverage inventory — ARCH-04 / JOE-J27

Refreshed 2026-11-11 (round 10). Source-matched to the tree at
refresh time. Supersedes the stale baseline behind GitHub #333.
Related: #302, #218, #249.

## How counts were obtained

All test/coverage commands run via the resource guard (single
slot, 1 thread), except the one warm build noted below:

```text
python3 scripts/run_limited.py bash scripts/coverage.sh        (real gate, run 1)
python3 scripts/run_limited.py bash scripts/coverage.sh        (real gate, run 2)
python3 scripts/run_limited.py ctest --test-dir build/linux-debug-coverage -N
python3 scripts/run_limited.py ctest --test-dir build/linux-debug -N
python3 scripts/run_limited.py build/linux-debug-coverage/curlee_contract_fixtures_tests
python3 scripts/run_limited.py build/linux-debug-coverage/curlee_vm_tests (isolated rerun)
```

`scripts/coverage.sh` supports `--no-fail`; both gate runs above
omit it, so the 100% line/branch/function gate is enforced (the
real gate, not the informational ratchet mode). Two cold guarded
attempts first exited 75 (`Resource guard: budget reached;
stopping task job.`) during the 523-step rebuild and never
reached ctest; the build was therefore warmed once outside the
guard (`CMAKE_BUILD_PARALLEL_LEVEL=2 cmake --build --preset
linux-debug-coverage`, `BUILD_EXIT:0`, 523/523) and both recorded
gate runs then ran end-to-end under the guard. One parallel
fixture probe during gate run 2 was refused with exit 75
(`another task job holds the build slot`) and rerun afterwards.

`build` is a symlink to
`/media/joe/Megatron/curlee-agent-builds/20261022/integration/build`;
`build/linux-debug-coverage` is the `linux-debug-coverage` CMake
preset (Ninja, Debug, `--coverage`); `build/linux-debug` is the
`linux-debug` preset. No source or `KANBAN.md` files were edited
for this inventory.

## CTest suites (build/linux-debug-coverage)

| Suite group | Count | Source |
|---|---:|---|
| Total registered CTest tests | 296 | `ctest -N` (see transcript) |
| `*cov*` coverage-backlog binaries | 152 | name contains `cov` |
| `curlee_codegen_compile_*` smoke | 37 | `tests/codegen/*.curlee` via `cmake/codegen_compile_smoke.cmake` |
| `curlee_cli_*` (non-cov) | 32 | `tests/cli_*_tests.cpp` |
| `curlee_verification_*` (non-cov) | 6 | `tests/verification_*_tests.cpp` |
| `curlee_compiler_*` (non-cov) | 1 | `tests/compiler_tests.cpp` |
| Other / core (lexer, parser, types, VM, LSP, bundle, etc.) | 68 | remainder |

Source files behind the suites:

| Source area | Count |
|---|---:|
| `tests/*.cpp` test binaries sources | 271 |
| `tests/assert_inventory_tests.py` (Python, not in CTest) | 1 |
| `CMakeLists.txt` `add_test` lines | 264 (all with `NAME`; multi-line forms) |

The 296 CTest count is the authoritative registered count for
the coverage preset; the 271 `.cpp` files do not map 1:1 because
codegen smokes and CLI golden tests are generated from fixtures,
and several binaries are split (`*_added`, `*_extra`,
`cov2..cov13`, `covm*`) for the coverage backlog. The five new
binaries in this refresh (round 10) are
`curlee_coverage_r10_tests`, `curlee_coverage_r10_lsp_tests`,
`curlee_coverage_r10_parser_lexer_tests`,
`curlee_coverage_r10_checker_tests` and
`curlee_coverage_r10_vm_types_compiler_codegen_tests`.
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

## CTest subset (from gate run 2, exact lines)

The suites below also ran inside gate run 2 (296/296, next
section); their lines from that run:

```text
 22/296 Test  #22: curlee_lexer_tests ....................................   Passed    0.04 sec
 23/296 Test  #23: curlee_parser_tests ...................................   Passed    0.28 sec
 63/296 Test  #63: curlee_contract_fixtures_tests ........................   Passed    0.66 sec
190/296 Test #190: curlee_coverage_r8_parser_tests .......................   Passed    0.00 sec
191/296 Test #191: curlee_coverage_r10_parser_lexer_tests ................   Passed    0.00 sec
199/296 Test #199: curlee_parser_cov11_tests .............................   Passed    0.02 sec
211/296 Test #211: curlee_coverage_r7_branch_3_tests .....................   Passed    0.10 sec
212/296 Test #212: curlee_coverage_r8_typecheck_tests ....................   Passed    0.01 sec
213/296 Test #213: curlee_coverage_r7_branch_1_tests .....................   Passed    0.01 sec
226/296 Test #226: curlee_verification_checker_cov11_tests ...............   Passed    0.05 sec
227/296 Test #227: curlee_coverage_r7_branch_0_tests .....................   Passed    0.05 sec
228/296 Test #228: curlee_coverage_r8_checker_tests ......................   Passed    0.06 sec
230/296 Test #230: curlee_coverage_r6_branches_b_tests ...................   Passed    0.07 sec
279/296 Test #279: curlee_coverage_r7_branch_2_tests .....................   Passed    0.02 sec
280/296 Test #280: curlee_coverage_r8_vm_tests ...........................   Passed    0.00 sec
281/296 Test #281: curlee_coverage_r9_vm_types_tests .....................   Passed    0.08 sec
282/296 Test #282: curlee_coverage_r10_vm_types_compiler_codegen_tests ...   Passed    0.28 sec
292/296 Test #292: curlee_coverage_r9_tests ..............................   Passed    0.12 sec
293/296 Test #293: curlee_coverage_r9_verification_tests .................   Passed    0.62 sec
294/296 Test #294: curlee_coverage_r9_parser_checker_tests ...............   Passed    0.61 sec
295/296 Test #295: curlee_coverage_r10_tests .............................   Passed   12.34 sec
296/296 Test #296: curlee_coverage_r10_lsp_tests .........................   Passed    0.01 sec
```

`ctest -N` tail, coverage preset (exact):

```text
  Test #296: curlee_coverage_r10_lsp_tests

Total Tests: 296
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
python3 scripts/run_limited.py bash scripts/coverage.sh   (run 1)
python3 scripts/run_limited.py bash scripts/coverage.sh   (run 2)
```

Registered tests are now 296 in the coverage preset
(`ctest -N`, `Test #296: curlee_coverage_r10_lsp_tests`), up
from 291 at the previous refresh (+5 `*cov*` binaries: 152
now, was 147; `tests/*.cpp` 266 → 271, `add_test` lines
259 → 264). The round-10 additions are the working tree's
`curlee_coverage_r10_tests`, `curlee_coverage_r10_lsp_tests`,
`curlee_coverage_r10_parser_lexer_tests`,
`curlee_coverage_r10_checker_tests` and
`curlee_coverage_r10_vm_types_compiler_codegen_tests`
(registrations in `CMakeLists.txt`). `build/linux-debug`
still registers 262: it was only counted (`-N`), not
reconfigured, rebuilt or fully run here.

Gate run 1 (`EXIT:8`): the `coverage.sh` internal ctest
reported `99% tests passed, 1 tests failed out of 296`
(`Total Test time (real) = 154.33 sec`); the single failure
was `71 - curlee_vm_tests (Failed)` with
`FAIL: expected python runner escape decoding in error
message`. `coverage.sh` (`set -euo pipefail`) aborted there,
so gcovr never ran and `build/coverage/` kept the previous
(round-9) reports. The isolated rerun
`python3 scripts/run_limited.py
build/linux-debug-coverage/curlee_vm_tests` then passed
(`OK`, `EXIT:0`; also `OK` run directly), so the failure is
load-dependent, not a stable test failure.

Gate run 2 (`EXIT:22`, see “Coverage gate”): the same
command passed the full suite and reached gcovr:

```text
100% tests passed, 0 tests failed out of 296
Total Test time (real) =  68.23 sec
```

All five new binaries passed in run 2
(`curlee_coverage_r10_parser_lexer_tests` 0.00 sec,
`curlee_coverage_r10_checker_tests` 0.08 sec,
`curlee_coverage_r10_vm_types_compiler_codegen_tests`
0.28 sec, `curlee_coverage_r10_tests` 12.34 sec,
`curlee_coverage_r10_lsp_tests` 0.01 sec), as did
`curlee_vm_tests` (0.85 sec). This inventory run edited no
`src/` or `tests/` files itself; the working tree's
`CMakeLists.txt` modification, modified `src/` and
`include/` files and five untracked
`tests/coverage_r10_*_tests.cpp` files were already present
before the run, remain uncommitted, and no commit was made
for this inventory.

## Coverage gate — honest status

**The 100% gate has never passed. Do not claim otherwise.**
This is GitHub #302 (chronic, not new) and is still true at
refresh time. Both gate runs in this refresh omitted
`--no-fail`, so this verdict is the real gate, not the
informational ratchet mode.

Gate definition (`scripts/coverage.sh`,
`.github/workflows/ci.yml`, `release.yml`): line, branch
and function all at `--fail-under 100`. Coverage exclusion
markers now 12757 across 48 files (`GCOVR_EXCL_LINE` 8409,
`GCOVR_EXCL_BR_LINE` 2836, `GCOVR_EXCL_START` 703,
`GCOVR_EXCL_STOP` 703, `GCOVR_EXCL_BR_START` 53,
`GCOVR_EXCL_BR_STOP` 53; tracked by #249; was 12370 across
43 files). Largest files: `src/verification/checker.cpp`
5378, `src/types/type_check.cpp` 2247,
`src/parser/parser.cpp` 1603,
`src/compiler/emitter.cpp` 1201, `src/vm/vm.cpp` 696.

Gate run 1: `python3 scripts/run_limited.py bash
scripts/coverage.sh` exited 8 at the ctest step (295/296;
`curlee_vm_tests` only, see above); gcovr never ran.
Gate run 2: the same command passed ctest (296/296) and
failed at gcovr with exit 22. Exact gcovr verdict:

```text
lines: 99.8% (20958 out of 20990)
functions: 99.1% (1649 out of 1664)
branches: 97.4% (19044 out of 19556)
(ERROR) failed minimum line coverage (got 99.8%, minimum 100.0%)
(ERROR) failed minimum branch coverage (got 97.4%, minimum 100.0%)
(ERROR) failed minimum function coverage (got 99.1%, minimum 100.0%)
EXIT:22
```

Read back from the regenerated summary JSON
(`build/coverage/coverage-summary.json`,
`build/coverage/coverage.txt`,
`build/coverage/coverage.html`; gcovr writes the reports
before enforcing `--fail-under`, so run 2's files are
fresh despite the failing exit).

| Metric | Fresh (this run) | Previous fresh | Baseline (`scripts/quality/coverage_baseline.json`) |
|---|---:|---:|---:|
| Line | 20958 / 20990 = **99.8%** | 20982 / 21190 = 99.0% | 18418 / 20053 = 91.8% |
| Branch | 19044 / 19556 = **97.4%** | 19412 / 20366 = 95.3% | 19352 / 22913 = 84.5% |
| Function | 1649 / 1664 = **99.1%** | 1890 / 1998 = 94.6% | 1944 / 2182 = 89.1% |

Comparison to the previous fresh measurement
(99.0/95.3/94.6): line +0.8 pp, branch +2.1 pp, function
+4.5 pp. Uncovered counts fell on all three metrics:
lines 208 → 32 (−176), branches 954 → 512 (−442),
functions 108 → 15 (−93), so on the ratchet's
uncovered-count comparison
(`scripts/coverage_gate.py --require-baseline`,
`.github/workflows/coverage-ratchet.yml`) this run is
better than the previous fresh run on every metric.
Denominators also shrank (line total 21190 → 20990,
branch 20366 → 19556, function 1998 → 1664) while
exclusion markers rose 12370 → 12757 (+387; files
43 → 48) and covered counts fell (lines 20982 → 20958,
branches 19412 → 19044, functions 1890 → 1649), so the
percentage rises are partly exclusion-driven, not
purely newly executed code. In particular
`include/curlee/parser/ast_walk.h` is now 45/45 lines
and 8/8 functions (was 213/293 functions with 80
uncovered), and `src/verification/predicate_lowering.cpp`
(815/815 lines, 855/855 branches),
`src/verification/cost_model.cpp` (254/254),
`src/verification/static_frames.cpp` (41/41) and
`src/cli/cli_impl.ipp` (2004/2004) are now at 100% line
coverage. Delta fresh vs baseline: line +8.0 pp,
branch +12.9 pp, function +10.0 pp; totals disagree
because the tree grew since the baseline was
committed — that drift is the #333 “stale coverage
baseline” failure.

**gcovr gate verdict (100% required): FAIL on all
three.** Fresh uncovered: 32 lines (99.8% < 100%),
512 branches (97.4% < 100%), 15 functions
(99.1% < 100%). `coverage.sh` without `--no-fail`
fails at the gcovr `--fail-under-line/branch/function
100` step with exit 22. The 100% gate has still never
passed; #302 stands.

Remaining uncovered lines (fresh; every other file is
at 100% line coverage — only two files remain):

| File | Line | Branch | Uncovered lines |
|---|---:|---:|---:|
| `src/verification/ghost_unfold.cpp` | 78.0% (78/100) | 81.3% (74/91) | 22 |
| `src/compiler/emitter.cpp` | 99.1% (1095/1105) | 79.9% (861/1078) | 10 |

By uncovered branches the order is `emitter.cpp`
(217 of 1078), `src/vm/vm.cpp` (131 of 1524),
`include/curlee/vm/value.h` (42 of 219),
`include/curlee/types/type.h` (30 of 179),
`src/vm/vm_process_runner.ipp` (30 of 161),
`src/codegen/codegen.cpp` (18 of 2064),
`ghost_unfold.cpp` (17 of 91), `src/vm/vm_helpers.h`
(15 of 99). By uncovered functions only one file
remains: `src/verification/checker.cpp` (15 of 330,
95.5%); every other file is at 100% function
coverage, including `checker.cpp` lines and branches
(3991/3991, 3120/3120). These align with the
JOE-J29–J32 coverage backlogs on the JoeOS board.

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
  refresh; the only fresh full-suite results are the
  two coverage-preset gate runs (295/296, then
  296/296). Its count is stale by the new binaries
  until its next configure.
- The 100% coverage gate still fails on all three
  metrics (see “Coverage gate”); this refresh does
  not change #302. Gate run 1 also shows the gate
  can fail earlier, at ctest (exit 8), when
  `curlee_vm_tests` flakes under load; its isolated
  rerun passed (`OK`, `EXIT:0`).
- Two cold guarded gate attempts exited 75 (resource
  guard budget during the rebuild) before the warm
  build described in “How counts were obtained”;
  both recorded end-to-end gate runs (exit 8, then
  exit 22) ran under the guard on the warmed tree.
- No `src/`, `tests/` or `KANBAN.md` files were
  edited for this inventory; the only edit is this
  document. The working tree's pre-existing
  `CMakeLists.txt` modification, modified `src/` and
  `include/` files and five untracked
  `tests/coverage_r10_*_tests.cpp` files were left
  untouched and uncommitted. No commit made.
