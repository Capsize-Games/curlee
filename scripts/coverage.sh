#!/usr/bin/env bash
set -euo pipefail

preset="linux-debug-coverage"
# Release blocking gate: 100% line, branch and function coverage of the counted set (GCOVR_EXCL markers + throw/unreachable branch exclusions).
fail_under="100"
fail_under_branch="100"
fail_under_function="100"
out_dir="build/coverage"
exclude_throw_branches=1
exclude_unreachable_branches=1
# Drop gcov noise without hiding real code: lines that look like non-code
# (brace/comment-only) and function-definition lines. Enabled by default;
# pass --include-noncode-lines / --include-function-lines to count them.
# These only shrink the counted totals; they never exclude a statement.
exclude_noncode_lines=1
exclude_function_lines=1

usage() {
  cat <<'EOF'
Usage: scripts/coverage.sh [--preset <cmake-preset>] [--out <dir>] [--fail-under <percent>] [--no-fail]
                           [--fail-under-branch <percent>] [--fail-under-function <percent>]
                           [--include-throw-branches] [--include-unreachable-branches]
                           [--include-noncode-lines] [--include-function-lines]

Builds + runs tests under coverage instrumentation, then prints a coverage summary.

Defaults:
  --preset      linux-debug-coverage
  --out         build/coverage
  --fail-under  100
  --fail-under-branch 100
  --fail-under-function 100

Notes:
  --fail-under is line coverage; branch and function gates default to
  100 as well. Pass --no-fail for an informational run (used by the
  ratchet, which compares uncovered counts against its own baseline).

  gcovr runs with --exclude-noncode-lines and --exclude-function-lines
  when the installed gcovr supports them (probed via gcovr --help, so
  older gcovr still works). Either flag shrinks the counted totals
  without excluding statements; the lcov fallback has no equivalent
  and therefore reports slightly larger totals. If the gcovr totals
  move, refresh the ratchet baseline once with
  coverage_gate.py --update-baseline after a full run.

Requires one of:
  - gcovr (recommended), or
  - lcov + genhtml

Examples:
  bash scripts/coverage.sh
  bash scripts/coverage.sh --fail-under 95
  bash scripts/coverage.sh --no-fail
  bash scripts/coverage.sh --include-throw-branches
EOF
}

no_fail=0

while [[ $# -gt 0 ]]; do
  case "$1" in
    --preset)
      preset="$2"; shift 2 ;;
    --out)
      out_dir="$2"; shift 2 ;;
    --fail-under)
      fail_under="$2"; shift 2 ;;
    --fail-under-branch)
      fail_under_branch="$2"; shift 2 ;;
    --fail-under-function)
      fail_under_function="$2"; shift 2 ;;
    --no-fail)
      no_fail=1; shift ;;
    --include-throw-branches)
      exclude_throw_branches=0; shift ;;
    --include-unreachable-branches)
      exclude_unreachable_branches=0; shift ;;
    --include-noncode-lines)
      exclude_noncode_lines=0; shift ;;
    --include-function-lines)
      exclude_function_lines=0; shift ;;
    -h|--help)
      usage; exit 0 ;;
    *)
      echo "Unknown arg: $1" >&2
      usage
      exit 2
      ;;
  esac
done

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$repo_root"

# Record the exclusion-marker count next to the coverage report so marker
# creep is visible in CI artifacts (issue #249). Fails on unpaired or
# unjustified markers before the expensive build starts.
python3 scripts/coverage_exclusions.py \
  --json-out "$out_dir/exclusion-markers.json"

cmake --preset "$preset"
cmake --build --preset "$preset"

# Ensure we don't pick up stale profiling data from previous builds/tests.
# This avoids gcov/gcovr failures on old .gcda files for targets that no longer exist
# or whose sources moved.
build_dir="$repo_root/build/${preset}"
find "$build_dir" -name '*.gcda' -delete 2>/dev/null || true
find "$build_dir" -name '*.gcov' -delete 2>/dev/null || true

ctest --preset "$preset" --output-on-failure

mkdir -p "$out_dir"

