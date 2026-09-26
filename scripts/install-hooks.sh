#!/bin/sh
# Install the commit hooks in the repository you run this from.
#
#   sh path/to/curlee/scripts/install-hooks.sh [--copy]
#
# Writes thin wrappers to <git dir>/curlee-hooks and sets core.hooksPath to
# that directory; the wrappers run the hooks of this Curlee checkout (or of
# $CURLEE_ROOT when set). With --copy the hooks themselves are copied
# instead, so they no longer follow this checkout. Nothing is written into
# the working tree.
set -eu
curlee=$(cd "$(dirname "$0")/.." && pwd)
git rev-parse --show-toplevel > /dev/null
dir=$(cd "$(git rev-parse --git-common-dir)" && pwd)/curlee-hooks
mkdir -p "$dir"
for hook in pre-commit commit-msg; do
  if [ "${1:-}" = "--copy" ]; then
    cp "$curlee/scripts/hooks/$hook" "$dir/$hook"
    cp "$curlee/scripts/hooks/curlee-root.sh" "$dir/curlee-root.sh"
  else
    {
      echo '#!/bin/sh'
      echo "CURLEE_ROOT=\${CURLEE_ROOT:-$curlee}"
      echo 'export CURLEE_ROOT'
      echo "exec \"\$CURLEE_ROOT/scripts/hooks/$hook\" \"\$@\""
    } > "$dir/$hook"
  fi
  chmod +x "$dir/$hook"
done
git config core.hooksPath "$dir"
echo "hooks installed in $dir"
