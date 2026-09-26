"""Count the numeric literals in function bodies and contracts."""
import re
from collections import Counter

from ..contracts.function import Function
from ..contracts.tree import Tree

_LITERAL = re.compile(r"(?<![\w.])(?:0[xX][0-9A-Fa-f_]+|\d[\d_]*)(?![\w.])")


def value(text: str) -> int:
    """The number a literal denotes."""
    digits = text.replace("_", "")
    if digits[:2].lower() == "0x":
        return int(digits, 16)
    return int(digits, 10)


def literals(func: Function, allowed: frozenset[int]) -> list[str]:
    """The literals of a function that are not on the allowed list."""
    texts = [func.body] + [clause.text for clause in func.clauses]
    return [
        found.group()
        for text in texts
        for found in _LITERAL.finditer(text)
        if value(found.group()) not in allowed
    ]


def count_by_file(tree: Tree, allowed: frozenset[int]) -> dict[str, int]:
    """Disallowed literals per file, for the files that have any."""
    counts = {
        path: sum(len(literals(func, allowed)) for func in funcs)
        for path, funcs in tree.items()
    }
    return {path: n for path, n in counts.items() if n}


def common_values(
    tree: Tree, allowed: frozenset[int], limit: int
) -> list[tuple[int, int]]:
    """The `limit` most used disallowed numbers as (value, uses)."""
    counter = Counter(
        value(text)
        for funcs in tree.values()
        for func in funcs
        for text in literals(func, allowed)
    )
    return counter.most_common(limit)
