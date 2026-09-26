"""Ledger files: sorted lines with `#` comments, a missing file is empty."""
from pathlib import Path


def read_lines(path: Path) -> list[str]:
    """The entries of a ledger file, without blanks and comments."""
    if not path.exists():
        return []
    lines = (x.strip() for x in path.read_text("utf-8").splitlines())
    return [x for x in lines if x and not x.startswith("#")]


def write_lines(path: Path, lines: list[str]) -> None:
    """Write the lines, one per line, creating the directory."""
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("".join(f"{x}\n" for x in lines), encoding="utf-8")


def load_counts(path: Path, count_first: bool) -> dict[str, int]:
    """`count name` lines, or `name count` when `count_first` is false."""
    entries: dict[str, int] = {}
    for line in read_lines(path):
        if count_first:
            count, name = line.split(" ", 1)
        else:
            name, count = line.rsplit(" ", 1)
        entries[name] = int(count)
    return entries
