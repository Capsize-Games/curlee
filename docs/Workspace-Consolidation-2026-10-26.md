# Workspace consolidation, 2026-10-26

The owner requested that Curlee repository and workspace work be committed,
integrated into `master` and version-tagged before further downstream use.
`release/1.6.1-consolidation` is the integration candidate. This record does not
declare that the merge, release gate or tag has completed.

## Preserved work

The primary checkout was on `develop` at
`1a97817954b704305af763b37534d5a13ad3a327`. Its tracked local modifications were
29 generated Python bytecode files. Those local bytes and all workspace
changes were backed up before reconciliation. The bytecode files are now
removed from the index, with their local copies preserved and covered by the
existing ignore rules.

Three detached workspaces based on `2c1b8ba4c0208435ab83bffa7c9451803ee67521`
had uncommitted changes. They are preserved as commits:

| Workspace | Recovery branch | Commit |
| --- | --- | --- |
| `curlee-ci-issues/curlee` | `recovery/20261026-ci-workspace` | `e50926970baa77fe3a6488d8ea732769143d1752` |
| `curlee-docs-issues/curlee` | `recovery/20261026-docs-workspace` | `8ba10dfed95bfeeb7225b8cfb927033d8e223e34` |
| `curlee-runtime-issues/curlee` | `recovery/20261026-runtime-workspace` | `740346acf5520941e794a138337ed63392c1caf7` |

The patches, changed-file archives, file hashes and pre-change workspace
identities are retained on the workstation under
`/media/joe/Megatron/curlee-agent-builds/20261026-release-consolidation/recovery`.
Generated builds and ignored local state are not source deliverables.
Separate repositories such as Curlee Retro and Curlee TV are not compiler
worktrees and are outside this compiler consolidation.

## Reconciliation decisions

- Merge the fetched `master` at `c83c04314845e3ef11e998b149fb530826e29fa3`.
  Keep the newer develop implementation of expression-ID handling, successful
  VM fuel profiles and supported list-initializer documentation. Preserve the
  master's CLI divmod regression suite and its CMake registration.
- The CI snapshot's gate scripts and regression files are already identical
  to develop. Retain the newer resource-guard, single-job, storage and uv
  workflow changes rather than replacing them with the earlier workspace copy.
- The documentation snapshot is present in revised current documentation and
  `docs/archive/wiki-2026-08`. Preserve those revisions and the current release
  requirements rather than restoring the older checklist and capability claims.
- The runtime snapshot's compiler, helper, test and guard work is present or
  superseded in develop. Its three `tests/downstream/joe_kernel` files are
  byte-identical to the retained `tests/fixtures/downstream/joe_kernel` files,
  including provenance. Keep that relocation and the expanded test suite.
- Carry forward the runtime workspace's distinct vendored Z3 pin change to
  `z3-5.1.0`. Upstream tag existence was checked; compatibility still requires
  the vendored build/test path. Host system-Z3 tests alone cannot qualify it.
- The unmerged `ops/workstation-ci-20261002` branch contains license and CI
  work already present in the candidate. Its license/scope/legacy-grant files
  are byte-identical; preserve them and the later guarded workflows.

Recovery snapshots and the ops branch are reconciled as merge parents while
preserving the newer candidate content. The distinct Z3 pin is applied
separately. These ancestry merges are not evidence of passing release checks.

## Version and validation

The existing immutable `v1.6.0` tag points to source declaring version `1.5.0`.
Do not move that tag. The candidate declares `1.6.1`; only a qualified final
`master` revision may receive the new matching tag.

The initial strict coverage command stopped at an unmatched
`GCOVR_EXCL_STOP` in `cost_model_helpers.h`. Removing that unmatched stop made
the exclusion audit pass. No new exclusion or lower threshold was introduced.

Run the [release checklist](Release-Checklist-and-Versioning.md) against the
final candidate: Debug build/tests, Debug and Release smoke, strict 100% line,
function and branch coverage of the counted set (as defined in the
[release checklist](Release-Checklist-and-Versioning.md); FIN-02 wording,
2026-11-16), and applicable quality/workflow contracts. Record
exact results, failures and exclusions before merging or tagging. A ratchet
baseline or an old report does not satisfy the release gate. Keep downstream
Curlee use paused until the requested consolidation and version are qualified.
