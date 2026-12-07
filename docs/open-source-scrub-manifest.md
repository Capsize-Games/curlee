# SPDX-License-Identifier: Apache-2.0

# Open-source scrub manifest

Forward-only scrub for a future public release. No git history is
rewritten by this manifest: a `remove-in-forward-commit` entry is deleted
from the tracked tree in a normal forward commit, and the content remains
in prior history until the owner separately decides the public history
strategy. Owner decisions already made (do not re-litigate): Apache-2.0
for Capsize-owned code, DCO (no CLA), GitHub-hosted CI only once public,
forward-only scrub, no commit/push/tag without explicit owner request.

Classes: `publish-as-is` / `publish-after-edit` /
`remove-in-forward-commit` / `move-to-private`.
Executed = done in the scrub change that added this manifest.
Deferred = classified only; the stated blocker must be cleared first.

## Classification

| Path | Class | Executed? | Reason / evidence |
| --- | --- | --- | --- |
| `KANBAN.md` | remove-in-forward-commit | yes (deleted) | Internal board, internal host paths (`~/...`), stale-mirror and cross-repo board references. Reference search: only prose mentions in `docs/compiler-test-inventory.md` (edited to remove the board reference); no CMake/test/link dependency. Owner retains a private copy from history. |
| `AGENTS.md` | move-to-private (removal executed as forward delete) | yes (deleted) | Agent/owner operating instructions with internal host paths (`<workspace>/joe/...`, local mirror path). Reference search: only a comment header in `scripts/code_standards_report.sh` (edited); no build/test dependency. Public contributor rules live in `CONTRIBUTING.md`. Owner retains a private copy from history. |
| `.roo/rules/rules.md` (`.roo/`) | remove-in-forward-commit | yes (deleted) | Agent-tool rules, not product documentation. References were two prose mentions in `docs/llm-system-prompt.md` (edited to remove the path). Now also covered by `.gitignore` (`.roo/`). |
| `.github/prompts/` (7 `*.prompt.md`) | remove-in-forward-commit | yes (deleted) | Internal LLM/agent workflow prompts. Only inbound reference was `CONTRIBUTING.md` (edited). No workflow or test reads them. |
| `.github/copilot-instructions.md` | remove-in-forward-commit | yes (deleted) | Agent instructions; duplicated by `CONTRIBUTING.md` for humans. Inbound references in `CONTRIBUTING.md` and a comment header in `scripts/code_standards_report.sh` were edited. |
| `.muse/` | move-to-private | n/a (not tracked) | No tracked `.muse/` content exists (`git ls-files .muse` is empty). Added `.muse/` to `.gitignore` so agent scratch can never be committed. Same for `.capsize-agent-comms/`. |
| `plans/` (20 files, incl. `plans/issues/`) | move-to-private | **deferred** | Removal would break live links from files that stay: `docs/Stability-and-Supported-Fragment.md`, `docs/Verification-Scope.md`, `docs/fuel-contracts.md` and `docs/verification-roadmap.md` link to `plans/issues/10-*.md`, `plans/issues/11-*.md`, `plans/joeos-port-readiness.md` and `plans/zero-external-test-roadmap.md`; `include/curlee/types/type.h`, `include/curlee/interop/npy_reader.h`, `scripts/audit_qemu_boot.sh` and `scripts/make_npy_fixture.py` cite them in comments. Per the scrub rule (removal breaks a link → downgrade), execution waits until those links are repointed to published design docs or removed. `plans/remaining-verification-design.md` contained a host path; it and the sibling-private-repo links in `plans/` were redacted in place at integration (plans stay tracked, scrubbed). The many `copilot-instructions.md` links inside `plans/**` are internal to this deferred class and leave the tree with it; they are the only remaining references to the deleted `.github/copilot-instructions.md` outside `.gitignore`'s `.roo/` entry and this manifest. |
| `tests/audit/joeos_*` (24 `.curlee` probes + `tests/audit/README.md`) | publish-after-edit | **deferred (not removed)** | Not in CTest, but removal would stale the quality ledgers `scripts/quality/contracts_debt.txt`, `scripts/quality/magic_numbers_debt.txt` and `scripts/quality/size_debt.txt`, which cite these files by path; the README also links `plans/joeos-port-readiness.md`. Publish path: rename/generalize the probes (drop the downstream codename), regenerate the ledgers, and repoint the README. Deleting them outright would lose audit coverage the ledgers track. |
| `tests/fixtures/downstream/joe_kernel/` (3 files) | publish-after-edit | **deferred (not removed)** | Removal breaks the build: `CMakeLists.txt` registers CTest `curlee_verify_irq_snn_guard` with `--corpus tests/fixtures/downstream/joe_kernel`. Publish path (owner decision pending, see architecture report): generalize the fixture name/provenance or move it private and re-register the test. `PROVENANCE.md` pins a sibling-repo commit and SHA-256 sums; it must be rewritten, not published as-is. |
| `docs/governance-plan.md` | publish-after-edit | no (stays, unedited here) | Pinned by `tests/repo_governance_tests.cpp` (reads the file and asserts phrases including `has not been approved`, `First contribution pipeline`, `Ninety-day measurement plan`), linked from `docs/README.md`, and cross-referenced by `.github/labels.yml`. Removing or rewording it breaks that test. The license/community wave edits it together with the test. |
| `docs/Workspace-Consolidation-2026-10-26.md` | remove-in-forward-commit | yes (deleted) | One-off internal workspace-recovery record with a `<build-storage>/...` host path. Reference search: no inbound links from any tracked file. |
| `docs/archive/wiki-2026-08/` (24 files) + `docs/archive/Verification-Scope-wiki-2026-08.md` | publish-after-edit | no (stays) | Historical wiki snapshot, linked from `docs/Home.md` and described by `docs/wiki-migration-history.md`, so removal breaks links. Publish path: owner decides deduplication against current `docs/`; until then it stays as an explicitly historical archive. |
| `docs/llm-system-prompt.md` | publish-after-edit | partially (edited) | Product-facing LLM syntax reference (issue #237 deliverable), so it is not internal scratch; the `.roo/rules/rules.md` path references were stripped in this scrub. Remaining publication review is for the license/community wave. |
| `docs/compiler-test-inventory.md` | publish-after-edit | partially (edited) | Internal test-inventory record; the `<build-storage>/...` host path and the `KANBAN.md` reference were stripped in this scrub. |
| `scripts/prepare_build_storage.sh`, `scripts/run_limited.py`, `.github/workflows/*.yml` | publish-after-edit | no (CI wave) | Contain internal host assumptions (`<build-storage>`, `[self-hosted, Linux, X64, curlee-ci]`). They stay until the GitHub-hosted CI wave replaces them; deleting them now would break every workflow that calls them. This is the architecture report's W3, not this scrub. |
| All other tracked files | publish-as-is (subject to the Apache-2.0/license wave) | n/a | No internal host path or board reference found by the scans below. SPDX/license relicensing is a separate wave and is not done here. |

## Reference-search evidence (run before any deletion)

- `git grep` / content search for `KANBAN.md`, `AGENTS.md`, `.roo`,
  `.github/prompts`, `copilot-instructions`, `joeos_`, `joe_kernel`,
  `governance-plan`, `Workspace-Consolidation`, `wiki-2026` and
  `~|<storage>` over all tracked files. Deletions above were
  executed only where the only inbound references were prose mentions
  in files edited in the same change, or comments.
- Build/test pins found and respected (hence deferred, not deleted):
  `CMakeLists.txt` (`curlee_verify_irq_snn_guard` corpus),
  `tests/repo_governance_tests.cpp` (`docs/governance-plan.md`),
  `scripts/quality/*_debt.txt` (`tests/audit/joeos_*` paths).

## Host-path and board-reference stripping (files that stay)

- `docs/compiler-test-inventory.md`: `<storage>/...` build path and the
  `KANBAN.md` mention removed.
- `docs/llm-system-prompt.md`: both `.roo/rules/rules.md` references removed.
- `CONTRIBUTING.md`: pointer to `.github/copilot-instructions.md` /
  `.github/prompts/` replaced with a reference to this file's own rules.
- `scripts/code_standards_report.sh`: comment header no longer cites
  `.github/copilot-instructions.md`, `AGENTS.md` or `<workspace>/hq/...`
  fleet paths.
- Remaining tracked host paths after this scrub are confined to the
  deferred classes above (`plans/remaining-verification-design.md`,
  `scripts/prepare_build_storage.sh`) and are removed by their waves.

## Secret scan

Repeatable, dependency-free working-tree scanner:
`scripts/secret_scan.py` (tracked + untracked, non-ignored files;
prints `file:line: rule-id` only, never the matched value; exit
0 clean / 1 findings / 2 usage error), with the matching gitleaks
config at `.gitleaks.toml`. Tests: `tests/secret_scan_tests.py`
(happy clean, sad placeholder-allowed, bad token/private-key flagged).

Working-tree scan result for this scrub (run 2026-11-27):

```
$ python3 scripts/secret_scan.py .
secret_scan: 0 finding(s)   (exit 0)
$ python3 tests/secret_scan_tests.py
Ran 6 tests ... OK
```

This is a working-tree result only. It does not clear git history.

### Launch gate (publish-blocking, owner-run, not executed here)

```bash
gitleaks git --config .gitleaks.toml --redact --verbose .
gitleaks dir --config .gitleaks.toml --redact --verbose .
```

`gitleaks` is not installed on this machine, so the history scan was
not run. If the history scan finds a live credential: rotate it first;
a forward scrub does not remediate a leaked secret, and history
rewrite is not authorized by the scrub decision.

## `.gitignore` additions in this scrub

`.muse/`, `.roo/` and `.capsize-agent-comms/` (agent scratch) were
added to the existing agent/harness section so internal agent state
cannot be re-committed after the forward removals above.

## SPDX header exemptions (new files added during integration)

Per the SPDX strategy in
[Open-source launch architecture](open-source-launch-architecture.md) §2.2:
Markdown, YAML and JSON files carry no per-file SPDX header, because the
repository-level `LICENSE` (Apache-2.0) governs them, and HTML-comment
SPDX lines are not churned into docs. The following NEW files are
therefore **exempt** by design (they inherit Apache-2.0 via `LICENSE`):

- `CHANGELOG.md` (Markdown)
- `THIRD_PARTY_NOTICES.md` (Markdown; the canonical third-party notice file)
- `docs/adoption-roadmap.md`, `docs/good-first-issues.md`,
  `docs/open-source-launch-architecture.md` (Markdown)
- `.readthedocs.yaml`, `mkdocs.yml` (YAML)
- `.github/ISSUE_TEMPLATE/bug_report.yml`,
  `.github/ISSUE_TEMPLATE/config.yml`,
  `.github/ISSUE_TEMPLATE/feature_request.yml`,
  `.github/PULL_REQUEST_TEMPLATE.md` (YAML/Markdown GitHub templates;
  SPDX comments would render in the contributor UI)
- `.github/workflows/docs.yml` (YAML; no tracked workflow carries an SPDX
  header, per repo convention)
- `docs/requirements.txt` (dependency pins; `LICENSE` governs)

Pinned downstream fixtures that retain their original header by design:
`tests/fixtures/downstream/joe_kernel/irq_snn_guard.curlee` and
`irq_snn_guard_test.curlee` are byte-for-byte copies pinned by SHA-256 in
`scripts/verify_irq_snn_guard.sh` (see their `PROVENANCE.md`); changing
their `LicenseRef-Capsize-Proprietary` header line would break the pin
and falsify the provenance record, so the license sweep exempts them.
They are test data representing downstream code, not a license grant.

NEW code/shell files that DO carry `# SPDX-License-Identifier: Apache-2.0`
(line 1, or line 2 after a shebang): `scripts/secret_scan.py`,
`scripts/docs_build.sh`, `tests/secret_scan_tests.py`,
`scripts/curlee_quality/tests/test_tool_scripts.py`,
`tests/audit_tests.cpp`, `tests/examples_tests.cpp`,
`docs/open-source-scrub-manifest.md` (this file; carries the header for
self-reference), `.gitleaks.toml`.
