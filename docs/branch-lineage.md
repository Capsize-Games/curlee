# Branch lineage decision (issue #320)

## Real line of development

`master` is the real line of development. At the time of this decision it
is at `072ac0f4` (release v1.8.0, `curlee 1.8.0`), 189 commits ahead of the
stale `engine-upgrades` branch, with the release cut from `master` itself.

## Stale copies

- `m0-stack` (named in the issue as the unpushed compiler branch): no
  longer exists locally or on any remote. Nothing to delete or merge.
- `origin/engine-upgrades` (named in the issue as the rewritten copy):
  no longer exists on any remote. Nothing to delete or merge.
- Local `engine-upgrades`: still present, 20 commits ahead of `master`
  and 189 behind. Its 20 unique commits (VM emitter loop/branch/const
  and array-parameter support, struct arrays, `break`/`continue`,
  bounded `for` with generated invariant/decreases, `else-if` chains,
  by-reference array parameters, module `const` declarations, unsigned
  range facts and narrowing obligations, truncating `/` and `%`,
  `--strict-loops` guards) are all superseded: `master` ships each of
  these features (see `docs/loop-contracts.md`, the `--strict-loops`
  CLI flag, and the v1.8.0 release). The branch was **not** deleted:
  its commit objects are unique, so deletion is an owner decision, not
  cleanup. It must not be merged and must not be used as a base.

## Quality-debt items from the issue

- Coverage vs the 94% gate: the standing baseline is now
  `scripts/quality/coverage_baseline.json` (line/function/branch
  100% on the measured set with committed exclusions); the old
  91.8/89.1/84.4 figures predate the exclusion audit recorded in
  `docs/branch-artifact-audit.md`.
- `scripts/tidy.sh` / `scripts/format.sh` whole-tree runs and the
  `checker.cpp` function-size backlog (notably `check_call`) remain
  tracked under the quality audit (`scripts/quality_audit.py`,
  `scripts/quality_gate.py`); they are not resolved by this note.
- Wiki scratch patch: obsolete. The wiki migrated in-tree
  (`docs/wiki-migration-history.md`), and the new syntax is documented
  in `docs/Language-Syntax.md` with contract details in
  `docs/contract-language.md`. No scratch file remains in the repo.

## Verifier-gap triage (reproduced on `master` at this decision)

- Still open: unbounded contract arithmetic accepted despite 64-bit
  runtime (already a documented known gap in
  `docs/Verification-Scope.md`, opt-in `strict_overflow` per #338);
  `old(a[i])` inside `forall i` rejected (`unknown predicate name`,
  documented in `docs/Verification-Scope.md`, pinned by
  `tests/fixtures/check_forall_old_rejected.curlee`).
- Fixed since the issue: `String`-parameter contracts are enforced,
  ghost bodies using `>>` expand (`8 >> 1` proves `4`), back-to-back
  calls inherit `ensures`, and list-initialised static arrays are
  mutable (issue #318).
