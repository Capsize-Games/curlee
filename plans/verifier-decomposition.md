# Verifier decomposition plan (`src/verification/checker.cpp`)

Status: planned. Step 8 of the LLM-cleanup salvage plan.
Branch: `quality/llm-cleanup`, worktree `.worktrees/llm-cleanup`.

This document is the measured inventory of the `Verifier` god-class and
the ordered plan for breaking it up without changing behaviour. All
numbers below were produced from the tree at the tip that carried the
seam commit's parent, using `scripts/quality_audit.py`,
`scripts/quality/function_sizes.py` and a throwaway tree-sitter
inventory (not committed). Re-measure before starting a slice; line
numbers will move.

---

## 1. Headline numbers

| Measurement | Value |
|---|---|
| `checker.cpp` raw lines | 9,273 |
| `checker.cpp` code lines (auditor `file.loc`) | 6,942 |
| `class Verifier` span | 525–9,242 |
| `class Verifier` code lines (auditor `class.loc`) | 6,480 |
| `Verifier` method definitions | 212 (199 unique names) |
| `Verifier` method code lines (total) | 6,318 |
| `Verifier` private data members | 43 |
| `Verifier` nested types inside the class | 7 |
| `Verifier` class-scope templates | 3 |
| `Verifier` public methods | 5 (ctor, `run`, `notes`, `unproven_array_accesses`, `unproven_narrowing_stores`) |
| Free functions in the anonymous namespace | 7 |
| Free function in the enclosing namespace (`verify`) | 1 |
| Structs/classes in the anonymous namespace | 6 |
| Type aliases in the anonymous namespace | 12 (`using` x 11 + `ExprLowerResult`) |
| Approx. unqualified member-call sites (rewiring surface) | 865 |

The class lives in an anonymous namespace inside
`namespace curlee::verification` (lines 30–9,244), so it has **internal
linkage**; `verify()` (9,246–9,271) is the only external entry point and
constructs a `Verifier`.

### Top 15 members by code lines

| Member | LOC | Lines |
|---|---|---|
| `lower_expr` | 697 | 3,373–4,245 |
| `check_stmt_node(const WhileStmt&)` | 244 | 8,038–8,484 |
| `check_call` | 224 | 5,519–5,847 |
| `check_stmt_node(const LetStmt&)` | 203 | 6,539–6,845 |
| `check_function` | 154 | 8,803–9,072 |
| `walk_expr_for_obligations` | 128 | 4,631–4,770 |
| `check_stmt_node(const IfStmt&)` | 122 | 7,192–7,364 |
| `check_fuel_obligation` | 118 | 9,080–9,231 |
| `check_expr_for_calls` | 118 | 5,875–6,007 |
| `check_return` | 101 | 6,009–6,140 |
| `pred_mentions_result` | 89 | 2,296–2,384 |
| `pred_mentions_port_opaque_read` | 89 | 2,205–2,293 |
| `pred_mentions_opaque_read` | 89 | 2,020–2,108 |
| `pred_mentions_global` | 89 | 2,113–2,201 |
| `collect_signatures` | 77 | 1,164–1,263 |

All 15 are far over the 60-line **function** limit; body extraction
alone will not fix them. Function-size cleanup is out of scope here
(that is the later `function_sizes` phase); this plan only gets each
*file* back under 500 and the *class* under 400.

---

## 2. File structure outside the class

### 2.1 Free functions (anonymous namespace)

| Name | Lines | LOC | Used by (Verifier members) |
|---|---|---|---|
| `token_to_string` | 79–128 | 44 | `pred_to_string` (transitively 2 members) |
| `pred_to_string` | 130–205 | 75 | `add_goal_note`, `check_fuel_obligation` |
| `collect_pred_names` | 207–263 | 50 | `check_fuel_obligation` (`model_vars_for_pred`) |
| `model_vars_for_pred` | 265–298 | 32 | `check_obligation` |
| `error_at` | 317–324 | 6 | 28 members |
| `note_at` | 326–333 | 6 | `check_function` |
| `int_literal_to_decimal` | 352–402 | 44 | `lower_expr` |
| `verify` (enclosing ns) | 9,246–9,271 | 24 | external entry point (constructs `Verifier`) |

