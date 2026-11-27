# Code-quality remediation plan

Status: architect plan only — no source was changed to produce it.
Base observed in this worktree: `540c9c2` (v1.7.4 launch) on top of
`269b264`. The assignment described the base as `269b264` without the
launch tree; the checkout actually contains the launch commit, so all
measurements below are of the tree as found. SPDX headers, `LICENSE`,
existing docs and workflows are untouched by this plan and must be
re-swept only at integration, per the assignment.

Sources of truth used, in order:

1. `quality.toml` + `scripts/quality_audit.py` (C++ audit) —
   `python3 scripts/quality_audit.py --format json --out /tmp/quality-report.json`
2. `scripts/curlee_quality/` + ledgers in `scripts/quality/`
   (`.curlee`-source contracts / magic numbers / sizes)
3. `.clang-tidy` + `scripts/tidy.sh` (histogram in §4)
4. `docs/C++23-Code-Quality-Standards.md`, `docs/cpp-maintainability.md`
5. KANBAN #327 heritage via `docs/good-first-issues.md` and the
   `src/verification/checker_pred_text.h` extraction precedent

Hard rules carried into every cluster (§7): behavior-preserving
refactors only (a violation that is a bug gets a failing test first),
zero new uncovered executable lines, full `ctest` before reporting,
goldens are the oracle and are never regenerated to make a refactor
pass, `clang-format` on touched files, `-Wall -Wextra` clean, no
commit/push/tag/history rewrite from worker branches.

---

## 1. Measured baseline (2026-11-27, this worktree)

### 1.1 C++ audit totals

Thresholds actually enforced by `scripts/quality_audit.py`
(`DEFAULT_THRESHOLDS`, also echoed in the JSON report):

| Gate | Audit value | Standards doc says | Note |
|---|---|---|---|
| Soft line length | 79 | 100 soft | Doc is stale; audit + `.clang-format` (79) win |
| Hard line length | 120 (error) | 120 hard | Agrees |
| Max file LOC | 500 | 600 | Doc is stale; `cpp-maintainability.md` agrees with 500 |
| Max function LOC | 60 | 80 | Doc is stale; maintainability doc agrees with 60 |
| Max class LOC | 400 | — | Audit only |
| Max complexity | 15 | 15 | Agrees |
| Duplicate window | 6 lines / >40 cross-file (warning) | 40/file-pair | Agrees in substance |

Finding F0 (doc drift, fix in docs only, no code): `docs/C++23-Code-Quality-Standards.md`
§Quantitative thresholds (100/600/80) contradicts the auditor and
`.clang-format`. Workers must code to the audit numbers (79/500/60/15).
Updating that page is a docs-only change owned by the integrator, not
by any code cluster, so it cannot mask a code regression.

Run result (`/tmp/quality-report.json`, 1.4 MB):

- Files scanned: **443**; with violations: **278 (63%)**
- Total violations: **665**

| Rule | Count | Severity | Share |
|---|---|---|---|
| `function.loc` (>60) | 207 | warning | 31% |
| `line.length.soft` (>79) | 179 | warning | 27% |
| `function.complexity` (>15) | 106 | warning | 16% |
| `dry.cross_file_duplicate_windows` (>40) | 88 | warning | 13% |
| `file.loc` (>500) | 43 | warning | 6% |
| `line.length.hard` (>120) | 36 | **error** | 5% |
| `class.loc` (>400) | 6 | warning | 1% |

By area: `src/` 70 files / 193 violations, `include/` 44 / 43,
`tests/` 325 / 425. Production code is 12 of the 43 `file.loc`
breaches but carries almost all `class.loc` and hard-length errors;
tests dominate raw counts only because there are 325 test files,
most of them small generated-style cases (see §1.4 caveat).

Existing coverage baseline (`scripts/quality/coverage_baseline.json`):
20,904/20,904 lines, 2,145/2,145 functions, 18,307/18,307 branches —
100% of the counted set. The merge bar is therefore not "keep the
percentage" but "zero new uncovered lines/functions/branches"
(`scripts/coverage_gate.py` ratchet). `build/coverage/quality-audit-report.json`
was **absent** in this worktree (no `build/` existed before this
investigation configured `build/linux-debug`); do not cite it.

### 1.2 Worst production files (audit LOC; `wc -l` in parentheses)

| Rank | File | Audit LOC (`wc -l`) | Hard>120 | Func viol. | Class LOC |
|---|---|---|---|---|---|
| 1 | `src/verification/checker.cpp` | 8646 (12415) | 993 | 17 | 8397 @L292 |
| 2 | `src/types/type_check.cpp` | 4419 (5763) | 213 | 26 | 4330 @L89 |
| 3 | `src/parser/parser.cpp` | 4411 (5456) | 426 | 28 | 4169 @L239 |
| 4 | `src/cli/cli_impl.ipp` | 3525 (4152) | 25 | 10 | — |
| 5 | `src/codegen/codegen.cpp` | 2858 (3749) | 17 | 18 | 2366 @L548 (`CEmitter`) |
| 6 | `src/vm/vm.cpp` | 1963 (2073) | 82 | 2 | — |
| 7 | `src/verification/predicate_lowering.cpp` | 1421 (1743) | 109 | 4 | — |
| 8 | `src/lsp/lsp.cpp` | 1026 (1087) | 0 | 1 | — |
| 9 | `src/resolver/resolver.cpp` | 1011 (1299) | 1 | 1 | 849 @L99 |
| 10 | `include/curlee/parser/ast.h` | 805 (1052) | 10 | 0 | — (many small structs) |
| 11 | `src/verification/cost_model.cpp` | 608 (973) | 24 | 0 | — |
| 12 | `src/parser/parser_dumper_stmt.cpp` | 523 (582) | 0 | 1 | — |
| 13 | `src/interop/python_runner_main_impl.ipp` | 507 (543) | 0 | 2 | dup-pair with `lsp_json.cpp` |

