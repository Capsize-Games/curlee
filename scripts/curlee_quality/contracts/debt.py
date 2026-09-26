"""The list of functions that still lack a contract."""
from pathlib import Path

from ..ledger import read_lines, write_lines
from .tree import Tree


def uncovered(tree: Tree) -> set[str]:
    """`path::function` for every function without a contract."""
    return {
        f"{path}::{func.name}"
        for path, funcs in tree.items()
        for func in funcs
        if not func.has_contract
    }


def load_debt(path: Path) -> set[str]:
    """Entries of the debt file; a missing file is an empty list."""
    return set(read_lines(path))


def write_debt(path: Path, entries: set[str]) -> None:
    """Write the entries sorted, one per line."""
    write_lines(path, sorted(entries))
