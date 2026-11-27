#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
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

cat > "$outdir/panic_harness.c" <<'PANIC_HARNESS'
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
extern int64_t curlee_main(void);
_Noreturn void curlee_panic(const char* msg)
{
    fprintf(stderr, "panic: %s\n", msg);
    exit(70);
}
int main(void) { return (int)curlee_main(); }
PANIC_HARNESS

cat > "$outdir/float_harness.c" <<'FLOAT_HARNESS'
int main(void)
{
    return (curlee_half32(5.0f) == 2.5f &&
            curlee_half64(5.0) == 2.5) ? 0 : 1;
}
FLOAT_HARNESS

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
    if [[ "$op" == "/" ]]; then
      expected="$(( a / b ))"
    else
      expected="$(( a % b ))"
    fi
    check_one "$a" "$op" "$b" "$expected"
    count=$((count + 1))
  done
done


# Nested RHS emission must classify the binary expression itself: the RHS
# callee's Int result is not a reason to skip the integer guard.
nested_src="$outdir/nested_rhs.curlee"
cat > "$nested_src" <<'NESTED'
fn denominator(x: Int) -> Int { return x; }
fn main() -> Int { return 100 / denominator(7); }
NESTED
"$bin" build "$nested_src" -o "$outdir/nested_rhs.c" >/dev/null 2>"$outdir/build.err" ||
  fail "build failed for nested integer RHS: $(cat "$outdir/build.err")"
grep -q 'curlee_divmod_guard' "$outdir/nested_rhs.c" ||
  fail "nested integer RHS was not guarded in generated C"

# Float division keeps IEEE semantics in both backends even when the RHS is a
# conversion call whose argument is an Int literal.
float_src="$outdir/float.curlee"
cat > "$float_src" <<'FLOAT'
fn half32(x: F32) -> F32 { return x / f32(2); }
fn half64(x: F64) -> F64 { return x / f64(2); }
fn main() -> Int { return 0; }
FLOAT
"$bin" build "$float_src" -o "$outdir/float.c" >/dev/null 2>"$outdir/build.err" ||
  fail "build failed for float division: $(cat "$outdir/build.err")"
if grep -q 'curlee_divmod_guard' "$outdir/float.c"; then
  fail "float division was lowered through the integer guard"
fi
cat "$outdir/float.c" "$outdir/float_harness.c" > "$outdir/float_all.c"
for optimization in 0 2; do
  "$cc" -std=c11 "-O$optimization" "$outdir/float_all.c" -o "$outdir/float_run" \
    2>"$outdir/cc.err" || fail "cc failed for F32/F64 at -O$optimization: $(cat "$outdir/cc.err")"
  "$outdir/float_run" || fail "compiled F32/F64 division failed at -O$optimization"
done
for width in 32 64; do
  cat > "$outdir/float_vm.curlee" <<FLOAT_VM
fn main() -> F$width { return 5.0 / f$width(2); }
FLOAT_VM
  vm_out="$("$bin" run "$outdir/float_vm.curlee" 2>"$outdir/run.err")" ||
    fail "VM float division failed for F$width: $(cat "$outdir/run.err")"
  [[ "${vm_out##* }" == "2.5" ]] || fail "VM F$width division result was not 2.5: $vm_out"
done

# Both undefined integer cases must take the generated panic path (not SIGFPE)
# at unoptimized and optimized settings, for both operators.
check_panic_case() {
  local name="$1" op="$2" lhs="$3" rhs="$4" operation="$5"
  local src="$outdir/${name}.curlee"
  cat > "$src" <<PANIC_CASE
fn calculate(lhs: Int, rhs: Int) -> Int { return lhs ${op} rhs; }
fn main() -> Int {
  let min: Int = -9223372036854775807 - 1;
  return calculate(${lhs}, ${rhs});
}
PANIC_CASE
  "$bin" build "$src" -o "$outdir/${name}.c" >/dev/null 2>"$outdir/build.err" ||
    fail "build failed for $name: $(cat "$outdir/build.err")"
  for optimization in 0 2; do
    "$cc" -std=c11 "-O$optimization" "$outdir/${name}.c" \
      "$outdir/panic_harness.c" -o "$outdir/panic_run" 2>"$outdir/cc.err" ||
      fail "cc failed for $name at -O$optimization: $(cat "$outdir/cc.err")"
    set +e
    panic_out="$("$outdir/panic_run" 2>&1)"
    panic_rc=$?
    set -e
    [[ "$panic_rc" == 70 ]] ||
      fail "$name at -O$optimization exited $panic_rc, expected panic exit 70 (possible SIGFPE)"
    [[ "$panic_out" == *"integer $operation by zero or overflow"* ]] ||
      fail "$name at -O$optimization lacked the expected panic diagnostic: $panic_out"
  done
}
check_panic_case divide_zero / 10 0 division
check_panic_case modulo_zero % 10 0 modulo
check_panic_case divide_overflow / min -1 division
check_panic_case modulo_overflow % min -1 modulo

# The helper takes operands by value, so even side-effecting extern operands
# execute once each (C leaves only their relative order unspecified).
side_src="$outdir/side_effect.curlee"
cat > "$side_src" <<'SIDE_EFFECT'
extern fn numerator() -> Int;
extern fn denominator() -> Int;
fn main() -> Int { return numerator() / denominator(); }
SIDE_EFFECT
"$bin" build "$side_src" -o "$outdir/side_effect.c" >/dev/null 2>"$outdir/build.err" ||
  fail "build failed for side-effect operands: $(cat "$outdir/build.err")"
cat > "$outdir/side_effect_harness.c" <<'SIDE_HARNESS'
#include <stdint.h>
extern int64_t curlee_main(void);
static int numerator_calls = 0;
static int denominator_calls = 0;
int64_t numerator(void) { ++numerator_calls; return 100; }
int64_t denominator(void) { ++denominator_calls; return 7; }
_Noreturn void curlee_panic(const char* msg) { (void)msg; __builtin_trap(); }
int main(void)
{
    return curlee_main() == 14 && numerator_calls == 1 &&
           denominator_calls == 1 ? 0 : 1;
}
SIDE_HARNESS
for optimization in 0 2; do
  "$cc" -std=c11 "-O$optimization" "$outdir/side_effect.c" \
    "$outdir/side_effect_harness.c" -o "$outdir/side_effect_run" \
    2>"$outdir/cc.err" ||
    fail "cc failed for side-effect operands at -O$optimization: $(cat "$outdir/cc.err")"
  "$outdir/side_effect_run" ||
    fail "side-effect div operands were not evaluated once at -O$optimization"
done

echo "PASS: $count sign-combination, F32/F64, nested-guard, panic, and operand-count checks passed across check/run/compiled-C"
