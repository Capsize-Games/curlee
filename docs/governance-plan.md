# Governance and repository-transfer plan

## Current state

The Curlee repository is private under the Capsize proprietary license. Its
current GitHub location is `w4ffl35/curlee`; the configured origin is the
matching repository. The `Capsize-Games` GitHub organization exists and is
associated with Capsize, but the API lookup for `Capsize-Games/curlee` returned
404 when this plan was prepared. The intended destination has not been
approved, and no repository transfer has been performed.

This page records a proposed organization transfer for review. `Capsize-Games`
is a candidate, not a decided target. The repository owner must approve the
exact destination and timing before anyone initiates the transfer.

## Proposed preparation

Before transfer, confirm and record:

- the owner-approved organization and exact repository slug;
- organization owner/admin authorization and repository transfer eligibility;
- that the destination slug is available and no conflicting repository exists;
- the receiving organization's visibility, access, branch protection, Actions,
  secrets, environments, and ruleset settings;
- the handling of issues, pull requests, releases, wiki, Pages, packages,
  webhooks, deploy keys, applications, and external integrations;
- the new canonical clone URL and any required collaborator/access changes;
- a tested redirect and link-update plan for README, docs, badges, CI, and
  automation references.

Capture the current repository settings and URLs before acting. After a
separately authorized transfer, verify the canonical URL, access, protections,
Actions, issue/milestone links, releases, clone/push access, and redirects. Do
not claim the transfer is complete until those checks pass.

## Decisions still required

- Approve or reject `Capsize-Games` as the destination.
- Confirm the destination slug and transfer window.
- Confirm the post-transfer repository administrators and access policy.
- Decide whether any organization-specific governance or contribution process
  must be added before transfer.

## Maintainer and review responsibilities

The repository owner, `@w4ffl35`, is the initial code owner for all paths in
[CODEOWNERS](../.github/CODEOWNERS). That preserves the existing ownership
while the organization transfer is planned. The owner handles release,
security, access and review decisions until additional maintainers agree to
specific responsibilities. Automated review and test results do not establish
human approval or a second independent maintainer.

## First contribution pipeline

1. Use the [bounded task form](../.github/ISSUE_TEMPLATE/bounded-task.yml) to
   record a reproducer, the smallest expected change, acceptance checks and
   dependencies.
2. The maintainer reproduces the issue, confirms the task can be completed
   without unpublished context, and labels it with its area, `status:ready`
   and `good first issue`. The canonical label set lives in
   [.github/labels.yml](../.github/labels.yml). Do not apply
   `good first issue` to a design decision or an unbounded subsystem rewrite.
3. A contributor links the issue in a small pull request with concrete test
   results. Review follows [CONTRIBUTING](../CONTRIBUTING.md), including the
   existing quality and coverage gates.
4. Remove `good first issue` when the task is claimed or its scope changes;
   record the completed outcome when its reviewed change merges.

## Ninety-day measurement plan

Start the measurement window when the owner opens an authorized contribution
path after transfer. Record the start date and baseline in the issue tracker;
no public contributor count is asserted here. At day 90, compare:

| Measure | Collection | Initial target for review |
| --- | --- | --- |
| Contributors | Distinct authors of merged PRs, excluding automation | At least one new contributor completes a bounded task |
| Real integration | Named downstream revision, exercised commands and observed result | One reproducible integration report, including limitations |
| PR throughput | Opened and merged PR counts, median first response and merge time | Review each ready PR within seven days; investigate longer waits |
| Onboarding | Ready bounded tasks and completed first contributions | Keep one independently reproducible first task available |

These are planning targets, not measured outcomes or promises of adoption.
The owner reviews misses and decides whether to change scope, recruit help or
pause onboarding. Publish the counts and exclusions used in that review.
