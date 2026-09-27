# C++ maintainability policy

CURLEE's preferred production-code limits are:

- at most 79 columns;
- at most 500 code lines per file;
- at most 60 code lines per function;
- at most 400 code lines per class;
- no tracked source that is not compiled, included, generated, or documented.

These are design constraints, not a request to compress readable code. A file
approaching 500 lines should normally be split around one responsibility. A
function approaching 60 lines should normally delegate named operations. A
class approaching 400 lines should be decomposed before gaining another role.

## Enforcement and migration

`.clang-format` uses a 79-column limit. `scripts/quality_audit.py` reports all
four size limits, complexity, duplication, trailing whitespace, and stale
comment markers. Existing size and 80–120-column debt is warning-level so the
repository can be improved incrementally; lines beyond 120 columns remain a
blocking error in CI.

Commit-time enforcement ratchets against the base revision:
`scripts/quality_gate.py` blocks a change only when it worsens a file's size
or line metrics (`--staged` from the pre-commit hook, `--base <rev>` in CI).
It reuses the auditor's measurements rather than re-implementing them.

Reformatting is not a regression: Allman brace reflow adds lines the auditor
counts, so reflowing an already-over-limit file would look like growth. Leave
the content of such a file untouched until it is decomposed. `*.ipp` fragments
are compiled C++, so `scripts/format.sh` covers them and new or split files are
formatted; legacy over-limit fragments keep their pre-format content.

Coverage is ratcheted the same way. `scripts/coverage_gate.py` runs
`scripts/coverage.sh`, reads the summary JSON it writes, and rejects a change
whose uncovered line, function, or branch count rises above
`scripts/quality/coverage_baseline.json`. Counting uncovered code rather than
a percentage keeps the gate stable when a refactor moves covered code between
files. Raise the baseline deliberately with
`python3 scripts/coverage_gate.py --update-baseline`. The pre-commit hook runs
it when `src/`, `include/`, `tests/`, or a CMake preset changes (bypass once
with `CURLEE_SKIP_COVERAGE=1`); the CI workflow is authoritative.

The first cleanup removed twelve unreferenced `*_impl.ipp` snapshots: five
production copies and seven test copies. The active implementation includes
(`cli_impl.ipp` and `python_runner_main_impl.ipp`) remain until their command
handlers can be separated without changing behavior. Dependency-ID path logic
was extracted from the CLI implementation into a focused header as the first
such split.

The migration order is:

1. Prevent new debt with 79-column formatting and quality-audit reporting.
2. Remove dead and duplicated source before refactoring live behavior.
3. Split CLI commands into separate translation units.
4. Split verifier, parser, type checker, code generator, VM, and emitter by
   syntax or opcode family.
5. Keep behavior stable with focused tests before each extraction and the full
   suite afterward.

Generated sources and third-party code should be excluded explicitly rather
than silently weakening thresholds for first-party code.
