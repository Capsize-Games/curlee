# Changelog

All notable changes to Curlee are recorded here in
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/) format. Versions
follow the policy in
[docs/Release-Checklist-and-Versioning.md](docs/Release-Checklist-and-Versioning.md):
patch releases fix bugs, minor releases add compatible features, and
breaking supported behavior requires a major version.

This file was seeded at the public launch from the `v1.7.x` tag line only,
using the tag messages and commit history in this repository. Earlier tags
(`v0.1.0`–`v1.6.2`) are not catalogued yet; do not read their absence as
"no changes".

## [1.12.3] - 2026-12-18

Patch release: documents and pins the intended pattern for
runtime-address device writes (issue #394). A direct `phys_write_*`
with a runtime address still fails closed; the supported shape is an
`extern fn` declaring a `modifies phys[START..END]` window plus a
`requires` bound proving the caller's address in-window, now covered
by golden contract tests (accept, missing window, mismatched window,
unbounded address) and a clearer unknown-address diagnostic. Also
bumps the docs toolchain (mkdocs-material 9.7.7,
pymdown-extensions 11.0.1), fixing all five open Dependabot alerts
for those packages.

## [1.12.2] - 2026-12-02

Patch release: completes the v1.12.1 release packaging fix. v1.12.1
repaired the tarball layout but the publish step still found no
dist-root license files to upload as standalone assets, so no
artifacts were published. Both locations are now staged. No language
or toolchain behavior changes since v1.12.0.

## [1.12.1] - 2026-12-02

Patch release: fixes the v1.12.0 release packaging (the tarball step
named license files at the wrong directory level, so no v1.12.0
artifacts were published). No language or toolchain behavior changes
since v1.12.0.

## [1.12.0] - 2026-12-02

Minor release: production-readiness sweep (issues #378-#392). The
language surface grows with error handling and collections; the
toolchain gains a formatter, a full LSP server, a complete installer
and run-path benchmarks; the verifier and runtime close the P0
safety gaps with a trust manifest, memory budgets and a symlink-safe
sandbox.

### Added

- Error handling and collections (issue #390): `Result`/`Option`/`?`,
  `Map`, general `Vec<T>` with builtins and `std` wrappers
  (`std/option`, `std/result`, `std/map`, `std/vec`); the generics
  non-goal is resolved in `docs/Structured-Data-(Future).md`.
- `curlee fmt` (issue #383): real formatter on the AST/Dumper,
  idempotent with `parse(fmt(x)) == parse(x)` over the stdlib and
  examples corpus; malformed input errors without clang-format.
- Full LSP server (issue #384): completion, rename, semantic tokens,
  code actions, verification diagnostics and schema metadata, with the
  VS Code extension wired to start `curlee_lsp`; unknown methods get a
  JSON-RPC error.
- Trust manifest (issue #381): `check`/`run`/`build` list every
  assumed or unproven item; `--deny-unproven` fails affected commands
  and `--strict-overflow-all` now gates `run` and `build` too.
- Complete installer (issue #388): runtime, versioned stdlib, public
  headers and licenses install with a fail-loud verifier; clean-container
  install runs `check`/`run`/`build`; Linux-only is explicit.
- Run-path benchmarks (issue #389): `scripts/benchmark.py --mode run`
  with a regression gate, CI job and `docs/Run-Performance.md`.
- Solver resource policy (issue #385): every solver is born with a
  default 300 s bound (scoped tightening falls back to it, never to
  unbounded); `Unknown` stays a hard error.
- Sanitizer coverage in CI (issue #382): ASan/UBSan main-suite job and
  PR fuzz smoke alongside the weekly long fuzz run.
- Exit-alpha measurement (issue #387): version-drift guard test pins
  newest-CHANGELOG to the CMake project version.
- Provenance note in `README.md`: syntax designed by a human, agent-written
  implementation.

### Fixed

- VM RNG seed honored so distinct `--seed` values diverge (#378).
- MemoryBudget bounds allocation bytes, stack and call depth (#379).
- Symlink-safe canonical FS resolution with fail-closed stat (#380).
- Unknown opcodes fail immediately; `Print` matches hosted bytes;
  `PythonCall` needs explicit embedder opt-in (#386).
- Checker monolith: trust-boundary recorder extracted with
  byte-identical diagnostics (#391); interface arity guard and
  per-run struct-map rebuild (#393).
- LeakSanitizer leaks in hosted tests and cost-model tests (#393).
- Parser/verification heap-use-after-free and buffer-overflow defects
  found by the new sanitizer coverage (#393).
- Install stdlib roots deduped by device and inode so double-mounted
  trees cannot report ambiguous imports (#388 follow-up).
- Strict-overflow per-obligation budget 5 s to 15 s: the shift
  round-trip costs ~4.8 s on Z3 4.13.3 and the old bound left no
  headroom under load (#393).

### Docs

- Reconciled `docs/LSP.md` with the implemented server surface.
- `docs/Run-Performance.md` publishes the interpreter envelope and
  fuel-to-workload sizing guidance.

## [1.11.0] - 2026-12-01

Minor release: the supported surface grew with hosted execution targets.

### Added

- `curlee build --target hosted-c` / `--target hosted-exe`: hosted C
  emission with a libc-backed runtime, build-time `--cap` / `--seed`
  baking under the same gates as `run`, and a native `--link` step that
  produces standalone Linux executables runnable without `curlee`.
  Verification-first is unchanged (no proof, no artifact); the
  freestanding kernel path is behavior-identical.

### Docs

- Documented the hosted build targets and capability baking.
- Recorded owner-directed agent delivery in `AGENTS.md` /
  `CONTRIBUTING.md`: owner delivery orders authorize the listed
  commit/push/tag/release writes; no PR or review gates.

## [1.10.5] - 2026-12-01

Patch release: quality-gate and style housekeeping. No language changes
since v1.10.4.

### Fixed

- Allow the quality gate to shift soft/size findings when hard errors
  fall, so already-clean files stay green.
- Wrapped overlong lines and shortened coverage-exclusion reasons;
  exempted textual-include checker coverage targets from the
  build-graph rule.

## [1.10.4] - 2026-11-30

Patch release: closed the remaining CI-only coverage branches with
toolchain-proof tests (issue #327). No language changes since v1.10.3.

## [1.10.3] - 2026-11-30

Patch release: bulk coverage remainder for issue #327 (checker,
type-checker, parser and small-file clusters) plus a comment-only
resolver cleanup for issue #359 (shortened overlong
coverage-exclusion reasons; no behavior change). No language changes
since v1.10.2.

## [1.10.2] - 2026-11-30

Patch release: reasoned the `GCOVR_EXCL_*` markers, added
coverage-gap tests, and extracted checker diagnostic helpers into
`checker_diag.h` (refactor, no behavior change). No language changes
since v1.10.1.

## [1.10.1] - 2026-11-29

Patch release: fixes the debug-suite hang on older Z3 solvers and a
false orphan-golden flag. No language changes since v1.10.0. (The
v1.10.0 tag was never published: its release pipeline stalled in the
debug test step for the Z3 hang fixed here.)

### Fixed

- Bound strict-overflow solver queries (project-mode collection and
  marked-function check) with a 5s per-obligation timeout, matching the
  existing timeout idiom. Combined shift/div/mod facts stall Z3 4.8.x
  indefinitely; a timeout reports Unknown, which records reliance in
  project mode and fails closed for marked functions.
- Registered `ptr.expected` in the golden-file comment driving the
  orphan-golden audit (added by #372, flagged as orphan).

## [1.10.0] - 2026-11-29

Minor release: verifier-driven language features and diagnostics.
Closes #339, #350, #355, #358; progress recorded on #327, #334, #340, #345.
Full debug suite 341/341, smoke, assert inventory and quality checks pass
on the release revision. Known pre-existing gaps, unchanged from the base
and out of scope: repo-wide `coverage.sh` 100% gate (51 bare exclusion
markers in untouched files) and `format.sh` (xargs quote bug, clang-format
v19 drift); targeted new-code coverage is 100% lines+branches throughout.

### Added

- `--strict-overflow=warn|error` project mode for `curlee check`
  (issue #355): overflow reliance in unmarked functions warns or fails
  with span-precise diagnostics; marked functions still fail as before.
- `&mut [T]` mutable slice parameters (issue #350): call-site coercion,
  symbolic lengths preserved across `&mut` havoc; slicing expressions
  stay explicitly rejected.
- i386 `Int` narrowing to `int32_t` on verifier proof with a
  `curlee_divmod_guard32` helper (issue #358); x86-64 output
  byte-identical.
- Same-call borrow/move transfer rejection for `Box` owners (issue #339):
  order-independent fail-closed diagnostics with new contract fixtures.
- `Ptr<T>` provenance, first fragment (issue #340): checked formation
  and reads over fixed-size arrays, same-object comparison, noescape,
  scope-expiry; C lowering and VM freestanding-only rejection.
- Capability transfer checks at every call plus the isolation-unit model
  (issue #345, phase 3).
- Decimal/lexeme helper extraction to `checker_literals.h`, step 1 of the
  quality refactor (issue #327, remains open for later phases).
- Shared compiler object libraries cut clean configure actions from 1317
  to 1102 (issue #334, validation-only; no source change).

## [1.9.0] - 2026-11-28

(tag `v1.9.0`, superseded by `v1.9.1` for a release-gate fix). Closes #292, #294, #320, #341,
#346, #347, #348, #349, #351, #352, #353, #354; progress recorded on
#327, #334, #339, #340, #345, #350, #355.

### Added

- `modifies` clauses accept physical byte ranges (`phys[START..END]`,
  `phys[START..BASE+LEN]`, issue #341). Constant-address `phys` writes must
  fit a listed range; runtime-address writes fail closed. An `extern fn`
  that lists only physical ranges is trusted to write no statics, so static
  facts outside the listed ranges survive the call. Values stay opaque.
- Provenance-preserving `addr_of` (issue #340, first slice): offset-only
  `+`/`-` chains keep the addressed array object and dereferences prove
  `0 <= offset < len`; other arithmetic erases provenance (trusted, as
  before). Cross-object dereference is a span-precise error.
- Local registry cache for pinned `name@version` imports (issue #353);
  version mismatch fails closed. A hosted registry service is explicitly
  undecided.
- `scripts/measure_int64_32bit_cost.sh` with ctest coverage (issue #292):
  reports the i386 cost of `Int` lowering to `int64_t` against a 32-bit
  twin. Follow-up narrowing optimization tracked in #358.
- Branch-lineage decision record for issue #320 (`docs/branch-lineage.md`):
  `master` is the line of development; stale copies must not be merged.

## [1.9.2] - 2026-11-29

Patch release: lands the safe subset of the quality-refactor batch
(wraps and the emitter/codegen splits that build and pass) and reverts
the batch's broken file splits to the verified baseline. Includes the
missing AST split headers and a refreshed assert-inventory hash.
No behavior change; full debug suite 338/338 and quality-gate ratchet
with no regressions. The audit still reports pre-existing hard lines
in restored monoliths (improved from the 1.9.1 baseline), tracked as
`#327` follow-up; `#334` remains open.

## [1.9.1] - 2026-11-28

Patch release: reasoned coverage exclusions in
`src/verification/cost_model_loop_bindings.ipp` (bare `GCOVR_EXCL_BR_LINE`
markers fail the release coverage gate). No behavior change; full debug
suite 338/338. Release artifacts publish from this tag after the `v1.9.0`
tag's preflight was blocked by the marker violation.

## [1.8.0] - 2026-11-28

Open-source launch release (supersedes the unreleased 1.7.4 line;
the version is a minor bump because the supported surface grew).

### Added

- Read-only `&[T]` slices with `len()` are a supported, verified
  surface; scalar `Box<[T]>` single-owner heap allocation with a
  pre-Z3 ownership pass, VM execution, and bounded-arena freestanding
  C codegen with native parity tests.
- Struct scalar field projection in contracts, including `where`
  refinements over struct fields (previously silently dropped).
- Local packages: `curlee.package` manifests, `pkg.<name>.<module>`
  imports, `deps.lock` pins, `curlee package verify`; canonical-path
  symlink confinement. Local paths only; no registry yet.
- String contracts: `==`/`!=` and `len()` over String values in
  `requires`/`ensures` via Z3 sequences; other String predicates
  fail closed.

### Changed

- Relicensed all Capsize-owned code from
  `LicenseRef-Capsize-Proprietary` to the Apache License, Version 2.0
  (see [LICENSE](LICENSE), [LICENSE_SCOPE.md](LICENSE_SCOPE.md), and
  [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)). Compiler output and
  Curlee-written programs are not encumbered. Earlier MIT grants and
  separate written licenses are unaffected.
- CI moved from workstation self-hosted runners to GitHub-hosted
  runners only; release artifacts now bundle the license texts and are
  published with an SBOM and build-provenance attestation.
- Documentation is published with MkDocs (Read the Docs configuration
  in `.readthedocs.yaml`), with a strict docs build gate.

### Fixed

- `strict_overflow` now also covers `<<` (lossless-shift obligation);
  cross-element `__vec_*` builtin use is rejected at check time.
- `std.vec` handles (`Vec`, `Vec<Int>`, `Vec<Bool>`) now resolve,
  type-check, and run as documented; cross-element builtin use such as
  `__vec_push_int` on a `Vec<Bool>` is rejected at check time instead
  of failing at run time.
- Bundle and chunk decoders reject hostile/truncated inputs with
  bounded allocations; fuzz/e2e harnesses no longer pass vacuously on
  empty fixture sets.

## [1.7.3] - 2026-11-23

Source revision `da19374` (tag `v1.7.3`).

### Changed

- Release checklist wording only: a failed gate blocks release unless
  otherwise instructed (owner-authorized override for a non-green gate).
  No behavior, version, or gate-threshold changes.

## [1.7.2] - 2026-11-23

Source revision `b95292d` (tag `v1.7.2`).

### Changed

- Documentation wording only: an internal codename was removed from
  repository docs and instructions. No behavior, gate, or coverage
  changes, and no version bump.

## [1.7.1] - 2026-11-21

Source revision `fd01d1d` (tag `v1.7.1`; includes `58f2b1b`, `7fafe10`,
`a5b2c37`, `74ded4a`).

### Added

- Privilege separation groundwork (#345): the type checker now rejects
  capability-typed struct fields, enum payloads, and static variables,
  including transitive wrappers, so authority crosses module boundaries
  only through explicit capability parameters or return types.

### Changed

- Checker internals (#327): the token/predicate string family moved out
  of `checker.cpp` into `checker_pred_text.h`, with a new internal test
  group covering zero-arg calls, shadowing, and hostile inputs.
- Build (#334): shared LSP JSON and frontend sources now compile once
  per configuration through object libraries, with
  `build_once_per_config_tests` pinning the wiring.
- Capability tests extended for the carrier collector, wrapper passes,
  and stateful/plain mismatch details; bare coverage exclusions replaced
  with reasoned ones.

## [1.7.0] - 2026-11-19

Source revision `ebf3522` (tag `v1.7.0`), integrating commit `49ae560`
(20 backlog items shipped as one tested unit).

### Added

- Typestates with `@linear` consumption (#263), relational equivalence
  checking via product construction (#264), and cross-module contract
  composition with dependency-ordered verification (#265, epic #266).
- Opt-in exact float verification (`CURLEE_VERIFY_FP`, #309), F32/F64
  fixed-size arrays end to end (#310), verifier-visible constants for
  immutable ingest-initialised statics (#312), and enum match-dispatch
  accounting in static fuel bounds (#335).
- x86_64 SSE freestanding boot path so float kernels agree with the VM
  (#314), with float `--link` re-opened under `-msse2 -ffp-contract=off`.
- Local filesystem bundle registry with publish/install and
  verify-before-copy (#251); fuzz harnesses for the chunk codec, VM, and
  emitter wired into CI (#246); nine external proof fixtures with
  expect/error directives (#244).

### Changed

- Freestanding optimization: `--opt-level 0/1/2/3/s/z` with `-O2` as the
  default for kernel/runtime builds (#291).
- Vendored Z3 pin raised from 5.1.0 to 5.4.1 with a shallow clone (#247).
- Shared compiler sources compile once per configuration through an
  object library (build actions 2390 → 1221; #334 remains open for its
  remaining acceptance formalities).
- Coverage-exclusion marker count is now tracked by a ratchet gate that
  fails on growth (#249); CI build storage is keyed by
  revision/run/variant/toolchain with runner identity validation (#337).
- README cleaned up (#294, follow-up remains open); governance anchors,
  labels, and repository-governance tests landed (#248); the supported
  fragment growth order is recorded against the JOE kernel/driver use
  case (#243).

### Removed

- Python interop stub surface descoped (#241): `python_ffi` calls are now
  a type-check/emission error. The VM opcode and runner protocol remain
  as tested plumbing for future issue-gated work, not a usable surface.

### Notes

- Left open for follow-up at this release (per `49ae560`): #292, #334,
  #327, #320, and #294. Already-complete items #267, #303, and #245 were
  verified and left in place; #339/#340/#341/#345 were deferred.
