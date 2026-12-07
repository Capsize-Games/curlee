# Open-source launch architecture (Curlee)

Status: **Architecture only. Not yet implemented.** This document records the
design for taking Curlee public under the owner decisions below. It does not
flip the license, move the repository, change visibility, or authorize a
commit, push, tag, or release. Every wave in §7 is a separate, separately
authorized implementation task with its own failing-test-first collateral
where behavior changes (repo `AGENTS.md`; `TESTING_STANDARD` happy/sad/bad).

Owner decisions already made (do not re-litigate):

1. **License:** Apache License 2.0 for all Capsize-owned code, stdlib,
   runtime, examples, docs, and the VS Code extension. Rationale: permissive
   for community adoption of a language, express patent grant, allows
   proprietary downstream (JOEOS kernels) without copyleft on generated or
   output code. Compiler output and Curlee-written programs are **not**
   encumbered (see §2.4). `licenses/MIT-legacy.txt` and the survival of
   pre-proprietary MIT grants are preserved. Contributions are
   inbound = outbound via Developer Certificate of Origin (DCO
   `Signed-off-by`), no CLA.
2. **Scrub:** forward-only. **Never rewrite git history.** No commit, push,
   or tag is authorized by this document.
3. **CI:** no self-hosted or local runners at all once public
   (GitHub-hosted only).
4. **Scope:** community infrastructure (§5) and adoption infrastructure
   (§6) are in scope.

Hard constraints carried into every wave: obey repo `AGENTS.md` (100%
line/function/branch coverage of the counted set, blocking; no baseline
refresh to hide gaps); leave changes uncommitted unless the owner separately
authorizes staging/committing; preserve unrelated work; do not flip repo
visibility; do not contact GitHub from an architecture task; do not invent
maintainers, contributors, metrics, or facts.

## 0. Evidence base (inspected, not assumed)

All claims below trace to files read at base commit `269b264`. Key state:

| Area | Observed fact | Source |
| --- | --- | --- |
| Current license | Capsize Proprietary, © 2026 Capsize LLC, no rights granted without separate written license | `LICENSE` |
| License scope | `LicenseRef-Capsize-Proprietary`; prior MIT notice preserved; change "does not withdraw existing grants" | `LICENSE_SCOPE.md`, `licenses/MIT-legacy.txt` |
| SPDX census | 641 tracked files carry `LicenseRef-Capsize-Proprietary` (via `git grep -l`); every `include/**/*.h`, most `src/**/*.cpp`, `tests/**/*.cpp`, `cmake/*.cmake`, `scripts/run_limited.py` carry the header line 1 | `git grep`, e.g. `src/main.cpp:1`, `include/curlee/cli/cli.h:1`, `tests/vendored_z3_pin_tests.cpp:1` |
| README posture | "private and proprietary", proprietary badge, Linux-only, pre-alpha, JOEOS milestone links, `w4ffl35/curlee` URLs | `README.md` |
| Contribution posture | "private repository. Contributions require authorization … and a separate written agreement" | `CONTRIBUTING.md` (License section) |
| Security posture | Private vulnerability reporting via GitHub Security Advisories; 5-business-day response; bundle hash is integrity-only | `SECURITY.md` |
| Governance | Transfer undecided; `Capsize-Games` is a candidate, API 404 at plan time, not approved; sole CODEOWNER `@w4ffl35`; 90-day measurement plan is targets, not outcomes | `docs/governance-plan.md`, `.github/CODEOWNERS` (`* @w4ffl35`) |
| Release policy | `vMAJOR.MINOR.PATCH`; compat from major 1; bundle format v1; ≥2 minor releases deprecation notice; counted-set 100% coverage wording with 13,748 `GCOVR_EXCL` markers at `2a922ee` | `docs/Release-Checklist-and-Versioning.md`, `.github/compatibility-policy.json` |
| CI today | **All** jobs `runs-on: [self-hosted, Linux, X64, curlee-ci]`; default shell is `scripts/run_limited.py`; every job calls `scripts/prepare_build_storage.sh` (requires `<build-storage>` mount or `CURLEE_BUILD_STORAGE`, ≥20 GiB, `GITHUB_SHA`/`RUNNER_NAME` fingerprinting) | `.github/workflows/ci.yml`, `coverage-ratchet.yml`, `fuzz.yml`, `quality-standards.yml`, `release.yml` |
| Release today | Already: SPDX SBOM (`anchore/sbom-action@v0` → `dist/SBOM.spdx.json`), `actions/attest-build-provenance@v2`, SHA-256 sums, `needs: [release-preflight]`; contract job greps for those strings | `.github/workflows/release.yml`, `ci.yml` `release-workflow-contract` |
| Z3 | System-first (`CURLEE_USE_SYSTEM_Z3=ON`, `cmake/FindZ3.cmake` via pkg-config), else `FetchContent` `GIT_TAG z3-5.4.1`, `GIT_SHALLOW`, static lib, git-hash/describe probes off; pin guarded by test | `CMakeLists.txt:72-129`, `cmake/FindZ3.cmake`, `tests/vendored_z3_pin_tests.cpp` |
| Presets | Linux-only conditions; CMake ≥3.25 for presets (3.23 direct); Ninja, C++23 | `CMakePresets.json`, `docs/Release-Checklist-and-Versioning.md` |
| Community today | One issue form (`bounded-task.yml`), canonical labels (9), no PR template, no `CHANGELOG`, no `NOTICE`, no Discussions config | `.github/ISSUE_TEMPLATE/`, `.github/labels.yml`, `git ls-files` |
| Pinned tests | `tests/repo_governance_tests.cpp` pins CODEOWNER `@w4ffl35`, label names, `governance-plan.md` phrases ("has not been approved", "Ninety-day measurement plan"…); any governance edit must update this test **with** the change | `tests/repo_governance_tests.cpp:37-72` |

Scale note: 2,233 tracked files, 536 commits on `HEAD` (1,135 across all
refs). A history rewrite at this scale is exactly what decision (2) forbids;
§3 is designed around that.

## 1. Principles

1. **Forward-only, additive-first.** Prefer adding Apache-2.0 headers,
   `NOTICE`, and new files over deleting history or renaming. Deletions in
   the scrub are working-tree deletions in a normal (future, authorized)
   commit: the blobs remain in history, which is why §3.4's history
   secret-scan is a *publish gate*, not a cleanup mechanism.
2. **No silent weakening.** The counted-set 100% coverage gate, quality
   ratchet, assert inventory, Curlee-source checks, and orphan-golden check
   survive the launch unchanged (owner decision 2026-10-22 in `AGENTS.md`).
   Public CI must reproduce them on GitHub-hosted runners, not relax them.
