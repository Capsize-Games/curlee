#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
#
# 32-bit-target cost of Int always lowering to int64_t (issue #292).
#
# Measurement only: this script changes no language semantics. It emits the
# freestanding C for a small verified Int loop kernel (variable multiply,
# modulo and divide, the operations GCC lowers to libgcc-ABI helpers on
# i386) and reports:
#
#   1. .text bytes of the emitted kernel compiled for i386 (-m32) as-is
#      (Int -> int64_t) at -O2 and -O0 (the `curlee build --link` default
#      is -O0, issue #291);
#   2. the undefined 64-bit helper symbols that i386 object needs
#      (__divdi3 / __moddi3 / ..., provided in-image by
#      runtime/libgcc32_helpers.c);
#   3. the same two numbers for a 32-bit-narrowed twin of the emitted C
#      (a mechanical int64_t -> int32_t rewrite, labelled ESTIMATE: Curlee
#      cannot emit it, it is the counterfactual the issue asks about);
#   4. the x86-64 (-m64/-native) .text bytes of the as-emitted kernel as a
#      reference (native int64_t arithmetic, no helpers);
#   5. the .text bytes of runtime/libgcc32_helpers.c compiled for i386:
#      the bundled cost every i386 image with 64-bit arithmetic carries.
#
# Skips visibly (exit 0) when the C toolchain lacks -m32 support.
#
# Usage:
#   bash scripts/measure_int64_32bit_cost.sh [--binary <path-to-curlee>]
set -euo pipefail

bin="./build/linux-debug/curlee"
while [[ $# -gt 0 ]]; do
  case "$1" in
    --binary) bin="$2"; shift 2 ;;
    -h|--help)
      echo "Usage: scripts/measure_int64_32bit_cost.sh [--binary <path-to-curlee>]"
      exit 0 ;;
    *) echo "Unknown arg: $1" >&2; exit 2 ;;
  esac
done

if [[ ! -x "$bin" ]]; then
  echo "curlee binary not found: $bin (run cmake --build --preset linux-debug first)" >&2
  exit 1
fi

cc="${CC:-cc}"
if ! echo 'int main(void){return 0;}' | "$cc" -m32 -x c - -o /dev/null 2>/dev/null; then
  echo "SKIP: C toolchain lacks -m32 support; install gcc-multilib to run this measurement."
  exit 0
fi

workdir="$(mktemp -d "${TMPDIR:-/tmp}/int64-cost.XXXXXX")"
trap 'rm -rf "$workdir"' EXIT

cat > "$workdir/kernel.curlee" <<'EOF'
fn kernel() -> Int {
  let acc: Int = 1;
  for (i in 1..64) {
    acc = (acc + i * 3) % (i + 1);
  }
  return acc * 7 / (acc + 8);
}

fn main() -> Int {
  return kernel();
}
EOF

"$bin" check "$workdir/kernel.curlee" >/dev/null
"$bin" build --target freestanding-c -o "$workdir/kernel.c" "$workdir/kernel.curlee" >/dev/null

# 32-bit-narrowed twin (counterfactual estimate only): the verifier and the
# language never produce this; it exists to size the alternative.
sed -e 's/int64_t/int32_t/g' -e 's/INT64_MIN/INT32_MIN/g' \
  "$workdir/kernel.c" > "$workdir/kernel32twin.c"

text_bytes() { size "$1" | awk 'NR==2 {print $1}'; }
undef_helpers() { nm -u "$1" 2>/dev/null | awk '{print $NF}' | grep -E '^__(div|mod|mul|udiv|umod|divmod|ash|ashr|lshr|cmp|neg).*(di|ti)[0-9]*$' | sort -u | tr '\n' ' ' || true; }

declare -a rows=()
measure() { # name, c-file, arch-flag, opt-flag
  local name="$1" file="$2" arch="$3" opt="$4" obj="$workdir/obj.o"
  "$cc" "$arch" "$opt" -ffreestanding -fno-builtin -nostdlib -c "$file" -o "$obj"
  local text helpers
  text="$(text_bytes "$obj")"
  helpers="$(undef_helpers "$obj")"
  [[ -z "$helpers" ]] && helpers="(none)"
  rows+=("$(printf '%-28s %8s  %s' "$name" "$text" "$helpers")")
}

measure "i386 as-emitted (int64) -O2" "$workdir/kernel.c" -m32 -O2
measure "i386 as-emitted (int64) -O0" "$workdir/kernel.c" -m32 -O0
measure "i386 int32 twin (ESTIMATE) -O2" "$workdir/kernel32twin.c" -m32 -O2
measure "i386 int32 twin (ESTIMATE) -O0" "$workdir/kernel32twin.c" -m32 -O0
measure "x86-64 as-emitted (int64) -O2" "$workdir/kernel.c" -m64 -O2

"$cc" -m32 -O2 -ffreestanding -fno-builtin -nostdlib -c runtime/libgcc32_helpers.c -o "$workdir/helpers32.o"
helpers_text="$(text_bytes "$workdir/helpers32.o")"

echo "Int->int64_t 32-bit-target cost (issue #292)"
echo "kernel: verified loop with variable * / % on Int (see script heredoc)"
printf '%-28s %8s  %s\n' "build" ".text" "undefined 64-bit helpers"
for row in "${rows[@]}"; do echo "$row"; done
echo "runtime/libgcc32_helpers.c i386 -O2 .text bytes: $helpers_text"
