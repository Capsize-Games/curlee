#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."

# Usage:
#   scripts/tidy.sh [build_dir]                 full clang-tidy run
#   scripts/tidy.sh --dedupe-summary [build_dir]
#       Same run, but the report counts unique (check, file, line)
#       diagnostics instead of raw output lines: one source location
#       reached through several TUs is counted once, and the summary
#       prints per-check totals plus the unique-diagnostic grand total.
dedupe=0
if [[ "${1:-}" == "--dedupe-summary" ]]; then
  dedupe=1
  shift
fi

build_dir=${1:-build/linux-debug}

if ! command -v clang-tidy >/dev/null 2>&1; then
  echo "error: clang-tidy not found on PATH" >&2
  echo "install (ubuntu/debian): sudo apt-get install clang-tidy" >&2
  exit 1
fi

if [[ ! -f "${build_dir}/compile_commands.json" ]]; then
  echo "error: ${build_dir}/compile_commands.json not found" >&2
  echo "hint: run: cmake --preset linux-debug" >&2
  exit 1
fi

files=$(git ls-files '*.c' '*.cc' '*.cpp' '*.cxx')

if [[ -z "${files}" ]]; then
  echo "no C/C++ source files found to lint"
  exit 0
fi

echo "running clang-tidy using build dir: ${build_dir}"

if [[ "${dedupe}" -eq 1 ]]; then
  raw=$(mktemp)
  trap 'rm -f "${raw}"' EXIT
  # clang-tidy exits nonzero when it reports diagnostics; the summary is
  # the deliverable here, so do not fail on findings.
  echo "${files}" | xargs clang-tidy -p "${build_dir}" >"${raw}" 2>&1 || true
  echo "unique diagnostics by check (check | unique file:line locations):"
  grep -oE '^[^(]+:[0-9]+:[0-9]+: (warning|error): .* \[[a-z0-9.-]+\]$' "${raw}" \
    | sed -E 's/^([^:]+):([0-9]+):[0-9]+: (warning|error): .* \[([a-z0-9.-]+)\]$/\4|\1:\2/' \
    | sort -u \
    | awk -F'|' '{count[$1]++; total++} END {for (c in count) printf "%s %d\n", c, count[c]; printf "TOTAL_UNIQUE %d\n", total}' \
    | sort -k2 -nr
  raw_lines=$(wc -l <"${raw}")
  echo "raw output lines: ${raw_lines} (includes duplicates across TUs and notes)"
else
  echo "${files}" | xargs clang-tidy -p "${build_dir}"
fi

echo "done"
