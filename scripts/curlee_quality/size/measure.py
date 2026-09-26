"""Measure functions, files and lines against the size limits."""
from pathlib import Path

from ..config import Config, is_excluded
from ..contracts.tree import Tree


def source_files(root: Path, config: Config) -> list[Path]:
    """The source files of the repository that the limits apply to."""
    return sorted(
        path
        for name in config.dirs
        for path in (root / name).rglob("*")
        if path.suffix in config.suffixes
        and not is_excluded(path.relative_to(root), config.exclude)
    )


def function_sizes(tree: Tree, config: Config) -> dict[str, int]:
    """`function path::name` -> lines, for Curlee functions over."""
    return {
        f"function {path}::{func.name}": func.body_lines
        for path, funcs in tree.items()
        for func in funcs
        if func.body_lines > config.function_lines
    }


def _lines(root: Path, config: Config) -> list[tuple[Path, list[str]]]:
    return [
        (path, path.read_text("utf-8").splitlines())
        for path in source_files(root, config)
    ]


def file_sizes(root: Path, config: Config) -> dict[str, int]:
    """`file path` -> lines, for source files over the limit."""
    sizes = {
        f"file {path.relative_to(root).as_posix()}": len(lines)
        for path, lines in _lines(root, config)
    }
    return {n: v for n, v in sizes.items() if v > config.file_lines}


def long_lines(root: Path, config: Config) -> dict[str, int]:
    """`long-lines path` -> lines over the width, for files with any."""
    counts = {
        f"long-lines {path.relative_to(root).as_posix()}": sum(
            len(line) > config.line_chars for line in lines
        )
        for path, lines in _lines(root, config)
    }
    return {name: n for name, n in counts.items() if n}


def oversize(root: Path, tree: Tree, config: Config) -> dict[str, int]:
    """Every function, file and set of lines over its limit."""
    return {
        **function_sizes(tree, config),
        **file_sizes(root, config),
        **long_lines(root, config),
    }