3. **Fork safety by construction.** Untrusted fork code never runs with
   secrets, never on a self-hosted runner (there are none after launch),
   and never with a write token (§4.3).
4. **Truth in positioning.** Pre-alpha, Linux-only, supported-fragment-only
   claims stay exactly as `docs/Stability-and-Supported-Fragment.md` and
   `docs/Verification-Scope.md` state them. Launch copy must not overstate
   "production-readiness stabilization" as full production readiness.

## 2. License and IP design

### 2.1 Target state

| Artifact | Today | Target |
| --- | --- | --- |
| `LICENSE` | Capsize Proprietary text | Full Apache License 2.0 text (canonical, unmodified), © line naming the copyright holder as decided in §8 (default: `Copyright 2026 Capsize LLC` retained in `NOTICE`, not edited into the license body) |
| `LICENSE_SCOPE.md` | Proprietary scope + MIT survival | Rewritten: Apache-2.0 scope, output non-encumbrance (§2.4), MIT-legacy survival (§2.5), third-party carve-outs (§2.6). Keep the filename, since `README.md`, `docs/README.md`, and `CONTRIBUTING.md` link it |
| Per-file headers | `// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary` (641 files) | `// SPDX-License-Identifier: Apache-2.0` (see §2.2 for the exact file classes) |
| `licenses/MIT-legacy.txt` | Preserved MIT notice (© 2026 Curlee contributors) | **Unchanged, byte-for-byte.** Referenced from `LICENSE_SCOPE.md` and `NOTICE` |
| `editors/vscode/LICENSE` | Copy of proprietary text | Apache-2.0 text (or a pointer file; VS Code Marketplace expects a `LICENSE` in the extension root, so keep a full copy) |
| `editors/vscode/package.json` | `"license": "SEE LICENSE IN LICENSE"`, publisher `w4ffl35` | `"license": "Apache-2.0"`; publisher unchanged until §8 org decision lands |
| `NOTICE` (new) | (none) | Apache-2.0 §4(d) notice: project name, copyright holder, MIT-legacy pointer, Z3 and Contributor Covenant attributions (§2.6) |
| `THIRD_PARTY_NOTICES.md` (new) | (none) | Human-readable index generated/checked alongside the release SBOM (§2.6) |

### 2.2 SPDX strategy

- **One identifier everywhere Capsize owns the file:**
  `SPDX-License-Identifier: Apache-2.0`. Valid SPDX expression, no
  `LicenseRef-*` remains in owned files after the flip wave.
- **Comment syntax per language** (match existing conventions: headers
  today are line 1, before `#pragma once`/includes):
  - C/C++ (`src/`, `include/`, `tests/`, `cli_fmt_tests/`): `// SPDX-…`
  - CMake (`CMakeLists.txt`, `cmake/*.cmake`): `# SPDX-…`
  - Python (`scripts/**/*.py`): `# SPDX-…` (after shebang where present)
  - Shell (`scripts/*.sh`): `# SPDX-…` (after shebang)
  - Curlee (`stdlib/v1/std/*.curlee`, `examples/**/*.curlee`): `// SPDX-…`
    (must still pass `scripts/curlee_quality/check.py all`, 79-col,
    contract, and size ledgers in `quality.toml`; header lines are comments
    and must not push a file over its ledger entry). Files with **no**
    header today (most `examples/*.curlee`, fixtures) get one only where
    the quality ledger tolerates it; fixtures under the `quality.toml`
    `exclude` list (`tests/fixtures`, `tests/contracts`, …) are **not**
    mass-headed, as they inherit the repo license via `LICENSE` (see below).
  - Markdown/YAML/JSON: no per-file header (repo-level `LICENSE` governs);
    do not churn docs with HTML-comment SPDX lines.
- **Files that must NOT be re-headed:** `licenses/MIT-legacy.txt`
  (historical grant text), `tests/fixtures/downstream/joe_kernel/*.curlee`
  until §3 decides their disposition (they carry the old identifier as
  provenance; rewriting the header without rewriting provenance would
  falsify `PROVENANCE.md`), third-party-derived files (§2.6), and
  `docs/archive/**` historical records (leave; add a banner via
  `docs/archive` index only if the docs wave wants one).
- **Enforcement (new, small):** extend `tests/repo_governance_tests.cpp`
  (the existing governance pin test) or add a sibling check in
  `scripts/quality_audit.py` to assert: (happy) every `src/`+`include/`
  file line 1 is the Apache-2.0 SPDX line; (sad) `LICENSE` contains the
  Apache-2.0 appendix marker and `licenses/MIT-legacy.txt` is unchanged
  (hash-pinned); (bad) any residual `LicenseRef-Capsize-Proprietary` in
  owned paths fails the check. This is a behavior change → tests first,
  per `TESTING_STANDARD`.
