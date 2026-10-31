#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#
# Cross-check read-only slice lengths through verification, the VM and native
# C. The fixture covers two different lengths, nested slice forwarding,
# signed `len` arithmetic and an unchanged fixed-size reference parameter ABI.
# The native harness also calls the generated slice function with length zero.
#
# Usage: bash scripts/verify_slice_len.sh --binary <path-to-curlee>

set -euo pipefail

bin=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    --binary) bin="$2"; shift 2 ;;
    *) echo "Unknown arg: $1"; exit 2 ;;
  esac
done


if [[ -z "$bin" || ! -x "$bin" ]]; then
  echo "usage: verify_slice_len.sh --binary <path-to-curlee>" >&2
  exit 1
fi

cc="${CC:-cc}"
outdir="$(mktemp -d)"
trap 'rm -rf "$outdir"' EXIT
src="$(cd "$(dirname "$0")/.." && pwd)/tests/contracts/array_reads/slice_parameter_len.curlee"

fail() { echo "FAIL: $*" >&2; exit 1; }

"$bin" check --strict-loops "$src" >"$outdir/check.out" 2>"$outdir/check.err" ||
  fail "strict check failed: $(cat "$outdir/check.err")"

run_out="$("$bin" run --fuel 2000000 "$src" 2>"$outdir/run.err")" ||
  fail "VM run failed: $(cat "$outdir/run.err")"
vm_value="${run_out##* }"
[[ "$vm_value" == "11" ]] ||
  fail "VM result mismatch: wanted 11, got $vm_value"

"$bin" build "$src" -o "$outdir/out.c" >"$outdir/build.out" \
  2>"$outdir/build.err" ||
  fail "C generation failed: $(cat "$outdir/build.err")"
grep -Eq 'curlee_fixed\(int64_t\* [A-Za-z_][A-Za-z_0-9]*\)' \
  "$outdir/out.c" || fail "fixed-array reference ABI changed"
grep -Eq 'curlee_size\(int64_t\* [A-Za-z_][A-Za-z_0-9]*, int64_t [A-Za-z_][A-Za-z_0-9]*\)' \
  "$outdir/out.c" || fail "slice pointer/length ABI missing"

cat >"$outdir/harness.c" <<'HARNESS'
#include <stdint.h>
#include <stdlib.h>
#include "out.c"

_Noreturn void curlee_panic(const char *message)
{
    (void)message;
    abort();
}

int main(void)
{
    int64_t empty[1] = {0};
    int64_t fixed[4] = {0};
    if (curlee_size(empty, 0) != 0) return 21;
    if (curlee_fixed(fixed) != 4) return 22;
    if (curlee_fixed_size_minus_five() != -1) return 23;
    if (curlee_main() != 11) return 24;
    return 0;
}
HARNESS

for optimization in 0 2; do
  "$cc" -std=c11 "-O$optimization" "$outdir/harness.c" \
    -o "$outdir/native-O$optimization" 2>"$outdir/cc-O$optimization.err" ||
    fail "native C -O$optimization compile failed: $(cat "$outdir/cc-O$optimization.err")"
  "$outdir/native-O$optimization" ||
    fail "native C/VM parity harness failed at -O$optimization"
done

echo "PASS: VM/-O0/-O2=11; empty slice=0; fixed reference length=4"

# A module-level fixed array is not present in either function-local length
# map, so the C emitter must use the fixed-array sizeof fallback for len().
global_src="$(cd "$(dirname "$0")/.." && pwd)/tests/contracts/array_reads/slice_len_global_array.curlee"
"$bin" check --strict-loops "$global_src" >"$outdir/global-check.out" \
  2>"$outdir/global-check.err" ||
  fail "global-array strict check failed: $(cat "$outdir/global-check.err")"
global_run="$("$bin" run --fuel 2000000 "$global_src" \
  2>"$outdir/global-run.err")" ||
  fail "global-array VM run failed: $(cat "$outdir/global-run.err")"
[[ "${global_run##* }" == "3" ]] ||
  fail "global-array VM result mismatch: wanted 3, got ${global_run##* }"
"$bin" build "$global_src" -o "$outdir/global.c" \
  >"$outdir/global-build.out" 2>"$outdir/global-build.err" ||
  fail "global-array C generation failed: $(cat "$outdir/global-build.err")"
cat >"$outdir/global-harness.c" <<'HARNESS'
#include <stdint.h>
#include <stdlib.h>
#include "global.c"

_Noreturn void curlee_panic(const char *message)
{
    (void)message;
    abort();
}

int main(void)
{
    return curlee_main() == 3 ? 0 : 25;
}
HARNESS
for optimization in 0 2; do
  "$cc" -std=c11 "-O$optimization" "$outdir/global-harness.c" \
    -o "$outdir/global-native-O$optimization" \
    2>"$outdir/global-cc-O$optimization.err" ||
    fail "global-array native C -O$optimization compile failed: $(cat "$outdir/global-cc-O$optimization.err")"
  "$outdir/global-native-O$optimization" ||
    fail "global-array native C -O$optimization disagrees with VM result 3"
done
echo "PASS: global fixed-array len VM/-O0/-O2 parity"
