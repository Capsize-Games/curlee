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
| Total registered CTest tests | 239 | `ctest -N` (see transcript) |
| `*cov*` coverage-backlog binaries | 95 | name contains `cov` |
| `curlee_codegen_compile_*` smoke | 37 | `tests/codegen/*.curlee` via `cmake/codegen_compile_smoke.cmake` |
| `curlee_cli_*` | 32 | `tests/cli_*_tests.cpp` |
| `curlee_verification_*` (non-cov) | 6 | `tests/verification_*_tests.cpp` |
| `curlee_compiler_*` (non-cov) | 1 | `tests/compiler_tests.cpp` |
| Other / core (lexer, parser, types, VM, LSP, bundle, etc.) | 68 | remainder |

Source files behind the suites:

| Source area | Count |
|---|---:|
| `tests/*.cpp` test binaries sources | 214 |
| `tests/assert_inventory_tests.py` (Python, not in CTest) | 1 |
| `CMakeLists.txt` `add_test` lines | 207 (143 with `NAME`; rest multi-line) |

The 239 CTest count is the authoritative registered count; the 214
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
  Test #239: curlee_ingest_robustness_cov2_tests

Total Tests: 239
EXIT:0
```

## Full CTest suite run (2026-11-10)

Command (via resource guard):

```text
python3 scripts/run_limited.py ctest --test-dir build/linux-debug --output-on-failure
```

Result (exact summary lines, second verification run):

```text
239/239 Test #239: curlee_ingest_robustness_cov2_tests ...................   Passed    0.00 sec

100% tests passed, 0 tests failed out of 239

Total Test time (real) =  27.87 sec
EXIT:0
```

A first full run on the same day also passed with
`100% tests passed, 0 tests failed out of 239` and
`Total Test time (real) =  32.21 sec`. All 239 tests passed; no
failures to list.

Full `ctest -N` list is reproducible with the command above; first
entries are `curlee_install_smoke`, `curlee_help`, `curlee_no_args`,
`curlee_missing_file`, `curlee_lex_reads_file`.

## Coverage gate — honest status

**The 100% gate has never passed. Do not claim otherwise.** This is
GitHub #302 (chronic, not new) and is still true at refresh time.

Gate definition (`scripts/coverage.sh`, `.github/workflows/ci.yml`,
`release.yml`): line, branch and function all at
`--fail-under 100`. `GCOVR_EXCL_LINE` markers in `src`/`include`:
7368 occurrences (tracked by #249).

Last summary on disk (`build/coverage/coverage-summary.json`,
gcovr 0.6, from the `linux-debug-coverage` preset — stale;
fresh rerun attempted 2026-11-10 and guard-blocked, see below):

| Metric | Covered / Total | Percent | Baseline (`scripts/quality/coverage_baseline.json`) |
|---|---:|---:|---:|
| Line | 20964 / 24072 | 87.1% | 18418 / 20053 = 91.8% |
| Branch | 21675 / 26872 | 80.7% | 19352 / 22913 = 84.5% |
| Function | 2024 / 2092 | 96.7% | 1944 / 2182 = 89.1% |

The baseline and the on-disk summary disagree in totals because the
tree grew since the baseline was committed — that drift is the
#333 “stale coverage baseline” failure. The ratchet
(`scripts/coverage_gate.py --require-baseline`,
`.github/workflows/coverage-ratchet.yml`) compares uncovered counts,
not percentages, and will reject added uncovered code even though
the absolute 100% gate remains unmet.

Fresh rerun attempted 2026-11-10 — **blocked, no fresh numbers**:
`python3 scripts/run_limited.py bash scripts/coverage.sh --no-fail`
was tried 5 times. Attempts 1, 3 and 4 ended
`Resource guard: budget reached; stopping task job.` (EXIT:75,
progress 138/1154, then 340/441, then 5/67 build steps), attempt 2
ended EXIT:124 (outer `timeout 1700`) at 570/1016, and attempt 5
ended `Resource guard: another task job holds the build slot.`
(EXIT:75). No attempt reached `ctest` or `gcovr`, so
`build/coverage/coverage-summary.json` is unchanged (Oct 28) and
the table above remains the stale last-recorded summary, not a
fresh result. On those stale numbers the 100% gate **fails**
(line 87.1%, branch 80.7%, function 96.7%, all < 100%). A fresh
`bash scripts/coverage.sh --no-fail` rerun is the ARCH-04 gate
action and remains outstanding.

Weakest files in the stale summary (line %): `src/vm/vm.cpp` 72.4%,
`src/parser/parser.cpp` 72.1%, `src/verification/checker.cpp` 86.5%,
`src/types/type_check.cpp` 81.4%, `src/compiler/emitter.cpp` 89.1%.
These align with the JOE-J29–J32 coverage backlogs on the JoeOS board.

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

- Full CTest suite (239) run end-to-end on 2026-11-10 — see
  “Full CTest suite run” above (`100% tests passed, 0 tests failed
  out of 239`, EXIT:0). The earlier 3-test subset and fixture harness
  pass remain recorded above.
- Fresh coverage summary not generated on 2026-11-10; on-disk
  summary is stale. `scripts/coverage.sh --no-fail` was re-run
  5 times via `scripts/run_limited.py` (see “Coverage gate”
  above) and blocked every time by the resource guard
  (EXIT:75) or the outer timeout (EXIT:124); it remains
  outstanding as the ARCH-04 gate action.
- `build/linux-debug-coverage` was partially rebuilt by those
  attempts (incremental progress to 5/67 steps remaining) but
  never completed, and was never tested or measured.