### 2.2 Structs / classes / aliases (anonymous namespace)

| Name | Lines | LOC | Used by |
|---|---|---|---|
| `ExprValue` | 300–313 | 12 | 21 members (the lowering result carrier) |
| `ExprLowerResult` (alias) | 315 | 1 | `lower_expr`, `lower_float_conversion`, `lower_struct_array_field_read`, `lower_struct_field_read` |
| `ArrayRefInfo` | 409–416 | 6 | `ref_array_info` |
| `ScopeExit` | 420–433 | 12 | `check_call` |
| `FunctionSig` | 435–455 | 14 | 10 members (`collect_signatures`, `check_call`, …) |
| `GlobalMeta` | 469–486 | 12 | `collect_globals` |
| `ScopeState` | 488–523 | 32 | `push_scope` / `pop_scope` |

`checker_literals.h` and `checker_numeric.h` (both under
`src/verification/`) provide the `checker_detail::*` helpers aliased at
lines 33–43; they are already separate headers and move with the class.

### 2.3 Verifier private data members (43)

Placeholder/subgraph owners:

| Group | Members |
|---|---|
| Solver & lowering context | `type_info_`, `solver_`, `lower_ctx_`, `cost_model_` |
| Diagnostics & proof facts | `diags_`, `notes_`, `facts_` |
| Scopes | `scopes_` |
| Signature/struct/enum tables | `functions_`, `struct_decls_`, `enums_`, `fuel_table_`, `ghost_fns_` |
| Binding tables | `phys_vars_`, `array_meta_`, `addr_of_consts_`, `opaque_read_vars_`, `opaque_port_read_vars_` |
| Module state | `globals_`, `static_effects_`, `invariant_statics_`, `invariant_metas_`, `opaque_global_vars_` |
| Fresh-name counters | `fresh_counter_`, `call_result_counter_`, `snapshot_counter_` |
| Mode flags | `bounds_check_enabled_`, `single_pass_depth_`, `control_diverged_`, `float_signature_call_seen_` |
| Loops | `loop_stack_`, `loop_entry_ctxs_` |
| Soundness recording | `unproven_array_accesses_`, `unproven_narrowing_stores_` |
| Float obligations | `pending_float_obligations_` |
| Phys/port Z3 tables | `phys_sorts_`, `phys_read_fns_`, `phys_write_fns_`, `phys_read_at_fns_`, `phys_write_at_fns_`, `port_in_fns_`, `port_out_fns_` |
| Current-function cursor | `current_function_` |

Nested types declared inside the class: `LoopExitState` (9 LOC),
`LoopInvariant` (5), `LoopFrame` (13), `ReadUse` enum (5),
`StructArrayFieldRef` (6), `StructFieldAssignInputs` (6),
`UnzippedCandidates` (12).

State sharing is the defining constraint: every concern below reaches
`solver_`, `lower_ctx_`, `facts_`, `diags_` and one or more binding
tables. There is no clean state partition; **only the method bodies
partition cleanly**.

---

## 3. Concern groups

Groups were derived from the call/state-cohesion structure, not from
names alone. Each group is sized so its body fragment lands under the
500-line **file** limit. `Projected file LOC` = group body LOC plus
~5% for fragment includes/namespace scaffolding. Every group below is
< 500 except group E1, which is called out and requires in-slice
function extraction.

Target naming: bodies go to `src/verification/verifier_<group>.ipp`
(the `.ipp` mechanism, see §4); the class declarations go to the
headers in §5.

