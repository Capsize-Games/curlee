#!/bin/sh
# Print the Curlee checkout that holds scripts/curlee_quality, or nothing.
# Looks at $CURLEE_ROOT, then at `curlee_root` under `[hooks]` in the
# repository's quality.toml (a path from the repository root), then at the
# repository itself. Usage: curlee-root.sh REPOSITORY_ROOT
repo=$1
found=${CURLEE_ROOT:-}
if [ -z "$found" ] && [ -f "$repo/quality.toml" ]; then
  found=$(python3 - "$repo" <<'PY'
import sys, tomllib
from pathlib import Path

repo = Path(sys.argv[1])
data = tomllib.loads((repo / "quality.toml").read_text(encoding="utf-8"))
key = data.get("hooks", {}).get("curlee_root", "")
print((repo / key).resolve() if key else "")
PY
  )
fi
[ -n "$found" ] || found=$repo
[ -f "$found/scripts/curlee_quality/check.py" ] && printf '%s\n' "$found"
exit 0