# Try gcovr first.
if command -v gcovr >/dev/null 2>&1; then
  # Clean previous reports (but keep directory).
  rm -f "$out_dir"/coverage.* || true

  # Notes:
  # - root = repo root
  # - object-directory = preset build dir
  # - exclude build/ and any third_party-style dirs (none currently)
  # build_dir defined above

  # CMake compiler-id objects can emit .gcno/.gcda files that don't map back to
  # stable sources, which causes noisy gcovr warnings/errors.
  find "$build_dir/CMakeFiles" -path '*/CompilerIdCXX/*' \( -name '*.gcno' -o -name '*.gcda' \) -delete 2>/dev/null || true

  # Clean up stale per-target object dirs left behind by removed or renamed
  # targets (e.g. the pre-object-library layout, which orphaned whole
  # target dirs). Their leftover .gcno files would otherwise merge into the
  # report with zero counts and fake misses. A target dir is live when its
  # executable sits at the build root, or when the target still exists in
  # the ninja graph (this keeps OBJECT libraries, which link no binary of
  # their own). Only truly stale dirs are removed.
  ninja_targets="$(mktemp)"
  ninja -C "$build_dir" -t targets all 2>/dev/null | cut -d: -f1 | sort -u > "$ninja_targets" || true
  while IFS= read -r -d '' d; do
    target="$(basename "$d" .dir)"
    if [[ ! -f "$build_dir/$target" && ! -f "$build_dir/$target.exe" ]] && ! grep -qxF "$target" "$ninja_targets"; then
      echo "coverage: removing stale target dir $d" >&2
      rm -rf "$d" 2>/dev/null || true
    fi
  done < <(find "$build_dir/CMakeFiles" -maxdepth 2 -type d -name '*.dir' -print0 2>/dev/null || true)
  rm -f "$ninja_targets"

  args=(
    --root "$repo_root"
    --object-directory "$build_dir"
    # Focus on production code coverage (tests are just coverage drivers).
    --filter '^src/'
    --filter '^include/'
    # Exclude build artifacts (including CMake compiler-id objects that gcovr can
    # fail to resolve back to sources).
    --exclude '^build/'
    --exclude '^tests/'
    --exclude '^examples/'
    --exclude '^scripts/'
    --exclude '^cmake/'
    --exclude '^wiki/'
    --exclude ".*${build_dir}/CMakeFiles/.*"
    --gcov-ignore-errors no_working_dir_found
    --merge-mode-functions merge-use-line-min
    --print-summary
    --txt
    --txt-metric branch
    --json-summary "$out_dir/coverage-summary.json"
    --output "$out_dir/coverage.txt"
    --html-details "$out_dir/coverage.html"
  )

  if [[ $exclude_throw_branches -eq 1 ]]; then
    args+=(--exclude-throw-branches)
  fi

  if [[ $exclude_unreachable_branches -eq 1 ]]; then
    args+=(--exclude-unreachable-branches)
  fi

  # Feature-probe gcovr so an older gcovr without these flags still
  # runs: the noise filter is best-effort, never a hard dependency.
  gcovr_help="$(gcovr --help 2>&1 || true)"
  if [[ $exclude_noncode_lines -eq 1 ]]; then
    if grep -q -- '--exclude-noncode-lines' <<<"$gcovr_help"; then
      args+=(--exclude-noncode-lines)
    else
      echo "note: gcovr lacks --exclude-noncode-lines; counting non-code lines" >&2
    fi
  fi

  if [[ $exclude_function_lines -eq 1 ]]; then
    if grep -q -- '--exclude-function-lines' <<<"$gcovr_help"; then
      args+=(--exclude-function-lines)
    else
      echo "note: gcovr lacks --exclude-function-lines; counting function lines" >&2
    fi
  fi

  # gcov can emit negative branch counts (GCC bug 68080). gcovr then
  # raises before deleting its *.gcov files and retries in parent
  # directories, leaking *.gcov sets above the repo (seen under ~ in
  # Nov 2026) and silently dropping the affected file from the report.
  # Warn-and-continue keeps the file counted and lets gcovr clean up.
  if grep -q -- '--gcov-ignore-parse-errors' <<<"$gcovr_help"; then
    args+=(--gcov-ignore-parse-errors negative_hits.warn_once_per_file)
  fi

  if [[ $no_fail -eq 0 ]]; then
    args+=(--fail-under-line "$fail_under")

    if [[ -n "$fail_under_branch" ]]; then
      args+=(--fail-under-branch "$fail_under_branch")
    fi

    if [[ -n "$fail_under_function" ]]; then
      args+=(--fail-under-function "$fail_under_function")
    fi
  fi

  gcovr_status=0
  gcovr "${args[@]}" || gcovr_status=$?

  # Final guard: remove any *.gcov gcovr left behind (it skips cleanup
  # when a TU fails to parse; see the negative_hits note above).
  find "$build_dir" -name '*.gcov' -delete 2>/dev/null || true
  find "$repo_root" -maxdepth 1 -name '*.gcov' -delete 2>/dev/null || true
  if [[ $gcovr_status -ne 0 ]]; then
    exit "$gcovr_status"
  fi

  # gcovr enforces its own --fail-under thresholds above; validate the
  # summary the ratchet reads, and reject a rounded 100% that still
  # leaves counted units uncovered.
  if [[ $no_fail -eq 0 ]]; then
    python3 - "$out_dir/coverage-summary.json" "$fail_under" \
      "$fail_under_function" "$fail_under_branch" <<'EOF'
import json
import sys

_, summary_path, line_min, function_min, branch_min = sys.argv
expected = {
    "line": float(line_min),
    "function": float(function_min),
    "branch": float(branch_min),
}
try:
    with open(summary_path, encoding="utf-8") as handle:
        summary = json.load(handle)
except (OSError, ValueError) as error:
    print(f"FAIL: cannot read coverage summary: {error}", file=sys.stderr)
    raise SystemExit(1)