- **Bulk edit mechanics:** single scripted pass (`grep -rl` over the 641
  files) in the license wave's own commit; verify with
  `git grep -c LicenseRef-Capsize-Proprietary` → only allow-listed paths
  remain (fixtures-downstream + archive + this architecture's quotations).
  Do not hand-edit 641 files.

### 2.3 Contributions: DCO, no CLA

- `CONTRIBUTING.md`: replace "Contributions require authorization … and a
  separate written agreement" with inbound = outbound Apache-2.0 + DCO:
  every commit carries `Signed-off-by: Name <email>` (`git commit -s`),
  certifying the [Developer Certificate of Origin 1.1](https://developercertificate.org/).
  Include the DCO text or link; state that unsigned commits are asked to
  amend (no history rewrite of merged commits; fix forward on the PR
  branch before merge).
- **CI gate:** a `dco` job (§4) checks every PR commit for `Signed-off-by`
  matching the commit author. Happy: all signed → pass. Sad: missing
  sign-off → fail with the exact `git commit --amend -s` / rebase
  instruction. Bad: forged/mismatched sign-off (name/email ≠ author) →
  fail; do not auto-fix contributor commits.
- No CLA bot, no copyright assignment, no license change to contributor
  code beyond Apache-2.0 inbound = outbound. Maintainers may not land
  unsigned third-party patches by proxy-signing; the author signs.

### 2.4 Compiler-output non-encumbrance (explicit)

Add to `LICENSE_SCOPE.md` and `README.md` (one sentence, same wording in
both; `tests/readme_claims_tests.cpp` pattern suggests claims tests may pin
README wording, so check and update pins in the same wave):

> Programs written in Curlee, and the output of the Curlee compiler,
> runtime, and code generator (including emitted C, VM bytecode, bundles,
> and linked freestanding images), are not encumbered by the Apache
> License 2.0 terms of the Curlee toolchain. You may use, distribute, and
> license your own Curlee programs and compiler output under any terms,
> including proprietary terms. Runtime files you redistribute as part of
> a compiled artifact (`runtime/rt.c`, `runtime/crt0.S`, stdlib sources)
> remain Apache-2.0 licensed as files, which permits that redistribution.

Rationale to state once in `LICENSE_SCOPE.md`: Apache-2.0 (unlike copyleft)
imposes no condition on output merely because a tool processed it; the
sentence removes doubt for JOEOS kernels and other proprietary downstream
users. This mirrors the owner rationale in decision (1); do not add a
separate "output exception" license, since Apache-2.0 needs none and a custom
exception would break SPDX purity (`Apache-2.0` stays the sole identifier).

### 2.5 MIT-legacy survival

- Versions published under the prior MIT terms retain those terms: anyone
  who received code under `licenses/MIT-legacy.txt` keeps MIT rights in
  that code. The Apache-2.0 flip is prospective (forward-only, decision 2).
- `LICENSE_SCOPE.md` must say this in the same paragraph that introduces
  Apache-2.0, and `NOTICE` must carry: "Portions previously released under
  the MIT License remain available under `licenses/MIT-legacy.txt`."
- Do **not** dual-license the whole tree `Apache-2.0 OR MIT`: it would
  imply MIT terms for new code (no patent grant, contradicting decision
  1's rationale) and complicate the SBOM. Legacy survival is scoped to
  the historical grants, not a going-forward dual license.

### 2.6 Third-party and NOTICE handling

Inventory discovered in this pass (each needs a `THIRD_PARTY_NOTICES.md`
row + SBOM coverage (§4.6), and none may be silently relicensed):

| Component | Where | License posture | Handling |
| --- | --- | --- | --- |
| Z3 (system or vendored `z3-5.4.1`) | `CMakeLists.txt` FetchContent; `cmake/FindZ3.cmake` | MIT (upstream Z3); verify against the pinned tag's `LICENSE.txt` at flip time, record the file hash | Row in `THIRD_PARTY_NOTICES.md`; vendored build must ship Z3's license in release tarballs; SBOM component with PURL |
| Contributor Covenant 2.1 | `CODE_OF_CONDUCT.md` (adapted) | CC BY 4.0 upstream (per covenant site) | Keep attribution block verbatim (already present); row in `NOTICE` |
| JOEOS downstream fixtures | `tests/fixtures/downstream/joe_kernel/*.curlee` + `PROVENANCE.md` (byte-copies at `2721682…`, SHA-256 pinned) | Same-owner (Capsize) code today | §3 classification decides: if kept, re-head to Apache-2.0 **and** update `PROVENANCE.md` wording in the same commit; checksums of content must be recomputed because headers change bytes |
| Wiki-migrated docs | `docs/archive/wiki-2026-08/**`, `docs/wiki-migration-history.md` | Same-owner historical | Keep; provenance file already records source/author |
| TextMate grammar | `editors/vscode/syntaxes/curlee.tmLanguage.json` | Owned (derived from Curlee lexer docs per `editors/vscode/README.md`) | Apache-2.0 via extension `LICENSE`; note derivation in `NOTICE` only if any upstream grammar was copied (verify at flip time, do not assume) |
| GitHub Actions (future) | `.github/workflows/*` (`actions/*`, `anchore/sbom-action`, `softprops/action-gh-release`) | MIT (each action) | Pin by full SHA (§4.5); listed by SBOM/attestation tooling, not vendored |

Rules: (a) `NOTICE` ships in every release tarball next to `LICENSE`;
(b) `anchore/sbom-action` output (`dist/SBOM.spdx.json`, already wired in
`release.yml`) is the machine-readable third-party record, so the launch
adds a CI check that the SBOM parses and names a `z3` component in both
system-Z3 and vendored-Z3 release jobs; (c) never edit an upstream license
file; (d) new dependencies require a `THIRD_PARTY_NOTICES.md` row in the
same PR (add to the PR template checklist, §5.2).

## 3. Scrub design (forward-only, no history rewrite)

### 3.1 Classification vocabulary

Every tracked path is assigned exactly one class. The scrub wave produces a
checked-in manifest (`docs/launch-scrub-manifest.md`, generated from
`git ls-files` + the patterns below) so reviewers can audit the decision
per path, and the publish gate (§3.4) re-derives it.

| Class | Meaning | Mechanism |
| --- | --- | --- |
| **publish** | Ship as-is (after license re-head where applicable) | No scrub edit |
| **scrub-forward** | Keep the path; remove/replace internal context in a new commit | Normal edit; history still contains the old text (acceptable only for non-secret context; see §3.3) |
| **move-private** | Remove from the public tree; keep in a private repo/location | `git rm` in a forward commit + record destination (private, named by owner, not in this doc) |
| **keep-with-rewrite** | Keep the path but rewrite its content to a public-safe equivalent (not history rewrite) | Replace body with public version; internal version moves private first |

### 3.2 Path-pattern classification (initial, to be confirmed per-file in the manifest)

**move-private** (internal operations, agent harness, private planning):

| Pattern | Why |
| --- | --- |
| `KANBAN.md` | Declares itself "LOCAL BOARD IS CANONICAL", imports GitHub issues, cross-refs `<sibling-repo>/KANBAN.md`, JOE-J26…J34 cards. Pure internal ops |
| `AGENTS.md` | Owner delivery controls, JOEOS appliance plans, absolute paths (`<sibling-repo>/plans/…`, `<mirror-storage>/…` mirror). Replace publicly with a short contributor-facing `AGENTS.md` or move to `docs/` contributor guide (keep-with-rewrite if the filename must stay for tooling) |
| `.roo/rules/rules.md` | Agent harness rules; references downstream `<workspace>/joeos` |
| `.github/prompts/*.prompt.md` (7 files) | Autonomous-agent task prompts (`continue_issues`, `work_on_open_tickets`, …). Agent-operating instructions, not contributor docs |
| `.github/copilot-instructions.md` | Borderline: contains real contributor workflow (issue gating, coverage) **and** internal agent policy. Default **keep-with-rewrite**: extract the contributor workflow into `CONTRIBUTING.md`, move the agent-only remainder private. Do not publish agent instructions verbatim |
| `plans/**` incl. `plans/issues/01..11-*.md`, `plans/joeos-port-readiness.md`, `plans/slices-heap-design.md`, `plans/*verification*.md` | Internal design/roadmap for JOEOS port + deferred #339–#345 backlog. Public roadmap, if wanted, is a new curated `docs/roadmap.md` (keep-with-rewrite at the *topic* level, not the file level) |
| `docs/llm-system-prompt.md`, `examples/llm-few-shot/**`, `tests/llm_validation/**`, `scripts/llm_validation_loop.py`, `scripts/generate_correct_samples.py` (review) | LLM/agent training-and-validation apparatus. Publish only if the owner wants the dataset story public; default move-private for prompts, publish for the *language* examples after review |
| `scripts/gh_pr_patch_body.sh`, `scripts/quality_bulk_issues.py` (review per-file) | Automation tied to internal issue flow; decide per file in the manifest |

**scrub-forward** (keep, strip internal context in a forward commit):

| Pattern | Scrub |
| --- | --- |
| `README.md` | Proprietary badge/posture → Apache-2.0; "repository is private" sentence out; JOEOS milestone links → public milestone or remove; keep pre-alpha + Linux-only truth |
| `docs/governance-plan.md` | Undecided-transfer narrative stays honest but is rewritten once §8 decides; until then it already says "has not been approved" (pinned by `repo_governance_tests.cpp`; update test + doc together) |
| `docs/Workspace-Consolidation-2026-10-26.md`, `docs/wiki-migration-history.md` | Historical records with internal paths; add provenance banner or move to `docs/archive/`; do not falsify history |
| `tests/audit/joeos_*.curlee` + `tests/audit/README.md` | Rename topic to the *language pattern* (port I/O, Phys, ring buffer) or move to `tests/freestanding/`; the probes are good public regression fixtures once JOEOS framing is generalized. Keep issue refs (#268–#286), as they become public issues |
| `tests/fixtures/downstream/joe_kernel/**` | Either keep-with-rewrite as `tests/fixtures/downstream/kernel_irq_guard/` with generalized provenance ("downstream kernel integration fixture, same-owner origin at public commit …") or move-private if JOEOS linkage must stay non-public. **Owner decision (§8)**; default scrub-forward + generalize, since `scripts/verify_irq_snn_guard.sh` and CTest (`curlee_verify_irq_snn_guard`) depend on the paths |
| `scripts/prepare_build_storage.sh` | Workstation-only (`<build-storage>`, runner fingerprinting). Public CI deletes the call (§4); the script itself is move-private or deleted forward (GitHub-hosted jobs use `actions/cache` + workspace-local `build/`) |
| `scripts/run_limited.py` | Workstation resource guard (swap/RSS budgets for a shared box). Public CI must not need it; keep the script (it is legitimate for local use) but remove it as the CI default shell. Scrub comments naming the shared workstation |
| `docs/Stdlib-and-Capabilities.md` (+ archive copy) | `git grep -i hetzner` hit: inspect and generalize deployment-specific text |
| `.github/workflows/*.yml` | Full §4 rewrite (runner labels, storage prep, shell): scrub by replacement |

**keep-with-rewrite** (public equivalent replaces internal original):

| Pattern | Public equivalent |
| --- | --- |
| `AGENTS.md` (if kept at root for agent tooling) | Contributor-facing summary pointing at `CONTRIBUTING.md`; internal controls move private |
| `docs/governance-plan.md` (post-decision) | Public `GOVERNANCE.md`-style maintainer doc (§5.4) once identities exist; until then the honest undecided text stands |

**publish** (everything else, notably): `src/**`, `include/**`, `stdlib/**`,
`runtime/**` (crt0/rt, needed for the freestanding story), `examples/*.curlee`
(non-llm), `tests/**` except the rows above, `cmake/**`, `CMakeLists.txt`,
`CMakePresets.json`, `docs/**` except the rows above, `editors/vscode/**`,
`LICENSE*`, `SECURITY.md`, `CODE_OF_CONDUCT.md`, and quality/coverage scripts
(`scripts/coverage*.{sh,py}`, `scripts/quality*`, `scripts/curlee_quality/**`),
since these gates *are* the project's credibility.

### 3.3 What scrub-forward can and cannot fix

Scrub-forward removes text from the *tip*. It does **not** remove it from
history, and flipping visibility exposes all 536 `HEAD` commits (1,135
refs-wide). Therefore:

- **Non-secret internal context** (paths, board text, JOEOS framing):
  scrub-forward is sufficient; residual history exposure is an accepted,
  recorded risk. The manifest must list each such path with "history
  retains internal context: accepted" so the acceptance is explicit, not
  discovered later.
- **Secrets are different.** If the §3.4 scan finds a credential, token,
  private key, or personal data in *any* reachable commit, forward scrub
  does **not** remediate it. The only owner-authorized options are:
  (a) rotate/revoke the credential and accept that history retains a dead
  secret (document in the scan report), or (b) the owner separately
  authorizes a history rewrite (**this architecture does not authorize
  (b)**, and decision (2) forbids assuming it). A live secret in history is
  a **publish blocker** until (a) is evidenced.
- Never commit the scan's raw findings with secret values; the report
  records rule ID, path, commit, and redacted fingerprint only.

### 3.4 History secret-scan gate (publish-blocking)

New workflow/script `scripts/launch_secret_scan.sh` (name follows existing
`scripts/verify_*.sh` convention), run once pre-publish and then as a
weekly scheduled job (§4):

1. **Tool:** `gitleaks` (pinned binary version + checksummed download, or
   the official container/action pinned by digest) over full history:
   `gitleaks git --full-history` equivalent (all refs that will be public:
   at minimum the default branch history; decide tags/branches in the
   manifest). Supplement with `trufflehog git --only-verified` if the
   owner wants verified-only signal; gitleaks alone is the gate.
2. **Custom rules** beyond defaults: `/home/…` absolute paths, internal
   hostnames/volume names (`Megatron`, `starscream`), agent-comms/board
   endpoints (`127.0.0.1:8078`, `:8190` patterns seen in standing rules;
   scan for the strings, not the services), JOEOS private-repo markers.
   These are *context* findings (triage, not auto-block) vs *credential*
   findings (auto-block).
3. **Gate semantics (happy/sad/bad):** happy: zero credential findings →
   publish may proceed (record tool version, rules hash, commit range,
   count in the scan report committed to the scrub manifest PR). Sad:
   context-only findings → each is dispositioned in the manifest
   (scrub-forward / accepted-history). Bad: any credential finding →
   **stop**: rotate first, re-scan, record rotation evidence reference
   (not the secret); publish stays blocked until clean or rotated+accepted
   by the owner in writing on the issue.
4. **Ongoing:** the same scan runs on every PR (diff mode) and weekly on
   the default branch (full mode, scheduled, §4.4) so the guarantee does
   not decay after launch. GitHub secret scanning + push protection are
   enabled at publish time (owner-only setting, §8 checklist) as a second
   layer; they complement, never replace, the local gate.
5. The scan itself is tested like other scripts: fixture repo with a
   planted fake token must fail (bad), clean fixture must pass (happy),
   missing tool/config must fail closed, never pass silently (sad).

## 4. GitHub-hosted CI design

### 4.1 What must change and why

Today every job is `runs-on: [self-hosted, Linux, X64, curlee-ci]`, wrapped
in `scripts/run_limited.py`, and begins with
`scripts/prepare_build_storage.sh` (workstation volume + runner
fingerprint). On GitHub-hosted runners all three break: no `curlee-ci`
label exists, there is no `<build-storage>`, and `run_limited.py`'s
shared-box swap budgets are meaningless (and its single-CPU affinity pin
would slow hosted builds). The rewrite keeps the *gates* identical and
replaces only the *substrate*.

### 4.2 Runner and job matrix

All runners GitHub-hosted. Primary image `ubuntu-24.04` (matches the
documented Ubuntu/Debian apt flow in `CONTRIBUTING.md`); add
`ubuntu-22.04` only as a compat job if the owner wants LTS coverage. Do
not invent a Windows/macOS matrix: `CMakePresets.json` conditions presets
on Linux and `README.md`/`docs/platform-support.md` declare other hosts
unsupported.

| Workflow | Jobs (hosted) | Trigger | Notes |
| --- | --- | --- | --- |
| `ci.yml` | `build-and-test` matrix `[linux-debug, linux-release]` on `ubuntu-24.04`; `freestanding`; `vendored-z3-build`; `coverage-gate` (PR only); contract jobs (`release-workflow-contract`, `compatibility-policy-contract`, `quality-audit-contract`, `orphan-golden-check`); `quality-audit`; `quality-checks` | `push` to default branch + `pull_request` | Port each existing job 1:1; replace substrate per §4.3 |
| `coverage-ratchet.yml` | `coverage-ratchet` on `ubuntu-24.04` | `push`, `pull_request` | `scripts/coverage_gate.py --require-baseline`; baseline file unchanged (no refresh to hide gaps, per `AGENTS.md`) |
| `quality-standards.yml` | `cpp-quality-ratchet` on `ubuntu-24.04` (`fetch-depth: 0` retained for merge-base) | `push`, `pull_request` | `quality_gate.py` + assert-inventory checks unchanged |
| `fuzz.yml` | `fuzz-linux` on `ubuntu-24.04`, Clang | `workflow_dispatch` + weekly cron (existing `0 3 * * 0`) | Keep bounded budgets (30 s/target, seed 1, RSS limits); upload crash artifacts |
| `release.yml` | `release-preflight` → `linux-release-artifacts` on `ubuntu-24.04` | `v*` tags + `workflow_dispatch` | §4.6; preflight still runs ctest + `smoke.sh --both` + 100% counted-set coverage |
| `secret-scan.yml` (new) | `gitleaks` diff scan | `pull_request`, weekly schedule on default branch | §3.4 |
| `dco.yml` (new, or a `ci.yml` job) | DCO sign-off check | `pull_request` | §2.3 |

Toolchain provisioning per job (replaces "Verify provisioned workstation
tools"): `sudo apt-get update && sudo apt-get install -y cmake ninja-build
g++ clang clang-format clang-tidy pkg-config ripgrep gcovr qemu-system-x86
libz3-dev` (subset per job, mirroring today's per-job tool lists), plus
`astral-sh/setup-uv` (SHA-pinned) for the `quality-checks` job's
`uv venv` + pytest flow. Jobs that must **not** have system Z3
(`vendored-z3-build`) simply omit `libz3-dev`; hosted images do not ship
it by default, which makes the vendored path the natural default there.

Substrate replacements, applied uniformly:

- `runs-on: [self-hosted, Linux, X64, curlee-ci]` → `runs-on: ubuntu-24.04`.
- Delete `Prepare build storage` steps; builds use the workspace-local
  `build/` presets already in `CMakePresets.json`. Set
  `CMAKE_BUILD_PARALLEL_LEVEL` to `$(nproc)` (hosted runners are
  single-tenant; the coverage/fuzz workflows already do this dance, so
  generalize it, keep `CTEST_PARALLEL_LEVEL` modest if memory-bound and
  record the measured choice, do not guess).
- Delete `defaults.run.shell: python3 scripts/run_limited.py …`; use the
  hosted default `bash -e`. Keep `run_limited.py` for local use only.
- `actions/checkout@v4` → SHA-pinned `actions/checkout` (§4.5) with
  `persist-credentials: false` on PR jobs.

### 4.3 Fork-PR safety and least-privilege permissions

- **No self-hosted runners, ever, after launch** (decision 3). This is the
  primary fork-safety control: fork code runs only on GitHub's ephemeral
  hosted VMs.
- Every workflow declares top-level `permissions: contents: read` (the
  pattern `coverage-ratchet.yml`/`quality-standards.yml` already use;
  `ci.yml` and `fuzz.yml` currently declare none and must be fixed). Job-level grants
  only where needed: `release.yml` packaging job gets
  `contents: write` + `id-token: write` + `attestations: write` (already
  its posture; move the grant from workflow level to the single job that
  publishes). No workflow gets `pull-requests: write` except an optional
  future labeler, which is out of scope here.
- `pull_request` (not `pull_request_target`) for all build/test jobs: fork
  PRs run with a read-only token and no secrets. Nothing in CI needs
  secrets today (no deployment keys, no external uploads); keep it that
  way, and if a future job needs a secret, it must not run on fork PRs.
- Require approval for first-time contributors' workflow runs (GitHub
  repo setting, §8 checklist) and keep branch protection requiring the
  `ci.yml` gates on the default branch (setting, owner-only).
- Concurrency: `concurrency: group: ${{ github.workflow }}-${{ github.ref }},
  cancel-in-progress: true` on PR workflows to bound hosted-minute burn;
  never cancel release runs.
- Fuzz crash artifacts and coverage summaries upload via
  `actions/upload-artifact` (already the pattern); artifacts from fork PRs
  are data, never executed by a privileged job (no `workflow_run`
  artifact-processing pattern without a dedicated security review).

### 4.4 Caching

- **ccache/sccache:** wrap hosted builds (`CMAKE_CXX_COMPILER_LAUNCHER=sccache`
  or ccache action, SHA-pinned) keyed on `CMakeLists.txt` + toolchain.
  Measure first: Curlee builds Z3 in the vendored job, so caching the
  FetchContent Z3 build (`~/.cache` / `_deps` keyed on the `z3-5.4.1` pin
  in `CMakeLists.txt` + `tests/vendored_z3_pin_tests.cpp` expectations) is
  the single biggest hosted-time win. Cache keys must include the pin so a
  pin bump invalidates.
- `actions/cache` for the `uv`/pytest environment in `quality-checks`.
- Never cache across the fork/trusted boundary in a way a fork can poison:
  rely on GitHub's per-scope cache isolation (fork PRs cannot write the
  base repo's caches); do not add `restore-keys` so broad they restore
  untrusted build outputs into release jobs. Release jobs start with no
  restored build tree (provenance, §4.6), ccache only if its integrity
  story is recorded in the release notes.
- Branch protection + required checks are named by job ID; renaming a job
  is a breaking CI change (update protection in the same admin session).

### 4.5 Actions supply chain

- Pin every third-party action to a full commit SHA with the version as a
  comment (`actions/checkout@<sha> # v4.x`): `actions/checkout`,
  `actions/upload-artifact`, `actions/cache`, `anchore/sbom-action`,
  `actions/attest-build-provenance`, `softprops/action-gh-release` (today
  all are tag-pinned: `@v4`, `@v0`, `@v2`; the `release-workflow-contract`
  greps must be updated to the SHA-pinned strings in the same PR).
- Dependabot (`.github/dependabot.yml`, new) for `github-actions` weekly;
  action bumps are reviewed PRs, never auto-merged.
- No `curl | bash` installs in CI. Tool installs are `apt-get` (pinned by
  the hosted image) or SHA/digest-pinned downloads with checksum
  verification (gitleaks, §3.4).

### 4.6 Z3 dual-path, fuzz, coverage/quality gates, release

- **Z3 both paths stay gated** (contributor reality + `#247` history):
  system-Z3 jobs (apt `libz3-dev`) for the main matrix, and
  `vendored-z3-build` (`-DCURLEE_USE_SYSTEM_Z3=OFF`, build `curlee`
  target + `--version` smoke) proving FetchContent `z3-5.4.1` works with
  no system package. Neither path may be dropped; `CONTRIBUTING.md`
  promises both.
- **Fuzz:** keep the six libFuzzer targets
  (`lexer, parser, bundle, chunk_codec, vm, emitter` per `fuzz.yml`),
  bounded budgets, and `tests/fuzz_regressions/**` corpora as the seed
  regression suite in normal CTest (`tests/fuzz_regression_tests.cpp`
  already exists). Longer fuzzing belongs to OSS-Fuzz onboarding (listed
  as a post-launch wave-5 option requiring owner approval for external
  service enrollment, not assumed here).
- **Coverage/quality:** unchanged thresholds: 100% line/branch/function
  of the counted set (`scripts/coverage.sh --fail-under 100
  --fail-under-branch 100 --fail-under-function 100`,
  `scripts/quality/coverage_baseline.json` ratchet via `coverage_gate.py`,
  `scripts/quality_gate.py`, `scripts/quality_audit.py`,
  `scripts/curlee_quality/check.py all`, assert inventory, orphan
  goldens). Hosted runners must install `gcovr` and produce the same
  `build/coverage/coverage-summary.json` artifacts. If hosted timing makes
  the coverage job slow, split jobs; never lower the gate.
- **Release:** keep the existing asset set (binary, tarball, `SHA256SUMS.txt`,
  `dist/SBOM.spdx.json`, provenance attestations, preflight gate) and add:
  `LICENSE` + `NOTICE` + `THIRD_PARTY_NOTICES.md` inside the tarball;
  the Z3 license file when the vendored path built the release binary
  (record which path built it in `RELEASE_NOTES.md`: today it says
  "repository-scoped workstation runner", which must become the hosted
  image string); SLSA provenance via the existing
  `actions/attest-build-provenance` (verify with the documented
  `gh attestation verify` commands). Release creation stays tag-triggered
  (`v*`) + `workflow_dispatch`; publishing a release remains an
  owner-authorized act (§8), this design only makes the pipeline capable.

## 5. Community design

### 5.1 Issue templates

Keep `.github/ISSUE_TEMPLATE/bounded-task.yml` (pinned by
`repo_governance_tests.cpp`) and add, as standard GitHub form YAML:

| Template | Fields (required marked *) | Labels applied |
| --- | --- | --- |
| `bug_report.yml` | Curlee version/commit*, OS, Z3 source (system/vendored), minimal `.curlee` reproducer*, expected vs actual*, `curlee check` output | `type:bug` (triage confirms) |
| `feature_request.yml` | Problem*, proposed language/tool behavior, verification-scope impact* (explicitly: does it expand `docs/Verification-Scope.md`?), alternatives | `type:task` after triage |
| `bounded-task.yml` (existing) | Unchanged (reproducer, scope, acceptance checks, dependencies) | triage adds `area:*`, `status:ready` |
| `config.yml` (new) | `blank_issues_enabled: false`; contact links → `SECURITY.md` (vulnerabilities, "do not file publicly"), Discussions (§5.5), docs | (none) |

Rules: bug reports without a reproducer get `status:needs-repro` (§5.3)
and a template comment, not closure. Security reports are never issues
(`SECURITY.md` already says so; `config.yml` enforces the routing).

### 5.2 PR template

New `.github/pull_request_template.md` with: linked issue (`Closes #…`
only when acceptance criteria are demonstrably met, per
`copilot-instructions.md` issue gating); summary; test evidence section
**requiring exact commands + results** (happy/sad/bad cases touched,
coverage command when code changed); checklist covering DCO sign-off present,
docs updated if behavior/scope changed (`Verification-Scope.md`,
`Stability-and-Supported-Fragment.md` sync rule), `THIRD_PARTY_NOTICES.md`
row if a dependency was added, no new `GCOVR_EXCL` without justification,
and Curlee-source quality (`scripts/curlee_quality/check.py all`) when
`.curlee` files changed. The template states the counted-set 100% gate in
one line so external contributors meet it before CI tells them.

### 5.3 Labels

`.github/labels.yml` is canonical (9 labels: `area:{compiler,runtime,
stdlib,docs,tooling}`, `type:{bug,task}`, `status:ready`,
`good first issue`) and pinned by `repo_governance_tests.cpp`. Extend, do
not rename (renames break the pin + governance doc):

- Add: `status:needs-repro`, `status:blocked`, `type:docs`,
  `type:rfc` (design proposals needing maintainer decision),
  `priority:p0..p3` only if triage actually uses them (the agent prompts
  reference `priority:p*`: publish the set or drop the reference in the
  scrub; do not ship labels nobody applies).
- Keep application rules from `docs/governance-plan.md`: `good first issue`
  only on reproduced, bounded, independently completable tasks; removed
  when claimed or re-scoped.
- Sync mechanism: labels live in the repo via a SHA-pinned label-sync
  action or a documented `gh label` script run by a maintainer at launch;
  `labels.yml` stays the source of truth either way.

### 5.4 Governance and CODEOWNERS (without inventing people)

- `.github/CODEOWNERS` stays `* @w4ffl35` until a real second maintainer
  exists. **Do not** add placeholder teams, guessed usernames, or
  `Capsize-Games/*` teams that do not exist. When the §8 org/identity
  decisions land, CODEOWNERS grows per-area entries (e.g.
  `/src/verification/`, `/docs/`) naming only confirmed accounts, and
  `tests/repo_governance_tests.cpp` is updated in the same PR (it pins
  `@w4ffl35` today).
- Publish a short `GOVERNANCE.md` (or keep `docs/governance-plan.md` as the
  public governance page; one home, not both): who decides (the named
  owner today), how decisions are recorded (issues + this doc), review
  expectations (every PR reviewed; verification-scope changes need a
  scope-doc update + tests), release authority (owner-only until a second
  maintainer is named), and the honest line that bus-factor is currently
  one. Governance that pretends otherwise is worse than none.
- `CODE_OF_CONDUCT.md` (Contributor Covenant 2.1, already present):
  replace "repository owner's contact address" enforcement vagueness with
  the actual reporting route once public (private advisory / owner email
  as the owner directs; do not invent an address, §8).

### 5.5 Discussions, changelog, good-first-issue seeding

- **Discussions:** enable at publish (owner setting) with categories
  Announcements (maintainer-posted), Q&A, Ideas (feeds `type:rfc` issues),
  Show and tell (downstream Curlee programs, the adoption signal). Issues
  stay for reproducible bugs/tasks; support questions are redirected to
  Q&A by `config.yml`. Seed no fake threads.
- **CHANGELOG:** new root `CHANGELOG.md`, Keep-a-Changelog format,
  `Unreleased` section from launch; entries are added per PR under
  Added/Changed/Fixed/Deprecated with issue links; release workflow notes
  (`dist/RELEASE_NOTES.md` generation in `release.yml`) link the changelog
  section for the tag instead of duplicating it. Backfill starts at the
  first public release; do not fabricate entries for private releases
  (`v1.6.1`/`v1.7.1` history is summarized in one "prior private releases"
  line if the owner wants it).
- **Good-first-issue seeding:** at launch, 3–5 real tasks triaged through
  the existing pipeline (`governance-plan.md` steps 1–4): each reproduced
  on the public HEAD, bounded (docs fix with a claims test, a golden-test
  addition, a diagnostics wording fix with golden updates), labeled
  `area:*` + `status:ready` + `good first issue`, with acceptance checks
  from the bounded-task form. Source candidates from real backlog texture
  (e.g. `docs` claims-test coverage, orphan-golden cleanups); the seeding
  PR must reproduce each candidate before labeling, and never label design
  decisions (`#339`–`#345`-scale work) as first issues. The 90-day
  measurement plan in `governance-plan.md` then runs against real data,
  reported with counts and exclusions as that doc requires.

## 6. Adoption design

### 6.1 Positioning (truthful, from inspected docs)

One-liner for README/badges: "Curlee is a verification-first programming
language (pre-alpha, Linux): contracts are proved with Z3 before a program
runs. No proof, no run." Everything else is bounded by
`docs/Stability-and-Supported-Fragment.md` (supported fragment),
`docs/Verification-Scope.md` (what proofs cover, and what they do not:
hardware, extern bodies, host, toolchain), and `docs/platform-support.md`
(Linux host; x86-64/i386 freestanding output targets). README keeps the
red pre-alpha badge, swaps the proprietary badge for Apache-2.0, and links
the §2.4 output sentence. No benchmarks, user counts, or "production"
claims may be added, as none are evidenced in the repo.

### 6.2 Getting-started funnel

`docs/Getting-Started.md` is already accurate (apt deps, presets, vendored
fallback, install, smoke). Launch polish, in order of reader need:

1. README "Build and try it" stays 6 lines: deps → `cmake --preset
   linux-debug` → build `curlee` target → `check`/`run
   examples/mvp_run_int.curlee`. Add the vendored-Z3 one-liner for readers
   without `libz3-dev` (today only in Getting-Started).
2. Add a "first proof" walkthrough (new `docs/first-proof.md` or a
   Getting-Started section) using the existing manual-demo fixtures
   (`check_ensures_fail.curlee` failing, then fixing the contract): the
   verification-gate experience is the product, so show a counterexample
   model, not just success.
3. Release-artefact path (§6.3) as the no-build option; source build stays
   primary until the first public release exists (do not promise binaries
   before the §4.6 pipeline has produced one publicly).
4. VS Code: `editors/vscode/README.md` F5/VSIX flow stays; Marketplace
   publishing waits for §8 publisher/org decisions.

### 6.3 Release artefacts

Per §4.6: `curlee-<tag>-linux-x86_64.tar.gz` (+ bare binary), `SHA256SUMS.txt`,
`SBOM.spdx.json`, provenance attestations, `LICENSE`/`NOTICE`/
`THIRD_PARTY_NOTICES.md` in the tarball, changelog-linked release notes
naming the exact source revision and the Z3 path used. Verification
instructions (`sha256sum --check`, `gh attestation verify`) already exist
in `release.yml`'s notes template; keep them and fix the runner description.
No package-manager channels (apt/Homebrew/cargo-style) in launch scope;
revisit only with real demand signals from Discussions.

## 7. Sequenced waves (dependencies and acceptance checks)

Each wave is a separate task/PR series. No wave commits, pushes, tags, or
flips visibility without its own explicit owner authorization; this
architecture authorizes none of them. Behavior changes follow
failing-test-first (happy/sad/bad) and the counted-set coverage rule.

| Wave | Contents | Depends on | Acceptance checks (all must be observed, not inferred) |
| --- | --- | --- | --- |
| **W0: Decisions & freeze** | Owner answers §8 (org destination, trademark posture, second-maintainer identity, CoC contact, downstream-fixture disposition). Freeze the scrub manifest generator input (`git ls-files` snapshot) | (none) | §8 items recorded as decided/open on the tracking issue; no code change in W0 |
| **W1: Scrub & secret gate** | Build `scripts/launch_secret_scan.sh` + rules (§3.4) with fixture tests; generate `docs/launch-scrub-manifest.md` covering 100% of `git ls-files`; execute move-private / scrub-forward / keep-with-rewrite edits (§3.2) **except** license text | W0 (fixture disposition) | Scan: planted-token fixture fails, clean fixture passes, missing tool fails closed. Manifest: every tracked path classified exactly once (script-checked). Full history credential scan run and dispositioned per §3.4. `git grep` spot-checks: no `~`, `Megatron`, `starscream` strings remain in publish-class tip files. CTest suite still green (path renames updated in `CMakeLists.txt`/scripts, e.g. irq-snn-guard) |
| **W2: License flip** | `LICENSE` → Apache-2.0; 641-file SPDX re-head (§2.2, scripted); `LICENSE_SCOPE.md` rewrite (§§2.4–2.5); `NOTICE` + `THIRD_PARTY_NOTICES.md` (§2.6); `editors/vscode/{LICENSE,package.json}`; `CONTRIBUTING.md` DCO (§2.3); governance-test SPDX/license assertions added test-first | W1 (so re-headed fixtures match their scrub disposition) | `git grep LicenseRef-Capsize-Proprietary` → allow-list only. `licenses/MIT-legacy.txt` byte-identical (`sha256sum` vs base). Extended `repo_governance_tests` pass. `scripts/curlee_quality/check.py all` passes (header churn vs ledgers). Full CTest + coverage counted-set gate pass with zero new uncovered lines |
| **W3: Hosted CI** | §4 rewrite of all five workflows + new `secret-scan`/`dco` jobs; SHA-pinning; least-privilege permissions; caching; Dependabot config. `release-workflow-contract` greps updated in the same change | W1 (workflow scrub overlaps), can overlap W2 | Workflow lint (`actionlint` or equivalent) clean. A test PR from a fork-shaped branch runs green with read-only token. Both Z3 jobs pass (system + vendored). Coverage/quality/fuzz jobs produce the same artifacts as today (`coverage-summary.json`, quality report). No `self-hosted`/`curlee-ci`/`prepare_build_storage`/`run_limited` strings remain in `.github/workflows/` |
| **W4: Community & adoption surface** | Issue templates + `config.yml`, PR template, label additions, `CHANGELOG.md`, `GOVERNANCE.md` (or governance-plan update), README/docs polish (§§5–6, incl. first-proof walkthrough) | W2 (README/license wording), W3 (PR template cites real CI job names) | `repo_governance_tests` updated + passing. Templates render (maintainer preview). Every README claim traceable to `Stability-and-Supported-Fragment.md`/`Verification-Scope.md` (claims-test pattern). Good-first-issue candidates reproduced before labeling |
| **W5: Publish (owner-only)** | Enable secret scanning + push protection, branch protection with required hosted checks, Discussions + categories, label sync, first public release from the §4.6 pipeline, Discussions announcement. **Visibility flip / org transfer happen only here, only by the owner** | W0–W4 all green | Pre-publish: §3.4 full-history scan clean/rotated-evidenced. Release: downloaded artefacts pass `sha256sum --check` + `gh attestation verify`; SBOM parses and names Z3. Post-publish: clone-from-public + Getting-Started flow succeeds on a clean machine/VM; 90-day measurement clock starts (`governance-plan.md`) |

Ordering notes: W1 before W2 (avoid re-heading files that will move
private); W3 can start once W1's workflow inventory is frozen; W4's README
needs W2's final license wording, so README polish must not land before
W2. If the owner wants a private dry-run, W3's hosted workflows can be
validated on the still-private repo (Actions runs identically) before W5.

## 8. Out of scope and owner-only decisions remaining

**Owner-only (this architecture recommends, the owner decides):**

1. **Organization transfer destination.** Stay at `w4ffl35/curlee`, or
   transfer to `Capsize-Games/curlee` (candidate per
   `docs/governance-plan.md`; existence/slug must be re-verified at
   decision time, as the recorded API lookup returned 404 for the repo), or
   another org. Includes: destination slug, transfer window, post-transfer
   admins, rulesets/secrets/environments migration, redirect/link updates
   (`README.md`, `docs/README.md`, `SECURITY.md` reporting URL,
   `editors/vscode/package.json` repository URL; `CONTRIBUTING.md`
   already lists the touchpoints). Until decided, CODEOWNERS and all URLs
   stay as-is.
2. **Trademark / project-name posture.** Whether "Curlee" (and the Capsize
   name/logo) gets a trademark policy for forks and downstream products.
   Apache-2.0 grants no trademark rights (§6 of the license), but whether
   to publish an explicit policy, register marks, or stay silent is a
   legal/owner call. No policy is drafted here and none should be implied
   by launch copy.
3. **Second maintainer identity.** Bus-factor is one (`@w4ffl35`). Naming
   a second maintainer (identity, areas, release authority) cannot be
   invented by this process; governance (§5.4) is written for one
   maintainer until a real person agrees. Relatedly: the CoC enforcement
   contact and any public maintainer email are owner-supplied values.
4. **Downstream-fixture disposition** (`tests/fixtures/downstream/joe_kernel/**`:
   generalize-and-publish vs move-private, §3.2) and the LLM-apparatus
   publication choice (§3.2): both turn on how public the JOEOS story
   should be.
5. **Publish acts themselves:** visibility flip, org transfer, enabling
   Discussions/secret-scanning settings, first public tag/release, VS
   Code Marketplace publishing (publisher identity in
   `editors/vscode/package.json` is `w4ffl35` today). Each needs its own
   explicit owner instruction; none follows automatically from this doc.

**Out of scope for the launch entirely:** Windows/macOS support (declared
unsupported); package-manager distribution; OSS-Fuzz enrollment (wave-5
option, separate approval); expanding the verification fragment
(#339–#345 remain deferred backlog per `AGENTS.md`, not launch content);
rewriting git history for any reason; lowering or re-baselining the
counted-set 100% coverage gate; closing or re-litigating the §0 owner
decisions.

## Appendix A. Pre-publish checklist (condensed, owner-run)

1. §3.4 scan report clean (or rotations evidenced) for the exact history
   to be published.
2. Scrub manifest: 100% of `git ls-files` classified.
3. `git grep LicenseRef-Capsize-Proprietary` allow-list-only; MIT-legacy
   hash unchanged.
4. All workflows hosted-only, SHA-pinned, least-privilege; fork-PR test green.
5. Branch protection requires the hosted gates.
6. Secret scanning + push protection on; Discussions + labels configured.
7. First-release artefacts verified from a clean download (checksums,
   attestation, SBOM).
8. README/docs claims re-read against the supported fragment.

Each item is checked with a command or a settings screenshot reference
recorded on the launch issue; none is asserted from memory.

