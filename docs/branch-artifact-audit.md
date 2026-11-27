# Branch-artifact exclusion audit

Base: `c03437a969ec88a100fbb024c864315e32410fb3` (clean worktree; parent tree has
uncommitted launch work in `src/parser/parser.cpp`, `src/cli/cli_impl.ipp`, etc.
and a full `build/coverage/` — line numbers there do not match this base, so
proof below is from a scoped coverage build in this worktree, not the parent's).

## 1. Census (tracked `src/` + `include/` only)

Raw `grep "branch artifact"`: **429 occurrences on 429 unique lines**
(a line carries the phrase once; this differs from the exclusion census,
where a line can carry both a `BR_LINE` and a `LINE` marker).

| Phrasing | Kind | Count | Files |
|---|---|---:|---|
| `r7 inlined template/variant branch artifact; no distinct source arm` | `GCOVR_EXCL_BR_LINE` | 300 | `src/parser/parser.cpp` (300) |
| `r11 branch artifact: std::string/fs unwind or i386-only libgcc32 path arm; …` | `GCOVR_EXCL_BR_LINE` | 14 | `src/cli/cli_impl.ipp` (14) |
| `r11 branch artifact: unwind/short-circuit arm [shadowed by caller/parser invariant; …]` (standalone comment above a `GCOVR_EXCL_BR_LINE: r11` marker) | comment + `BR_LINE` | 115 | `emitter_stmt.cpp` 30, `emitter_expr.cpp` 24, `emitter_call.cpp` 21, `emitter_array.cpp` 19, `emitter_operators.cpp` 10, `emitter_function.cpp` 9, `emitter.cpp` 2 |

All exclusion markers (context): 5,902 instances on 5,867 unique lines —
`BR_LINE` 3,423, `LINE` 1,079, `EXCL_START/STOP` 647+647, `BR_START/BR_STOP` 53+53.
Top files overall: `checker.cpp` 2,542, `type_check.cpp` 908, `parser.cpp` 636,
`vm.cpp` 309, `cost_model.cpp` 248, `cli_impl.ipp` 162. The phrase subset is
concentrated: only `parser.cpp`, `cli_impl.ipp`, and the emitter TUs.

## 2. Legitimacy verdicts

Method: classified every one of the 429 lines by source tokens (real
`if`/ternary/`&&`/`||`/`switch` on the line or, for the standalone comments,
on the associated marked line), read the surrounding context, and ran a
strip-and-rerun experiment: with the 300 parser markers temporarily removed,
scoped gcovr (coverage preset; `curlee_parser_tests`,
`curlee_coverage_r7_branch_{0..3}_tests`,
`curlee_coverage_r11_compiler_codegen_tests`, `curlee_coverage_c_cli_tests`,
`curlee_cli_bad_args_tests`; `--exclude-throw-branches
--exclude-unreachable-branches --merge-mode-functions merge-use-line-min`)
shows what each marker actually suppresses. Adding test runs only ever adds
taken branches, so "all taken / no branches" in this slice stays true in the
full union.

### (a) Legitimate artifact, but inert — 267 parser lines

E.g. `parser.cpp:900` (`return TypeName{`), `:1006` (function signature),
`:1019` (`std::vector<…> path;`), `:1169` (`err.has_value())` continuation).
Scoped gcovr reports **no counted branches at all** on these lines once the
marker is removed (the branch, if any, is attributed to the `if` line, or is a
throw/unreachable arc already excluded by the gate flags). The marker
suppressed nothing.

### (a) Legitimate, branches already fully taken — 24 parser lines

E.g. `parser.cpp:1735` (`return *colon_err;`), `:3874`
(`std::get<Block>(…)`), `:4211`, `:5269`. Every gcov branch on the line is
taken ≥1 in the slice; the marker was stale.

### (a) Legitimate, keep — 9 parser lines

`parser.cpp:1010, 1158, 1236, 1248, 3048` (`return *err;`), `:1599`,
`:1659`, `:3950`, `:5330`. Removal exposes a never-taken fallthrough arc
(variant/optional EH edge, `throw=false`) in the slice. Kept; rationale
rewritten to name that concrete arc instead of the generic r7 text.

### (b) Finding: rationale does not match the line — cli_impl.ipp (7 lines)

`cli_impl.ipp:425` is `if (f.name == "main")` — not i386, not fs. The other
six are real arch branches: ternaries at `:2752/:2845/:2846`, the
`is_i386 && find("int64_t") != npos` short-circuit at `:2786`, and
`if (!needs_libgcc32)` / `if (needs_libgcc32)` at `:2787/:2891`. These are
real source branches whose i386 arm is genuinely unreachable **in this
environment** (`gcc -m32` link fails: no multilib/`-lgcc`; matches the
sibling `GCOVR_EXCL_LINE: r11 i386 libgcc32-only … i386 smoke fails in
this env` notes). Not testable here, so kept — but the rationale now says
"real is_i386 ternary/if; i386 arm unreachable in this env (no
multilib/libgcc32)" instead of claiming a stdlib/fs artifact. The remaining
7 cli markers (`:2856`, `:2899–2904`, `:2935`) were inert double-markers
(branch attributed to the next line, or the line already
`GCOVR_EXCL_LINE`-excluded): removed, `EXCL_LINE` kept.

