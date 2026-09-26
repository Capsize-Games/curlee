"""The per-item ceiling on the size of functions, files and lines."""
from pathlib import Path

from ..ledger import load_counts, write_lines


def load_ceiling(path: Path) -> dict[str, int]:
    """`<name> <lines>` lines, the lines being the last word."""
    return load_counts(path, count_first=False)


def write_ceiling(path: Path, sizes: dict[str, int]) -> None:
    """Write the entries sorted by name."""
    write_lines(path, [f"{name} {n}" for name, n in sorted(sizes.items())])


def problems(
    sizes: dict[str, int], ceiling: dict[str, int], ledger: Path
) -> list[str]:
    """Items over their ceiling, and ceilings that can be lowered."""
    found = []
    for name in sorted(sizes.keys() | ceiling.keys()):
        now = sizes.get(name, 0)
        allowed = ceiling.get(name, 0)
        if now > allowed:
            found.append(
                f"{name}: {now} lines, over its limit"
                + (f" of {allowed}" if allowed else "")
            )
        elif now < allowed:
            found.append(
                f"{name}: down to {now}; lower or remove its entry in "
                f"{ledger.as_posix()} (was {allowed})"
            )
    return found
