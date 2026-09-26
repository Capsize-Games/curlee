# C++ maintainability policy

CURLEE's preferred production-code limits are:

- at most 79 columns;
- at most 200 code lines per file;
- at most 20 code lines per function;
- at most 150 code lines per class;
- no tracked source that is not compiled, included, generated, or documented.

These are design constraints, not a request to compress readable code. A file
approaching 200 lines should normally be split around one responsibility. A
function approaching 20 lines should normally delegate named operations. A
class approaching 150 lines should be decomposed before gaining another role.

## Enforcement and migration

`.clang-format` uses a 79-column limit. `scripts/quality_audit.py` reports all
four size limits, complexity, duplication, trailing whitespace, and stale
comment markers. Existing size and 80–120-column debt is warning-level so the
repository can be improved incrementally; lines beyond 120 columns remain a
blocking error in CI.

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
