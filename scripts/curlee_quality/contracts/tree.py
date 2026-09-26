"""The Curlee sources of a repository, parsed."""
from pathlib import Path

from ..config import Config, is_excluded
from .function import Function
from .parser import parse_curlee_file

CURLEE_SUFFIX = ".curlee"
Tree = dict[str, list[Function]]


def find_files(root: Path, config: Config) -> list[Path]:
    """Every `.curlee` file under the scanned directories."""
    return sorted(
        path
        for name in config.dirs
        for path in (root / name).rglob("*" + CURLEE_SUFFIX)
        if not is_excluded(path.relative_to(root), config.exclude)
    )


def parse_tree(root: Path, config: Config) -> Tree:
    """Functions per file, keyed by the file's path from the root."""
    return {
        path.relative_to(root).as_posix(): parse_curlee_file(path)
        for path in find_files(root, config)
    }