The `wc -l` vs audit-LOC gap is blank/comment/`GCOVR_EXCL` lines;
both are given so a worker can reproduce either number.

### 1.3 Worst functions (audit heuristic; names resolved by reading the line)

| LOC / Cx | File:line | Function (read from source) | Shape |
|---|---|---|---|
| 1704 / 372 | `src/vm/vm.cpp:279` | VM `run` dispatch loop (`while(ip…)` + `switch(OpCode)`) | One switch, ~60 opcodes |
| 1058 / 175 | `src/cli/cli_impl.ipp:2950` | `curlee::cli::run(argc,argv)` | One arg-dispatch function |
| 781 / 180 | `src/verification/checker.cpp:3809` | `Checker::lower_expr` (`std::visit` lambda) | One visitor, all `Expr` kinds |
| 603 / 159 | `src/types/type_check.cpp:4409` | `check_expr_node(CallExpr)` | Call/borrow/builtin checking |
| 420 / 116 | `src/verification/predicate_lowering.cpp:694` | `lower_node(Pred)` (`std::visit`) | One visitor, all `Pred` kinds |
| 396 / 70 | `src/parser/parser.cpp:3843` | `Parser::parse_stmt` | Statement dispatch |
| 255 / 55 | `src/codegen/codegen.cpp:3038` | `CEmitter::emit_expr_node(CallExpr)` | Builtin/variant/phys call lowering |
| 265 / 51 | `src/verification/checker.cpp:6365` | (checker stmt/expr family) | — |
| 227 / 40 | `src/types/type_check.cpp:1490` | (type-check family) | — |
| 215 / 45 | `src/verification/checker.cpp:8033` | (checker family) | — |
| 214 / 44 | `src/verification/checker.cpp:6923` | (checker family) | — |
| 213 / 39 | `src/parser/parser.cpp:259` | (parser family) | — |

Next tier in `codegen.cpp` alone (all `CEmitter` members):
L2090 148/30, L1690 122/24, L223 107/40 (`expr_uses_port_io`),
L1826 97/22, L1491 96/21, L588 90/21 (`CEmitter::run`),
L139 78/25 (`stmt_uses_port_io`), L416 78/18.

### 1.4 Auditor caveats (read before quoting any number)

- `quality_audit.py` finds functions with a regex
  (`FUNCTION_HEADER_RE`) and brace counting over a comment/literal
  mask. It does **not** record function names (JSON has only
  line spans) and it merges a test file's `main` + all cases into
  apparent 1000–3000-line "functions" (e.g. `tests/vm_tests.cpp:223`
  3369/526). Test-file `function.loc` numbers are therefore
  **not** directly actionable; use `scripts/quality/function_sizes.py`
  (tree-sitter) for a true per-function list before touching tests.
- `class.loc` on `checker.cpp`/`type_check.cpp`/`parser.cpp`/
  `codegen.cpp` measures the single implementation class that spans
  the TU (8397/4330/4169/2366). Splitting functions without splitting
  the class leaves `class.loc` red; the fix is TU decomposition (§3),
  not line-shuffling inside one class.
- Complexity is approximate (keyword + `&&`/`||`/`?` counting). A
  `std::visit` visitor scores as one huge function even when each
  alternative is trivial. Splitting by alternative (the
  `PredFormatter` pattern already in `checker_pred_text.h`) is the
  intended fix and genuinely lowers the metric.
- Duplicate windows (6 normalized lines) fire heavily on test
  harness boilerplate (`fail()`/`CapturedRun`/`run_cli` prologues in
  ~86 test files) and on one true production pair:
  `src/interop/python_runner_main_impl.ipp` (58) ↔
  `src/lsp/lsp_json.cpp` (43) — two hand-rolled JSON parsers.

### 1.5 `.curlee`-source ledgers (`scripts/curlee_quality`, separate gate)

These scan Curlee programs (`stdlib/`, `examples/`, `tests/**/*.curlee`),
not C++, and must not be conflated with §1.1:

- Contracts: 240 functions, 89 with contracts (37%), **151 in
  `scripts/quality/contracts_debt.txt`**. Worst: `tests/audit/joeos_05_bitwise_pack_pci.curlee` (9).
- Magic numbers: `scripts/quality/magic_numbers_debt.txt` (83 rows);
  worst `joeos_05…` (56 literals), `joeos_13_addr_of_virtio_desc` (26),
  `joeos_03…` (24). Allowed literals default to {0,1,2}.
