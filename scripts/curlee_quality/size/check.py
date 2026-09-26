"""The size check: functions, files and lines against a ceiling."""
import sys
from pathlib import Path

from ..config import Config
from ..contracts.tree import parse_tree
from .ceiling import load_ceiling, problems, write_ceiling
from .measure import oversize

REPORT_ROWS = 15


def report(sizes: dict[str, int]) -> str:
    largest = sorted(sizes.items(), key=lambda item: (-item[1], item[0]))
    lines = [f"{len(sizes)} items over their limit; the largest:"]
    lines += [f"  {n:5}  {name}" for name, n in largest[:REPORT_ROWS]]
    return "\n".join(lines)


def run(root: Path, config: Config, show: bool, write: bool) -> int:
    """Check the sizes; with `write`, rewrite the ceiling."""
    sizes = oversize(root, parse_tree(root, config), config)
    ledger = config.sizes_ledger
    if write:
        write_ceiling(root / ledger, sizes)
        return 0
    found = problems(sizes, load_ceiling(root / ledger), ledger)
    print(f"{len(sizes)} functions, files and line counts over their limit")
    if show:
        print(report(sizes))
    if found:
        print("\n".join(found), file=sys.stderr)
    return 1 if found else 0
