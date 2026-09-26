"""The magic-number check: literals against a per-file ceiling."""
import sys
from pathlib import Path

from ..config import Config
from ..contracts.tree import Tree, parse_tree
from .debt import load_debt, problems, write_debt
from .scan import common_values, count_by_file

REPORT_ROWS = 15


def report(tree: Tree, counts: dict[str, int], config: Config) -> str:
    worst = sorted(counts.items(), key=lambda item: (-item[1], item[0]))
    lines = ["files with the most numeric literals:"]
    lines += [f"  {n:5}  {name}" for name, n in worst[:REPORT_ROWS]]
    lines.append("numbers used most:")
    lines += [
        f"  {uses:5}  {number}"
        for number, uses in common_values(tree, config.allowed, REPORT_ROWS)
    ]
    return "\n".join(lines)


def run(root: Path, config: Config, show: bool, write: bool) -> int:
    """Check the literals; with `write`, rewrite the ceiling."""
    tree = parse_tree(root, config)
    counts = count_by_file(tree, config.allowed)
    ledger = config.magic_ledger
    if write:
        write_debt(root / ledger, counts)
        return 0
    debt = load_debt(root / ledger)
    print(f"numeric literals {sum(counts.values())} in {len(counts)} files")
    if show:
        print(report(tree, counts, config))
    found = problems(counts, debt, ledger)
    if found:
        print("\n".join(found), file=sys.stderr)
    return 1 if found else 0