- Sizes: `scripts/quality/size_debt.txt` is only 22 rows, all
  `.curlee` function/long-line debt — the C++ size debt lives in the
  audit JSON, not in this ledger. Do not "fix" C++ sizes by editing
  this file.
- Reproduce: `PYTHONPATH=scripts python3 -m curlee_quality.check all --report`
  (exit 0 at baseline; `--write-debt` rewrites a ledger and is a
  behavior decision, never a cleanup shortcut).

### 1.6 #327 heritage

#327 ("Clean up worst quality+coverage files") already established
the working pattern, and this plan reuses it verbatim:

- `checker_pred_text.h` (commit `a5b2c37`): extracted the predicate
  string family from `checker.cpp` into `checker_detail`, one
  overload per variant alternative, with the header comment recording
  namespace, duplication and size-gate rationale.
- Sibling extractions already present: `checker_literals.h`,
  `checker_numeric.h`, `checker_call_helpers.h` (checker);
  `codegen_helpers.h`, `codegen_control_flow.h` (codegen);
  `type_check_helpers.h`, `type_check_capability_helpers.h` (types);
  `cost_model_helpers.h`, `predicate_lowering_float.h` (verification);
  `emitter_*.cpp` split by family (compiler emitter — the model for
  TU splitting); `parser_dumper_expr/stmt.cpp` (parser).
- `docs/good-first-issues.md` §3 applies the same pattern to
  `src/vm/chunk_codec.cpp` (494 lines) as the smallest open slice.

Rule inherited from that work: extracted helpers go in an internal
`*_detail` namespace in a header beside the `.cpp`, keep internal
linkage conventions, carry a header comment stating what family was
moved and why, and get their own internal-test coverage. Never move
code into a public `include/curlee/**` header to satisfy the audit.

---

## 2. Ranked violation clusters

Ranking = (production risk × size) first, test-only noise last.
"Risk" means: does a careless refactor change emitted C, diagnostics,
verifier verdicts, or VM behavior?

| # | Cluster | Files (exclusive) | Headline numbers | Risk |
|---|---|---|---|---|
| C1 | Codegen (own cluster, per assignment) | `src/codegen/codegen.cpp`, `codegen_helpers.h`, `codegen_control_flow.h`, `include/curlee/codegen/codegen.h` | 2858 LOC, `CEmitter` 2366, CallExpr 255/55, 9 funcs >60 | **Highest** — emitted C is byte-compared by goldens |
| C2 | Verifier checker | `src/verification/checker.cpp`, `checker_*.h`, `include/curlee/verification/checker.h` | 8646 LOC, 993 hard lines, `lower_expr` 781/180 | Highest — verdicts + diagnostic text are golden |
| C3 | Type checker | `src/types/type_check.cpp`, `type_check_*.h`, `include/curlee/types/type_check.h`, `type.h` | 4419 LOC, CallExpr 603/159, 15 funcs >60 | High — diagnostics golden |
| C4 | Parser + AST | `src/parser/parser.cpp`, `parser_dumper*`, `parser_helpers.h`, `include/curlee/parser/*.h` | 4411 LOC, `parse_stmt` 396/70, 426 hard lines | High — parse errors golden |
| C5 | VM dispatch | `src/vm/vm.cpp`, `vm_helpers.h`, `vm_process_runner.ipp`, `include/curlee/vm/*.h` | `run` 1704/372 single function | High — execution semantics; split by opcode family only |
| C6 | CLI dispatch | `src/cli/cli_impl.ipp` (+ its TU) | `run` 1058/175, file 3525 LOC | Medium — help/error text golden via CLI tests |
| C7 | Predicate lowering + remaining prod | `src/verification/predicate_lowering.cpp/.h`, `cost_model.cpp`, `src/lsp/*`, `src/resolver/*`, `src/interop/*`, `src/vm/chunk_codec.cpp`, misc `src/**` under 600 LOC | `lower_node` 420/116; JSON dup pair 58/43 | Medium |
| C8 | Test-code quality | `tests/**` C++ (325 files) | 141 `function.loc` (mostly auditor artifact), 86 dup files | Low behavior risk, high churn risk |
| C9 | `.curlee` ledgers | `stdlib/**`, `examples/**`, `tests/**/*.curlee` + `scripts/quality/*.txt` | 151 contract-debt, 83 magic rows | Language-source change; verifier must still accept/reject identically |

No two clusters share a file. Shared public headers belong to the
cluster that owns their implementation; a cluster that needs another
cluster's header changed stops and hands that file to its owner
(§6) instead of editing across the boundary.

---

## 3. Fix strategy per cluster

General moves, in preference order (all behavior-preserving):

1. **Extract by family** into an internal header/TU following
   `checker_pred_text.h` (one responsibility, `*_detail` namespace,
   header comment with rationale). This is the only move that fixes
   `file.loc`, `class.loc` and `function.loc` simultaneously.
2. **Split a visitor by alternative**: replace one `std::visit`
   mega-lambda with a formatter/handler struct of small overloads.
3. **Extract opcode/statement cases** into named per-family functions
   (VM, parser) taking the exact state the case already uses — no new
   state, no reordering of checks, no diagnostic-text edits.
