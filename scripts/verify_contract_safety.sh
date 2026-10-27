#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
# Regression checks for contracts on imported and unsupported signatures.
set -euo pipefail

bin=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    --binary) bin="$2"; shift 2 ;;
    *) echo "Unknown arg: $1"; exit 2 ;;
  esac
done
if [[ -z "$bin" || ! -x "$bin" ]]; then
  echo "usage: verify_contract_safety.sh --binary <path-to-curlee>" >&2
  exit 1
fi

outdir="$(mktemp -d)"
trap 'rm -rf "$outdir"' EXIT
fail() { echo "FAIL: $*" >&2; exit 1; }
script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
reject_signature_contract() {
  local source="$1"
  local label="$2"
  local err="$outdir/signature.err"
  if "$bin" check "$source" >/dev/null 2>"$err"; then
    fail "$label was accepted"
  fi
  grep -q "does not support contracts on this function signature" "$err" ||
    fail "missing unsupported-signature diagnostic for $label: $(cat "$err")"
}

self_fixture="$script_dir/../tests/fixtures/check_fuel_recursive.curlee"
if "$bin" check "$self_fixture" >/dev/null 2>"$outdir/self_fuel.err"; then
  fail "self-recursive fuel cost was accepted"
fi
[[ "$(grep -c "recursive call: fuel cost is not bounded" "$outdir/self_fuel.err")" -eq 1 ]] ||
  fail "self-recursive fuel diagnostic was duplicated or missing: $(cat "$outdir/self_fuel.err")"
grep -q "check_fuel_recursive.curlee:7:10: error: recursive call: fuel cost is not bounded" \
  "$outdir/self_fuel.err" ||
  fail "self-recursive fuel diagnostic lost its established span: $(cat "$outdir/self_fuel.err")"

cat >"$outdir/mutual_fuel.curlee" <<'CURLEE'
fn even(n: Int) -> Int [ fuel 5; ] { return odd(n - 1); }
fn odd(n: Int) -> Int [ fuel 5; ] { return even(n - 1); }
fn main() -> Int [ fuel 100; ] { return even(10); }
CURLEE
if "$bin" check "$outdir/mutual_fuel.curlee" >/dev/null 2>"$outdir/fuel.err"; then
  fail "mutually recursive fuel cost was accepted"
fi
grep -q "recursive call: fuel cost is not bounded" "$outdir/fuel.err" ||
  fail "missing mutual-recursion fuel diagnostic: $(cat "$outdir/fuel.err")"

cat >"$outdir/three_node_cycle.curlee" <<'CURLEE'
fn alpha(n: Int) -> Int [ fuel 5; ] { return beta(n - 1); }
fn beta(n: Int) -> Int [ fuel 5; ] { return gamma(n - 1); }
fn gamma(n: Int) -> Int [ fuel 5; ] { return alpha(n - 1); }
fn main() -> Int [ fuel 100; ] { return alpha(10); }
CURLEE
if "$bin" check "$outdir/three_node_cycle.curlee" >/dev/null 2>"$outdir/three_node.err"; then
  fail "three-function fuel cycle was accepted"
fi
grep -q "recursive call: fuel cost is not bounded" "$outdir/three_node.err" ||
  fail "missing three-function recursion diagnostic: $(cat "$outdir/three_node.err")"

cat >"$outdir/diamond.curlee" <<'CURLEE'
fn leaf(x: Int) -> Int [ fuel 8; ] { return x; }
fn left(x: Int) -> Int [ fuel 20; ] { return leaf(x); }
fn right(x: Int) -> Int [ fuel 20; ] { return leaf(x + 1); }
fn root(x: Int) -> Int [ fuel 80; ] {
  let a: Int = left(x);
  let b: Int = right(x);
  return a + b;
}
fn main() -> Int [ fuel 100; ] { return root(1); }
CURLEE
"$bin" check "$outdir/diamond.curlee" >/dev/null 2>"$outdir/diamond.err" ||
  fail "acyclic diamond call graph was rejected: $(cat "$outdir/diamond.err")"

cat >"$outdir/profile.curlee" <<'CURLEE'
fn main() -> Int { return 1; }
CURLEE
"$bin" run --profile --fuel 7 "$outdir/profile.curlee" >"$outdir/profile.out" 2>"$outdir/profile.err" ||
  fail "successful profiled run failed: $(cat "$outdir/profile.err")"
grep -q "steps=2 fuel_limit=7 fuel_used=2 fuel_remaining=5" "$outdir/profile.out" ||
  fail "successful run did not report consumed fuel: $(cat "$outdir/profile.out")"

cat >"$outdir/bounded_loop.curlee" <<'CURLEE'
fn sum_to(n: Int) -> Int [
  requires n >= 0;
  fuel 20 * n + 20;
] {
  let total: Int = 0;
  let i: Int = 0;
  while (i < n)
    [ invariant 0 <= i && i <= n;
      decreases n - i; ]
  {
    i = i + 1;
    total = total + i;
  }
  return total;
}
fn main() -> Int [ fuel 100; ] { return sum_to(3); }
CURLEE
"$bin" check "$outdir/bounded_loop.curlee" >/dev/null 2>"$outdir/bounded_check.err" ||
  fail "bounded-loop fuel contract did not verify: $(cat "$outdir/bounded_check.err")"
"$bin" run --profile --fuel 200 "$outdir/bounded_loop.curlee" \
  >"$outdir/bounded_profile.out" 2>"$outdir/bounded_profile.err" ||
  fail "bounded-loop profiled run failed: $(cat "$outdir/bounded_profile.err")"
bounded_steps="$(sed -nE 's/^curlee profile: steps=([0-9]+) .*/\1/p' \
  "$outdir/bounded_profile.out")"