| # | Group | Target fragment | Members | Methods | Body LOC | Projected |
|---|---|---|---|---|---|---|
| A | Scope + entry + symbol/binding primitives | `verifier_core_scope.ipp` | ctor, `run`, `notes`, accessors, `push_scope`, `pop_scope`, `addr_of_const`, `fresh_symbol`, `fresh_array_symbol`, `fresh_array_symbol_with_id`, `declare_var`, `declare_array_var`, `declare_struct_array_var`, `lookup_var`, `lookup_array`, `lookup_phys_var`, `assign_var`, `add_fact`, `bind_quantified`, `add_goal_note`, `add_hint_note`, `add_model_note` | 23 | 305 | ~320 |
| B | Struct/array/phys/port Z3 table machinery | `verifier_core_tables.ipp` | `bind_struct_fields`, `struct_field_kind`, `scalar_struct_field_kind`, `fresh_struct_field_symbols`, `fresh_struct_array_field_symbol`, `fresh_struct_array_field_symbols`, `havoc_struct_array`, `havoc_struct_state`, `havoc_construct_state`, `fresh_float_term`, `snapshot_float_states`, `phys_sort`, `phys_read_fn`, `phys_write_fn`, `phys_read_at_fn`, `phys_write_at_fn`, `runtime_phys_read_element_kind`, `runtime_phys_write_element_kind`, `port_width_for_op`, `parse_port_literal`, `try_int_val`, `port_in_fn`, `port_out_fn`, `base_phys_element_kind` | 24 | 364 | ~380 |
| C | Predicate/opaque-read analysis + notes | `verifier_predicate.ipp` | `pred_mentions_opaque_read`, `pred_mentions_global`, `pred_mentions_port_opaque_read`, `pred_mentions_result`, `expr_is_opaque_read`, `array_lit_is_opaque_read`, `expr_is_port_opaque_read`, `array_lit_is_port_opaque_read`, `expr_is_global_read`, `array_lit_is_global_read`, `add_opaque_read_note`, `opaque_contract_message`, `reject_opaque_read_contract` | 13 | 551 | ~580 |
| D1 | Signature/struct/global collection | `verifier_collection.ipp` | `supported_type`, `signature_involves_float`, `reject_mixed_float_contracts`, `ref_array_info`, `attach_ghost_body`, `collect_signatures`, `collect_structs`, `collect_globals` | 8 | 280 | ~295 |
| D2 | Const-array ingestion | `verifier_ingest.ipp` | `ingest_min_max`, `const_list_values`, `const_list_element_value`, `parse_decimal_i64`, `min_max_of` | 5 | 90 | ~95 |
| E1 | Expression lowering (giant) | `verifier_expr.ipp` | `lower_expr`, `unknown_array_error`, `find_struct_array_field` | 3 | 722 | **~760, over limit** |
| E2 | Struct/member lowering | `verifier_struct_lower.ipp` | `resolve_struct_array_field_access`, `struct_array_read_term`, `lower_struct_array_field_read`, `lower_struct_field_read`, `lower_struct_field_assign_inputs`, `lower_matching_value`, `lower_struct_literal_field`, `lower_struct_literal_fields`, `struct_value_fields`, `find_struct_decl_field` | 10 | 165 | ~175 |
| F | Array-read obligations | `verifier_array_reads.ipp` | `read_in_bounds`, `element_fact`, `check_read_in_bounds`, `report_read_out_of_bounds`, `process_array_reads`, `check_array_index_bounds`, `record_access_soundness`, `push_range_fact`, `push_bounds_fact`, `lower_checked_index` | 10 | 184 | ~195 |
| G | Float obligations + condition facts | `verifier_float.ipp` | `lower_clause`, `check_float_obligation`, `check_float_magnitudes`, `drain_pending_float_obligations`, `check_float_clause`, `add_float_refinement_fact`, `check_float_call_requires`, `lower_float_conversion`, `expr_has_float_comparison`, `lower_condition_facts`, `assume_condition_fact`, `expr_is_float` | 12 | 326 | ~340 |
| H | Obligation proving + call-arg lowering | `verifier_obligations.ipp` | `check_obligation`, `walk_expr_for_obligations`, `walk_call_args_for_obligations`, `call_modelled_param_kind`, `struct_arg_fields`, `lower_aggregate_call_arg`, `lower_call_arg`, `lower_callee_snapshots`, `is_handled_direct_call` | 9 | 294 | ~310 |
| I | Narrowing stores | `verifier_narrowing.ipp` | `check_narrowing_store`, `add_narrowing_diagnostic`, `record_narrowing_soundness` | 3 | 67 | ~75 |
| J1 | Static effects + frame violations | `verifier_statics.ipp` | `static_is_tracked`, `havoc_static`, `havoc_static_array`, `havoc_written_statics`, `report_frame_violations`, `frame_violation_diagnostic` | 6 | 92 | ~100 |
| J2 | Static invariants + aliasing | `verifier_invariants.ipp` | `collect_invariant_statics`, `register_invariant_static`, `reject_unchecked_writers`, `invariant_context`, `assume_static_invariant`, `prove_static_invariant`, `invariant_applies`, `invariant_names_in`, `invariant_names_of_call`, `callee_static_set`, `mut_ref_argument`, `reject_mut_invariant_arguments`, `reject_aliased_static_arguments`, `names_static_array`, `aliasing_diagnostic`, `prove_invariants_before_call`, `assume_invariants_after_call`, `assume_entry_invariants` | 18 | 239 | ~255 |
| J3 | Invariant initialisation + contract arrays | `verifier_invariant_init.ipp` | `check_exit_invariants`, `initial_array_term`, `ingested_array_term`, `literal_array_term`, `list_array_term`, `lower_initial_element`, `check_static_invariant_initializers`, `check_initial_value`, `bind_contract_arrays`, `forget_mut_ref_array_facts` | 10 | 181 | ~195 |
| K | Statement dispatch, `let`, array-let, ghost | `verifier_stmt_let.ipp` | `check_stmt`, `check_stmts`, `lower_ghost_let`, `check_stmt_node(GhostLetStmt)`, `check_stmt_node(LetStmt)`, `check_array_let`, `add_array_let_repeat_facts`, `add_array_let_list_facts`, `reject_hiding_contract_static` | 9 | 370 | ~385 |
| L | Assignment / block / index-assign | `verifier_stmt_assign.ipp` | `check_stmt_node(AssignStmt)`, `check_stmt_node(IndexAssignStmt)`, `check_stmt_node(BlockStmt)`, `check_stmt_node(UnsafeStmt)`, `check_stmt_node(ExprStmt)`, `retrack_struct_assignment`, `assign_struct_array_field`, `check_scoped_block` | 8 | 204 | ~215 |
| M | `if` / `match` | `verifier_stmt_branch.ipp` | `check_stmt_node(IfStmt)`, `check_stmt_node(MatchStmt)`, `sorted_names` (tmpl), `build_branch_candidates` (tmpl), `filter_diverged_arms` (tmpl) | 5 | 224 | ~240 |
| N | `while` / break / continue / return | `verifier_stmt_while.ipp` | `check_stmt_node(WhileStmt)`, `check_stmt_node(BreakStmt)`, `check_stmt_node(ContinueStmt)`, `check_stmt_node(ReturnStmt)` | 4 | 289 | ~300 |
| O | Calls | `verifier_calls.ipp` | `check_call`, `is_python_ffi_call`, `check_expr_for_calls` | 3 | 360 | ~375 |
| P | Returns / unit exit / ensures / struct return | `verifier_returns.ipp` | `check_return` (both overloads), `check_unit_exit`, `check_ensures_clauses`, `check_struct_return` | 5 | 143 | ~150 |
| Q | Loop analysis (free-name collection) | `verifier_loop_analysis.ipp` | `collect_mut_ref_arrays`, `collect_call_writes`, `collect_stmt_mut_refs`, `collect_assigned_names`, `collect_declared_names` | 5 | 193 | ~205 |
| R | Loop joins + preservation | `verifier_loop_join.ipp` | `join_term_binding`, `join_float_binding`, `join_name`, `join_branch_states`, `lower_loop_clause`, `check_invariants_preserved`, `check_loop_invariant`, `loop_invariants`, `check_loop_continuation_obligations`, `capture_loop_exit_state`, `keep_static_invariants_at_break`, `run_continue_step` | 12 | 304 | ~320 |
| S | Break-join / exit candidates | `verifier_loop_break.ipp` | `carry_post_body_bindings`, `fresh_cond_exit_state`, `assert_normal_exit_candidate`, `collect_break_exit_candidates`, `unzip_loop_exit_states`, `join_while_break_candidates`, `build_while_break_join`, `ends_with_return` | 8 | 162 | ~175 |
| T | Function checking + fuel | `verifier_function.ipp` | `check_function`, `check_fuel_obligation` | 2 | 272 | ~285 |

