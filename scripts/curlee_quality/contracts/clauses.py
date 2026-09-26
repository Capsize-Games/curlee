"""Contract clauses that repeat on many functions."""
from collections import Counter

from .tree import Tree

THRESHOLD = 5


def repeated(tree: Tree) -> list[tuple[str, int]]:
    """Clause texts on THRESHOLD or more functions, most common first."""
    counts = Counter(
        " ".join(clause.text.split())
        for funcs in tree.values()
        for func in funcs
        for clause in func.clauses
    )
    common = [(t, n) for t, n in counts.items() if n >= THRESHOLD]
    return sorted(common, key=lambda item: (-item[1], item[0]))
