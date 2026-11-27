#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# docs_build.sh — local reproduction of the Read the Docs / docs CI build.
#
# Usage: bash scripts/docs_build.sh
#
# Creates .venv-docs (via `uv venv` when uv is available, else python3 -m venv),
# installs the pinned dependencies from docs/requirements.txt, then runs
# `mkdocs build --strict` — the same gate as .github/workflows/docs.yml and
# RTD's fail_on_warning. The build log is echoed and a warning summary is
# printed honestly: pre-existing legacy links to files outside docs/ and to
# the frozen docs/archive/ snapshot are expected at `info` level (see the
# `validation:` block in mkdocs.yml); any WARNING lines are real regressions.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$repo_root"

venv_dir=".venv-docs"
requirements="docs/requirements.txt"

log() { printf '%s\n' "$*"; }

if command -v uv >/dev/null 2>&1; then
  if [ ! -x "$venv_dir/bin/mkdocs" ]; then
    log "creating $venv_dir with uv (python 3.12)"
    uv venv --python 3.12 "$venv_dir"
    log "installing pinned docs dependencies from $requirements"
    VIRTUAL_ENV="$repo_root/$venv_dir" uv pip install --python "$venv_dir/bin/python" -r "$requirements"
  else
    log "reusing existing $venv_dir (delete it to force a reinstall)"
  fi
else
  if [ ! -x "$venv_dir/bin/mkdocs" ]; then
    log "creating $venv_dir with python3 -m venv"
    python3 -m venv "$venv_dir"
    log "installing pinned docs dependencies from $requirements"
    "$venv_dir/bin/pip" install -r "$requirements"
  else
    log "reusing existing $venv_dir (delete it to force a reinstall)"
  fi
fi

log "mkdocs version: $("$venv_dir/bin/mkdocs" --version)"

build_log="$(mktemp)"
trap 'rm -f "$build_log"' EXIT

set +e
"$venv_dir/bin/mkdocs" build --strict 2>&1 | tee "$build_log"
build_rc=${PIPESTATUS[0]}
set -e

warnings="$(grep -c '^WARNING' "$build_log" || true)"
infos="$(grep -c '^INFO' "$build_log" || true)"
log ""
log "=== docs build summary ==="
log "exit code: $build_rc (0 = strict build passed)"
log "WARNING lines: $warnings"
log "INFO lines: $infos"
if [ "$warnings" -gt 0 ]; then
  log "--- WARNING lines ---"
  grep '^WARNING' "$build_log" || true
fi
log "site output: $repo_root/site/ (gitignored)"

exit "$build_rc"
