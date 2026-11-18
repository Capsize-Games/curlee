#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#
# code_standards_report.sh -- read-only status report for this repo's
# agent-facing code standards. It runs nothing that modifies the tree
# (no -i formatting, no --write-debt, no builds) and exits 1 when any
# enforced check fails.
#
# Standards sources (this repo):
#   CONTRIBUTING.md ("Code style", "Tests", coverage 100%)
#   .github/copilot-instructions.md (verification-first, scope, gates)
#   AGENTS.md (resource limits, 100% coverage gate, local-only hosting)
#   docs/quality-checks.md + quality.toml (Curlee checks + ledgers)
#   .clang-format / .clang-tidy (C++ style + lint)
#   scripts/quality_audit.py (C++ audit thresholds)
#   scripts/quality_gate.py (ratchet over changed files)
#   scripts/coverage.sh (100% line/function/branch gate)
# Fleet context: ~/Projects/hq/standards/CAPSIZE_PROJECT_STANDARDS.md,
#   ~/Projects/hq/agent-platform/SHARED_RULES.md and TESTING_STANDARD.md
#   (happy/sad/bad, real coverage; Curlee holds the stricter 100% bar).
#
# Usage: bash scripts/code_standards_report.sh [--help]

set -uo pipefail

cd "$(dirname "$0")/.."
ROOT="$PWD"

PASS=0
FAIL=0
SKIP=0

section() { printf '\n=== %s ===\n' "$1"; }
ok() { PASS=$((PASS + 1)); printf '[PASS] %s\n' "$1"; }
bad() { FAIL=$((FAIL + 1)); printf '[FAIL] %s\n' "$1"; }
skipped() { SKIP=$((SKIP + 1)); printf '[SKIP] %s\n' "$1"; }

if [[ "${1:-}" == "-h" || "${1:-}" == "--help" ]]; then
  sed -n '2,28p' "$0"
  exit 0
fi

printf 'Curlee code-standards status (read-only, no builds)\n'
printf 'Repo: %s\n' "$ROOT"

section "0. Git state"
printf 'branch: %s\n' "$(git branch --show-current 2>/dev/null)"
TRACKED_DIRTY="$(git status --short 2>/dev/null | grep -v '^??' || true)"
if [[ -z "$TRACKED_DIRTY" ]]; then
  ok "no modified tracked files"
else
  bad "tracked files have uncommitted changes:"
  printf '%s\n' "$TRACKED_DIRTY" | head -n 20
fi
printf 'untracked entries: %s\n' \
  "$(git status --short 2>/dev/null | grep -c '^??' || true)"
git log --oneline -3

section "1. C++ audit (advisory counts, thresholds enforced by gate)"
THRESHOLDS="$(python3 -c \
  "import sys; sys.path.insert(0, 'scripts'); \
import quality_audit; print(quality_audit.DEFAULT_THRESHOLDS)" \
  2>/dev/null || echo unavailable)"
printf 'thresholds: %s\n' "$THRESHOLDS"
AUDIT_JSON="$(mktemp)"
if python3 scripts/quality_audit.py --format json \
    --out "$AUDIT_JSON" >/dev/null 2>&1; then
  python3 - "$AUDIT_JSON" <<'EOF'
import json, sys
from collections import Counter
d = json.load(open(sys.argv[1]))
s = d["summary"]
print("files scanned: %(files_scanned)d, with violations: "
      "%(files_with_violations)d, total: %(total_violations)d" % s)
for rule, n in sorted(s["violations_by_rule"].items()):
  print(f"  {rule}: {n}")
EOF
  printf '(full per-file list in %s)\n' "$AUDIT_JSON"
else
  bad "quality_audit.py failed to run"
  rm -f "$AUDIT_JSON"
fi

section "2. C++ ratchet gate (enforced: changed files vs HEAD)"
GATE_OUT="$(mktemp)"
if python3 scripts/quality_gate.py --base HEAD \
    >"$GATE_OUT" 2>&1; then
  ok "$(cat "$GATE_OUT")"
else
  bad "quality gate regressed:"
  head -n 20 "$GATE_OUT"
fi
rm -f "$GATE_OUT"

section "3. Curlee checks (contracts/magic/sizes, ledger-bound)"
CQ_OUT="$(mktemp)"
if python3 scripts/curlee_quality/check.py all --report \
    >"$CQ_OUT" 2>&1; then
  ok "curlee_quality check.py all passes (ledgers match tree)"
else
  bad "curlee_quality check.py all failed"
