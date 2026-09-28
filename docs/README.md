# Curlee documentation

This directory holds in-repo documentation. The detailed, evolving language
reference (supported fragment, syntax, modules, execution model, release
policy) currently lives in the project's GitHub wiki, which is the source of
truth while Curlee is in "production-readiness stabilization":

- Wiki home: https://github.com/w4ffl35/curlee/wiki
- Supported fragment + stability: https://github.com/w4ffl35/curlee/wiki/Stability-and-Supported-Fragment

> If this repository is transferred to a different owner/organization, update
> the wiki links above (and in the README) to the new location.

## In-repo resources

| File | Purpose |
| --- | --- |
| [`../README.md`](../README.md) | Project overview, build & run instructions |
| [`modules.md`](modules.md) | Import resolution, merged visibility, and module linking |
| [`cpp23-best-practices.md`](cpp23-best-practices.md) | C++23 reference for LLM agents contributing code |
| [`loop-contracts.md`](loop-contracts.md) | Loop invariants and `decreases` variant clauses (issue #261) |
| [`contract-language.md`](contract-language.md) | What `requires`/`ensures` can state: ghost functions, array reads, static invariants, `modifies` |
| [`fuel-contracts.md`](fuel-contracts.md) | Static fuel bounds / WCET contract clauses (issue #262) |
| [`addr-of.md`](addr-of.md) | `addr_of(arr)` — physical address of a Curlee-owned array (issue #286) and the alignment guarantee |
| [`../CONTRIBUTING.md`](../CONTRIBUTING.md) | Contributor guide |
| [`../SECURITY.md`](../SECURITY.md) | Vulnerability reporting |
| [`../.github/compatibility-policy.json`](../.github/compatibility-policy.json) | Semver/bundle-format compatibility policy |
| [`../plans/issues/10-float-type-verification.md`](../plans/issues/10-float-type-verification.md) | Decision doc + F1/F2/F3 implementation logs: floating-point type (`F32`/`F64`) and its verification strategy (issue #305) — **implemented** (F1 front end + F2 execution + F3 verification); i386 freestanding and `build --link` exclude floats (#314) |
| [`../plans/issues/11-constant-array-ingestion.md`](../plans/issues/11-constant-array-ingestion.md) | Spec + I-A implementation log: build-time constant-array ingestion from `.npy` into module-level `static` arrays (issue #306, tracker #311) — **implemented for integer element kinds**; float payloads (I-B) and `--ingest-root`/`--ingest-hash` (I-C) not shipped |
| [`../LICENSE`](../LICENSE) | MIT license |

## Build & test quick reference

```bash
# Dependencies (Ubuntu/Debian): cmake ninja-build g++ libz3-dev pkg-config
cmake --preset linux-debug
cmake --build --preset linux-debug
ctest --preset linux-debug --output-on-failure

bash scripts/smoke.sh
```

If `libz3-dev` is not installed, CMake automatically fetches and builds Z3 from
source (vendored path). This is exercised in CI so it keeps working.

## Status notes

- **Python interop is stubbed.** `python_ffi.call` is not yet implemented;
  see the README for details.
- **Post-MVP status.** Floats (`F32`/`F64`) are **implemented**: the front end
  (F1), VM execution and freestanding x86_64 codegen (F2), and float contracts
  over the linear real + error-budget model (F3) — issue #305. Named exceptions:
  i386 freestanding and `curlee build --link` reject floats (#314), computed-float
  equality is a hard error, and a symbolic weight × state product is out of the
  contract fragment (#312). Constant-array ingestion (`ingest(...)`, issue #306
  track 1, tracker #311) is **implemented for integer element kinds**; float
  payloads are not. Open follow-ups: #309 (F4 / `QF_FP`), #310 (float array
  element kinds), #312 (verifier-visible ingested constants), #313 (bare-`return`
  bounds hole), #314 (SSE boot path), #315 (CLI bare-relative-filename + `import`
  SIGABRT). This work lives on branch `issues/305-306-float-and-ingest`,
  committed and **unpushed**.
- **Coverage gate.** `scripts/coverage.sh` defaults to a 94% line threshold;
  the CI gate enforces 100% line/branch/function over the non-excluded surface.
- **`assert()` in release builds.** Curlee uses `assert()` for internal
  invariants in the parser, resolver, verifier, and LSP. These compile out
  under `NDEBUG` (release builds). This is an accepted trade-off while the
  codebase stabilizes; see CONTRIBUTING.md.
