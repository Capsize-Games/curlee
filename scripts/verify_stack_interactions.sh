#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#
# Language features used together: `for`, `break`/`continue`, `else if`,
# `const` tables, by-reference array parameters (scalar and struct
# elements), narrowing stores and plain blocks. Every program in
# tests/stack/ states what it expects in leading `//` comments:
#
#   // run: N        accepted by `check --strict-loops` (so no runtime guard
#                    is needed); the VM and the compiled C both print N,
#                    and the C has no bounds guard.
#   // reject: TEXT  refused by `check` and by `check --strict-loops`, the
#                    latter with TEXT in its diagnostics.
#   // guarded: LEN  accepted by `check` but refused by `--strict-loops`;
#                    the C carries a bounds guard whose length is the
#                    literal LEN. Combined with `// run: N`, the VM and the
#                    compiled C both print N.
#   // trap: TEXT    accepted by `check`; the VM stops with TEXT and the
#                    compiled C stops in curlee_panic.
#
# Usage: bash scripts/verify_stack_interactions.sh --binary <curlee>

set -euo pipefail

bin=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    --binary) bin="$2"; shift 2 ;;
    *) echo "Unknown arg: $1"; exit 2 ;;
  esac
done
if [[ -z "$bin" || ! -x "$bin" ]]; then
  echo "usage: verify_stack_interactions.sh --binary <curlee>"
  exit 1
fi

cc="${CC:-cc}"
root="$(cd "$(dirname "$0")/.." && pwd)"
outdir="$(mktemp -d)"
trap 'rm -rf "$outdir"' EXIT

fail() { echo "FAIL: $*" >&2; exit 1; }

header() { sed -n "s|^// $2: ||p" "$1" | head -n 1; }

cat > "$outdir/harness.c" <<'HARNESS'
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
extern int64_t curlee_main(void);
_Noreturn void curlee_panic(const char* msg)
{
    fprintf(stderr, "panic: %s\n", msg);
    exit(3);
}
int main(void)
{
    printf("%ld\n", (long)curlee_main());
    return 0;
}
HARNESS

build_c() {
  local src="$1" name="$2"
  "$bin" build "$src" -o "$outdir/$name.c" >/dev/null 2>"$outdir/err" ||
    fail "$name: build failed: $(cat "$outdir/err")"
  "$cc" -std=c11 -Wall -Wextra -Werror "$outdir/$name.c" \
    "$outdir/harness.c" -o "$outdir/$name.bin" 2>"$outdir/err" ||
    fail "$name: cc failed: $(cat "$outdir/err")"
}

vm_result() {
  local out
  out="$("$bin" run --fuel 5000000 "$1" 2>"$outdir/err")" ||
    fail "$(basename "$1"): run failed: $(cat "$outdir/err")"
  echo "${out##* }"
}

check_rejected() {
  local src="$1" name="$2" text="$3"
  if "$bin" check "$src" >/dev/null 2>&1; then
    fail "$name: accepted by check, expected a rejection"
  fi
  if "$bin" check --strict-loops "$src" >/dev/null 2>"$outdir/err"; then
    fail "$name: accepted by check --strict-loops, expected a rejection"
  fi
  grep -qF -- "$text" "$outdir/err" ||
    fail "$name: rejection lacks '$text': $(cat "$outdir/err")"
}

check_agreement() {
  local src="$1" name="$2" want="$3" got
  got="$(vm_result "$src")"
  [[ "$got" == "$want" ]] || fail "$name: VM gave $got, want $want"
  got="$("$outdir/$name.bin")"
  [[ "$got" == "$want" ]] || fail "$name: compiled C gave $got, want $want"
}

check_proven() {
  local src="$1" name="$2" want="$3"
  "$bin" check --strict-loops "$src" >/dev/null 2>"$outdir/err" ||
    fail "$name: check --strict-loops refused it: $(cat "$outdir/err")"
  build_c "$src" "$name"
  if grep -q 'curlee_bounds_guard' "$outdir/$name.c"; then
    fail "$name: proven program still has a runtime bounds guard"
  fi
  check_agreement "$src" "$name" "$want"
}

check_guarded() {
  local src="$1" name="$2" len="$3" want="$4"
  "$bin" check "$src" >/dev/null 2>"$outdir/err" ||
    fail "$name: check refused it: $(cat "$outdir/err")"
  if "$bin" check --strict-loops "$src" >/dev/null 2>&1; then
    fail "$name: --strict-loops accepted an unproven access"
  fi
  build_c "$src" "$name"
  grep -qF "curlee_bounds_guard(" "$outdir/$name.c" ||
    fail "$name: no bounds guard in the generated C"
  grep -qF "(int64_t)$len, " "$outdir/$name.c" ||
    fail "$name: guard does not use the array length $len"
  [[ -z "$want" ]] || check_agreement "$src" "$name" "$want"
}

check_trap() {
  local src="$1" name="$2" text="$3" code=0
  "$bin" check "$src" >/dev/null 2>"$outdir/err" ||
    fail "$name: check refused it: $(cat "$outdir/err")"
  if "$bin" run --fuel 5000000 "$src" >/dev/null 2>"$outdir/err"; then
    fail "$name: the VM finished instead of stopping"
  fi
  grep -qF -- "$text" "$outdir/err" ||
    fail "$name: VM stop lacks '$text': $(cat "$outdir/err")"
  build_c "$src" "$name"
  "$outdir/$name.bin" >/dev/null 2>"$outdir/err" || code=$?
  [[ "$code" == 3 ]] ||
    fail "$name: compiled C exited with $code, want the panic exit (3)"
  grep -qF -- "$text" "$outdir/err" ||
    fail "$name: C panic lacks '$text': $(cat "$outdir/err")"
}

count=0
for src in "$root"/tests/stack/*.curlee; do
  name="$(basename "$src" .curlee)"
  run="$(header "$src" run)"
  reject="$(header "$src" reject)"
  guarded="$(header "$src" guarded)"
  trap_text="$(header "$src" trap)"
  if [[ -n "$reject" ]]; then
    check_rejected "$src" "$name" "$reject"
  elif [[ -n "$guarded" ]]; then
    check_guarded "$src" "$name" "$guarded" "$run"
  elif [[ -n "$trap_text" ]]; then
    check_trap "$src" "$name" "$trap_text"
  elif [[ -n "$run" ]]; then
    check_proven "$src" "$name" "$run"
  else
    fail "$name: no // run, // reject, // guarded or // trap header"
  fi
  count=$((count + 1))
done

[[ "$count" -gt 0 ]] || fail "no programs found in tests/stack"
echo "PASS: $count programs in tests/stack behave as their headers say"
