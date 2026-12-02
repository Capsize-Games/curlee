# Verification module boundaries

The verifier lives in `src/verification/` with its public surface in
`include/curlee/verification/`. The historic monolith
(`checker.cpp`, ~14k lines, issue #391) is being split along the
seams below. Each row names the owner of one concern; cross-module
facts travel only through the named interface, never through shared
mutable state.

| Module | Owns | Interface to the checker |
|---|---|---|
| `trust_boundary` | Trusted `extern` declarations and opaque (uninterpreted) values for the trust manifest (issue #381) | `TrustBoundaryRecorder`: `record_extern_fn/static`, `record_phys/port_read`, `record_addr_of/global/opaque_param`; read back via `extern_boundaries()` / `opaque_values()` |
| `cost_model` | Fuel pricing of expressions | `CostModel`, constructed with a lowering callback |
| `predicate_lowering` | Contract-predicate lowering (`LoweringContext`, float/string helpers) | `predicate_lowering.h` free functions and context |
| `solver` | Z3 context and obligation discharge | `Solver` |
| `static_effects`, `static_frames`, `static_phys_frames`, `static_touches` | Static-variable effect and frame computation | Pure functions over the program AST |
| `body_effects`, `ghost_unfold`, `total_expr_pred`, `contract_static_mentions` | Body effects, ghost unfolding, total-expression rewriting, contract static mentions | Pure functions / small tables |
| `checker` (residual) | Per-function checking orchestration: scopes, obligations, diagnostics | `verify()` in `checker.h` |

## The `trust_boundary` contract

- **Append-only, program scope.** Entries are recorded once per
  declaration or introduction site and never cleared: declarations
  are program scope, so a per-function reset would drop them.
- **Recording order is manifest order.** The CLI renders entries in
  the order the verifier visited them; reordering recording sites
  changes golden CLI output.
- **Kinds are fixed here.** Call sites name a recording method, never
  a string literal, so a new opaque source cannot drift out of sync
  with the manifest renderer in `src/cli/trust_manifest.cpp`. The
  known kinds are `fn` / `static` (boundaries) and `phys-read` /
  `port-read` / `addr-of` / `global` / `param` (opaque values).
- **Diagnostics are untouched.** Recording never emits a diagnostic;
  the `extern boundary` note still comes from the checker, so
  golden diagnostics are byte-identical with or without the split.

## Split roadmap

`trust_boundary` is the first extraction (it was also the newest
checker concern, added for issue #381, so it had the cleanest seam).
Next candidates, in dependency order: the strict-overflow reporting
helpers (`check_strict_overflow` / `report_strict_overflow`), the
single-pass soundness recorders (unproven accesses and narrowing
stores share the loop-entry soundness model), and the Int32
narrowing tracker (issue #358). Each extraction must keep every
golden diagnostic byte-identical (or explicitly version the golden)
and keep the counted-set coverage gate green.