fi
head -n 30 "$CQ_OUT"
rm -f "$CQ_OUT"
printf 'ledgers (may only shrink): '
wc -l < scripts/quality/contracts_debt.txt | tr -d ' '
printf 'contracts / '
wc -l < scripts/quality/magic_numbers_debt.txt | tr -d ' '
printf 'magic / '
wc -l < scripts/quality/size_debt.txt | tr -d ' '
printf 'sizes\n'

section "4. Assert inventory (CONTRIBUTING.md: reviewed invariants)"
AI_OUT="$(mktemp)"
if python3 scripts/assert_inventory.py >"$AI_OUT" 2>&1; then
  ok "assert inventory matches reviewed conditions"
else
  bad "assert inventory mismatch:"
  head -n 10 "$AI_OUT"
fi
rm -f "$AI_OUT"

section "5. Orphan goldens"
ORPH_OUT="$(mktemp)"
if python3 scripts/check_orphan_goldens.py >"$ORPH_OUT" 2>&1; then
  ok "no orphan golden/expected files"
  head -n 8 "$ORPH_OUT"
else
  bad "orphan golden check failed:"
  head -n 15 "$ORPH_OUT"
fi
rm -f "$ORPH_OUT"

section "6. clang-format (dry run, read-only)"
if ! command -v clang-format >/dev/null 2>&1; then
  skipped "clang-format not on PATH"
else
  COUNT="$(git ls-files '*.c' '*.cc' '*.cpp' '*.cxx' '*.h' '*.hh' \
    '*.hpp' '*.hxx' '*.ipp' | wc -l)"
  if [[ "$COUNT" -eq 0 ]]; then
    skipped "no C/C++ files tracked"
  else
    FMT_OUT="$(mktemp)"
    if git ls-files -z '*.c' '*.cc' '*.cpp' '*.cxx' '*.h' '*.hh' \
        '*.hpp' '*.hxx' '*.ipp' \
        | xargs -0 -r clang-format --dry-run --Werror \
        >"$FMT_OUT" 2>&1; then
      ok "clang-format clean ($COUNT files)"
    else
      bad "clang-format would reformat files in $COUNT-file set:"
      printf 'distinct files flagged: %s\n' "$(grep -E \
        "error: code should be clang-formatted" "$FMT_OUT" \
        | cut -d: -f1 | sort -u | wc -l)"
      printf 'tool: %s (version skew can flag the whole tree)\n' \
        "$(clang-format --version)"
      head -n 15 "$FMT_OUT"
    fi
    rm -f "$FMT_OUT"
  fi
fi

section "7. clang-tidy (heavy: not run here)"
if [[ -f build/linux-debug/compile_commands.json ]]; then
  printf 'compile_commands.json present; run when needed:\n'
  printf '  bash scripts/tidy.sh build/linux-debug\n'
else
  printf 'no compile_commands.json; configure first:\n'
  printf '  cmake --preset linux-debug\n'
fi
skipped "clang-tidy omitted (full-repo run is a heavy job)"

section "8. Coverage gate (100% line/function/branch)"
SUMMARY="build/coverage/coverage-summary.json"
if [[ -f "$SUMMARY" ]]; then
  printf 'report date: %s\n' "$(stat -c %y "$SUMMARY" 2>/dev/null)"
  python3 - "$SUMMARY" <<'EOF'
import json, sys
d = json.load(open(sys.argv[1]))
for m in ("line", "function", "branch"):
  print(f"{m}: {d[m+'_covered']}/{d[m+'_total']} "
        f"({d[m+'_percent']}%)")
EOF
  python3 - "$SUMMARY" <<'EOF' 2>/dev/null
import json, sys
d = json.load(open(sys.argv[1]))
assert d["line_percent"] == 100.0
assert d["function_percent"] == 100.0
assert d["branch_percent"] == 100.0
EOF
  if [[ $? -eq 0 ]]; then
    ok "last coverage report is 100% line/function/branch"
  else
    bad "last coverage report is below 100%"
  fi
  printf 're-run (heavy, guarded): '
  printf 'python3 scripts/run_limited.py bash scripts/coverage.sh\n'
else
  skipped "no build/coverage/coverage-summary.json yet"
  printf 'generate (heavy, guarded): '
  printf 'python3 scripts/run_limited.py bash scripts/coverage.sh\n'
fi

section "Summary"
printf 'PASS=%d FAIL=%d SKIP=%d\n' "$PASS" "$FAIL" "$SKIP"
if [[ "$FAIL" -gt 0 ]]; then
  printf 'result: FAIL (see sections marked [FAIL])\n'
  exit 1
fi
printf 'result: OK (no enforced check failed)\n'