4. **Named constants** for repeated literals (C++ `constexpr` beside
   the family; `.curlee` named constants for magic debt) — only where
   the literal is a domain bound, never for 0/1/2 or string text.
5. **Rewrap lines** with `clang-format` (79 cols). Hard-length (>120)
   lines are the only line-length item worth standalone commits;
   soft-length warnings fall out of extraction + formatting and must
   not be chased by compressing readable code
   (`cpp-maintainability.md`: "not a request to compress").
6. Never: rename for tidy alone, reorder map/switch iteration,
   change diagnostic strings, change emission order, or regenerate
   a golden (Hard Rule 4).

### C1 — Codegen (`src/codegen/codegen.cpp`, own cluster)

- Split `CEmitter` (2366 class LOC) by emission family into new
  internal headers beside the `.cpp`, mirroring `emitter_*.cpp`:
  (a) type/decl emission (L1280–1490 region), (b) expression emission
  split by `emit_expr_node` overload family — calls/phys/index first
  (the 255-line `CallExpr` overload at L3038 decomposes into
  builtin-reject, `variant_is`/`variant_unwrap`, ordinary-call and
  phys-arg helpers, preserving check order exactly), (c) statement/
  control-flow emission (reuse `codegen_control_flow.h`).
- Free-function family at the top (`stmt_uses_port_io` 78/25,
  `expr_uses_port_io` 107/40): split by `Stmt`/`Expr` alternative into
  overloads; keep the mutual recursion and short-circuit order.
- 17 hard lines: rewrap only; if a hard line is an emitted-C string
  literal, prove the emitted bytes are unchanged via the codegen
  goldens before accepting the rewrap (a source rewrap must not split
  a C string that goldens compare byte-for-byte — concatenate, don't
  reflow inside the literal).
- Done when: no `codegen.cpp` function >60/15, file trending to
  ≤500 per resulting TU/header, goldens byte-identical (§7).

### C2 — Verifier checker (`src/verification/checker.cpp`)

- Continue the #327 extraction line: next families after
  pred-text/literals/numeric/call-helpers are (a) `lower_expr`
  alternatives (781/180 — split by `Expr` kind into handler
  overloads, keeping `ExprValue` kind/flag semantics and every
  `error_at` string verbatim), (b) the L6365/L6923/L8033/L10801/L11594
  functions in line order, one family per change.
- 993 hard lines is the largest single error count in the repo:
  most carry trailing `// GCOVR_EXCL…` markers. Rewrap the code, keep
  each marker on the line/branch it documents; a marker moved to a
  different line is a coverage change and needs the §7 coverage proof.
  Never delete a marker to shorten a line.
- This file is `#include`d by internal test TUs (see the `GCOVR_EXCL`
  "merge-use-line-min" comments): extraction must keep the include
  structure working for `verification_checker_internal_tests` or that
  test target breaks. Prefer headers the `.cpp` includes (the
  existing pattern) over new `.cpp` TUs for checker extractions.

### C3 — Type checker (`src/types/type_check.cpp`)

- `check_expr_node(CallExpr)` (603/159) first: extract in existing
  check order — scoped/enum-variant, builtin, borrow/`&mut`
  double-pass, ordinary call — into helpers in
  `type_check_helpers.h` / `type_check_capability_helpers.h` style.
  Diagnostic strings and `std::nullopt` return points are the
  contract; goldens pin them.
- Then the L476/L802/L1254/L1490/L3168/L3881 family in size order.
- 213 hard lines: rewrap with format; no string-literal reflows.

### C4 — Parser + AST (`src/parser/parser.cpp`, `include/curlee/parser/ast.h`)

- `parse_stmt` (396/70) and the L259/L4711/L5189 functions: extract
  per-statement-kind parsers. Preserve token-consumption order and
  error-recovery (`start_pos` semantics) exactly — parser goldens
  and `parser_internal_tests` pin recovery behavior.
- `ast.h` (805 LOC) breaches `file.loc` by accumulation of small
  structs, not by one class: split by node family (`ast_expr.h` /
  `ast_stmt.h` style) only if the include graph stays acyclic;
  otherwise record it as a justified exception (header of pure data
  types at 805 with zero function violations) rather than churn
  every includer. Decision + rationale goes in the cluster PR.
- `parser_dumper_stmt.cpp` (523): one function over; extract by
  statement kind into the existing dumper split.

### C5 — VM (`src/vm/vm.cpp`)

- The 1704/372 `run` loop is a single `switch(OpCode)`. Extract by
  opcode family (constants/locals, arithmetic, control flow, calls,
  I/O/phys) into functions taking `(chunk, ip, stack, locals, fuel,
  span)`-equivalent state. Non-negotiables: fuel decrements once per
  instruction in the same place, `span` lookup unchanged,
  `err_result` strings unchanged, push/pop order unchanged.
  Case bodies contain `GCOVR_EXCL_BR_LINE` markers — move them with
  their statement (see C2).
- Do not convert the switch to a dispatch table or handler map:
  that changes inlining/branch coverage shape and risks the
  "switch dispatch artifact" exclusions. Function extraction only.
