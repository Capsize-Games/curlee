#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
#
# Cross-check Box<[T]> through verification, the VM and native C.
# Every contract fixture with a `run:` result must build to freestanding
# C, compile under gcc (and gcc -m32), and execute at -O0/-O2 with the
# VM result. Extra probes cover failed allocation, arena slot and byte
# exhaustion, and fragmentation reuse.
#
# Usage: bash scripts/verify_box_arena.sh --binary <path-to-curlee>

set -euo pipefail

bin=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    --binary) bin="$2"; shift 2 ;;
    *) echo "Unknown arg: $1"; exit 2 ;;
  esac
done

if [[ -z "$bin" || ! -x "$bin" ]]; then
  echo "usage: verify_box_arena.sh --binary <path-to-curlee>" >&2
  exit 1
fi

cc="${CC:-gcc}"
root="$(cd "$(dirname "$0")/.." && pwd)"
outdir="$(mktemp -d)"
trap 'rm -rf "$outdir"' EXIT

fail() { echo "FAIL: $*" >&2; exit 1; }

m32_ok=0
if printf 'int main(void){return 0;}\n' |
    "$cc" -m32 -x c - -o "$outdir/m32-probe" 2>/dev/null; then
  m32_ok=1
else
  echo "SKIP: gcc -m32 unavailable; i386 Box checks skipped"
fi

check_run_native() {
  local src="$1" want="$2" label="$3"
  "$bin" check "$src" >"$outdir/check.out" 2>"$outdir/check.err" ||
    fail "$label check failed: $(cat "$outdir/check.err")"
  local run_out
  run_out="$("$bin" run --fuel 2000000 "$src" 2>"$outdir/run.err")" ||
    fail "$label VM run failed: $(cat "$outdir/run.err")"
  [[ "${run_out##* }" == "$want" ]] ||
    fail "$label VM mismatch: wanted $want, got $run_out"
  "$bin" build "$src" -o "$outdir/gen.c" >"$outdir/build.out" \
    2>"$outdir/build.err" ||
    fail "$label C generation failed: $(cat "$outdir/build.err")"
  grep -q "curlee_box_arena" "$outdir/gen.c" ||
    fail "$label emitted C lacks the bounded Box arena"
  "$cc" -ffreestanding -fno-builtin -nostdlib -std=c11 -Wall -Werror \
    -pedantic -c "$outdir/gen.c" -o "$outdir/gen.o" \
    2>"$outdir/cc.err" ||
    fail "$label freestanding compile failed: $(cat "$outdir/cc.err")"
  if [[ "$m32_ok" == 1 ]]; then
    "$cc" -m32 -ffreestanding -fno-builtin -nostdlib -std=c11 -Wall \
      -Werror -pedantic -c "$outdir/gen.c" -o "$outdir/gen32.o" \
      2>"$outdir/cc32.err" ||
      fail "$label freestanding -m32 compile failed: $(cat "$outdir/cc32.err")"
  fi
  cat >"$outdir/harness.c" <<HARNESS
#include <stdint.h>
#include <stdlib.h>
int64_t curlee_main(void);
_Noreturn void curlee_panic(const char *message)
{
    (void)message;
    abort();
}
int main(void) { return curlee_main() == $want ? 0 : 31; }
HARNESS
  local opt
  for opt in 0 2; do
    "$cc" -std=c11 "-O$opt" "$outdir/gen.c" "$outdir/harness.c" \
      -o "$outdir/native-O$opt" 2>"$outdir/link.err" ||
      fail "$label native -O$opt link failed: $(cat "$outdir/link.err")"
    "$outdir/native-O$opt" ||
      fail "$label native -O$opt disagrees with VM result $want"
  done
  if [[ "$m32_ok" == 1 ]]; then
    "$cc" -m32 -std=c11 -O2 "$outdir/gen.c" "$outdir/harness.c" \
      -o "$outdir/native32" 2>"$outdir/link32.err" ||
      fail "$label native -m32 link failed: $(cat "$outdir/link32.err")"
    "$outdir/native32" ||
      fail "$label native -m32 disagrees with VM result $want"
  fi
  echo "PASS: $label VM/-O0/-O2=$want"
}

