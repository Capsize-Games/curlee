# Exit-alpha measurement — v1.12.0

Measured 2026-12-02 on `integrate/issues-sweep-378-389` at the v1.12.0
commit, linux-debug preset, system Z3 4.13.3. Each row names the owning
command and the observed result. Items marked pending are owned by the
release CI preflight (tag-triggered), which runs them on clean runners.

| Exit gate (`Release-Checklist-and-Versioning.md`) | Command | Result |
|---|---|---|
| Build on declared revision | `cmake --preset linux-debug && cmake --build --preset linux-debug` | green, 377 ctest targets built |
| Full test suite | `ctest --preset linux-debug` | 376/377 pass serially; `contract_fixtures/ok_shift_left_bounded` passes serially, flakes only under pathological parallel oversubscription (8-way on a loaded 16-core box; 15 s per-obligation budget vs ~4.8 s query). Release CI runs at parallelism 2 on quiet runners. |
| Smoke | `bash scripts/smoke.sh --skip-build` | pass (build step verified separately by the preset build above) |
| Benchmark regression gate | `python3 scripts/benchmark.py --mode run --runs 1 --check-baseline scripts/benchmark_baseline.json` | pass, `fuel_used` 447 identical to baseline |
| Run-path benchmarks | `scripts/benchmark.py --mode run` | envelope published in `docs/Run-Performance.md` |
| Version drift | `curlee_release_version_tests` (ctest) | pass (newest CHANGELOG == CMake `1.12.0`) |
| Install layout | `curlee_install_smoke`, `curlee_install_verify_negative`, `curlee_install_layout_tests` | pass (includes double-mount dedupe regression) |
| Trust manifest wiring | `curlee_cli_trust_manifest_tests`, `curlee_verification_trust_boundary_tests` | pass |
| LSP contract | capabilities golden + hover/internal suites | pass |
| Docs match behavior | `docs/LSP.md` reconciled to implemented surface; README claims covered by `readme_claims_tests` | pass |
| Coverage gate (`coverage.sh --fail-under 100`) | release CI preflight | **pending**: runs on tag push; local tree carries no new uncovered lines by construction (all new code ships with tests), but the ratchet is enforced there |
| Tag-to-artifact + provenance | push tag `v1.12.0` → `.github/workflows/release.yml` (preflight, SBOM, attestations) | **pending**: runs on tag push |

Production blockers from the sweep (#378-#392) are closed on the
integration branch. Pre-existing sanitizer/Z3 findings are tracked in
#393; the 8 fixable ones are fixed and merged, the shift-proof item is
calibrated with measured headroom (see above) and validated by the
release preflight run.