[[ "$bounded_steps" =~ ^[0-9]+$ ]] ||
  fail "missing bounded-loop profile step count: $(cat "$outdir/bounded_profile.out")"
(( bounded_steps <= 100 )) ||
  fail "bounded-loop profile used $bounded_steps steps, exceeding main fuel bound 100"

cat >"$outdir/postlib.curlee" <<'CURLEE'
fn positive(x: Int) -> Int [ requires x >= 0; ensures result > 0; ] { return x + 1; }
fn need(x: Int) -> Int [ requires x > 0; ensures result > 0; ] { return x; }
CURLEE
cat >"$outdir/pass.curlee" <<'CURLEE'
import postlib as lib;
fn main() -> Int { let p: Int = lib.positive(0); return lib.need(p); }
CURLEE
"$bin" check "$outdir/pass.curlee" >/dev/null 2>"$outdir/pass.err" ||
  fail "qualified requires/ensures did not compose: $(cat "$outdir/pass.err")"

cat >"$outdir/fail.curlee" <<'CURLEE'
import postlib as lib;
fn main() -> Int { return lib.need(0); }
CURLEE
if "$bin" check "$outdir/fail.curlee" >/dev/null 2>"$outdir/fail.err"; then
  fail "qualified call with a false requires clause was accepted"
fi
grep -q "requires clause not satisfied" "$outdir/fail.err" ||
  fail "missing requires diagnostic: $(cat "$outdir/fail.err")"

cat >"$outdir/string_bad.curlee" <<'CURLEE'
fn bad(s: String) -> Int [ ensures result == 1; ] { return 0; }
fn main() -> Int { return bad("test"); }
CURLEE
reject_signature_contract "$outdir/string_bad.curlee" "String ensures contract"

cat >"$outdir/string_requires.curlee" <<'CURLEE'
fn bad(s: String) -> Int [ requires true; ] { return 0; }
fn main() -> Int { return bad("test"); }
CURLEE
reject_signature_contract "$outdir/string_requires.curlee" "String requires contract"

cat >"$outdir/string_fuel.curlee" <<'CURLEE'
fn bad(s: String) -> Int [ fuel 3; ] { return 0; }
fn main() -> Int { return bad("test"); }
CURLEE
reject_signature_contract "$outdir/string_fuel.curlee" "String fuel contract"

cat >"$outdir/string_modifies.curlee" <<'CURLEE'
static count: Int = 0;
fn bad(s: String) -> Int [ modifies count; ] {
  count = count + 1;
  return 0;
}
fn main() -> Int { return bad("test"); }
CURLEE
reject_signature_contract "$outdir/string_modifies.curlee" "String modifies contract"

cat >"$outdir/string_refinement.curlee" <<'CURLEE'
fn bad(s: String where true) -> Int { return 0; }
fn main() -> Int { return bad("test"); }
CURLEE
reject_signature_contract "$outdir/string_refinement.curlee" "String parameter refinement"

cat >"$outdir/implicit_unit.curlee" <<'CURLEE'
fn bad() [ ensures true; ] { return; }
fn main() -> Int { bad(); return 0; }
CURLEE
if "$bin" check "$outdir/implicit_unit.curlee" >/dev/null 2>"$outdir/unit.err"; then
  fail "contract on a function without an explicit return type was accepted"
fi
grep -q "missing return type annotation for function 'bad'" "$outdir/unit.err" ||
  fail "missing implicit-Unit return-type diagnostic: $(cat "$outdir/unit.err")"

cat >"$outdir/body_bad.curlee" <<'CURLEE'
fn bad(x: Int) -> Int [ ensures result == 1; ] { return 0; }
CURLEE
cat >"$outdir/body_main.curlee" <<'CURLEE'
import body_bad;
fn main() -> Int { return 0; }
CURLEE
if "$bin" check "$outdir/body_main.curlee" >/dev/null 2>"$outdir/body.err"; then
  fail "false ensures in an imported function body was accepted"
fi
grep -q "ensures clause not satisfied" "$outdir/body.err" ||
  fail "missing imported ensures diagnostic: $(cat "$outdir/body.err")"

cat >"$outdir/state.curlee" <<'CURLEE'
static count: Int = 0;
fn set_count() -> Unit [ modifies count; ] { count = 1; return; }
CURLEE
cat >"$outdir/frame.curlee" <<'CURLEE'
import state as lib;
fn main() -> Int [ modifies; ] { lib.set_count(); return 0; }
CURLEE
if "$bin" check "$outdir/frame.curlee" >/dev/null 2>"$outdir/frame.err"; then
  fail "qualified call's transitive static write escaped the caller frame"
fi
grep -q "may write 'count'" "$outdir/frame.err" ||
  fail "missing qualified-call frame diagnostic: $(cat "$outdir/frame.err")"

mkdir -p "$outdir/pkg"
cp "$outdir/postlib.curlee" "$outdir/pkg/postlib.curlee"
cat >"$outdir/dotted.curlee" <<'CURLEE'
import pkg.postlib;
fn main() -> Int { let p: Int = pkg.postlib.positive(0); return pkg.postlib.need(p); }
CURLEE
"$bin" check "$outdir/dotted.curlee" >/dev/null 2>"$outdir/dotted.err" ||
  fail "fully-qualified imported contracts did not compose: $(cat "$outdir/dotted.err")"

cat >"$outdir/string_ok.curlee" <<'CURLEE'
fn echo(s: String) -> String { return s; }
fn main() -> Int { echo("test"); return 0; }
CURLEE
"$bin" check "$outdir/string_ok.curlee" >/dev/null 2>"$outdir/string_ok.err" ||
  fail "clause-free String function was rejected: $(cat "$outdir/string_ok.err")"

echo "PASS: imported and unsupported signature contracts fail or compose as expected"
