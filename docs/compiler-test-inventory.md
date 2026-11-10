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
| Total registered CTest tests | 266 | `ctest -N` (see transcript) |
| `*cov*` coverage-backlog binaries | 122 | name contains `cov` |
| `curlee_codegen_compile_*` smoke | 37 | `tests/codegen/*.curlee` via `cmake/codegen_compile_smoke.cmake` |
| `curlee_cli_*` (non-cov) | 32 | `tests/cli_*_tests.cpp` |
| `curlee_verification_*` (non-cov) | 6 | `tests/verification_*_tests.cpp` |
| `curlee_compiler_*` (non-cov) | 1 | `tests/compiler_tests.cpp` |
| Other / core (lexer, parser, types, VM, LSP, bundle, etc.) | 68 | remainder |

Source files behind the suites:

| Source area | Count |
|---|---:|
| `tests/*.cpp` test binaries sources | 241 |
| `tests/assert_inventory_tests.py` (Python, not in CTest) | 1 |
| `CMakeLists.txt` `add_test` lines | 234 (all with `NAME`; multi-line forms) |

The 266 CTest count is the authoritative registered count for the
coverage preset; the 241 `.cpp` files do not map 1:1 because
codegen smokes and CLI golden tests are generated from fixtures,
and several binaries are split (`*_added`, `*_extra`,
`cov2..cov13`, `covm*`) for the coverage backlog. The four new
binaries in this refresh are `curlee_parser_cov8_tests` (#192),
`curlee_types_extra_cov13_tests` (#204),
`curlee_verification_checker_cov8_tests` (#211) and
`curlee_vm_cov5_tests` (#258). `build/linux-debug` still registers
262 tests: it was counted (`-N`) but not reconfigured or rebuilt
in this refresh, so it does not yet see the four new binaries.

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
ctest (266/266, next section); their lines from that run:

```text
 22/266 Test  #22: curlee_lexer_tests ....................................   Passed    0.02 sec
 23/266 Test  #23: curlee_parser_tests ...................................   Passed    0.02 sec
 63/266 Test  #63: curlee_contract_fixtures_tests ........................   Passed    0.51 sec
```

`ctest -N` tail, coverage preset (exact):

```text
  Test #266: curlee_ingest_robustness_cov2_tests

Total Tests: 266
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

Registered tests are now 266 in the coverage preset
(`ctest -N`, `Test #266: curlee_ingest_robustness_cov2_tests`),
up from 262 at the previous refresh (+4 `*cov*` binaries:
122 now, was 118; `tests/*.cpp` 237 → 241, `add_test` lines
230 → 234). The four additions are the working tree's
`curlee_parser_cov8_tests`, `curlee_types_extra_cov13_tests`,
`curlee_verification_checker_cov8_tests` and
`curlee_vm_cov5_tests` (registrations in `CMakeLists.txt`).
`build/linux-debug` still registers 262: it was only counted
(`-N`), not reconfigured, rebuilt or fully run here.

The coverage preset was rebuilt for this run (186 ninja steps
in total). Two initial
`run_limited.py bash scripts/coverage.sh --no-fail` attempts
were stopped by the resource guard during linking
(`EXIT:75`, “Resource guard: budget reached” — system swap
growth from unrelated workloads; no test or compiler failure).
The remaining link targets were then finished in small
guarded batches (`cmake --build --preset linux-debug-coverage
--target …`, each `EXIT:0`), after which the final
`coverage.sh --no-fail` invocation below found
`ninja: no work to do`, deleted stale `.gcda` files, ran the
full ctest suite and completed through gcovr (`EXIT:0`).

`linux-debug-coverage` ctest (fresh build, inside coverage.sh):

```text
100% tests passed, 0 tests failed out of 266
Total Test time (real) =  44.78 sec
EXIT:0
```

All four new binaries passed in that run
(`curlee_parser_cov8_tests` 0.01 sec,
`curlee_types_extra_cov13_tests` 0.01 sec,
`curlee_verification_checker_cov8_tests` 0.08 sec,
`curlee_vm_cov5_tests` 0.54 sec), as did the previous
refresh's two former failures (#65
`curlee_cli_check_import_path_tests`, #156
`curlee_cli_bad_args_cov4_tests`). This inventory run edited
no `src/` or `tests/` files itself; the working tree's
`CMakeLists.txt` modification and four untracked
`tests/*cov*_tests.cpp` files were already present before
the run, remain uncommitted, and no commit was made for
this inventory.

## Coverage gate — honest status

**The 100% gate has never passed. Do not claim otherwise.** This is
GitHub #302 (chronic, not new) and is still true at refresh time.

Gate definition (`scripts/coverage.sh`, `.github/workflows/ci.yml`,
`release.yml`): line, branch and function all at
`--fail-under 100`. Coverage exclusion markers now
7604 across 38 files (`GCOVR_EXCL_LINE` 5319,
`GCOVR_EXCL_BR_LINE` 777; tracked by #249; was 7368).

Fresh rerun 2026-11-10 (this refresh):
`python3 scripts/run_limited.py bash scripts/coverage.sh --no-fail`
rebuilt the `linux-debug-coverage` preset (186 steps; see
the guard-stop note in the previous section), ran the full
ctest suite (266/266, see above) and completed through
gcovr (`EXIT:0`), regenerating
`build/coverage/coverage-summary.json`,
`build/coverage/coverage.txt` and
`build/coverage/coverage.html`. Because `coverage.sh`
reached gcovr itself, no separate direct-gcovr fallback
run was needed; the numbers below are the `coverage.sh`
gcovr 7.2 artifact (filters `^src/` + `^include/`,
throw/unreachable branches excluded), read back from the
regenerated summary JSON (`lines: 87.2% (20985 out of
24062)`, `functions: 96.7% (2023 out of 2091)`,
`branches: 80.5% (21716 out of 26976)`).

| Metric | Fresh (this run) | Previous fresh | Baseline (`scripts/quality/coverage_baseline.json`) |
|---|---:|---:|---:|
| Line | 20985 / 24062 = **87.2%** | 20985 / 24062 = 87.2% | 18418 / 20053 = 91.8% |
| Branch | 21716 / 26976 = **80.5%** | 21715 / 26976 = 80.5% | 19352 / 22913 = 84.5% |
| Function | 2023 / 2091 = **96.7%** | 2023 / 2091 = 96.7% | 1944 / 2182 = 89.1% |

Comparison to the previous fresh measurement
(87.2/80.5/96.7): all three percentages are unchanged to
one decimal — the comparison target is met exactly, with
no improvement. Count deltas are line +0 covered / +0
total, branch +1 / +0, function +0 / +0; uncovered counts
are therefore lines 3077 → 3077, branches 5261 → 5260,
functions 68 → 68. In other words the four new `*cov*`
binaries (2320 lines of test code) covered no previously
uncovered production line or function and exactly one
previously uncovered branch: they are regression tests
over already-covered code, not gap closures. Delta fresh
vs baseline: line −4.6 pp, branch −4.0 pp, function
+7.6 pp; totals disagree because the tree grew since the
baseline was committed — that drift is the #333 “stale
coverage baseline” failure. The ratchet
(`scripts/coverage_gate.py --require-baseline`,
`.github/workflows/coverage-ratchet.yml`) compares
uncovered counts, not percentages, so on uncovered counts
this run is level with the previous fresh run on lines
and functions and one branch better.

**gcovr gate verdict (100% required): FAIL on all three.**
Fresh uncovered: 3077 lines (87.2% < 100%),
5260 branches (80.5% < 100%), 68 functions (96.7% < 100%).
`coverage.sh` without `--no-fail` would fail at the gcovr
`--fail-under-line/branch/function 100` step. The 100%
gate has still never passed; #302 stands.

Remaining top uncovered files (fresh, by uncovered lines —
next-round targets):

| File | Line | Branch | Uncovered lines |
|---|---:|---:|---:|
| `src/parser/parser.cpp` | 72.8% (2721/3737) | 68.9% (2298/3333) | 1016 |
| `src/verification/checker.cpp` | 86.5% (3994/4618) | 69.5% (4516/6501) | 624 |
| `src/vm/vm.cpp` | 72.4% (1206/1666) | 69.9% (1536/2196) | 460 |
| `src/types/type_check.cpp` | 81.4% (1598/1962) | 76.2% (1989/2610) | 364 |
| `src/compiler/emitter.cpp` | 89.1% (1109/1245) | 78.7% (865/1099) | 136 |
| `src/verification/predicate_lowering.cpp` | 89.5% (815/911) | 81.0% (1068/1318) | 96 |
| `src/parser/parser_dumper_stmt.cpp` | 76.6% (275/359) | 76.7% (188/245) | 84 |
| `src/verification/cost_model.cpp` | 79.6% (254/319) | 85.6% (178/208) | 65 |

Next by uncovered lines: `include/curlee/vm/value.h`
(55), `include/curlee/types/type.h` (54),
`src/vm/vm_helpers.h` (42), `src/cli/cli_impl.ipp` (24).
By uncovered branches the order is `checker.cpp` (1985),
`parser.cpp` (1035), `vm.cpp` (660), `type_check.cpp` (621).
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
  (266/266). Its count is stale by the four new binaries
  until its next configure.
- The 100% coverage gate still fails on all three metrics
  (see “Coverage gate”); this refresh does not change #302.
- The four new `*cov*` binaries added no new line or
  function coverage (+1 branch only; see “Coverage gate”),
  so the top-uncovered targets above are unchanged.
- No `src/`, `tests/` or `KANBAN.md` files were edited for
  this inventory; the only edit is this document. The
  working tree's pre-existing `CMakeLists.txt` modification
  and four untracked `tests/*cov*_tests.cpp` files were left
  untouched and uncommitted. No commit made.
