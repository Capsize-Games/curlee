#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# R2 demonstrated end-to-end verified SNN proof (see
# docs/r2-verified-snn-proof.md for what is and is not proved).
#
# Regenerates the example's float weights deterministically, gate-checks
# the example under --strict-loops, runs it on the VM, emits freestanding
# C and checks the exact ingested values appear, then proves the gate is
# real: a mutated copy whose scaled_probe contract is false (1.5 * x <= 1.0
# for x in [0, 10]) must be REJECTED by the verifier.
set -euo pipefail

bin=""
example=""
transcript=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    --binary) bin="$2"; shift 2 ;;
    --example) example="$2"; shift 2 ;;
    --transcript) transcript="$2"; shift 2 ;;
    *) echo "Unknown arg: $1" >&2; exit 2 ;;
  esac
done
if [[ -z "$example" ]]; then
  example="$(cd "$(dirname "$0")/.." && pwd)/examples/verified_snn_guard"
fi
if [[ -z "$bin" || ! -x "$bin" ]]; then
  echo "usage: run_r2_verified_snn_proof.sh --binary <curlee> [--example <dir>] [--transcript <file>]" >&2
  exit 1
fi

fail() { echo "FAIL: $*" >&2; exit 1; }
source="$example/verified_snn_guard.curlee"
weights="$example/weights_f64.npy"
[[ -f "$source" ]] || fail "missing example source: $source"

outdir="$(mktemp -d)"
trap 'rm -rf "$outdir"' EXIT

# Run the whole proof through a tee so --transcript captures exactly what
# was printed (the committed docs/r2-verified-snn-proof.md is one such run).
exec > >(tee "${transcript:-/dev/stdout}") 2>&1

echo "== R2 verified SNN proof =="
echo "binary: $bin"
echo "example: $source"

# 1. Deterministic weights: stdlib-only generation, byte-identical every
#    run (values [1.5, -0.5, 3.25, 0.0] as little-endian <f8).
python3 - "$weights" <<'PY'
import struct, sys
vals = [1.5, -0.5, 3.25, 0.0]
dict_text = "{'descr': '<f8', 'fortran_order': False, 'shape': (4,), }"
hdr = dict_text.encode()
hdr += b" " * ((64 - (10 + len(hdr) + 1) % 64) % 64) + b"\n"
blob = b"\x93NUMPY\x01\x00" + struct.pack("<H", len(hdr)) + hdr + struct.pack("<4d", *vals)
with open(sys.argv[1], "wb") as fh:
    fh.write(blob)
PY
echo "weights_f64.npy sha256: $(sha256sum "$weights" | awk '{print $1}')"

# 2. The example verifies and runs.
"$bin" check --strict-loops "$source" > /dev/null ||
  fail "strict proof check failed for $source"
echo "PASS: curlee check --strict-loops verified_snn_guard.curlee"
run_out="$("$bin" run --fuel 1000000 "$source")" ||
  fail "VM run failed for $source"
grep -Fxq "curlee run: result 0" <<< "$run_out" ||
  fail "VM returned an unexpected result: $run_out"
echo "PASS: curlee run -> result 0"

# 3. Freestanding C carries the exact ingested float values.
"$bin" build --target freestanding-c -o "$outdir/verified_snn_guard.c" "$source" > /dev/null ||
  fail "freestanding-c build failed"
grep -Fxq "static double W[4] = {1.5, -0.5, 3.25, 0.0};" "$outdir/verified_snn_guard.c" ||
  fail "generated C does not contain the exact ingested weights"
echo "PASS: freestanding C contains static double W[4] = {1.5, -0.5, 3.25, 0.0};"

# 4. Negative mutation: a false contract on the ingested-weight scaling
#    must be rejected (1.5 * 10 = 15 > 1.0, so result <= 1.0 is false).
cp "$source" "$weights" "$outdir/"
python3 - "$outdir/verified_snn_guard.curlee" <<'PY'
from pathlib import Path
import sys
path = Path(sys.argv[1])
text = path.read_text(encoding="utf-8")
old = "ensures result >= 0.0"
new = "ensures result <= 1.0"
if text.count(old) != 1:
    raise SystemExit("expected exactly one scaled_probe ensures to mutate")
path.write_text(text.replace(old, new), encoding="utf-8")
PY
if "$bin" check --strict-loops "$outdir/verified_snn_guard.curlee" \
  > /dev/null 2> "$outdir/mutation.err"; then
  fail "mutated contract (result <= 1.0 for 1.5 * x) was accepted"
fi
grep -q "ensures clause not satisfied" "$outdir/mutation.err" ||
  fail "mutated contract failed for an unexpected reason: $(cat "$outdir/mutation.err")"
echo "PASS: mutated contract rejected (ensures clause not satisfied)"

echo "R2 PROOF PASS"
