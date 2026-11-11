# Compiler test / coverage inventory — ARCH-04 / JOE-J27

Refreshed 2026-11-11 (round 11). Source-matched to the tree at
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
real gate, not the informational ratchet mode). The build was
already warm (`ninja: no work to do`), so the single recorded
gate run ran end-to-end under the guard: ctest 299/299, then
gcovr. No warm build outside the guard was needed in this
refresh.

`build` is a symlink to
`/media/joe/Megatron/curlee-agent-builds/20261022/integration/build`;
`build/linux-debug-coverage` is the `linux-debug-coverage` CMake
preset (Ninja, Debug, `--coverage`); `build/linux-debug` is the
`linux-debug` preset. No source or `KANBAN.md` files were edited
for this inventory.

## CTest suites (build/linux-debug-coverage)

| Suite group | Count | Source |
|---|---:|---|
| Total registered CTest tests | 299 | `ctest -N` (see transcript) |
| `*cov*` coverage-backlog binaries | 155 | name contains `cov` |
| `curlee_codegen_compile_*` smoke | 37 | `tests/codegen/*.curlee` via `cmake/codegen_compile_smoke.cmake` |
| `curlee_cli_*` (non-cov) | 32 | `tests/cli_*_tests.cpp` |
| `curlee_verification_*` (non-cov) | 6 | `tests/verification_*_tests.cpp` |
| `curlee_compiler_*` (non-cov) | 1 | `tests/compiler_tests.cpp` |
| Other / core (lexer, parser, types, VM, LSP, bundle, etc.) | 68 | remainder |

Source files behind the suites:

| Source area | Count |
|---|---:|
| `tests/*.cpp` test binaries sources | 274 |
| `tests/assert_inventory_tests.py` (Python, not in CTest) | 1 |
| `CMakeLists.txt` `add_test` lines | 267 (all with `NAME`; multi-line forms) |

The 299 CTest count is the authoritative registered count for
the coverage preset; the 274 `.cpp` files do not map 1:1 because
codegen smokes and CLI golden tests are generated from fixtures,
and several binaries are split (`*_added`, `*_extra`,
`cov2..cov13`, `covm*`) for the coverage backlog. The three new
binaries in this refresh (round 11) are
`curlee_coverage_r11_compiler_codegen_tests`,
`curlee_coverage_r11_checker_tests` and
`curlee_coverage_r11_vm_types_tests`.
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

The suites below also ran inside the gate run (299/299, next
section); their lines from that run:

```text
 22/299 Test  #22: curlee_lexer_tests ....................................   Passed    0.77 sec
 23/299 Test  #23: curlee_parser_tests ...................................   Passed    0.06 sec
 63/299 Test  #63: curlee_contract_fixtures_tests ........................   Passed    1.09 sec
229/299 Test #229: curlee_coverage_r11_compiler_codegen_tests ............   Passed    0.04 sec
231/299 Test #231: curlee_coverage_r11_checker_tests .....................   Passed    0.02 sec
297/299 Test #297: curlee_coverage_r10_tests .............................   Passed    2.40 sec
298/299 Test #298: curlee_coverage_r10_lsp_tests .........................   Passed    0.03 sec
299/299 Test #299: curlee_coverage_r11_vm_types_tests ....................   Passed    0.02 sec
```

`ctest -N` tail, coverage preset (exact):

```text
  Test #299: curlee_coverage_r11_vm_types_tests

Total Tests: 299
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

Registered tests are now 299 in the coverage preset
(`ctest -N`, `Test #299: curlee_coverage_r11_vm_types_tests`), up
from 296 at the previous refresh (+3 `*cov*` binaries: 155
now, was 152; `tests/*.cpp` 271 → 274, `add_test` lines
264 → 267). The round-11 additions are the working tree's
`curlee_coverage_r11_compiler_codegen_tests`,
`curlee_coverage_r11_checker_tests` and
`curlee_coverage_r11_vm_types_tests`
(registrations in `CMakeLists.txt`). `build/linux-debug`
still registers 262: it was only counted (`-N`), not
reconfigured, rebuilt or fully run here.

Gate run (`EXIT:22`, see “Coverage gate”): the command
passed the full suite and reached gcovr:

```text
100% tests passed, 0 tests failed out of 299
```

