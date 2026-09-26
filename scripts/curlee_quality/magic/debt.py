"""The per-file ceiling on disallowed numeric literals."""
from pathlib import Path

from ..ledger import load_counts, write_lines


def load_debt(path: Path) -> dict[str, int]:
    """`count path` lines; a missing file is an empty ceiling."""
    return load_counts(path, count_first=True)


def write_debt(path: Path, counts: dict[str, int]) -> None:
    """Write `count path` lines sorted by path."""
    write_lines(path, [f"{n} {name}" for name, n in sorted(counts.items())])


def problems(
    counts: dict[str, int], debt: dict[str, int], ledger: Path
) -> list[str]:
    """Files over their ceiling, and ceilings that can be lowered."""
    found = []
    for name in sorted(counts.keys() | debt.keys()):
        now = counts.get(name, 0)
        ceiling = debt.get(name, 0)
        if now > ceiling:
            found.append(
                f"{name}: {now} numeric literals, at most {ceiling} "
                "allowed; name them with a const"
            )
        elif now < ceiling:
            found.append(
                f"{name}: down to {now}; lower its entry in "
                f"{ledger.as_posix()} from {ceiling}"
            )
    return found