- `chunk_codec.cpp` (#327 good-first-issue §3) rides in C7, not C5,
  to keep C5 to the single dispatch function.

### C6 — CLI (`src/cli/cli_impl.ipp`)

- `run(argc,argv)` (1058/175): extract per-subcommand dispatch
  (`check`/`run`/`lex`/`bundle`/…) into named functions, preserving
  usage/help text byte-for-byte (`curlee --help`, `curlee_no_args`
  and bad-args tests pin it) and exit codes.
- Follow `cpp-maintainability.md` migration step 3 ("Split CLI
  commands into separate translation units") only as far as the
  `.ipp` include structure allows without touching other clusters'
  files; header extraction in the #327 style is acceptable.

### C7 — Predicate lowering + remaining production

- `predicate_lowering.cpp`: `lower_node` (420/116) splits by `Pred`
  alternative exactly as `PredFormatter` did for pred-text; keep
  `guarded_by` short-circuit semantics for `&&`/`||`.
- JSON duplication (`python_runner_main_impl.ipp` ↔ `lsp_json.cpp`):
  the two parsers serve different hosts (Python-runner protocol vs
  LSP). Unify into one internal JSON TU **only** if both test suites
  (`python_runner_*`, `lsp_*`) pass unchanged; otherwise leave the
  duplication and record it as a justified exception — the
  `checker_pred_text.h` header already documents the precedent of
  intentionally *not* unifying LSP/verifier predicate text.
- `cost_model.cpp` (608), `lsp.cpp` (1026), `resolver.cpp` (1011,
  class 849): single-function/single-class extractions in size
  order; each is one small change, not a campaign.
- `chunk_codec.cpp`: per good-first-issues §3, one helper family,
  fuzz-regression fixtures as oracle.

### C8 — Test code (`tests/**`)

- First re-measure with `scripts/quality/function_sizes.py`
  (tree-sitter) and discard the auditor's merged-`main` artifacts.
  What remains is mostly (a) harness duplication and (b) genuinely
  long case lists.
- Harness duplication (86 files): extract the shared
  `fail`/`CapturedRun`/`run_cli` prologue into one test-support
  header and include it. This is the highest-leverage test change
  and the riskiest for churn: do it per test-family (cli_check_*,
  cli_bundle_*, coverage_*), one family per change, and prove each
  family's binary still passes. Do not bulk-rewrite 86 files at once.
- Long test files (e.g. `vm_tests.cpp` 3557): split by case family
  into sibling files already following the `*_cases_N.cpp` /
  `*_covN_tests.cpp` convention. Splitting a test file must not
  drop a case: diff the `--gtest`-style case list / assertion count
  before and after (these are plain `main` test binaries — compare
  exit behavior plus a case-name inventory).
- Test files get no coverage requirement of their own, but a split
  that loses a case shows up as a production-coverage drop in §7.

### C9 — `.curlee` ledgers (stdlib/examples/tests sources)

- Contracts debt (151): add real `requires`/`ensures` only where the
  contract is provable by the verifier today; a vacuous contract
  (`requires true`) is flagged by `curlee_quality.contracts.vacuity`
  and does not clear debt. Work file-by-file in audit order
  (`joeos_05` first). Any `.curlee` change must keep its test's
  accept/reject verdict identical unless the contract itself is the
  bug (then failing-test-first, Hard Rule 1).
- Magic numbers (83 rows): introduce named constants for domain
  bounds (ports, ring sizes, PCI offsets in the `joeos_*` audits);
  leave idiomatic 0/1/2 (already allowed). Rewriting a test's
  literal can change what the test proves — the test's expected
  verdict/output is the oracle.
- Ledger files are rewritten only by
  `python3 -m curlee_quality.check <x> --write-debt` after the source
  change passes; hand-editing a ledger to silence the check is
  forbidden (it is the `.curlee` analogue of regenerating a golden).

---

## 4. clang-tidy: deduplicated histogram and disposition

Config today (`.clang-tidy`): enables `clang-analyzer-*`,
`bugprone-*`, `modernize-*`, `performance-*`, `readability-*`,
`cppcoreguidelines-*`, minus only
`cppcoreguidelines-avoid-magic-numbers`,
`cppcoreguidelines-owning-memory`,
`cppcoreguidelines-pro-bounds-pointer-arithmetic` and
`readability-magic-numbers`. `WarningsAsErrors` is empty; the only
`CheckOptions` entry is the `NULL` macro spelling. There is no
size/complexity configuration, so tidy defaults (e.g. identifier
length, cognitive complexity) do not match the audit gates (60/15)
and must not be treated as the same signal.

Method (reproducible; run by the integrator to confirm §4.1):

```sh
cmake --preset linux-debug   # produces build/linux-debug/compile_commands.json
for f in src/codegen/codegen.cpp src/verification/checker.cpp \
         src/types/type_check.cpp src/vm/vm.cpp; do
  clang-tidy -p build/linux-debug "$f" --quiet
done
# dedupe on (file, line, check) before counting; raw output repeats
# every diagnostic per TU that includes the file (checker.cpp above all)
```

### 4.1 Measured histogram (deduplicated on file:line:check, target file only)

Ran 2026-11-27 with `cmake --preset linux-debug` then
`clang-tidy -p build/linux-debug <file> --quiet` (clang-tidy 19.1.7).
Counts below count each `(file, line, check)` once; without dedupe
every diagnostic repeats per including TU.

| Check | codegen.cpp (205) | checker.cpp (580) | vm.cpp (100) | Class |
|---|---|---|---|---|
| `readability-identifier-length` | 74 | 259 | 34 | Style-config noise — configure (§4.2) |
| `modernize-use-trailing-return-type` | 70 | 146 | 18 | Style-config noise — disable |
| `modernize-use-designated-initializers` | 0 | 39 | 0 | Configure, fix legal sites |
| `bugprone-unchecked-optional-access` | 2 | 33 | 0 | **Real defect class — fix in code** |
| `modernize-use-auto` / `use-emplace` | 2 | 0 | 19 / 15 | Style — fix opportunistically in touched code only |
| `readability-function-cognitive-complexity` | 10 | 14 | 1 | Real — same giants as audit §1.3; fixed by §3 extraction |
| `readability-misleading-indentation` | 0 | 17 | 0 | Review each — may be `GCOVR_EXCL` comment artifact; any real one is fixed in code |
| `performance-inefficient-string-concatenation` | 9 | 2 | 0 | Real (codegen string building) — fix in C1 |
| `bugprone-branch-clone` | 3 | 4 | 0 | Review each — identical branches in checkers are often intentional diagnostic symmetry; fix only true clones |
| `bugprone-easily-swappable-parameters` | 0 | 10 | 1 | Review each — fix by strong types/named args only where call sites actually confuse order |
| `readability-convert-member-functions-to-static`, `use-anyofallof`, `named-parameter`, `container-contains`, `modernize-raw-string-literal`, misc. | ~27 | ~34 | ~10 | Style/readability — fix only inside already-touched functions |

Totals: codegen 205, checker 580, vm 100 unique findings. No
`clang-analyzer-*` finding survived dedupe on these three files —
the analyzer is clean at baseline; keep it enabled as a regression
tripwire (a new analyzer finding in a worker change is a stop).

**Unresolved — `src/types/type_check.cpp` tidy did not complete.**
Two full runs (240 s and 280 s timeouts, the second with
`-clang-analyzer-*` disabled) and one single-check run
(`readability-identifier-length` only) all timed out; the warnings
counter passed 1,536,081 and was still climbing, i.e. tidy as
configured (no `HeaderFilterRegex`) drowns in transitive-header
diagnostics on this TU while the equally Z3-heavy `checker.cpp`
completes. Consequences: (a) W0 must add a `HeaderFilterRegex`
scoped to `src/`+`include/` (or run tidy per-file with a timeout)
before W3 can show a tidy delta — this is a config fix, not a code
fix, and it must be validated by re-running the three completed
files and showing their histograms unchanged; (b) until then W3's
tidy evidence is "audit delta + clean `-Wall -Wextra` build", and
its tidy delta is explicitly unverified. Do not let any worker
"fix" this by disabling checks for `type_check.cpp`.

### 4.2 Disposition rules (apply to the histogram, not to taste)

Fix in code (never disable — disabling any of these hides a defect):

- `clang-analyzer-*`, `bugprone-*` (all), `performance-*`,
  `cppcoreguidelines-pro-type-*`, `cppcoreguidelines-narrowing-conversions`
  / `bugprone-narrowing-conversions`, `readability-simplify-boolean-expr`,
  `bugprone-use-after-move`, `modernize-use-nullptr` (already the
  house style), `modernize-use-override`, `readability-const-return-type`
  where it appears in production code.
- Any tidy finding that coincides with an audit giant function is
  fixed by the §3 extraction for that cluster, not by a tidy-driven
  micro-edit in the same change.

Configure (set an option; the check stays on):

- `readability-identifier-length`: set `MinimumVariableNameLength`
  (and parameter/local equivalents) so the established short names
  in tiny scopes (loop indices, `ip`, `e`, `s`) stop firing while
  single-letter globals/long-lived names still would. Justification:
  `docs/C++23-Code-Quality-Standards.md` already permits "single-letter
  variables except tiny loop indices" in reverse — the code convention
  allows tiny-scope short names; the default threshold (3) does not.
- `readability-function-cognitive-complexity`: set `Threshold: 25`
  as a tidy tripwire *above* the audit's complexity-15 gate, so tidy
  flags only egregious functions and the audit remains the binding
  gate. Justification: two different complexity models; making tidy
  stricter than the audit would double-report every §3 target.
- `modernize-use-designated-initializers`: keep on if it fires only
  where C++20 designated init is legal and order-correct (the AST
  code already uses it); configure `IgnoreSingleElementAggregates`
  rather than disabling. It becomes a disable candidate only if the
  histogram shows it firing on ordered/variant payloads where
  designated init would change meaning — in which case fix those
  sites or scope the check, never blanket-disable.

Disable in `.clang-tidy` (each with the justification that must be
written beside it in the config comment):

- `modernize-use-trailing-return-type`: house style is LLVM
  (`.clang-format` `BasedOnStyle: LLVM`) with leading return types
  throughout all 443 files; converting is a repo-wide mechanical
  churn with zero defect content and would detonate every golden's
  surrounding diff. Style choice, not a hidden defect.
- `readability-identifier-naming` (if enabled by `readability-*`
  defaults in the local clang-tidy 19): the repo mixes
  `snake_case` functions, `PascalCase` types and `*_` members by
  design (see any public header); a naming-convention rewrite is
  the same churn argument as above. Disable or fully configure to
  the documented conventions — do not rename code to defaults.
- `cppcoreguidelines-avoid-non-const-global-variables` /
  `cppcoreguidelines-macro-usage` class findings, **only** where the
  histogram shows them firing on test harness globals / `GCOVR_EXCL`
  marker macros: production occurrences are fixed in code; test-only
  occurrences are suppressed by scoping the check, with the config
  comment naming the test-only scope. A production occurrence may
  not be swept into this disable.
- Already-disabled stays disabled: `*-magic-numbers` (the repo's
  magic-number governance is `scripts/curlee_quality` + named
  constants in §3, and `quality.toml` allowed {0,1,2}; re-enabling
  the tidy check would double-govern), `cppcoreguidelines-owning-memory`
  and `pro-bounds-pointer-arithmetic` (raw-span/bytecode code in
  `vm.cpp`/`chunk_codec.cpp` is bounds-checked by explicit guards
  that the VM tests pin; the check cannot see those guards).

Forbidden: disabling or `NOLINT`-ing any `bugprone-*` /
`clang-analyzer-*` finding, widening a threshold to make a specific
file pass, or adding a check to the disable list in the same change
that touches the code it flags. `.clang-tidy` changes land as their
own integrator-owned change (C0 below), reviewed against the §4.1
histogram, before workers start — otherwise workers cannot tell a
pre-existing tidy finding from one they introduced.

---

## 5. Worker partition (no overlapping files)

| Worker | Cluster | Exclusive files | First change |
|---|---|---|---|
| W0 (integrator) | C0 config | `.clang-tidy`, `docs/C++23-Code-Quality-Standards.md` (F0 numbers only) | Land §4.2 config so all workers share one tidy baseline |
| W1 | C1 codegen | `src/codegen/**`, `include/curlee/codegen/**` | `CallExpr` overload (L3038) decomposition |
| W2 | C2 checker | `src/verification/checker.cpp`, `src/verification/checker_*.h`, `include/curlee/verification/checker.h` | `lower_expr` (L3809) by-alternative split |
| W3 | C3 types | `src/types/**`, `include/curlee/types/**` | `check_expr_node(CallExpr)` (L4409) extraction |
| W4 | C4 parser | `src/parser/**`, `include/curlee/parser/**` | `parse_stmt` (L3843) per-kind extraction |
| W5 | C5 VM | `src/vm/vm.cpp`, `src/vm/vm_helpers.h`, `src/vm/vm_process_runner.ipp`, `include/curlee/vm/**` | Arithmetic opcode family out of `run` |
| W6 | C6+C7 | `src/cli/**`, `src/verification/predicate_lowering.*`, `src/verification/cost_model.cpp`, `src/lsp/**`, `src/resolver/**`, `src/interop/**`, `src/vm/chunk_codec.cpp` | `lower_node` (L694) split, then CLI `run` |
| W7 | C8 tests | `tests/**/*.cpp`, `tests/**/*.h`, `tests/**/*.ipp` (no `tests/**/*.curlee`, no goldens) | cli_check_* harness header, one family |
| W8 | C9 `.curlee` | `stdlib/**`, `examples/**`, `tests/**/*.curlee`, `scripts/quality/*.txt` (via `--write-debt` only) | `joeos_05` contracts |

Boundary rules: W6 owns `chunk_codec.cpp` so W5 stays on the single
dispatch function; W7 never edits a `.golden` or `.curlee` file
(that is W8 / nobody — see §7); W2's extractions stay in headers
because internal tests include `checker.cpp`. Any cross-cluster
header need is filed as a blocker to the owning worker, not edited.

Ordering: W0 first. Then W1/W2/W3 in parallel (highest risk, longest
pole). W4/W5 next (same extraction shape, independent files). W6,
then W7 (test harness work is easier once production splits settle,
since internal-test include structure may move), W8 anytime ( disjoint
file set) but its verifier-verdict oracle depends on W2/W3 behavior
staying frozen — W8 rebases its verdict check after W2/W3 land.

---

## 6. Verification protocol (per cluster, all steps required)

Common preamble for every worker change:

```sh
python3 scripts/quality_audit.py --format json --out /tmp/qa-before.json  # once, at cluster start
cmake --preset linux-debug
cmake --build --preset linux-debug   # CMAKE_BUILD_PARALLEL_LEVEL=1 for the full run
```

1. **Targeted tests first (happy / sad / bad).** Run the cluster's
   ctest slice (table below) *before* the refactor to get a green
   baseline, then after each extraction. A behavior-preserving
   refactor needs no new test **unless** an extracted helper has no
   existing caller-path coverage — then the happy path (valid input,
   asserted result), sad path (expected error/empty/boundary,
   asserted outcome) and bad path (malformed/hostile input, safe
   rejection, no partial output) tests land in the same change,
   following the repo's existing test style for that family.
   If a violation turns out to be a bug: failing test first, then
   the fix, and the change stops being "behavior-preserving" —
   flag it in the report.
2. **Audit delta.** Re-run the audit; the change must show fewer
   violations for its files and **zero new violations anywhere**
   (`quality_gate.py` ratchet semantics: never worsen a file).
   Quote the before/after counts for the touched files.
3. **Coverage (zero new uncovered lines).** `scripts/coverage.sh`
   full run is the authority but is slow; the scoped alternative
   accepted by this plan is: build the `linux-debug-coverage`
   preset, run only the cluster's test binaries, then
   `gcovr -r . --filter '<touched src paths>'` over that build and
   show every changed/added executable line executed. State either
   (a) the full `coverage.sh` result, or (b) the scoped gcovr
   output plus one sentence per new helper naming the test that
   drives it. "Tests pass" alone is not coverage evidence.
   `GCOVR_EXCL` markers: count before/after with
   `python3 scripts/coverage_exclusions.py`; growth needs a reason
   per marker, per #249.
4. **Golden integrity (Hard Rule 4).** Before the change:
   `find tests -name '*.golden' | sort | xargs sha256sum > /tmp/goldens-before.txt`.
   After: same command and `diff`. **Any** differing golden is a
   behavior change: stop, prove byte-correctness from the docs
   (diagnostic wording in `docs/`, emitted-C rules in
   `include/curlee/codegen/codegen.h`) or revert. Never regenerate
   a golden to make a refactor pass.
5. **Format + warnings.** `clang-format` the touched files
   (`scripts/format.sh` semantics; in practice
   `clang-format -i <touched files>` — do not run the repo-wide
   script mid-cluster, it would reformat other clusters' files).
   Build the touched targets with `-Wall -Wextra` (already the
   project flags) and show a clean compile.
6. **Tidy delta.** `clang-tidy -p build/linux-debug <touched files>`
   against the W0 baseline config: no new check may fire on touched
   lines; pre-existing counts for the file may only shrink.
7. **Full suite last.** `ctest --preset linux-debug` with
   `CMAKE_BUILD_PARALLEL_LEVEL=1` for the whole cluster before
   reporting (not per micro-change). Known flake: if
   `curlee_vm_tests` shows its environment-dependent stdin/stdout
   handshake failure, confirm with an isolated rerun plus the debug
   suite before blaming the change (repo `AGENTS.md`).

Per-cluster slices and oracles:

| Cluster | Targeted ctest slice (`ctest --preset linux-debug -R …`) | Primary oracle beyond unit tests |
|---|---|---|
| C1 codegen | `codegen`, `compiler`, `e2e` | Codegen/compiler goldens byte-identical; emitted C for `tests/run/addition.curlee` diffed before/after |
| C2 checker | `verification_checker`, `verification`, `checker_helpers`, `predicate` | Diagnostic goldens (`tests/diagnostics/`, `tests/cli_diagnostics/`) + verifier accept/reject verdicts unchanged |
| C3 types | `types`, `capability` | Type diagnostic goldens; CLI check goldens |
| C4 parser | `parser`, `lexer` | Parse-error goldens; `parser_internal_tests` recovery cases |
| C5 VM | `vm`, `chunk_codec`, `fuzz_regression` | VM result/output equality on `tests/run/**`; fuzz fixtures byte-identical |
| C6 CLI | `cli`, `curlee_help`, `curlee_no_args` | `--help`/usage stdout-stderr byte-identical; exit codes |
| C7 pred/misc | `predicate_lowering`, `cost_model`, `lsp`, `resolver`, `python_runner`, `npy` | LSP hover goldens; predicate-lowering verdicts |
| C8 tests | The split family's own binaries, then full suite | Case inventory identical before/after split; production coverage does not drop |
| C9 `.curlee` | The owning `.curlee` test targets (`audit`, `stack`, `run`, `examples`, `llm_few_shot`) | Verifier verdict + program output identical per file; ledgers only via `--write-debt` |

Reporting format per cluster: audit before/after for touched files,
targeted ctest result, coverage evidence (full or scoped per step 3),
golden diff result (must be "identical"), format/warning result,
tidy delta, full-suite result. Green counts without the coverage
line do not meet the bar.

---

## 7. Risks, blockers and explicit non-goals

- **BLOCKER-class:** any golden diff, any verifier verdict flip, any
  emitted-C byte diff, any VM output diff during a "behavior-preserving"
  change. Stop that cluster; the change is reclassified as a behavior
  change and needs its own failing-test-first treatment.
- `checker.cpp` is included by internal test TUs: W2 must run
  `verification_checker_internal_tests` after every extraction, not
  just at cluster end.
- Allman reflow (`BreakBeforeBraces: Allman`, 79 cols) *adds* lines:
  reformatting an over-limit file makes `file.loc` look worse
  (`cpp-maintainability.md`). Extract first, format the resulting
  files; never format-only a giant file.
- Non-goals: lowering any threshold, refreshing
  `scripts/quality/coverage_baseline.json`, adding audit exclusions,
  renaming for tidy, unifying the LSP/runner JSON parsers without
  both suites green, and touching `LICENSE`/workflows/SPDX headers.
- The standards-doc threshold drift (F0) is real but docs-only;
  fixing it must not be bundled into a code cluster where it could
  be mistaken for moving the goalposts.
