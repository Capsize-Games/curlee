#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
# Verify the provenance-pinned downstream Curlee proof corpus and a local
# caller mutation that must violate an imported parameter precondition.
set -euo pipefail

bin=""
corpus=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    --binary) bin="$2"; shift 2 ;;
    --corpus) corpus="$2"; shift 2 ;;
    *) echo "Unknown arg: $1" >&2; exit 2 ;;
  esac
done
if [[ -z "$bin" || ! -x "$bin" || -z "$corpus" ]]; then
  echo "usage: verify_irq_snn_guard.sh --binary <curlee> --corpus <directory>" >&2
  exit 1
fi

fail() { echo "FAIL: $*" >&2; exit 1; }
source="$corpus/irq_snn_guard.curlee"
test_source="$corpus/irq_snn_guard_test.curlee"
verify_sha256() {
  local expected="$1" path="$2" actual
  [[ -f "$path" ]] || fail "missing pinned corpus file: $path"
  actual="$(sha256sum "$path" | awk '{print $1}')"
  [[ "$actual" == "$expected" ]] ||
    fail "pinned source checksum mismatch for $(basename "$path"): $actual"
}
verify_sha256 \
  caa01be68093145afe4ba971ed5c130328e721e402e26e05beb6608c56d4dba0 "$source"
verify_sha256 \
  5843575c95c7e04875c840f3480cc534db4c258bd9dfc2ad3eb249e0d297a279 "$test_source"

outdir="$(mktemp -d)"
trap 'rm -rf "$outdir"' EXIT
"$bin" check --strict-loops "$test_source" > /dev/null 2> "$outdir/check.err" ||
  fail "strict proof failed: $(cat "$outdir/check.err")"
run_out="$("$bin" run --fuel 3000000 "$test_source" 2> "$outdir/run.err")" ||
  fail "VM run failed: $(cat "$outdir/run.err")"
grep -Fxq "curlee run: result 0" <<< "$run_out" ||
  fail "VM returned an unexpected result: $run_out"

cp "$source" "$test_source" "$outdir/"
python3 - "$outdir/irq_snn_guard_test.curlee" <<'PY'
from pathlib import Path
import sys

path = Path(sys.argv[1])
text = path.read_text(encoding="utf-8")
old = "              membrane, irq, timeout, pressure, errors"
new = "              32, irq, timeout, pressure, errors"
if text.count(old) != 1:
    raise SystemExit("expected exactly one logic-step call to mutate")
path.write_text(text.replace(old, new), encoding="utf-8")
PY
if "$bin" check --strict-loops "$outdir/irq_snn_guard_test.curlee" \
  > /dev/null 2> "$outdir/mutation.err"; then
  fail "caller mutation violating membrane <= 31 was accepted"
fi
grep -q "requires clause not satisfied" "$outdir/mutation.err" ||
  fail "mutated caller failed for an unexpected reason: $(cat "$outdir/mutation.err")"

echo "PASS: pinned IRQ guard proves and returns 0; invalid caller mutation is rejected"
