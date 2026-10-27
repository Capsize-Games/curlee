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

## Maintainer review plan

The issue tracker currently has a `good first issue` label and area/status
labels. A search of the repository found no `CODEOWNERS` file. The label's
existence alone does not establish a reviewed onboarding path. Before opening
the repository more broadly, the maintainer should:

1. Name the owner or owners for repository, release, security, and review
   decisions. Add `CODEOWNERS` only after those owners agree to the assignment.
2. Check that each `good first issue` candidate has a reproducible scope,
   acceptance criteria, and no hidden dependency on unpublished context.
3. Record a baseline for contributors, first-time contribution completion,
   review/merge time, and one verified real integration. Do not invent targets
   before measuring the baseline.
4. Review the measures after 90 days and decide whether to continue, revise, or
   stop the onboarding process. Define thresholds with the maintainers before
   starting that period.

No success threshold, maintainer assignment, or onboarding pipeline is decided
by this proposal. Current public-use or adoption counts have not been measured
here.

The issue tracker is not a source of implicit approval for these owner
decisions. No external transfer or repository setting has been changed by
creating this plan.
