# R2 verified SNN proof transcript

Reproducible demonstration: `examples/verified_snn_guard/` checked by
`scripts/run_r2_verified_snn_proof.sh`. Regenerate with:

```bash
bash scripts/run_r2_verified_snn_proof.sh --binary ./build/linux-debug/curlee
```

Recorded run (weights regenerated deterministically by the script;
SHA-256 `4811fd625f0c0498211f6b2deffe3e7b4e40cad46ec3314c144e8dfa699679ed`):

```
== R2 verified SNN proof ==
binary: ./build/linux-debug/curlee
example: /home/joe/Projects/curlee/examples/verified_snn_guard/verified_snn_guard.curlee
weights_f64.npy sha256: 4811fd625f0c0498211f6b2deffe3e7b4e40cad46ec3314c144e8dfa699679ed
PASS: curlee check --strict-loops verified_snn_guard.curlee
PASS: curlee run -> result 0
PASS: freestanding C contains static double W[4] = {1.5, -0.5, 3.25, 0.0};
PASS: mutated contract rejected (ensures clause not satisfied)
R2 PROOF PASS
```

The example is a fixed-point leaky-integrate SNN detector (bounded
membrane 0..4095, literal calibration weights, threshold classification)
feeding an explicit 4-state FSM (observe/suspect/confirmed/cooldown) that
alone owns actions. Event 3 (unknown/invalid) fails closed to observe
with no action, at verification time contracts and at run time.

## What IS proved (Z3, `curlee check --strict-loops`)

- Membrane step: from the stated input ranges, the result stays within
  `0..4095` (leak, literal-weighted sum, clamp).
- Classification: every score in range yields an event in `0..2`.
- FSM: every `(state, event)` in range yields a next state in `0..3`;
  every action in range yields `0..2`.
- Float ingestion (phase I-B): `weights_f64.npy` is a finite `<f8` rank-1
  payload; the ingested `[F64; 4]` array is immutable, so its exact
  values are verifier-visible: `scaled_probe` proves `W[0] * x >= 0` for
  `0 <= x <= 10` from the exact weight `1.5`, and `weight_at` proves the
  payload bounds `-0.5 <= result <= 3.25` at a variable index.
- The mutation control: replacing `ensures result >= 0.0` with the false
  `ensures result <= 1.0` (counterexample `x = 10` gives `15.0`) is
  rejected with `ensures clause not satisfied`, showing the float
  contracts above are discharged against the actual ingested values, not
  assumed.
- The same ingested values appear bit-exactly in generated freestanding
  C, and the VM run returns 0.

## What is NOT proved

- No claim that the calibration constants form a trained or accurate
  detector; classification quality is outside the model.
- No end-to-end weighted-sum proof over symbolic inputs: products of two
  variables (bilinear `weight[i] * x[i]` at a variable index, dot
  products, matvec) remain outside the decidable fragment and are
  rejected, per `docs/Verification-Scope.md`. Only constant-index
  ingested weights and literal scalings prove.
- Float reasoning is the Real `(r, e)` carrier model of issue #305, not
  bit-precise IEEE-754 (QF_FP); subnormal-range literal behaviour and
  computed-float equality remain constrained exactly as documented
  there. Ingested payload elements themselves must be finite — NaN/Inf
  weights are rejected at ingest and can never reach a contract.
- No hardware, kernel, timing, or downstream JOE correspondence claim;
  the VM run and C emission are checked as artifacts, not as a proof of
  equivalence between them.
- Module-level mutable state remains opaque across calls (issue #287);
  only the immutable ingested array crosses that boundary, at the exact
  values and bounds above.
