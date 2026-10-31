#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#
# Verify that a same-named local array shadows a slice parameter's length
# only inside its lexical block, then that the outer symbolic length returns.
#
# Usage: bash scripts/verify_slice_shadow_len.sh --binary <path-to-curlee>

set -euo pipefail

bin=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    --binary) bin="$2"; shift 2 ;;
    *) echo "Unknown arg: $1" >&2; exit 2 ;;
  esac
done
if [[ -z "$bin" || ! -x "$bin" ]]; then
  echo "usage: verify_slice_shadow_len.sh --binary <path-to-curlee>" >&2
  exit 1
fi

root="$(cd "$(dirname "$0")/.." && pwd)"
cc="${CC:-cc}"
outdir="$(mktemp -d)"
trap 'rm -rf "$outdir"' EXIT

fail() { echo "FAIL: $*" >&2; exit 1; }

verify_fixture() {
  local fixture="$1" expected="$2" label="$3"
  local src="$root/tests/contracts/array_reads/$fixture"
  local stem="${fixture%.curlee}"

  "$bin" check --strict-loops "$src" >"$outdir/$stem-check.out" \
    2>"$outdir/$stem-check.err" ||
    fail "$label strict check failed: $(cat "$outdir/$stem-check.err")"

  local run_out
  run_out="$("$bin" run --fuel 2000000 "$src" 2>"$outdir/$stem-run.err")" ||
    fail "$label VM run failed: $(cat "$outdir/$stem-run.err")"
  local vm_value="${run_out##* }"
  [[ "$vm_value" == "$expected" ]] ||
    fail "$label VM result mismatch: wanted $expected, got $vm_value"

  "$bin" build "$src" -o "$outdir/$stem.c" >"$outdir/$stem-build.out" \
    2>"$outdir/$stem-build.err" ||
    fail "$label C generation failed: $(cat "$outdir/$stem-build.err")"

  cat >"$outdir/$stem-harness.c" <<HARNESS
#include <stdint.h>
#include <stdlib.h>
#include "$stem.c"

_Noreturn void curlee_panic(const char *message)
{
    (void)message;
    abort();
}

int main(void)
{
    if (curlee_main() != $expected) return 21;
    return 0;
}
HARNESS

  for optimization in 0 2; do
    "$cc" -std=c11 "-O$optimization" "$outdir/$stem-harness.c" \
      -o "$outdir/$stem-native-O$optimization" \
      2>"$outdir/$stem-cc-O$optimization.err" ||
      fail "$label native C -O$optimization compile failed: $(cat "$outdir/$stem-cc-O$optimization.err")"
    "$outdir/$stem-native-O$optimization" ||
      fail "$label native C -O$optimization disagrees with VM result $expected"
  done
}

verify_fixture slice_shadowed_local_len.curlee 7 "shadowed local"
verify_fixture slice_shadow_initializer_len.curlee 9 "shadow initializer"
verify_fixture slice_shadow_len_wide_arithmetic.curlee 2147483648 \
  "wide length arithmetic"
echo "PASS: VM/-O0/-O2 shadowing and initializer length parity"