Body LOC totals: 23 groups, 6,318 LOC (matches the method-total exactly).

---

## 4. Mechanism: how bodies leave the class

`Verifier` is declared inside an **anonymous namespace**
(`checker.cpp:30`). A member function of a TU-local class cannot be
defined in another translation unit, so real `verifier_<concern>.cpp`
files are impossible while the linkage stands. Two options were priced:

1. **`.ipp` method fragments (recommended).** Declarations move to
   headers under `src/verification/`; bodies move to
   `verifier_<group>.ipp` fragments that `checker.cpp` textually
   `#include`s *after* the class declarations. Out-of-line definitions
   of anonymous-namespace class members in the same TU are valid and
   preserve linkage exactly. This mirrors the existing repo pattern
   (`vm_process_runner.ipp`, `cli_impl.ipp`, `lsp_handlers.ipp`,
   `python_runner_main_impl.ipp`). Zero linkage change, zero CMake
   change (`.ipp` is not compiled directly).
2. **Promote linkage, use `.cpp`.** Move `Verifier` and the ~12
   anonymous-namespace helpers out of the anonymous namespace into
   `curlee::verification` (or a `curlee::verification::detail`
   namespace). Then bodies can live in real `.cpp` files. Cost: the
   class and every helper acquire external linkage, every helper must
   be declared in a header, and the internal test's
   `#define private public` include order must be re-checked. This is
   an intentional API/linkage change and needs an explicit decision —
   it is *not* folded into a mechanical slice.

