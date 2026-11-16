# KANBAN — curlee (Curlee language) — LOCAL BOARD IS CANONICAL

This file is the canonical local board for Curlee work in this repo. GitHub (w4ffl35/curlee) is a stale mirror: the repos have been local-only since 2026-10-26 (see AGENTS.md). Every open GitHub issue is imported below with number, title and URL for reference; nothing is closed on GitHub from this board. Compiler-qualification cards JOE-J26..J34 live canonically on the JoeOS board (/home/joe/Projects/joe/KANBAN.md) and are cross-referenced at the end, not duplicated.

Imported 2026-11-10 via `gh issue list -R w4ffl35/curlee --state open`: 42 open issues. Before this file there was no board file in this repo (count before: 0).

Tags: `[GitHub]` = imported GitHub issue. `[board-only]` = local card with no GitHub issue. `[GitHub+board]` = both (GitHub issue plus a local architecture card).

## Ready

- [ARCH-03 / GitHub #338] feat(verification): strict integer-overflow obligations for verified arithmetic `[GitHub+board]` milestone=M0 size=M deps: ARCH-02 | acceptance: strict-overflow obligations enforced for the server fragment; rejected-overflow fixtures fail `curlee check` | gate: verification_checker tests. https://github.com/w4ffl35/curlee/issues/338 | status=Done (2026-11-10: implementation already complete, 6 new fixtures, 264 fixtures 0 failed + ctest subset 3/3 PASS verified; GitHub #338 closed 2026-11-11) | FIN-01 (2026-11-16): Done — retained under Ready heading for history; treat as Done, not Ready

## Blocked

- [#333] CI red repo-wide: stale coverage baseline, audit hard-length line, runner pip (blocks #330 #331 #332) `[GitHub]` (blocks #330/#331/#332 per its title) https://github.com/w4ffl35/curlee/issues/333 | FIN-01 (2026-11-16): closed on GitHub 2026-11-11 (v1.6.1 release; board release line above) — annotated closed, not Blocked

## Backlog

- [#345] feat(lang): privilege separation and tenant isolation model for freestanding targets `[GitHub]` https://github.com/w4ffl35/curlee/issues/345
- [#344] docs(verification): assurance registry for everything outside the proof `[GitHub]` https://github.com/w4ffl35/curlee/issues/344
- [#343] feat(verification): validate the path from source proof to executable (VM/C correspondence) `[GitHub]` https://github.com/w4ffl35/curlee/issues/343
- [#342] docs(verification): guarantee taxonomy separating safety, correctness, privilege, isolation `[GitHub]` https://github.com/w4ffl35/curlee/issues/342
- [#341] feat(verification): narrow phys and extern trust with range modifies clauses `[GitHub]` https://github.com/w4ffl35/curlee/issues/341
- [#340] feat(verification): Ptr<T> provenance for pointer arithmetic on owned arrays `[GitHub]` https://github.com/w4ffl35/curlee/issues/340
- [#339] feat(verification): length-symbolic slices and single-owner heap with temporal safety `[GitHub]` https://github.com/w4ffl35/curlee/issues/339
- [#337] ci: preserve compatible build objects across guarded retries and invalidate stale coverage reports `[GitHub]` https://github.com/w4ffl35/curlee/issues/337
- [#335] fix(verification): account for enum match dispatch in static fuel bounds `[GitHub]` https://github.com/w4ffl35/curlee/issues/335
- [#334] Build compiler sources once per configuration to reduce workstation resource use `[GitHub]` https://github.com/w4ffl35/curlee/issues/334
- [#327] [quality-refactor] Clean up worst quality+coverage files `[GitHub]` https://github.com/w4ffl35/curlee/issues/327
- [#320] Compiler lineage and quality debt found while adopting it in curlee-retro `[GitHub]` https://github.com/w4ffl35/curlee/issues/320
- [#317] Contracts cannot state a function's effect on static arrays: no array reads in contracts, no frame clause, no static invariants `[GitHub]` https://github.com/w4ffl35/curlee/issues/317
- [#316] feat(lang): discretized, truth-table-verifiable SNN logic units as a JOE-native primitive `[GitHub]` https://github.com/w4ffl35/curlee/issues/316
- [#314] feat(freestanding): enable SSE on the x86_64 boot path so float kernels agree with the verified VM `[GitHub]` https://github.com/w4ffl35/curlee/issues/314
- [#312] feat(verification): treat immutable ingest-initialised statics as verifier-visible constants `[GitHub]` https://github.com/w4ffl35/curlee/issues/312
- [#310] feat(lang): add F32/F64 to fixed-size array element kinds (unblocks #306 phase I-B) `[GitHub]` https://github.com/w4ffl35/curlee/issues/310
- [#309] feat(verification): opt-in exact QF_FP lowering for Float contracts (CURLEE_VERIFY_FP) (issue #305 phase F4) `[GitHub]` https://github.com/w4ffl35/curlee/issues/309
- [#303] VM: inline addition of two function-call results fails type-check, despite curlee check passing `[GitHub]` https://github.com/w4ffl35/curlee/issues/303
- [#302] Release workflow's 100% coverage gate has never actually passed (chronic, not new) `[GitHub]` https://github.com/w4ffl35/curlee/issues/302 | FIN-01 (2026-11-16): closed on GitHub 2026-11-11 (v1.6.1 release; board release line below) — annotated closed, not Backlog
- [#294] docs: verify and clean up README (badges, stale capability claims, tone) `[GitHub]` https://github.com/w4ffl35/curlee/issues/294
- [#292] perf: investigate 32-bit-target cost of Int always lowering to int64_t (measure before optimizing) `[GitHub]` https://github.com/w4ffl35/curlee/issues/292
- [#291] perf: freestanding builds compile at implicit -O0 (curlee build --link never passes an optimization flag) `[GitHub]` https://github.com/w4ffl35/curlee/issues/291
- [#267] M3 follow-up: fuel-cost model future hardening (mutual-recursion diagnostics, bounded-loop exercise, drift oracle) `[GitHub]` https://github.com/w4ffl35/curlee/issues/267
- [#266] Zero-External-Test Epic: self-proving contracts roadmap (#260-#265) with prerequisite sequencing `[GitHub]` https://github.com/w4ffl35/curlee/issues/266
- [#265] M6: Cross-module contract composition (Post_A ⇒ Pre_B) with dependency-ordered verification `[GitHub]` https://github.com/w4ffl35/curlee/issues/265
- [#264] M5: Equivalence checking (relational verification) via ghost-code contracts and equiv declarations `[GitHub]` https://github.com/w4ffl35/curlee/issues/264
- [#263] M4: Typestates and affine/linear types for compile-time state tracking `[GitHub]` https://github.com/w4ffl35/curlee/issues/263
- [#251] Design the agent-bundle distribution workflow `[GitHub]` https://github.com/w4ffl35/curlee/issues/251
- [#250] Decide and document the platform support strategy `[GitHub]` https://github.com/w4ffl35/curlee/issues/250
- [#249] Track and reduce GCOVR_EXCL_LINE usage in the 100% coverage gate `[GitHub]` https://github.com/w4ffl35/curlee/issues/249
- [#248] Define post-publication success metrics and maintainership governance `[GitHub]` https://github.com/w4ffl35/curlee/issues/248
- [#247] Bump the vendored Z3 pin and reduce configure time `[GitHub]` https://github.com/w4ffl35/curlee/issues/247
- [#246] Extend fuzzing to the VM, bytecode decoder, and emitter `[GitHub]` https://github.com/w4ffl35/curlee/issues/246
- [#245] Harden assert() usage in production code paths `[GitHub]` https://github.com/w4ffl35/curlee/issues/245
- [#244] External validation: stress-test the verifier on third-party programs `[GitHub]` https://github.com/w4ffl35/curlee/issues/244
- [#243] Grow the supported fragment toward one concrete use case and publish the roadmap `[GitHub]` https://github.com/w4ffl35/curlee/issues/243
- [#242] Migrate the GitHub wiki into the repo as docs/ `[GitHub]` https://github.com/w4ffl35/curlee/issues/242
- [#241] Implement python_ffi.call or permanently descope Python interop `[GitHub]` https://github.com/w4ffl35/curlee/issues/241
- [#218] Post-feature-complete: raise coverage gate to 100% `[GitHub]` https://github.com/w4ffl35/curlee/issues/218 | FIN-01 (2026-11-16): closed on GitHub 2026-11-11 (v1.6.1 release; board release line below) — annotated closed, not Backlog

## New architecture issues (synthesis 2026-11-10, curlee scope)

- [ARCH-02] Freeze qualified compiler + source correspondence `[board-only]` project=curlee milestone=M0 size=M deps: ARCH-01 | maps-to: JOE-J01/J26/J34 | acceptance: server/toolchain.lock.json source_correspondence_verified=true with reproducible compiler hash; locked artifact rebuilds identically. | gate: curlee ctest (239) + server toolchain tests (35) | status=In Progress (2026-11-10: reproducibility fixed + committed db1c1ca, bit-identical Release/Debug; recapture of locked artifact pending owner toolchain decision; coverage gate is now the critical path per owner)
- [ARCH-04] Refresh compiler test / coverage inventory (JOE-J27) `[board-only]` project=curlee milestone=M0 size=S deps: ARCH-02 | maps-to: JOE-J27 | acceptance: Source-matched test/coverage inventory published; no stale baseline (supersedes GitHub curlee #333 baseline). | gate: coverage report rerun | status=Done (2026-11-11: COVERAGE GATE PASSES 100% line/branch/function, real gate exit 0, commit 92ec26d; closes #302 gap and #333 baseline refresh)
- [ARCH-03] Close #338 arithmetic / return-traversal regressions `[board-only]` project=curlee milestone=M0 size=M deps: ARCH-02 | maps-to: JOE-J28 / GitHub curlee #338 | acceptance: Strict integer-overflow obligations enforced for the server fragment; rejected-overflow fixtures fail check. | gate: verification_checker tests + rejected-overflow fixtures (same work as GitHub #338 above — one card, two references; do not double-count)

Milestone M0 Freeze exit: locked compiler reproducible with source_correspondence_verified=true, #338 closed for the server fragment, coverage inventory source-matched. See /home/joe/Projects/joe/docs/hetzner-replacement.md.

## Cross-reference: compiler qualification (canonical on the JoeOS board)

- [JOE-J26] Build and identify the isolated DEVELOPMENT compiler artifact `[board-only: JoeOS board]` phase=JOE-P5 status-was=release-blocking deps: JOE-J01 (source: plans/hetzner-replacement/execution-issues.json JOE-J26; acceptance there)
- [JOE-J27] Refresh source-matched compiler test and coverage inventory `[board-only: JoeOS board]` phase=JOE-P5 status-was=release-blocking deps: JOE-J26 (source: plans/hetzner-replacement/execution-issues.json JOE-J27; acceptance there)
- [JOE-J28] Close required #338 arithmetic and return-traversal regressions `[board-only: JoeOS board]` phase=JOE-P5 status-was=release-blocking deps: JOE-J27 (source: plans/hetzner-replacement/execution-issues.json JOE-J28; acceptance there)
- [JOE-J29] Close verifier and predicate-lowering coverage backlog `[board-only: JoeOS board]` phase=JOE-P5 status-was=release-blocking deps: JOE-J27, JOE-J28 (source: plans/hetzner-replacement/execution-issues.json JOE-J29; acceptance there)
- [JOE-J30] Close parser, AST and resolver coverage backlog `[board-only: JoeOS board]` phase=JOE-P5 status-was=release-blocking deps: JOE-J27, JOE-J28 (source: plans/hetzner-replacement/execution-issues.json JOE-J30; acceptance there)
- [JOE-J31] Close VM and type-check coverage backlog `[board-only: JoeOS board]` phase=JOE-P5 status-was=release-blocking deps: JOE-J27, JOE-J28 (source: plans/hetzner-replacement/execution-issues.json JOE-J31; acceptance there)
- [JOE-J32] Close emitter, CLI, codegen and language-surface coverage `[board-only: JoeOS board]` phase=JOE-P5 status-was=release-blocking deps: JOE-J27, JOE-J28 (source: plans/hetzner-replacement/execution-issues.json JOE-J32; acceptance there)
- [JOE-J33] Close remaining report rows and uncalled-function census `[board-only: JoeOS board]` phase=JOE-P5 status-was=release-blocking deps: JOE-J29, JOE-J30, JOE-J31, JOE-J32 (source: plans/hetzner-replacement/execution-issues.json JOE-J33; acceptance there)
- [JOE-J34] Pass final compiler release gate and bind deployable toolchain `[board-only: JoeOS board]` phase=JOE-P5 status-was=release-blocking deps: JOE-J33, JOE-J26 (source: plans/hetzner-replacement/execution-issues.json JOE-J34; acceptance there)


Release 2026-11-11: merged to master (1cdb241), pushed to local mirror and GitHub (owner override), tagged v1.6.1, GitHub release published. Coverage gate PASSES 100/100/100 of the counted set (see FIN-02 wording, 2026-11-16). GitHub closed with evidence: #302, #218, #333, #338. Remaining 38 open issues are unimplemented features/docs/perf - correctly left open.

## Finish architecture (audit 2026-11-16, FIN cards)

Source: Ember audit workflow 2026-11-16 over curlee HEAD 2a922ee and joe HEAD adb1ea9 (full split on the JoeOS board, /home/joe/Projects/joe/KANBAN.md FIN-01..FIN-11). Correction to the release line above: the gate enforces 100% of the counted set — throw/unreachable branches are excluded by default in scripts/coverage.sh, there are 13,748 GCOVR_EXCL markers across 48 files, and the 1cdb241 baseline refresh shrank the counted branch total (22913 -> 18307). The claim must be reworded wherever it is stated as unqualified 100%.

- [FIN-01] Truth/board reconciliation (curlee side) `[board-only]` size=S deps: none | acceptance: ARCH-03 moved out of Ready (Done), #333 out of Blocked, #302/#218 out of Backlog per the 2026-11-11 GitHub closures; ARCH-02 status updated for the joe 1060286 lock recapture | maps-to: ARCH-02/03, #302/#218/#333/#338 | status=In Progress (2026-11-16)
- [FIN-02] Counted-set claim + marker triage + lock recapture `[board-only]` size=M deps: none | acceptance: claim reworded to counted set; #249 triage list produced; marker attribution triage: ghost_unfold/emitter blocks are live code — un-exclude only via the heavy coverage gate proving the lines counted, otherwise keep exclusions documented as attribution exclusions; joe server/toolchain.lock.json recaptured from this HEAD with bit-identical rebuild, release_qualified only after the final gate + server toolchain tests on that artifact | gate: scripts/coverage.sh + toolchain tests (heavy, serialized) | maps-to: #249, ARCH-04, joe FIN-02/JOE-J34 | status=Ready
