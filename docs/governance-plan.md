# Governance

## Decided public-launch governance

Curlee launches publicly as an Apache License 2.0 project (Capsize-owned
code, standard library, runtime, examples, documentation, and the VS Code
extension). Compiler output and Curlee-written programs are not
encumbered by the compiler's license; standard-library or runtime files
redistributed with a program remain under their own Apache-2.0 terms.
Releases published before the relicensing keep the terms they were
published under: the prior proprietary terms are recorded in
[LICENSE_SCOPE.md](../LICENSE_SCOPE.md), and earlier MIT grants preserved
in [licenses/MIT-legacy.txt](../licenses/MIT-legacy.txt) survive. See the
licensing note in [CHANGELOG.md](../CHANGELOG.md).

Contributions use the Developer Certificate of Origin: inbound equals
outbound under Apache-2.0, every commit carries a `Signed-off-by:` line
(`git commit -s`), and there is no CLA. The pull request template asks
for that sign-off on every PR.

This page is the decided governance for the public launch. The owner
approved the transfer destination on 2026-11-27: the repository moves
from `w4ffl35/curlee` to `Capsize-Games/curlee` as part of the public
launch, and the canonical location is `Capsize-Games/curlee` from the
transfer onward. Links under the old location redirect, except
security-advisory and milestone URLs, which are repointed in-tree.

## Maintainer and review responsibilities

The repository owner, `@w4ffl35`, is the sole maintainer and the initial
code owner for all paths in [CODEOWNERS](../.github/CODEOWNERS). No
second maintainer is named, and none should be inferred: automated
review and test results do not substitute for human approval or a second
independent maintainer. The maintainer owns release, security, access,
and review decisions; additional maintainers may be added only by an
explicit owner decision recorded here.

Review service levels (best effort for a single maintainer, measured in
the ninety-day plan below):

- **Issues:** first maintainer response within seven days; reports
  missing a reproducer are labelled `status:needs-info` instead of
  being left untriaged.
- **Pull requests:** first review of a PR linked to a `status:ready`
  issue within seven days.
- **Security:** reports through the private path in
  [SECURITY.md](../SECURITY.md) get a response within five business
  days, as that page already promises.

Misses are reviewed in the ninety-day measurement review, not hidden.

## Label taxonomy

The canonical label set lives in
[.github/labels.yml](../.github/labels.yml); apply those names verbatim.
This page and that file must stay in agreement;
`tests/repo_governance_tests.cpp` pins both.

| Label | Meaning |
| --- | --- |
| `area:compiler` | Frontend, verification, codegen, or CLI behavior |
| `area:runtime` | VM, freestanding build, or execution behavior |
| `area:stdlib` | Curlee standard library or examples |
| `area:docs` | Documentation, guides, or in-repo pages |
| `area:tooling` | CI, coverage, quality gates, or scripts |
| `type:bug` | Reproduced incorrect behavior (bug-report form) |
| `type:task` | Bounded change with acceptance checks |
| `type:feature` | Proposed new behavior (feature-request form) |
| `status:ready` | Reproduced and scoped; awaiting a contributor |
| `status:needs-info` | Waiting on a reproducer or detail from the reporter |
| `good first issue` | Small, reproducible first contribution |

## First contribution pipeline

1. Open an issue with the bug-report, feature-request, or
   [bounded task form](../.github/ISSUE_TEMPLATE/bounded-task.yml):
   a reproducer, the smallest expected change, acceptance checks, and
   dependencies. Blank issues are disabled; the template chooser links
   the documentation and the private security path instead.
2. The maintainer reproduces the issue, confirms the task can be
   completed without unpublished context, and labels it with its area,
   `status:ready` and `good first issue`. The canonical label set lives
   in [.github/labels.yml](../.github/labels.yml). Do not apply
   `good first issue` to a design decision or an unbounded subsystem
   rewrite. Seeded starter tasks live in
   [good-first-issues.md](good-first-issues.md).
3. A contributor links the issue in a small pull request with concrete
   test results and a DCO `Signed-off-by:` line on every commit. Review
   follows [CONTRIBUTING](../CONTRIBUTING.md), including the existing
   quality and coverage gates (100% of the counted set).
4. Remove `good first issue` when the task is claimed or its scope
   changes; record the completed outcome when its reviewed change
   merges.

## Ninety-day measurement plan

Start the measurement window when the repository opens publicly under
this governance. Record the start date and baseline in the issue
tracker; no public contributor count is asserted here. At day 90,
compare:

| Measure | Collection | Initial target for review |
| --- | --- | --- |
| Contributors | Distinct authors of merged PRs, excluding automation | At least one new contributor completes a bounded task |
| Real integration | Named downstream revision, exercised commands and observed result | One reproducible integration report, including limitations |
| PR throughput | Opened and merged PR counts, median first response and merge time | Review each ready PR within seven days; investigate longer waits |
| Onboarding | Ready bounded tasks and completed first contributions | Keep one independently reproducible first task available |

These are planning targets, not measured outcomes or promises of
adoption. The maintainer reviews misses and decides whether to change
scope, recruit help or pause onboarding. Publish the counts and
exclusions used in that review.

## Future transfer checklist

Before any future separately authorized repository transfer, confirm and record:

- the owner-approved organization and exact repository slug;
- organization owner/admin authorization and repository transfer
  eligibility;
- that the destination slug is available and no conflicting repository
  exists;
- the receiving organization's visibility, access, branch protection,
  Actions, secrets, environments, and ruleset settings;
- the handling of issues, pull requests, releases, wiki, Pages,
  packages, webhooks, deploy keys, applications, and external
  integrations;
- the new canonical clone URL and any required collaborator/access
  changes;
- a tested redirect and link-update plan for README, docs, badges, CI,
  and automation references.

Capture the current repository settings and URLs before acting. After a
separately authorized transfer, verify the canonical URL, access,
protections, Actions, issue/milestone links, releases, clone/push
access, and redirects. Do not claim the transfer is complete until
those checks pass.
