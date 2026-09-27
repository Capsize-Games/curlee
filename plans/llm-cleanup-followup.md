# LLM-friendliness cleanup — state and follow-up

Branch: `quality/llm-cleanup` (worktree `.worktrees/llm-cleanup`), forked from
`origin/master` (`2d4f8a1`). 36 commits. Build clean, `ctest` 128/128,
`python3 scripts/quality_gate.py --base origin/master` exits 0.

This file records what is done, what is left, and the loop to continue with.
It is the companion to `plans/verifier-decomposition.md`, which covers the
`Verifier` class in detail.

## What this branch did

- Rebuilt the old `quality/top-offenders-cleanup` branch from `origin/master`,
  keeping only the sound commits.
- **Removed the harmful idiom.** `class X { #include "x_methods_N.ipp" };`
  (five core classes) was not decomposition — it cut the class body into
  arbitrarily numbered chunks, removed the declaration surface, and made the
  class size invisible to the size auditor. It is gone; the chunking commit
  `a2f4a2f` (cli) was dropped for the same reason.
- **Fixed the guardrails.**
  - `scripts/format.sh` now covers `*.ipp` (it is compiled C++).
  - `scripts/coverage.sh` writes one JSON schema for both the `gcovr` and the
    `lcov` paths, so `scripts/coverage_gate.py` is not silently inert where
    only lcov is installed.
  - `scripts/quality_audit.py` now measures through a literal/comment-aware
    mask (`scripts/quality_lex.py`), so braces inside `'{'`, `"a{b}"`,
    comments and raw strings no longer fabricate phantom functions. That fix
    deleted 46 phantom findings and surfaced 47 real ones that had been
    swallowed inside fabricated blobs.
- **Two exemplar decompositions** (the pattern to repeat):
  - `src/parser/parser_dumper.h`: 598-line class with inline bodies →
    79-line declaration header plus `parser_dumper_stmt.cpp` /
    `parser_dumper_expr.cpp`.
  - `src/lsp/lsp_json.h`: → declaration header plus `lsp_json.cpp` /
    `lsp_json_writer.cpp`.
- **Started in-place method decomposition** of `src/verification/checker.cpp`:
  19 oversized methods down to 6, audited `loc` 6942 → 6815 against a 7108
  baseline. Includes unifying the four near-identical `pred_mentions_*` walks.

## What is left

97 functions over 60 code lines, across 20 files (`function_sizes.py`, which
collapses nested lambdas correctly — `quality_audit.py` reports each lambda
separately, so its count is higher):

| file | over-60 functions |
|---|---|
| `src/parser/parser.cpp` | 16 |
| `src/types/type_check.cpp` | 11 |
| `src/cli/cli_impl.ipp` | 9 |
| `src/codegen/codegen.cpp` | 8 |
| `src/verification/checker.cpp` | 6 |
| `src/lsp/lsp.cpp` | 6 |
| `src/compiler/emitter.cpp` | 6 |
| `src/verification/predicate_lowering.cpp` | 5 |
| `src/verification/cost_model.cpp` | 4 |
| `src/vm/chunk_codec.cpp`, `src/bundle/bundle.cpp` | 2 each |
| `vm_process_runner.ipp`, `vm.cpp`, `resolver.cpp`, `module_loader.cpp`, `ingest.cpp`, `lsp_handlers.ipp`, `lexer.cpp`, `python_runner_main_impl.ipp`, `npy_reader.cpp` | 1 each |

Largest offenders to start with:

| LOC | function | file |
|---|---|---|
| 1573 | `VM::run` | `src/vm/vm.cpp` |
| 983 | `run` | `src/cli/cli_impl.ipp` |
| 697 | `lower_expr` | `src/verification/checker.cpp` |
| 631 | `cmd_read_only` | `src/cli/cli_impl.ipp` |
| 550 | `check_expr_node` | `src/types/type_check.cpp` |
| 416 | `lower_node` | `src/verification/predicate_lowering.cpp` |
| 396 | `parse_stmt` | `src/parser/parser.cpp` |
| 353 | module loader | `src/cli/cli_impl.ipp` |
| 308 | `emit_expr_node` | `src/compiler/emitter.cpp` |
| 244 / 224 / 203 | `check_stmt_node`, `check_call`, `check_stmt_node` | `src/verification/checker.cpp` |
| 202 | `cmd_build` | `src/cli/cli_impl.ipp` |
| 196 | `run_process_argv` | `src/vm/vm_process_runner.ipp` |
| 185 / 181 / 171 / 160 | `parse_function`, `parse_primary`, `parse_call`, `parse_program` | `src/parser/parser.cpp` |

## How to continue (Path A)

For each file, decompose the god methods **in place** by pure extract-method:
extract cohesive sub-steps into named private member functions (or free
functions in the existing anonymous namespace when no member state is needed),
replace the code with the call, keep the class boundary and linkage unchanged.
Do not move anything to another TU and do not promote linkage.

Loop per function:

1. Extract one function's sub-steps into helpers.
2. `cmake --build build/linux-debug` — must succeed with no new warnings.
3. `ctest --test-dir build/linux-debug --output-on-failure` — must be 128/128.
   This is the behavioral guard; a failure means semantics changed.
4. Commit that one function. One function per commit so a bisect can find a
   regression.
5. Repeat.

For the largest ones (`VM::run`, `run`, `lower_expr`, `check_expr_node`,
`lower_node`, `parse_stmt`) expect several commits each; extract in stages and
keep the build green after every commit.

### The line budget is the real constraint

`quality_gate.py` compares each **changed** C++ file against its `origin/master`
version and fails if an **already-over-limit** file gets bigger. So a legacy
over-limit file (which most of these are) must stay at or below its baseline
audited `loc`. Note the auditor counts `{` and `}` as code lines, so each new
helper costs about 3 audited lines (signature + two braces), more if the
signature wraps.

Measure the budget before starting a file:

```
python3 -c "import sys;sys.path.insert(0,'scripts');\
from quality_audit import analyze_file,DEFAULT_THRESHOLDS;from pathlib import Path;\
m=analyze_file(Path('src/verification/checker.cpp'),DEFAULT_THRESHOLDS)[0];\
print('loc',m['loc'],'soft',m['soft_length_count'])"
```

Compare against the same measurement on the `origin/master` version of the
file. Where a file has no headroom, the budget has to be earned: look for
duplicated logic first (as with `pred_mentions_*`) and unify it. Do not delete
explanatory comments to buy budget, and keep helper signatures to one line so
each helper costs exactly 3 lines.

Also note: the gate treats a **new** file that exceeds a limit as a regression
(baseline 0). That is intentional — new files must comply — so a decomposition
that lands pieces in new files only passes if each piece is within limits.

## Tooling caveats to remember

- **Do not run `clang-format` over a legacy over-limit file.** Allman reflow
  adds audited code lines, so formatting such a file reads as a regression.
  Format the pieces you extract into new files, and format in place only once
  a file is within limits. This is recorded in `docs/cpp-maintainability.md`.
- `scripts/quality/function_sizes.py` is the accurate reporter (tree-sitter);
  it needs the `~/.venvs/curlee-tools` venv. `scripts/quality_audit.py` is the
  gate's metric and is a heuristic, now literal-aware.
