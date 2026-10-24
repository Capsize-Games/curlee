> Historical wiki snapshot (August 2026). Check the [current reference](README.md) before relying on feature or workflow claims.

# RC Validation Report: v1.0.0-rc1

This report records the production-candidate validation campaign for GA confidence.

## Commit under validation

- Main repo: `master` @ `0c52aa6` (plus #200 changes in this work item)
- Validation runner: `scripts/rc_validation.sh`
- Matrix/checklist spec: [Release Checklist and Versioning](Release-Checklist-and-Versioning.md)

## Validation outcomes

| Matrix row | Target | Outcome |
|---|---|---|
| Platform | Linux x86_64 (`linux-debug`) | PASS |
| Fuzz regression corpus | lexer + parser + verification + VM replay | PASS |
| Soak success loop | 300 iterations (`run_success`, plain + JSON profile) | PASS |
| Soak failure loop | 150 iterations (`run_infinite_loop` with low fuel, plain + JSON profile) | PASS |
| Pilot application | `examples/pilot_budget_gate.curlee` end-to-end | PASS |

## Commands run

```bash
cmake --build --preset linux-debug --target curlee_fuzz_regression_tests
ctest --preset linux-debug -R curlee_fuzz_regression_tests --output-on-failure
./scripts/rc_validation.sh --preset linux-debug
./scripts/coverage.sh
```

## Findings

- No parser/verifier/VM crashes observed during corpus replay.
- No non-deterministic exit-code drift observed in soak loops.
- Structured profile JSON marker remained stable during failure soak runs.
- Pilot application passed `check`, `run`, `bundle build`, `bundle verify`, and `bundle run`.

## Defects discovered

- None in this campaign.

## GA go/no-go update

- Matrix execution: **GO**
- Additional blocker issues required: **No**
