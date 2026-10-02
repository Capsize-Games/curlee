#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#
# Narrowing-store cross-check: for a table of proven-in-range values at
# each unsigned array element width's boundary, `curlee run` (the VM) and
# the compiled-and-executed emitted C must agree with each other and with
# the value actually stored — no truncation, no off-by-one at the max.
# Mirrors verify_trunc_divmod.sh's shape (check, then run, then build +
# cc + execute, then compare) rather than building parallel machinery.
#
# Usage: bash scripts/verify_narrowing.sh --binary <path-to-curlee>

set -euo pipefail

bin=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    --binary) bin="$2"; shift 2 ;;
    *) echo "Unknown arg: $1"; exit 2 ;;
  esac
done
if [[ -z "$bin" || ! -x "$bin" ]]; then
  echo "usage: verify_narrowing.sh --binary <path-to-curlee>"
  exit 1
fi

cc="${CC:-cc}"
outdir="$(mktemp -d)"
trap 'rm -rf "$outdir"' EXIT

fail() { echo "FAIL: $*" >&2; exit 1; }

cat > "$outdir/harness.c" <<'HARNESS'
#include <stdint.h>
#include <stdio.h>
extern int64_t curlee_main(void);
int main(void) { printf("%ld\n", (long)curlee_main()); return 0; }
HARNESS

# U8/U16/U32 widen to Int on read (issue #274), so the program can return
# the stored value directly. U64 does not (issue #277: "arithmetic with
# U64 is not supported"), so it is checked separately below via equality
# instead of by returning the stored value.
cases=(
  "U8 255 0"
  "U8 255 255"
  "U16 65535 0"
  "U16 65535 65535"
  "U32 4294967295 0"
  "U32 4294967295 4294967295"
)

# One (elem_kind, max, value) case: a value proven in
# `0 <= v <= max` is stored into a `[<kind>; 4]` element and read back.
# The verifier's proof, the VM run and the compiled-C run must all equal
# the stored value exactly (the narrowing-store obligation makes this the
# accepted case; a rejected/out-of-range value never reaches `run`/`build`
# at all, so there is nothing to cross-check there).
check_one() {
  local kind="$1" max="$2" val="$3"
  local src="$outdir/t.curlee"
  cat > "$src" <<EOF
fn f(v: Int) -> Int
  [ requires 0 <= v && v <= ${max}; ]
{
  let t: [${kind}; 4] = [0; 4];
  t[0] = v;
  return t[0] + 0;
}
fn main() -> Int { return f(${val}); }
EOF
  "$bin" check "$src" >/dev/null 2>"$outdir/check.err" ||
    fail "check rejected a provably in-range $kind store of $val:" \
         "$(cat "$outdir/check.err")"

  local run_out
  run_out="$("$bin" run "$src" 2>"$outdir/run.err")" ||
    fail "run failed for $kind $val: $(cat "$outdir/run.err")"
  [[ "${run_out##* }" == "$val" ]] ||
    fail "run mismatch for $kind $val: want $val got ${run_out##* }"

  "$bin" build "$src" -o "$outdir/out.c" >/dev/null 2>"$outdir/build.err" ||
    fail "build failed for $kind $val: $(cat "$outdir/build.err")"
  "$cc" -std=c11 "$outdir/out.c" "$outdir/harness.c" -o "$outdir/run_c" \
    2>"$outdir/cc.err" ||
    fail "cc failed for $kind $val: $(cat "$outdir/cc.err")"
  local c_val
  c_val="$("$outdir/run_c")"
  [[ "$c_val" == "$val" ]] ||
    fail "compiled-C mismatch for $kind $val: want $val got $c_val"
}

# U64 has no arithmetic and does not widen to Int for a comparison
# (issue #277), so the stored value cannot be returned or compared to a
# bare Int literal directly; it is compared to a second U64 value instead
# (`expected`, adapted from a literal in `let` position — issue #277's own
# widening gate caps that literal at < 2^32, so this does not exercise the
# full 64-bit range, but that range is already exercised by the *proof*
# side in cli_check_narrowing_tests.cpp's U64 cases, which store an
# unconstrained-but-nonneg Int with no literal involved at all; this test
# is only about the VM and C agreeing on the read-back value).
check_u64_nonneg() {
  local val="$1"
  local src="$outdir/u64.curlee"
  cat > "$src" <<EOF
fn f(v: Int) -> Bool
  [ requires 0 <= v; ]
{
  let t: [U64; 4] = [0; 4];
  t[0] = v;
  let expected: U64 = ${val};
  return t[0] == expected;
}
fn main() -> Int {
  if (f(${val})) { return 1; }
  return 0;
}
EOF
  "$bin" check "$src" >/dev/null 2>"$outdir/check.err" ||
    fail "check rejected a provably non-negative U64 store of $val:" \
         "$(cat "$outdir/check.err")"

  local run_out
  run_out="$("$bin" run "$src" 2>"$outdir/run.err")" ||
    fail "run failed for U64 $val: $(cat "$outdir/run.err")"
  [[ "${run_out##* }" == "1" ]] ||
    fail "run mismatch for U64 $val: VM did not read back the exact value"

  "$bin" build "$src" -o "$outdir/out.c" >/dev/null 2>"$outdir/build.err" ||
    fail "build failed for U64 $val: $(cat "$outdir/build.err")"
  "$cc" -std=c11 "$outdir/out.c" "$outdir/harness.c" -o "$outdir/run_c" \
    2>"$outdir/cc.err" ||
    fail "cc failed for U64 $val: $(cat "$outdir/cc.err")"
  local c_val
  c_val="$("$outdir/run_c")"
  [[ "$c_val" == "1" ]] ||
    fail "compiled-C mismatch for U64 $val: C did not read back the exact" \
         "value (got $c_val)"
}

count=0
for entry in "${cases[@]}"; do
  read -r kind max val <<< "$entry"
  check_one "$kind" "$max" "$val"
  count=$((count + 1))
done
check_u64_nonneg 4294967295
count=$((count + 1))

echo "PASS: $count narrowing-store cases agree across check/run/compiled-C"