native_only() {
  local src="$1" want="$2" label="$3"
  "$bin" check "$src" >"$outdir/check.out" 2>"$outdir/check.err" ||
    fail "$label check failed: $(cat "$outdir/check.err")"
  "$bin" build "$src" -o "$outdir/gen.c" >"$outdir/build.out" \
    2>"$outdir/build.err" ||
    fail "$label C generation failed: $(cat "$outdir/build.err")"
  cat >"$outdir/harness.c" <<HARNESS
#include <stdint.h>
#include <stdlib.h>
int64_t curlee_main(void);
_Noreturn void curlee_panic(const char *message)
{
    (void)message;
    abort();
}
int main(void) { return curlee_main() == $want ? 0 : 31; }
HARNESS
  "$cc" -std=c11 -O2 "$outdir/gen.c" "$outdir/harness.c" \
    -o "$outdir/native-only" 2>"$outdir/link.err" ||
    fail "$label native link failed: $(cat "$outdir/link.err")"
  "$outdir/native-only" ||
    fail "$label native result is not arena-bound result $want"
  echo "PASS: $label native arena result=$want"
}

fixtures=(
  "box_alloc_read_write.curlee:49"
  "box_branch_both_free.curlee:3"
  "box_loop_preserve.curlee:7"
  "box_move_ok.curlee:5"
  "box_return_ok.curlee:4"
  "box_slice_borrow.curlee:9"
  "box_zero_and_failed.curlee:5"
)
for entry in "${fixtures[@]}"; do
  check_run_native "$root/tests/contracts/box/${entry%%:*}" \
    "${entry##*:}" "${entry%%:*}"
done

cat >"$outdir/failed_alloc.curlee" <<'EOF'
fn main() -> Int {
  let neg: Box<[Int]> = box_new::<Int>(0 - 1, 1);
  let big: Box<[Int]> = box_new::<Int>(131073, 1);
  let score: Int = 0;
  if (box_ok(neg)) { score = score + 100; }
  if (box_ok(big)) { score = score + 100; }
  let n: Int = len(neg) + len(big);
  box_free(neg);
  box_free(big);
  return score + n + 7;
}
EOF
check_run_native "$outdir/failed_alloc.curlee" 7 "failed_alloc"

cat >"$outdir/unsigned_boxes.curlee" <<'EOF'
fn main() -> Int {
  let a: Box<[U8]> = box_new::<U8>(3, 7);
  let b: Box<[U16]> = box_new::<U16>(2, 5);
  let c: Box<[U32]> = box_new::<U32>(2, 6);
  if (box_ok(a)) {
    if (box_ok(b)) {
      if (box_ok(c)) {
        a[1] = 42;
        b[1] = 40;
        c[1] = 30;
        let v: Int = a[1] + b[0] + c[0];
        box_free(a);
        box_free(b);
        box_free(c);
        return v;
      }
      box_free(a);
      box_free(b);
      box_free(c);
      return 0;
    }
    box_free(a);
    box_free(b);
    box_free(c);
    return 0;
  }
  box_free(a);
  box_free(b);
  box_free(c);
  return 0;
}
EOF
check_run_native "$outdir/unsigned_boxes.curlee" 53 "unsigned_boxes"

cat >"$outdir/dynamic_len.curlee" <<'EOF'
fn main() -> Int {
  let n: Int = 3;
  let b: Box<[Int]> = box_new::<Int>(n, 7);
  if (box_ok(b)) {
    if (len(b) > 1) {
      b[1] = 42;
      let v: Int = b[1] + len(b);
      box_free(b);
      return v;
    }
    box_free(b);
    return 0;
  }
  box_free(b);
  return 0;
}
EOF
check_run_native "$outdir/dynamic_len.curlee" 45 "dynamic_len"

cat >"$outdir/u64_box.curlee" <<'EOF'
fn main() -> Int {
  let d: Box<[U64]> = box_new::<U64>(2, 6);
  if (box_ok(d)) {
    d[1] = 30;
    let ok: Bool = d[1] > d[0];
    box_free(d);
    if (ok) { return 12; }
    return 3;
  }
  box_free(d);
  return 0;
}
EOF
check_run_native "$outdir/u64_box.curlee" 12 "u64_box"

cat >"$outdir/reassign_box.curlee" <<'EOF'
fn main() -> Int {
  let b: Box<[Int]> = box_new::<Int>(1, 1);
  box_free(b);
  b = box_new::<Int>(1, 41);
  if (box_ok(b)) {
    let v: Int = b[0];
    box_free(b);
    return v + 1;
  }
  box_free(b);
  return 0;
}
EOF
check_run_native "$outdir/reassign_box.curlee" 42 "reassign_box"

