"""The contract check: vacuous clauses and the debt list."""
import sys
from pathlib import Path

from ..config import Config
from .clauses import THRESHOLD, repeated
from .debt import load_debt, uncovered, write_debt
from .tree import Tree, parse_tree
from .vacuity import vacuity


def vacuous_problems(tree: Tree) -> list[str]:
    """Clauses that say nothing next to clauses that do. A function with
    only such clauses has no contract and belongs on the debt list."""
    return [
        f"{path}:{func.line}: {func.name}: {clause.kind} "
        f"`{clause.text}`: {reason}"
        for path, funcs in sorted(tree.items())
        for func in funcs
        if func.has_contract
        for clause in func.clauses
        if (reason := vacuity(clause))
    ]


def debt_problems(tree: Tree, debt: set[str]) -> list[str]:
    now = uncovered(tree)
    missing = sorted(now - debt)
    stale = sorted(debt - now)
    return [f"no contract, not in the debt list: {e}" for e in missing] + [
        f"in the debt list but has a contract now: {e}" for e in stale
    ]


def summary(tree: Tree, debt: set[str]) -> str:
    total = sum(len(funcs) for funcs in tree.values())
    covered = total - len(uncovered(tree))
    percent = 100 * covered // total if total else 100
    return (
        f"functions {total}, with contracts {covered} ({percent}%), "
        f"in the debt list {len(debt)}"
    )


def report(tree: Tree) -> str:
    counts = {
        path: sum(not func.has_contract for func in funcs)
        for path, funcs in tree.items()
    }
    lines = ["functions without a contract, by file:"] + [
        f"  {count:4}  {path}"
        for path, count in sorted(counts.items(), key=lambda i: (-i[1], i[0]))
        if count
    ]
    lines.append(f"clause texts on {THRESHOLD} or more functions:")
    lines += [f"  {n:4}  {text}" for text, n in repeated(tree)]
    return "\n".join(lines)


def run(root: Path, config: Config, show: bool, write: bool) -> int:
    """Check the contracts; with `write`, rewrite the debt list."""
    tree = parse_tree(root, config)
    if write:
        write_debt(root / config.contracts_ledger, uncovered(tree))
        return 0
    debt = load_debt(root / config.contracts_ledger)
    print(summary(tree, debt))
    if show:
        print(report(tree))
    problems = vacuous_problems(tree) + debt_problems(tree, debt)
    if problems:
        print("\n".join(problems), file=sys.stderr)
    return 1 if problems else 0