All three new binaries passed
(`curlee_coverage_r11_compiler_codegen_tests` 0.04 sec,
`curlee_coverage_r11_checker_tests` 0.02 sec,
`curlee_coverage_r11_vm_types_tests` 0.02 sec). This
inventory run edited no `src/` or `tests/` files itself;
the working tree's `CMakeLists.txt` modification, modified
`src/` and `include/` files and three untracked
`tests/coverage_r11_*_tests.cpp` files were already present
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
markers now 13085 across 48 files (`GCOVR_EXCL_LINE` 8454,
`GCOVR_EXCL_BR_LINE` 3115, `GCOVR_EXCL_START` 705,
`GCOVR_EXCL_STOP` 705, `GCOVR_EXCL_BR_START` 53,
`GCOVR_EXCL_BR_STOP` 53; tracked by #249; was 12757 across
48 files). Largest files: `src/verification/checker.cpp`
5384, `src/types/type_check.cpp` 2247,
`src/parser/parser.cpp` 1603,
`src/compiler/emitter.cpp` 1329, `src/vm/vm.cpp` 760.

Gate run: `python3 scripts/run_limited.py bash
scripts/coverage.sh` passed ctest (299/299) and failed
at gcovr with exit 22. Exact gcovr verdict:

```text
lines: 98.7% (20930 out of 21212)
functions: 99.0% (1666 out of 1683)
branches: 95.1% (18675 out of 19637)
(ERROR) failed minimum line coverage (got 98.7%, minimum 100.0%)
(ERROR) failed minimum branch coverage (got 95.1%, minimum 100.0%)
(ERROR) failed minimum function coverage (got 99.0%, minimum 100.0%)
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
| Line | 20930 / 21212 = **98.7%** | 20958 / 20990 = 99.8% | 18418 / 20053 = 91.8% |
| Branch | 18675 / 19637 = **95.1%** | 19044 / 19556 = 97.4% | 19352 / 22913 = 84.5% |
| Function | 1666 / 1683 = **99.0%** | 1649 / 1664 = 99.1% | 1944 / 2182 = 89.1% |

Comparison to the previous fresh measurement
(99.8/97.4/99.1): line −1.1 pp, branch −2.3 pp, function
−0.1 pp. Uncovered counts rose on all three metrics:
lines 32 → 282 (+250), branches 512 → 962 (+450),
functions 15 → 17 (+2), so on the ratchet's
uncovered-count comparison
(`scripts/coverage_gate.py --require-baseline`,
`.github/workflows/coverage-ratchet.yml`) this run is
worse than the previous fresh run on every metric.
Denominators grew (line total 20990 → 21212,
branch 19556 → 19637, function 1664 → 1683) while
exclusion markers rose 12757 → 13085 (+328; files
48 → 48) and covered counts moved lines 20958 → 20930
(−28), branches 19044 → 18675 (−369), functions
1649 → 1666 (+17), so the percentage falls are not
exclusion-driven. In particular
`src/compiler/emitter.cpp` is now 1095/1095 lines and
765/765 branches (was 1095/1105 lines, 861/1078
branches) and `src/verification/ghost_unfold.cpp`
is now 78/78 lines and 65/65 branches (was 78/100
lines, 74/91 branches), both at 100%; the regression
is concentrated in `src/verification/checker.cpp`.
Delta fresh vs baseline: line +6.9 pp,
branch +10.6 pp, function +9.9 pp; totals disagree
because the tree grew since the baseline was
committed — that drift is the #333 “stale coverage
baseline” failure.

**gcovr gate verdict (100% required): FAIL on all
three.** Fresh uncovered: 282 lines (98.7% < 100%),
962 branches (95.1% < 100%), 17 functions
(99.0% < 100%). `coverage.sh` without `--no-fail`
fails at the gcovr `--fail-under-line/branch/function
100` step with exit 22 (gcovr 7.2 bitmask: line 2 |
branch 4 | function 16). The 100% gate has still never
passed; #302 stands.

Remaining uncovered (fresh; every other file is at
100% on all three metrics — only one file remains):

| File | Line | Branch | Function |
|---|---:|---:|---:|
| `src/verification/checker.cpp` | 93.4% (3970/4252) | 76.3% (3104/4066) | 95.2% (334/351) |

Uncovered counts, all in `checker.cpp`: 282 lines,
962 branches, 17 functions. Every other file is at
100% line, branch and function coverage, including
`src/compiler/emitter.cpp` (1095/1095, 765/765,
49/49) and `src/verification/ghost_unfold.cpp`
(78/78, 65/65, 10/10), which were the only other
files below 100% line coverage at the previous
refresh. These align with the JOE-J29–J32 coverage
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
  single coverage-preset gate run (299/299). Its count
  is stale by the new binaries until its next configure.
- The 100% coverage gate still fails on all three
  metrics (see “Coverage gate”); this refresh does
  not change #302.
- No `src/`, `tests/` or `KANBAN.md` files were
  edited for this inventory; the only edit is this
  document. The working tree's pre-existing
  `CMakeLists.txt` modification, modified `src/` and
  `include/` files and three untracked
  `tests/coverage_r11_*_tests.cpp` files were left
  untouched and uncommitted. No commit made.
