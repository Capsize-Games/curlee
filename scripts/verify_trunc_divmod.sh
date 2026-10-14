#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#
# Truncating `/`/`%` cross-check: for a table of Int sign/magnitude
# combinations, the verifier's proof (an `ensures` on the exact result),
# `curlee run` (the VM) and the compiled-and-executed emitted C must all
# agree with each other and with the host shell's own integer arithmetic,
# which truncates toward zero exactly like C11 6.5.5 (confirmed below
# before it is trusted as the ground truth for the whole table).
#
# Usage: bash scripts/verify_trunc_divmod.sh --binary <path-to-curlee>

set -euo pipefail

bin=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    --binary) bin="$2"; shift 2 ;;
    *) echo "Unknown arg: $1"; exit 2 ;;
  esac
done
if [[ -z "$bin" || ! -x "$bin" ]]; then
  echo "usage: verify_trunc_divmod.sh --binary <path-to-curlee>"
  exit 1
fi

cc="${CC:-cc}"
outdir="$(mktemp -d)"
trap 'rm -rf "$outdir"' EXIT

fail() { echo "FAIL: $*" >&2; exit 1; }

if [[ "$(( -7 / 2 ))" != "-3" || "$(( -7 % 2 ))" != "-1" ]]; then
  fail "bash arithmetic is not truncating on this host; ground truth invalid"
fi

cat > "$outdir/harness.c" <<'HARNESS'
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
extern int64_t curlee_main(void);
// Emitted C guards every `/`/`%` with curlee_divmod_guard (issue #326),
// which panics instead of trapping; the table never divides by zero,
// so reaching it is a test failure.
_Noreturn void curlee_panic(const char* msg)
{
    fprintf(stderr, "unexpected curlee_panic: %s\n", msg);
    abort();
}
int main(void) { printf("%ld\n", (long)curlee_main()); return 0; }
HARNESS

pairs=(
  "7 3" "-7 3" "7 -3" "-7 -3"
  "1 2" "-1 2" "1 -2" "-1 -2"
  "8 4" "-8 4" "8 -4" "-8 -4"
  "100 7" "-100 7" "100 -7" "-100 -7"
  "0 5" "1000000000 3" "-1000000000 3"
)

# Every check for one (a, op, b, expected) combination: the verifier proof,
# the VM run, and the compiled-C run must all equal `expected`.
check_one() {
  local a="$1" op="$2" b="$3" expected="$4"
  local src="$outdir/t.curlee"
  cat > "$src" <<EOF
fn f() -> Int [ ensures result == ${expected}; ] {
  return (${a}) ${op} (${b});
}
fn main() -> Int { return f(); }
EOF
  "$bin" check "$src" >/dev/null 2>"$outdir/check.err" ||
    fail "check rejected a provable '$a $op $b' fact (expected" \
         "$expected): $(cat "$outdir/check.err")"

  local run_out
  run_out="$("$bin" run "$src" 2>"$outdir/run.err")" ||
    fail "run failed for '$a $op $b': $(cat "$outdir/run.err")"
  [[ "${run_out##* }" == "$expected" ]] ||
    fail "run mismatch for '$a $op $b': want $expected got ${run_out##* }"

  "$bin" build "$src" -o "$outdir/out.c" >/dev/null 2>"$outdir/build.err" ||
    fail "build failed for '$a $op $b': $(cat "$outdir/build.err")"
  "$cc" -std=c11 "$outdir/out.c" "$outdir/harness.c" -o "$outdir/run_c" \
    2>"$outdir/cc.err" ||
    fail "cc failed for '$a $op $b': $(cat "$outdir/cc.err")"
  local c_val
  c_val="$("$outdir/run_c")"
  [[ "$c_val" == "$expected" ]] ||
    fail "compiled-C mismatch for '$a $op $b': want $expected got $c_val"
}

count=0
for pair in "${pairs[@]}"; do
  read -r a b <<< "$pair"
  for op in "/" "%"; do
    expected="$(( a $op b ))"
    check_one "$a" "$op" "$b" "$expected"
    count=$((count + 1))
  done
done

echo "PASS: $count sign-combination cases agree across check/run/compiled-C"
