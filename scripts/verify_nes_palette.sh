#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#
# The real use case for `const` array list literals: the NES 2C02G NTSC
# master palette (64 RGB triples, flattened to 192 U8 values), written
# as a `const [U8; 192]` table exactly as a game engine would. Checks
# that `master_r(i)` — `NES[i * 3]`, `requires 0 <= i && i < 64` —
# proves its own array-bounds obligation with no runtime guard under
# `--strict-loops` (the const array's own data doesn't even need to
# participate: `i < 64` already implies `i * 3 < 192` by arithmetic
# alone), and that the verifier's proof, the VM, and the compiled-and-
# executed emitted C all agree with the real reference values for
# every one of the 64 entries.
#
# The values themselves are embedded here (not read from a sibling
# repository at test time): they are VileEngine's own NES master
# palette (engine/VilePlatform/NesPalette.h, nes_master_palette), R
# channel of each of the 64 entries, in order.
#
# Usage: bash scripts/verify_nes_palette.sh --binary <path-to-curlee>

set -euo pipefail

bin=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    --binary) bin="$2"; shift 2 ;;
    *) echo "Unknown arg: $1"; exit 2 ;;
  esac
done
if [[ -z "$bin" || ! -x "$bin" ]]; then
  echo "usage: verify_nes_palette.sh --binary <path-to-curlee>"
  exit 1
fi

cc="${CC:-cc}"
outdir="$(mktemp -d)"
trap 'rm -rf "$outdir"' EXIT

fail() { echo "FAIL: $*" >&2; exit 1; }

# R, G, B, R, G, B, ... for all 64 entries (192 values).
nes_flat=(
  84 84 84 0 30 116 8 16 144 48 0 136 68 0 100 92 0 48
  84 4 0 60 24 0 32 42 0 8 58 0 0 64 0 0 60 0 0 50 60
  0 0 0 0 0 0 0 0 0 152 150 152 8 76 196 48 50 236 92
  30 228 136 20 176 160 20 100 152 34 32 120 60 0 84 90 0
  40 114 0 8 124 0 0 118 40 0 102 120 0 0 0 0 0 0 0 0
  0 236 238 236 76 154 236 120 124 236 176 98 236 228 84
  236 236 88 180 236 106 100 212 136 32 160 170 0 116 196 0
  76 208 32 56 204 108 56 180 204 60 60 60 0 0 0 0 0 0
  236 238 236 168 204 236 188 188 236 212 178 236 236 174
  236 236 174 212 236 180 176 228 196 144 204 210 120 180
  222 120 168 226 144 152 226 180 160 214 228 160 162 160 0
  0 0 0 0 0
)
if [[ ${#nes_flat[@]} -ne 192 ]]; then
  fail "embedded NES palette has ${#nes_flat[@]} values, expected 192"
fi

nes_list="$(IFS=,; echo "${nes_flat[*]}")"

lib="const NES: [U8; 192] = [ ${nes_list} ];
fn master_r(i: Int) -> Int
  [ requires 0 <= i && i < 64; ]
{
  return NES[i * 3];
}
"

harness="$outdir/harness.c"
cat > "$harness" <<'HARNESS'
#include <stdint.h>
#include <stdio.h>
extern int64_t curlee_main(void);
int main(void) { printf("%ld\n", (long)curlee_main()); return 0; }
HARNESS

src="$outdir/t.curlee"
printf '%s\nfn main() -> Int { return master_r(0); }\n' "$lib" > "$src"

"$bin" check --strict-loops "$src" >/dev/null 2>"$outdir/check.err" ||
  fail "check --strict-loops rejected master_r: $(cat "$outdir/check.err")"

"$bin" build "$src" -o "$outdir/out0.c" >/dev/null 2>"$outdir/build.err" ||
  fail "build failed: $(cat "$outdir/build.err")"
if grep -q 'curlee_bounds_guard' "$outdir/out0.c"; then
  fail "expected no runtime bounds guard in generated C, found one"
fi

count=0
for i in $(seq 0 63); do
  printf '%s\nfn main() -> Int { return master_r(%d); }\n' "$lib" "$i" > "$src"
  expected="${nes_flat[$((i * 3))]}"

  run_out="$("$bin" run "$src" 2>"$outdir/run.err")" ||
    fail "run failed for i=$i: $(cat "$outdir/run.err")"
  vm_val="${run_out##* }"
  [[ "$vm_val" == "$expected" ]] ||
    fail "VM mismatch at i=$i: want $expected got $vm_val"

  "$bin" build "$src" -o "$outdir/out.c" >/dev/null 2>"$outdir/build.err" ||
    fail "build failed for i=$i: $(cat "$outdir/build.err")"
  "$cc" -std=c11 "$outdir/out.c" "$harness" -o "$outdir/run_c" \
    2>"$outdir/cc.err" || fail "cc failed for i=$i: $(cat "$outdir/cc.err")"
  c_val="$("$outdir/run_c")"
  [[ "$c_val" == "$expected" ]] ||
    fail "compiled-C mismatch at i=$i: want $expected got $c_val"

  count=$((count + 1))
done

echo "PASS: master_r agrees with the VM and compiled C on all $count NES palette entries"