### (b) Finding: rationale does not match the line — emitter (20 lines)

The standalone comment claims the marked arm is "shadowed by caller/parser
invariant", but 20 associated marked lines are themselves real branches,
e.g. `emitter_call.cpp:148` (`if (callee == "__fs_read_text")`, a chain
whose fallthrough and match arms are both reachable), `emitter_operators.cpp:21`
(`switch (expr.op)`), `emitter_stmt.cpp:475`
(`if (arm.pattern.payload_name.has_value())`), `emitter_array.cpp:256`,
`emitter_expr.cpp:62/153/165/226/235/463`, `emitter_function.cpp:180`.
What gcov actually adds on those lines is inlined `string_view` equality
(size/memcmp), optional, and EH-unwind arcs; `GCOVR_EXCL_BR_LINE` is
per-line, not per-branch, so it cannot exclude only those arcs. Kept, with
comment + marker rewritten to state exactly that. The other 95 comment
sites sit on plain statements (`return`, emit calls) and are consistent
with inlined/EH arcs; kept unchanged.

## 3. Changes made

| Action | Count | Where |
|---|---:|---|
| Marker removed (inert, no counted branches) | 267 | `src/parser/parser.cpp` |
| Marker removed (stale, all branches taken) | 24 | `src/parser/parser.cpp` |
| Marker removed (inert double-marker; `EXCL_LINE` kept) | 7 | `src/cli/cli_impl.ipp:2856,2899,2901–2904,2935` |
| Marker kept, rationale normalized to concrete arc | 9 | `src/parser/parser.cpp` (kept lines above) |
| Marker kept, rationale corrected (real i386/string branches) | 7 | `src/cli/cli_impl.ipp:425,2752,2786,2787,2845,2846,2891` |
| Comment + marker normalized (real branch, inlined arcs) | 20 | emitter TUs listed in §2 |
| Tests added | 0 | No (b) case was testable-but-untested: cli i386 arms need multilib; emitter/parser source arms are already driven — the excluded arcs are the inlined ones. Adding a test would not move those arcs. |

No new `GCOVR_EXCL` markers added; no goldens regenerated.

## 4. Verification

- Rebuilt slice (`CMAKE_BUILD_PARALLEL_LEVEL=1`, coverage preset) and reran
  all 8 targets above: all exit 0.
- Scoped gcovr before vs after (same flags/drivers): `parser.cpp` counted
  branches 2132 → 2156 (+24, exactly the stale removals, now counted and
  taken), missing-branch lines **126 → 126, zero new missing**;
  `cli_impl.ipp` 2009 → 2009 branches, missing unchanged; every emitter TU
  identical branch and missing counts. The 267+7 inert removals added no
  counted branches, as predicted.
- `python3 scripts/coverage_exclusions.py`: total **5,902 → 5,604 (−298)**.
  It still exits 1 on 21 pre-existing bare-marker errors in
  `src/codegen/codegen.cpp`/`codegen_helpers.h` — identical on the untouched
  base, unrelated to this audit.
- `scripts/quality/coverage_baseline.json` `exclusion_total` is **5912**
  (note: it already disagreed with the script's 5,902 on base). This change
  takes the script count to **5,604 (−308 vs the 5912 baseline)** and only
  shrinks it. The baseline file was **not** rewritten: refreshing it
  requires a full `coverage_gate.py --update-baseline` run, which must not
  be done from a scoped build.

## 5. Unresolved / human decisions

1. Refresh `exclusion_total` (5912 → expected 5604) via a full coverage
   gate run on a machine that can run the whole suite.
2. The 9 kept parser lines and 20 emitter real-branch lines can only be
   fully un-excluded if gcovr gains per-branch exclusion or the inlined
   arcs are moved off the branch line (e.g. hoisting string compares into
   a helper). Product decision; the current per-line exclusion is honest
   but coarse.
3. cli i386 arms (`needs_libgcc32`, crt0/flags ternaries) need a multilib
   (`gcc -m32`) environment to test; in such an env several cli markers
   could likely be removed. The pre-existing validator failure in
   `codegen.cpp` bare markers is out of scope here.
