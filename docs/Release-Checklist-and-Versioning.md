# Release checklist and versioning

The release workflow is defined in [release.yml](../.github/workflows/release.yml).
This page describes its gates and the version policy; it does not certify a
particular tag or claim that release artifacts have been published.

## Compatibility and versioning

The [machine-readable policy](../.github/compatibility-policy.json) applies
from major version 1. Within a major version, it covers the supported language
fragment, stable CLI commands and exit semantics, and the outer bundle format.
Diagnostic wording, internal VM bytecode layout and experimental or future
features have separate stability boundaries.

Use `vMAJOR.MINOR.PATCH` tags. Patch releases fix bugs; minor releases add
compatible features; breaking supported behavior requires a major version and
migration guidance. Do not move an existing release tag to another commit.
Record the exact source revision and artifact checksums for each release.

Deprecations require migration notes, at least two minor releases of notice,
and removal no earlier than the next major version. Historical wiki examples
of migration exercises do not establish that an exercise is still tracked or
that its removal window has been satisfied.

## Preflight

1. Review the final diff and resolve blocking findings. Record which commands
   ran, their results and any exclusions or skipped checks.
2. Check that the supported fragment, verification scope and execution docs
   describe the implemented behavior, including known limitations.
3. Run Debug tests, Debug and Release smoke checks, and the coverage gate on
   the proposed release revision. On this workstation, use the resource guard:

```bash
python3 scripts/run_limited.py cmake --preset linux-debug
python3 scripts/run_limited.py cmake --build --preset linux-debug
python3 scripts/run_limited.py ctest --preset linux-debug --output-on-failure
python3 scripts/run_limited.py bash scripts/smoke.sh --both
python3 scripts/run_limited.py bash scripts/coverage.sh --fail-under 100 --fail-under-branch 100 --fail-under-function 100
```

The coverage gate requires 100% line, branch and function coverage **of the counted set**:
production sources under `src/` and `include/` after gcovr
exclusions — all `GCOVR_EXCL_*` markers (13,748 markers in 48
files at curlee `2a922ee`, including 759 START/STOP range spans
covering ~3,078 lines) plus `--exclude-throw-branches` and
`--exclude-unreachable-branches` (defaults in
`scripts/coverage.sh`). Counted totals: 20,904 lines, 18,307
branches, 2,145 functions (`scripts/quality/coverage_baseline.json`).
This is not 100% of all production lines or branches. A failed gate blocks release unless otherwise instructed. An incomplete
run or a stale baseline is not passing evidence. Guard exit status 75 means
the workstation resource reserve is unavailable; retry when capacity returns.

CI also enforces quality, Curlee-source checks, orphan-golden detection and
workflow contracts. The assertion inventory is checked in the quality workflow.
Coverage exclusions must have paired range markers and a specific justification
in source.

## Merge, tag and publish

After review and required checks pass, merge `develop` into `master` through a
pull request. Update the project version consistently with the selected tag,
and test that revision before publishing it. The tag-triggered workflow runs
its own preflight before packaging.

The workflow is configured to publish a Linux binary, a tarball, checksums,
an SPDX JSON SBOM and GitHub provenance attestations. Verify the actual run and
release assets before reporting publication. Do not infer success from the
existence of a tag or a workflow file.

Release notes should identify the concrete behavior changes, included issues,
compatibility or migration changes, source revision and actual verification
results. Include failed or skipped checks when relevant; do not replace them
with an unqualified claim that tests passed.

For a published artifact, verify the downloaded checksums and attestations:

```bash
sha256sum --check SHA256SUMS.txt
# Run from the repository, or set its current canonical owner/name explicitly.
gh attestation verify curlee --repo "$(gh repo view --json nameWithOwner --jq .nameWithOwner)"
```

## Production support matrix

Linux is the supported build/test host; CI uses Linux x86-64 workstation
runners. Windows and macOS are unsupported and have no release matrix. Output
targets and their restrictions are documented separately in
[platform support](platform-support.md) and the
[supported fragment](Stability-and-Supported-Fragment.md).

The current presets use schema version 6, which needs CMake 3.25 or later.
`CMakeLists.txt` separately declares a 3.23 minimum for direct configuration.
Builds require Ninja, a C++23 compiler and Z3 development files or the vendored
fallback. See [Getting Started](Getting-Started.md).

## Exit-alpha criteria

A production declaration requires:

- passing build, test, smoke, coverage and workflow-contract checks on the
  declared source revision;
- a reproducible tag-to-artifact pipeline with verified checksums and
  provenance;
- documentation and tests matching the declared support boundary;
- tested execution limits, capability boundaries and runtime behavior;
- resolution of production blockers in that declared scope.

These are acceptance criteria, not a claim that Curlee has met them. The
[earlier checklist](archive/wiki-2026-08/Release-Checklist-and-Versioning.md)
and [RC report](RC-Validation-Report-v1.0.0-rc1.md) are historical records.