This plan takes option 1 for the body slices, and treats the class split
(§5) as a separate, explicitly-considered step. If the class split
chooses option 2 for the final shape, the fragments rename to `.cpp`
with no content change.

---

## 5. Declarations-only size and the class-split verdict

Projected declarations-only `class Verifier`: **776 raw lines / 757
code lines** (measured by replacing each body with its signature span;
includes data members, nested types and access specifiers).

That is:

- **89% over the 400-line class limit** (757 vs 400), and
- **51% over the 500-line file limit** (776 vs 500) for a header that
  held only the class declarations.

**Verdict: `Verifier` must be split into multiple classes.** Two classes
would technically fit (757/2 = 379 < 400) but would leave no headroom
and would each still exceed the 500-line file limit once their data
members and helpers are counted, so a 2-way split is not viable. The
proposed split is **6 classes plus a state struct**.

### 5.1 Proposed classes

| Class | Header | Members it owns | Methods | Est. decl lines |
|---|---|---|---|---|
| `VerifierState` (struct) | `verifier_state.h` | all 43 data members + 7 nested types (`LoopFrame`, `LoopExitState`, `LoopInvariant`, `ReadUse`, `StructArrayFieldRef`, `StructFieldAssignInputs`, `UnzippedCandidates`) | 0 | ~130 |
| `VerifierCore` | `verifier_core.h` | groups A, B, C (scope/entry, Z3 tables, predicate/opaque analysis) | 60 | ~215 |
| `CollectionPhase` | `verifier_collection.h` | groups D1, D2 | 13 | ~50 |
| `ExprLowerer` | `verifier_expr.h` | groups E1, E2, F, G | 35 | ~125 |
| `ObligationProver` | `verifier_obligations.h` | groups H, I, J1, J2, J3 | 46 | ~165 |
| `BodyChecker` | `verifier_body.h` | groups K, L, M, N, O, P, T | 40 | ~145 |
| `LoopChecker` | `verifier_loop.h` | groups Q, R, S | 25 | ~90 |
| `Verifier` (facade) | `verifier.h` | ctor, `run`, 3 accessors; owns `VerifierState` and the six collaborators by value | 5 | ~30 |

