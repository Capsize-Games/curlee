# Release coverage decision

Owner decision, 2026-10-22: keep 100% line, function and branch coverage
blocking for merge and release, and continue closing the gaps. Do not lower
these thresholds or refresh a baseline to accept additional uncovered code.

# Verification-language delivery controls

Owner resumption, 2026-11-01: architect the remaining JOEOS appliance work,
record phases and dependency-linked issues on the shared kanban board, and
work through ready issues with one supervised Luna worker. This resumes local
planning, implementation and required checks under the resource limits above.
No production cutover, commit, amend, push, merge or tag is authorized.
Preserve existing source history, WIP and evidence.

Owner priority revision, 2026-10-28:
The WXRQ critical path is the minimal correct known-source compiler plus a
bounded serving image, not completion of the entire verification roadmap.
See `/home/joe/Projects/joe/plans/hetzner-replacement/deployment-plan.md` and
`/home/joe/Projects/joe/plans/hetzner-replacement/release-gate.md`.

Retain required #338 arithmetic fixes and source/artifact qualification.
Readonly slices are optional for first-image delivery; heap/Box/temporal,
#340 provenance, #341 range framing and #345 confinement are deferred unless
a concrete required server behavior proves dependent on them. Preserve their
WIP and evidence. Compare and freeze a known-source development candidate
without discarding history or unfinished work. Deferring code does not exempt
any retained production code from the full 100% coverage gate above.

The earlier owner assignment to finish #338 through #345 on
`codex/local-only-policy` remains a separate backlog, using one supervised
Luna worker when that work is explicitly resumed. Do not commit,
amend, push, merge or tag without an explicit owner request. A local merge
also requires a named target branch and a green full gate; no target branch
has been supplied. Name paths explicitly when staging is authorized.

Verify the completed #338 implementation and the committed #342 taxonomy,
#343 trust-path documentation and #344 registry rather than recreating them.
For that deferred language backlog, the sequence is #339 slices/heap/temporal,
then #340 provenance, #341 physical framing and #345 privilege/isolation. It
must not automatically resume ahead of WXRQ delivery. The approved phase-one
slice design is `plans/slices-heap-design.md`; completing that phase alone
does not complete all of #339.

For each implementation change, preserve focused failing test collateral
before the fix. Prove every added or changed executable line, function and
branch covered from the gcovr HTML report. The existing repository-wide
coverage deficit (#302) does not excuse new uncovered code. Development
progress requires zero new uncovered coverage; the 100% full-repository
merge/release gate above remains unchanged. Green test counts alone are not
coverage evidence. Do not add exclusions or refresh a baseline to hide gaps.

If `curlee_vm_tests` exhibits its known environment-dependent stdin/stdout
handshake failure, confirm with an isolated rerun and the debug suite before
changing code. Preserve the #338 return-without-ensures traversal regression
and the fixes in `0349319` and `895ea05`.

# Source hosting (GitHub primary, local mirror as backup)

Owner decision, 2026-10-26: CURLEE and JOEOS use the owner's local mirrors.
Do not push their source, branches, tags, LFS objects, wikis or releases to
GitHub, including through backup automation. Do not create GitHub PRs or use
GitHub Actions for new work on these repositories. Keep the existing GitHub
copies private. Moving the mirror to the cloud is future work.

Owner reversal, 2026-11-18: the local-only decision above is reversed for
CURLEE. GitHub (`github` remote) is the primary source host again; push
branches and commits there. The local mirror below is kept as a backup
remote (`origin`) and may be pushed alongside. The JOEOS mirror entry and
backup policy remain local-only and unchanged until a separate owner
decision says otherwise.

- CURLEE push: `github` (`git@github.com:w4ffl35/curlee.git`) primary;
  `origin`
  (`file:///media/joe/starscream1/github-active/mirrors/w4ffl35/curlee.git`)
  backup mirror.
- JOEOS: unchanged; use the local mirror only.
- Local builds, reviews and release evidence must preserve the existing
  checks, including 100% line, function and branch coverage. Changing hosting
  does not qualify the paused compiler candidate or authorize a release.
- Preserve host history when reconciling divergent refs; never discard
  commits to make two hosts match.

The JOEOS server feasibility assessment lives in the JOE repository at
`plans/hetzner-replacement/architecture.md`. A booting prototype is not
evidence of HTTPS, SSH, film playback, target-driver compatibility or
production security.