cat >"$outdir/fragmentation.curlee" <<'EOF'
fn main() -> Int {
  let a: Box<[Int]> = box_new::<Int>(100, 1);
  let b: Box<[Int]> = box_new::<Int>(100, 2);
  let c: Box<[Int]> = box_new::<Int>(100, 3);
  box_free(b);
  let d: Box<[Int]> = box_new::<Int>(50, 9);
  if (box_ok(a)) {
    if (box_ok(c)) {
      if (box_ok(d)) {
        let v: Int = d[49] + a[99] + c[99];
        box_free(a);
        box_free(c);
        box_free(d);
        return v;
      }
      box_free(a);
      box_free(c);
      box_free(d);
      return 0;
    }
    box_free(a);
    box_free(c);
    box_free(d);
    return 0;
  }
  box_free(a);
  box_free(c);
  box_free(d);
  return 0;
}
EOF
check_run_native "$outdir/fragmentation.curlee" 13 "fragmentation"

# Slot exhaustion is a native arena bound: the 65th live owner fails
# instead of crashing, and freeing the failed owner is a no-op.
{
  echo "fn main() -> Int {"
  for i in $(seq 0 64); do
    echo "  let b$i: Box<[Int]> = box_new::<Int>(1, 1);"
  done
  echo "  let ok: Int = 0;"
  for i in $(seq 0 64); do
    echo "  if (box_ok(b$i)) { ok = ok + 1; }"
  done
  for i in $(seq 0 64); do echo "  box_free(b$i);"; done
  echo "  return ok;"
  echo "}"
} >"$outdir/slot_limit.curlee"
native_only "$outdir/slot_limit.curlee" 64 "slot_limit"

# Byte-budget exhaustion: one full-arena owner leaves no budget for a
# second live owner, which therefore reports box_ok == false.
cat >"$outdir/budget_limit.curlee" <<'EOF'
fn main() -> Int {
  let a: Box<[Int]> = box_new::<Int>(131072, 1);
  let b: Box<[Int]> = box_new::<Int>(1, 2);
  let score: Int = 0;
  if (box_ok(a)) { score = score + 1; }
  if (box_ok(b)) { score = score + 10; }
  box_free(a);
  box_free(b);
  return score;
}
EOF
native_only "$outdir/budget_limit.curlee" 1 "budget_limit"

# Stale/forged descriptor control: a freed owner's descriptor must not
# read through a reused slot, and a tampered generation must not read
# at all. Both trap through curlee_panic, caught here with longjmp.
"$bin" build "$root/tests/contracts/box/box_alloc_read_write.curlee" \
  -o "$outdir/stale.c" >"$outdir/build.out" 2>"$outdir/build.err" ||
  fail "stale-descriptor C generation failed: $(cat "$outdir/build.err")"
cat >"$outdir/stale_harness.c" <<'HARNESS'
#include <setjmp.h>
#include <stdint.h>
#include <stdlib.h>
static jmp_buf panic_buf;
#include "stale.c"
_Noreturn void curlee_panic(const char *message)
{
    (void)message;
    longjmp(panic_buf, 1);
}
int main(void)
{
    curlee_box old_box = curlee_box_new_i64(2, 7);
    curlee_box_free_owner(old_box);
    curlee_box live = curlee_box_new_i64(2, 9);
    if (setjmp(panic_buf) == 0)
    {
        (void)curlee_box_get_i64(old_box, 0);
        return 41;
    }
    if (curlee_box_get_i64(live, 0) != 9) return 42;
    live.gen += 1;
    if (setjmp(panic_buf) == 0)
    {
        (void)curlee_box_get_i64(live, 0);
        return 43;
    }
    return 0;
}
HARNESS
"$cc" -std=c11 -O2 "$outdir/stale_harness.c" -o "$outdir/stale" \
  2>"$outdir/stale.err" ||
  fail "stale-descriptor harness failed: $(cat "$outdir/stale.err")"
"$outdir/stale" || fail "stale/forged descriptor was not rejected"
echo "PASS: stale/forged descriptor rejected, live owner intact"

echo "PASS: Box arena parity corpus complete"
