# Resource limits for agent work

Owner correction, 2026-10-22: concurrent workers exhausted this workstation's
resources and locked up the desktop. Preserve these limits across handoffs.

- Run at most one Luna worker at a time. Do not start additional workers to
  increase throughput.
- Serialize builds, coverage, fuzzing and tests. Use one compiler job and one
  test job, low CPU and I/O priority, and a memory budget.
- Run heavy commands through `python3 scripts/run_limited.py <command> ...`.
  Exit status 75 means the resource reserve or exclusive job slot is
  unavailable; continue lightweight work instead of bypassing the guard.
- Normal guarded processes have a 2 GiB `RLIMIT_AS` address-space cap. ASan
  maps 16+ TiB of virtual shadow address space on 64-bit systems without
  reserving that amount of physical RAM, so only the bounded fuzz execution
  step may use `python3 scripts/run_limited.py --asan-fuzzer ...`; this mode
  raises the virtual address-space cap to 64 TiB while retaining the same
  exclusive slot, one-CPU affinity, low priorities, host-memory reserve, and
  2 GiB aggregate RSS monitor. Every libFuzzer run in this mode must set
  `-rss_limit_mb=512 -malloc_limit_mb=128`. Never use this mode for configure,
  build, test, coverage, or other commands.
- Use the lowest best-effort I/O priority (class 2, priority 7). Idle-only
  scheduling starved a linker behind ongoing disk traffic for 16 minutes.
- Keep at least 5 GiB of system memory available. Do not start heavy work
  below 6 GiB available; stop this task's job if the reserve is reached.
- Limit a build or test process tree to 2 GiB and avoid task-induced swapping.
  If resource controls are unavailable, use a monitored process group and
  per-process address-space limits; do not run an unrestricted build.
- The guard also records `SwapFree` at job start and stops its process group
  with exit status 75 if system swap use grows by more than 64 MiB, regardless
  of which workload caused the change.
- Redirect compiler output to a log and inspect bounded excerpts. Do not
  stream thousands of warnings into the chat.
- Disable core dumps for task processes. Refuse new jobs below 512 MiB free
  on the system disk and stop them below 256 MiB; keep compiler temporary
  files on the external build volume too. Do not alter shared app databases
  or remove unrelated files to make room.
- Reuse completed checks and build objects. Keep generated builds on the
  task's external build volume while the root filesystem has little space.
- Review changes adversarially before committing. Passing review does not
  replace the repository's test and release gates.

November 1 JOEOS resumption margin: background workloads already use
substantial swap. Admit this workstream's C++ builds and compiler coverage only
with at least 8 GiB available RAM and memory PSI avg10 at or below 1, then
retain the guard and all limits above. Preserve partial objects and continue
lightweight independent work when held; no speculative retries or stopping
unrelated workloads to create headroom.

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