Decl-line estimate = the 757 measured total apportioned by method count
(3.05 lines/declaration + nested type/data block). Every class lands
well under 400; every header lands well under 500.

### 5.2 Shared state, and why not a mixin chain

A linear inheritance chain (`VerifierCore` → `ExprLowerer` →
`BodyChecker` → …) would keep every call unqualified and share state for
free, but it is **infeasible here**: the call graph is mutually
recursive. `lower_expr` (ExprLowerer) calls `check_array_index_bounds`
and `check_obligation` (ObligationProver), while `check_obligation` and
much of the body checker call back into `lower_expr`. A chain gives
visibility in one direction only, so the back-edges would need virtual
hooks — an unnecessary design change for a no-behaviour-change cleanup.

Recommended wiring instead:

- `VerifierState` is pure data (all members public; it is TU-local).
- Each collaborator holds `VerifierState& state_` plus a back-pointer
  `Verifier& owner_` to the facade hub.
- Cross-concern calls become `owner_.expr().lower_expr(...)`,
  `owner_.obligations().check_obligation(...)`, etc. The facade exposes
  const accessors returning each collaborator.
- `Verifier` owns the state and the six collaborators by value and
  declares them last, after the collaborator classes are complete
  (collaborators only forward-declare `Verifier`).

Cost: an estimated **865 unqualified call sites** must be qualified with
the target collaborator. This is mechanical but is the single largest
behaviour-risk operation in the whole decomposition and must be done in
its own commits (one collaborator boundary at a time) under the full
test suite.

### 5.3 Preserving the `run()` ordering

`Verifier::run` is currently the only ordering authority
(checker.cpp:555–592). The facade keeps the identical sequence,
unchanged:

```
collect_structs -> collect_globals -> collect_signatures ->
compute_static_effects -> report_frame_violations ->
collect_invariant_statics -> check_static_invariant_initializers ->
reject_unchecked_writers -> for each function: check_function ->
partition diags_ into errors vs notes
```

Only the receiver changes (`owner_.collection().collect_structs(...)`,
…). No phase moves between collaborators, so the observable diagnostic
order is byte-identical. The 128-test suite (including the golden
diagnostic tests and `verification_checker_internal_tests`) is the
guard.

---

## 6. Ordered slice sequence

Body-extraction slices (each a separate commit) are ordered
**most-self-contained first** so the mechanism is proven on small,
well-tested groups before the big ones. The class split (§5) is a
separate, later phase and is *not* a slice here.

Each slice must: build clean, pass `ctest` 128/128, keep every touched
file ≤500 code lines and ≤79 columns, and leave `checker.cpp` (or the
fragment) no larger than before. `clang-format` on every touched C++
file.

