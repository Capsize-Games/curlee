#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#
# By-reference array parameters (this ticket): `fn clear(buf: &mut [U8; N],
# c: U8)` fills a static framebuffer-sized array via a `while` loop with an
# explicit invariant/decreases contract (not `for`, out of scope). Checks
# that the loop's array-bounds obligation proves with no runtime guard
# under `--strict-loops`, and that the write through `&mut buf` is visible
# to the caller (main reads the static array back after the call) with the
# verifier's proof, the VM, and the compiled-and-executed emitted C all
# agreeing on the result.
#
# Usage: bash scripts/verify_ref_array.sh --binary <path-to-curlee>

set -euo pipefail

bin=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    --binary) bin="$2"; shift 2 ;;
    *) echo "Unknown arg: $1"; exit 2 ;;
  esac
done
if [[ -z "$bin" || ! -x "$bin" ]]; then
  echo "usage: verify_ref_array.sh --binary <path-to-curlee>"
  exit 1
fi

cc="${CC:-cc}"
outdir="$(mktemp -d)"
trap 'rm -rf "$outdir"' EXIT

fail() { echo "FAIL: $*" >&2; exit 1; }

src="$outdir/t.curlee"
cat > "$src" <<'CURLEE'
static FB: [U8; 61440] = [0; 61440];
static SEED: [U8; 1] = [7; 1];

fn clear(buf: &mut [U8; 61440], c: U8) -> Unit
{
    let i: Int = 0;
    while (i < 61440)
        [ invariant 0 <= i && i <= 61440; decreases 61440 - i; ]
    {
        buf[i] = c;
        i = i + 1;
    }
    return;
}

fn main() -> Int
{
    let c_val: U8 = SEED[0];
    clear(&mut FB, c_val);
    let a: U8 = FB[0];
    let b: U8 = FB[30720];
    let z: U8 = FB[61439];
    return a + b + z;
}
CURLEE

expected=21

"$bin" check --strict-loops "$src" >/dev/null 2>"$outdir/check.err" ||
  fail "check --strict-loops rejected clear: $(cat "$outdir/check.err")"

"$bin" build "$src" -o "$outdir/out.c" >/dev/null 2>"$outdir/build.err" ||
  fail "build failed: $(cat "$outdir/build.err")"
if grep -q 'curlee_bounds_guard' "$outdir/out.c"; then
  fail "expected no runtime bounds guard in generated C, found one"
fi
if ! grep -Eq 'clear\(uint8_t\* [A-Za-z_0-9]+, uint8_t [A-Za-z_0-9]+\)' "$outdir/out.c"; then
  fail "expected clear() to take a pointer parameter (no array copy) in generated C"
fi

harness="$outdir/harness.c"
cat > "$harness" <<'HARNESS'
#include <stdint.h>
#include <stdio.h>
extern int64_t curlee_main(void);
int main(void) { printf("%ld\n", (long)curlee_main()); return 0; }
HARNESS

run_out="$("$bin" run --fuel 2000000 "$src" 2>"$outdir/run.err")" ||
  fail "run failed: $(cat "$outdir/run.err")"
vm_val="${run_out##* }"
[[ "$vm_val" == "$expected" ]] ||
  fail "VM mismatch: want $expected got $vm_val"

"$cc" -std=c11 "$outdir/out.c" "$harness" -o "$outdir/run_c" \
  2>"$outdir/cc.err" || fail "cc failed: $(cat "$outdir/cc.err")"
c_val="$("$outdir/run_c")"
[[ "$c_val" == "$expected" ]] ||
  fail "compiled-C mismatch: want $expected got $c_val"

echo "PASS: clear() on a static framebuffer agrees with the VM and compiled C ($expected)"
