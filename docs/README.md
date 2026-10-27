# Curlee documentation

Maintained project documentation lives in this directory. The GitHub Wiki has
been migrated into the repository; see [the migration provenance](wiki-migration-history.md)
for the source revision and author of each imported page. The wiki is no longer
the documentation authority.

## Current references

| Page | Purpose |
| --- | --- |
| [`Stability-and-Supported-Fragment.md`](Stability-and-Supported-Fragment.md) | Implemented language and target support |
| [`Language-Syntax.md`](Language-Syntax.md) | Syntax reference |
| [`Verification-Scope.md`](Verification-Scope.md) | What verification proves and the limits of its logic |
| [`Modules-and-Imports.md`](Modules-and-Imports.md) | Import resolution, visibility, and module linking |
| [`Running-Programs.md`](Running-Programs.md) | VM, freestanding build, capabilities, and execution behavior |
| [`Bundles.md`](Bundles.md) | Bundle format and local bundle commands |
| [`bundle-distribution.md`](bundle-distribution.md) | Distribution status and deferral rationale |
| [`platform-support.md`](platform-support.md) | Host-platform boundary and build evidence |
| [`verification-roadmap.md`](verification-roadmap.md) | Use case, scope rules, and tracked verification work |
| [`Assurance-Registry.md`](Assurance-Registry.md) | Trusted components outside proofs, with owners and re-checks |
| [`governance-plan.md`](governance-plan.md) | Maintainer decisions that remain open |

## In-repository guides

| Page | Purpose |
| --- | --- |
| [`contract-language.md`](contract-language.md) | Contracts over arrays and statics, ghost functions, frame clauses, and static invariants |
| [`loop-contracts.md`](loop-contracts.md) | Loop invariants, `decreases`, `break`, and `continue` |
| [`fuel-contracts.md`](fuel-contracts.md) | Static fuel bounds |
| [`modules.md`](modules.md) | Import and visibility rules |
| [`addr-of.md`](addr-of.md) | `addr_of` behavior and alignment constraints |
| [`cpp23-best-practices.md`](cpp23-best-practices.md) | C++23 implementation guidance |
| [`quality-checks.md`](quality-checks.md) | Curlee source quality checks |
| [`llm-system-prompt.md`](llm-system-prompt.md) | Prompt used by the sample-generation workflow |
| [`../CONTRIBUTING.md`](../CONTRIBUTING.md) | Contribution process |
| [`../SECURITY.md`](../SECURITY.md) | Vulnerability reporting |
| [`../LICENSE`](../LICENSE) and [`../LICENSE_SCOPE.md`](../LICENSE_SCOPE.md) | Current license and scope |

## Migrated proposals and historical pages

Pages named `Future` or otherwise labeled as proposals describe unimplemented
designs, not current language commitments. The RC validation report is a
historical record. The release checklist contains release targets and evidence
that must be checked against the current workflows before a release. The
provenance index distinguishes these pages from current references.

## Build and test quick reference

On Linux, install CMake, Ninja, a C++23 compiler, `pkg-config`, and Z3
development files (or allow CMake to build its pinned Z3 dependency):

```bash
cmake --preset linux-debug
cmake --build --preset linux-debug
ctest --preset linux-debug --output-on-failure
bash scripts/smoke.sh
```

The supported host boundary and the current CI matrix are recorded in
[`platform-support.md`](platform-support.md).