| Order | Slice | Rationale |
|---|---|---|
| 1 | I narrowing (67) | Smallest, self-contained, dedicated tests (`cli_check_narrowing_tests`). Proves cut/paste + `.ipp` include on the safest possible group. |
| 2 | J1 static effects/frame (92) | Leaf; only `diags_`/`static_effects_`; frame tests exist. |
| 3 | P returns/unit/ensures (143) | Narrow state; golden diagnostics cover `ensures`. |
| 4 | E2 struct lowering (165) | Struct fixtures cover it; no loops. |
| 5 | F array reads (184) | Narrow, large contract-fixture corpus. |
| 6 | J3 invariant init (181) | Depends on A/B/C declared but bodies can move independently. |
| 7 | Q loop analysis (193) | Name collection only, no solver state. |
| 8 | D2 array ingest (90) | Small; only used by D1. |
| 9 | L stmt assign/block (204) | Mid-size; assignment fixtures. |
| 10 | M stmt branch (224) | `if`/`match`; branch-join tests. |
| 11 | J2 statics/invariants (239) | Bigger; invariant fixtures. |
| 12 | T function/fuel (272) | Depends on nearly everything declared, but bodies independent. |
| 13 | N stmt while/break (289) | Loop body; keep after Q/R/S analysis helpers? No — Q/R/S are separate; this is only the `while` statement walker. |
| 14 | H obligations (294) | Core prover; do after the obligation callers moved. |
| 15 | R loop join (304) | Join machinery; loop tests. |
| 16 | A core scope/entry (305) | Foundation; move late so `run()` is touched once, with all callers already relocated. |
| 17 | G float obligations (326) | Float fixtures; after `lower_expr`'s float call sites are known. |
| 18 | O calls (360) | Large; call/contract fixtures. |
| 19 | B core tables (364) | Z3 table helpers; independent bodies. |
| 20 | K stmt let/array-let (370) | Large `let`/array-let surface. |
| 21 | S break-join (162) | Safer once R moved. |
| 22 | D1 collection (280) | Signature/global collection; move after B/J so the tables it populates are stable. |
| 23 | C predicate/opaque analysis (551) | Large but leaf-ish; 4 near-identical 89-line `pred_mentions_*` walkers — good candidate to also factor a shared helper. |
| 24 | E1 `lower_expr` (722) | Highest risk and over-limit: this slice **must** additionally extract sub-functions from `lower_expr` (the per-`Expr`-alternative arms of its `std::visit`) so the fragment lands ≤500 and the function ≤60. Do it last, alone. |

After slice 24, `checker.cpp` holds only `#include`s, the
`verify()` entry point (~24 lines), and the fragment includes.

Then, and only then, the class split (§5) proceeds as its own ordered
sequence: extract `VerifierState` first (mechanical, no call changes),
then move one collaborator boundary per commit (each commit qualification
of that collaborator's call sites only), ending with the facade `run()`
rewiring.

### 6.1 Risk notes per phase

- **Slices 1–23 are textual moves.** Risk is limited to include
  ordering and the `#define private public` include in
  `tests/verification_checker_internal_tests.ipp` (which textually
  includes `checker.cpp`; fragments must therefore be included by
  `checker.cpp`, not only by the header, so the test TU sees them under
  the macro). Verify that test TU compiles every slice.
- **Slice 24 changes control flow shape** (function extraction) even
  though it preserves behaviour; it needs the tightest review and
  ideally its own before/after golden-diagnostic comparison.
- **The class split is where behaviour can actually break.** The 865
  call-site qualification is mechanical but easy to get subtly wrong
  when receiver `this` was implicit inside a `std::visit` lambda or a
  class-scope template (`check_stmt`'s dispatch, `sorted_names`,
  `build_branch_candidates`, `filter_diverged_arms`). Those four sites
  need explicit attention.

---

## 7. What this task (step 8) delivers

1. This plan, committed alone.
2. The seam: `class Verifier` (with all bodies still inline, unchanged)
   moved from `checker.cpp` to `src/verification/verifier.h`, included
   by `checker.cpp`. Anonymous-namespace linkage preserved verbatim.
   `tests/verification_checker_internal_tests.cpp` /
   `.ipp` still textually include `checker.cpp`, which pulls the header
   transitively; the `#define private public` region still covers it.

The subsequent slices in §6 are separate tasks.
