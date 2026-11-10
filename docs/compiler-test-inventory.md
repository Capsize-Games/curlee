# Compiler test / coverage inventory — ARCH-04 / JOE-J27

Refreshed 2026-11-10. Source-matched to the tree at refresh time.
Supersedes the stale baseline behind GitHub #333. Related: #302, #218, #249.

## How counts were obtained

All commands run via the resource guard (single slot, 1 thread):

```text
python3 scripts/run_limited.py ctest --test-dir build/linux-debug -N
python3 scripts/run_limited.py build/linux-debug/curlee_contract_fixtures_tests
python3 scripts/run_limited.py ctest --test-dir build/linux-debug -R "curlee_contract_fixtures_tests|curlee_lexer_tests|curlee_parser_tests" --output-on-failure
```

`build` is a symlink to
`/media/joe/Megatron/curlee-agent-builds/20261022/integration/build`;
`build/linux-debug` is the `linux-debug` CMake preset (Ninja, Debug).
No source or `KANBAN.md` files were edited for this inventory.

## CTest suites (build/linux-debug)

| Suite group | Count | Source |
|---|---:|---|
| Total registered CTest tests | 262 | `ctest -N` (see transcript) |
| `*cov*` coverage-backlog binaries | 118 | name contains `cov` |
| `curlee_codegen_compile_*` smoke | 37 | `tests/codegen/*.curlee` via `cmake/codegen_compile_smoke.cmake` |
| `curlee_cli_*` | 32 | `tests/cli_*_tests.cpp` |
| `curlee_verification_*` (non-cov) | 6 | `tests/verification_*_tests.cpp` |
| `curlee_compiler_*` (non-cov) | 1 | `tests/compiler_tests.cpp` |
| Other / core (lexer, parser, types, VM, LSP, bundle, etc.) | 68 | remainder |

Source files behind the suites:

| Source area | Count |
|---|---:|
| `tests/*.cpp` test binaries sources | 237 |
| `tests/assert_inventory_tests.py` (Python, not in CTest) | 1 |
| `CMakeLists.txt` `add_test` lines | 230 (all with `NAME`; multi-line forms) |

The 262 CTest count is the authoritative registered count; the 237
`.cpp` files do not map 1:1 because codegen smokes and CLI golden
tests are generated from fixtures, and several binaries are split
(`*_added`, `*_extra`, `cov2..cov11`, `covm*`) for the coverage backlog.

## Fixture harness

| Harness | Location | Fixtures | Result |
|---|---|---:|---|
| Contract fixtures | `tests/contract_fixtures_tests.cpp` → `curlee_contract_fixtures_tests` | 264 | `264 fixtures, 0 failed` |
| Contract fixture files | `tests/contracts/**/*.curlee` | 264 | matches harness count |
| Legacy fixtures | `tests/fixtures/*.curlee` (top level) | 172 | exercised via CLI/CTest |
| All `.curlee` under `tests/` | — | 1174 | includes codegen, correct_samples, fuzz_regressions |

Fixture harness transcript (exact):

```text
$ python3 scripts/run_limited.py build/linux-debug/curlee_contract_fixtures_tests
264 fixtures, 0 failed
EXIT:0
```

## CTest subset run (exact output)

```text
$ python3 scripts/run_limited.py ctest --test-dir build/linux-debug -R "curlee_contract_fixtures_tests|curlee_lexer_tests|curlee_parser_tests" --output-on-failure
Internal ctest changing into directory: /home/joe/Projects/curlee/build/linux-debug
Test project /media/joe/Megatron/curlee-agent-builds/20261022/integration/build/linux-debug
    Start 22: curlee_lexer_tests
1/3 Test #22: curlee_lexer_tests ...............   Passed    0.00 sec
    Start 23: curlee_parser_tests
2/3 Test #23: curlee_parser_tests ..............   Passed    0.04 sec
    Start 62: curlee_contract_fixtures_tests
3/3 Test #62: curlee_contract_fixtures_tests ...   Passed    0.49 sec

100% tests passed, 0 tests failed out of 3

Total Test time (real) =   0.54 sec
EXIT:0
```