for label, minimum in expected.items():
    covered = summary.get(f"{label}_covered")
    total = summary.get(f"{label}_total")
    percent = summary.get(f"{label}_percent")
    if not isinstance(covered, int) or not isinstance(total, int):
        print(f"FAIL: {label} coverage missing from summary", file=sys.stderr)
        raise SystemExit(1)
    if not isinstance(percent, (int, float)) or percent < minimum:
        print(f"FAIL: {label} coverage {percent}% < {minimum:g}%",
              file=sys.stderr)
        raise SystemExit(1)
    if minimum == 100 and covered != total:
        print(f"FAIL: {label} coverage {percent}% but not all counts covered",
              file=sys.stderr)
        raise SystemExit(1)
EOF
  fi

  echo ""
  echo "Coverage report: $out_dir/coverage.html"
  echo "Coverage summary: $out_dir/coverage.txt"
  exit 0
fi

# Fallback: lcov/genhtml
if command -v lcov >/dev/null 2>&1 && command -v genhtml >/dev/null 2>&1; then
  build_dir="$repo_root/build/${preset}"

  lcov --capture --directory "$build_dir" --output-file "$out_dir/coverage.info" >/dev/null
  lcov --remove "$out_dir/coverage.info" "/usr/*" "$repo_root/build/*" --output-file "$out_dir/coverage.filtered.info" >/dev/null
  genhtml "$out_dir/coverage.filtered.info" --output-directory "$out_dir/html" >/dev/null

  # Take one summary pass and reuse it for the JSON and the thresholds
  # below. lcov prints one row per metric, e.g.
  # "lines......: 91.8% (18418 of 20053 lines)".
  summary="$(lcov --summary "$out_dir/coverage.filtered.info")"
  printf '%s\n' "$summary" | tee "$out_dir/coverage.txt"

  line_pct="" line_covered="" line_total=""
  func_pct="" func_covered="" func_total=""
  branch_pct="" branch_covered="" branch_total=""

  # Row shape: "label....: PCT% (COVERED of TOTAL unit)".
  metric_re='^[[:space:]]*(lines|functions|branches)\.+:[[:space:]]*'
  metric_re+='([0-9]+(\.[0-9]+)?)%'
  metric_re+='[[:space:]]*\(([0-9]+)[[:space:]]+of[[:space:]]+([0-9]+)'

  while IFS= read -r row; do
    if [[ "$row" =~ $metric_re ]]; then
      case "${BASH_REMATCH[1]}" in
        lines) prefix=line ;;
        functions) prefix=func ;;
        branches) prefix=branch ;;
      esac
      printf -v "${prefix}_pct" '%s' "${BASH_REMATCH[2]}"
      printf -v "${prefix}_covered" '%s' "${BASH_REMATCH[4]}"
      printf -v "${prefix}_total" '%s' "${BASH_REMATCH[5]}"
    fi
  done <<<"$summary"

  # Same key set the gcovr branch writes, so the ratchet reads either tool.
  cat > "$out_dir/coverage-summary.json" <<EOF
{
  "line_covered": ${line_covered:-null},
  "line_total": ${line_total:-null},
  "line_percent": ${line_pct:-null},
  "function_covered": ${func_covered:-null},
  "function_total": ${func_total:-null},
  "function_percent": ${func_pct:-null},
  "branch_covered": ${branch_covered:-null},
  "branch_total": ${branch_total:-null},
  "branch_percent": ${branch_pct:-null}
}
EOF

  # One gate per metric: the row must be present, the percentage must
  # reach the threshold, and (for a 100 gate) every counted unit must be
  # covered, so a rounded 100% with uncovered units still fails.
  check_metric() {
    local label="$1" pct="$2" covered="$3" total="$4" min="$5"
    if [[ -z "$pct" ]]; then
      echo "FAIL: ${label} coverage missing from lcov summary" >&2
      exit 1
    fi
    awk -v pct="$pct" -v min="$min" 'BEGIN { exit !(pct+0 >= min+0) }' || {
      echo "FAIL: ${label} coverage ${pct}% < ${min}%" >&2
      exit 1
    }
    if [[ "$min" == "100" && "$covered" != "$total" ]]; then
      echo "FAIL: ${label} coverage ${pct}% but not all counts covered" >&2
      echo "      (${covered} of ${total})" >&2
      exit 1
    fi
  }

  if [[ $no_fail -eq 0 ]]; then
    check_metric "line" "$line_pct" "${line_covered:-}" "${line_total:-}" \
      "$fail_under"
    check_metric "function" "$func_pct" "${func_covered:-}" "${func_total:-}" \
      "$fail_under_function"
    check_metric "branch" "$branch_pct" "${branch_covered:-}" \
      "${branch_total:-}" "$fail_under_branch"
  fi

  echo ""
  echo "Coverage report: $out_dir/html/index.html"
  echo "Coverage summary: $out_dir/coverage.txt"
  exit 0
fi

echo "Neither gcovr nor (lcov+genhtml) is installed." >&2
echo "Install one of:" >&2
echo "  sudo apt-get update && sudo apt-get install -y gcovr" >&2
echo "  sudo apt-get update && sudo apt-get install -y lcov" >&2
exit 2
