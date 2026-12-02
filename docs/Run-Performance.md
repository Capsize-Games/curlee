# Run performance envelope

Issue #389. Reproducible interpreter benchmarks plus guidance for sizing
`--fuel` (and `--max-memory`, issue #379) from measured workloads.

## How to run

```bash
cmake --preset linux-debug
cmake --build --preset linux-debug
python3 scripts/benchmark.py --mode run --runs 2 \
  --check-baseline scripts/benchmark_baseline.json
```

`--mode check` (the default) preserves the historical `curlee check`
timing. `--mode run` executes the fixed fixture set in
`scripts/benchmark.py:RUN_FIXTURES` via `curlee run --profile
--profile-format json` and reports per-fixture wall time, deterministic
`fuel_used`, derived `fuel_per_sec`, and peak child RSS.

## Current envelope (linux-debug, reference machine)

Measured with `scripts/benchmark_baseline.json`; re-measure on your
hardware with `--save-baseline` and compare relatively, not absolutely.

| fixture | fuel_used | notes |
|---|---|---|
| `addition.curlee` | 4 | arithmetic baseline |
| `array_vm.curlee` | 26 | array allocation |
| `break_loop.curlee` | 185 | loop with early exit |
| `call_return.curlee` | 6 | call overhead |
| `continue_loop.curlee` | 193 | loop with continue |
| `float_arithmetic.curlee` | 33 | float ops |

Total: 447 fuel over ~0.48 s wall time (process-startup dominated for
these tiny fixtures: ~0.08 s each). `fuel_used` is deterministic for a
given binary and flags; wall time is not.

## Regression gate

CI (`.github/workflows/benchmark.yml`) runs the benchmark on PRs and
fails when:

- any fixture's `fuel_used` differs from the baseline exactly
  (deterministic: a drift means the cost model changed and the baseline
  must be deliberately regenerated with `--save-baseline`), or
- any fixture's wall time exceeds 5x its baseline (smoke threshold for
  pathological slowdowns; shared runners are noisy, so timing alone is
  advisory).

## Fuel-to-workload sizing

- The CLI default is `--fuel 10000` (see `curlee run` usage). The whole
  fixed set above consumes 447 fuel, so 10000 covers small scripts with
  wide margin; size up from the measured `fuel_used` of a workload
  similar to yours (run it once with `--profile`) times a safety margin
  of 2-5x for input growth.
- Loops dominate consumption: ~190 fuel per ~100-iteration simple loop
  at this scale. Estimate loop-heavy programs linearly from a measured
  small input.
- Memory is bounded separately by `--max-memory` (issue #379,
  `MemoryBudget`): size it from observed peak RSS (`peak_child_rss_kb`
  in the benchmark report) plus headroom, not from fuel.
- `scripts/benchmark.py --fuel <n>` runs the envelope under a custom
  limit to validate a sizing choice before deploying it.