`ctest -N` tail (exact):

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

Registered tests are now 262 in both presets (`ctest -N`,
`Test #262: curlee_ingest_robustness_cov2_tests`), up from
256 at the previous refresh and 239 before that (+23 `*cov*`
binaries: 118 now, was 95). The coverage preset was rebuilt
fresh for this run (98 build steps); `build/linux-debug`
was only counted (`-N`), not rebuilt or fully run here.

`linux-debug-coverage` ctest (fresh build, inside coverage.sh):

```text
100% tests passed, 0 tests failed out of 262
Total Test time (real) =  76.26 sec
EXIT:0
```

The previous refresh's two fresh-build failures (#65
`curlee_cli_check_import_path_tests`, #156
`curlee_cli_bad_args_cov4_tests`) now pass. Both had shared
one cause — the reproducibility change
(`curlee_add_build_info`: relative
`CURLEE_RUNTIME_DIR="runtime"` plus
`-ffile-prefix-map=${CMAKE_SOURCE_DIR}=.`) — and the working
tree already contained the cwd-independent fixes before
this run (exe-ancestor `runtime/` lookup in
`src/cli/cli_impl.ipp` `runtime_file()`, exe-ancestor repo
root in `tests/cli_check_import_path_tests.cpp`, and the
new `*cov*` registrations in `CMakeLists.txt`). This
inventory run edited no `src/` or `tests/` files itself;
those working-tree changes remain uncommitted (no commit
made for this inventory).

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
rebuilt the `linux-debug-coverage` preset (98 steps), ran
the full ctest suite (262/262, see above) and completed
through gcovr (`EXIT:0`), regenerating
`build/coverage/coverage-summary.json`,
`build/coverage/coverage.txt` and
`build/coverage/coverage.html`. Because `coverage.sh`
reached gcovr itself, no separate direct-gcovr fallback
run was needed; the numbers below are the `coverage.sh`
gcovr 7.2 artifact (filters `^src/` + `^include/`,
throw/unreachable branches excluded), read back from the
regenerated summary JSON.

| Metric | Fresh (this run) | Previous fresh | Baseline (`scripts/quality/coverage_baseline.json`) |
|---|---:|---:|---:|
| Line | 20985 / 24062 = **87.2%** | 20964 / 24037 = 87.2% | 18418 / 20053 = 91.8% |
| Branch | 21715 / 26976 = **80.5%** | 21670 / 26922 = 80.5% | 19352 / 22913 = 84.5% |
| Function | 2023 / 2091 = **96.7%** | 2023 / 2091 = 96.7% | 1944 / 2182 = 89.1% |

Comparison to the previous fresh measurement
(87.2/80.5/96.7): all three percentages are unchanged to
one decimal. Count deltas are line +21 covered / +25
total, branch +45 / +54, function +0 / +0; uncovered
counts therefore grew slightly (lines 3073 → 3077,
branches 5252 → 5261, functions 68 → 68) because the tree
grew (new `*cov*` tests plus the `runtime_file()` fix)
faster than the added tests covered. Delta fresh vs
baseline: line −4.6 pp, branch −4.0 pp, function +7.6 pp;
totals disagree because the tree grew since the baseline
was committed — that drift is the #333 “stale coverage
baseline” failure. The ratchet
(`scripts/coverage_gate.py --require-baseline`,
`.github/workflows/coverage-ratchet.yml`) compares uncovered
counts, not percentages, so on uncovered counts this run
is marginally worse than the previous fresh run despite
identical percentages.

**gcovr gate verdict (100% required): FAIL on all three.**
Fresh uncovered: 3077 lines (87.2% < 100%),
5261 branches (80.5% < 100%), 68 functions (96.7% < 100%).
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
  rebuilt or fully run in this refresh; the only fresh
  full-suite result is the coverage-preset run (262/262).
- The 100% coverage gate still fails on all three metrics
  (see “Coverage gate”); this refresh does not change #302.
- No `src/`, `tests/` or `KANBAN.md` files were edited for
  this inventory; the only edit is this document. The
  working tree's pre-existing `src/`/`tests/` changes were
  left untouched and uncommitted. No commit made.
