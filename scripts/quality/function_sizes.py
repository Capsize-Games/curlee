#!/usr/bin/env python3
"""Report oversized C++ functions using a real parser (tree-sitter).

Unlike the brace-counting heuristic in quality_audit.py, this walks the
actual AST, so nested lambdas, comments with braces, and forward
declarations cannot confuse it. Used to drive phase-2 (function-size)
cleanup; requires the `tree_sitter` + `tree_sitter_cpp` packages.

Usage:
    python3 scripts/quality/function_sizes.py [--limit 60] [paths...]
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

try:
    from tree_sitter import Language, Parser
    import tree_sitter_cpp
except ImportError:  # pragma: no cover - tooling dependency
    print(
        "tree-sitter not installed; run:\n"
        "  python3 -m venv ~/.venvs/curlee-tools && "
        "~/.venvs/curlee-tools/bin/pip install tree_sitter tree_sitter_cpp",
        file=sys.stderr,
    )
    raise SystemExit(2)

SUFFIXES = (".cpp", ".cc", ".cxx", ".h", ".hpp", ".hh", ".hxx", ".ipp")

FUNC_NODES = {
    "function_definition",
    "lambda_expression",
}


def make_parser() -> Parser:
    return Parser(Language(tree_sitter_cpp.language()))


def is_code_line(raw: bytes) -> bool:
    stripped = raw.strip()
    if not stripped:
        return False
    if stripped.startswith(b"//") or stripped.startswith(b"/*"):
        return False
    return True


def code_lines(src: bytes, start_byte: int, end_byte: int) -> int:
    segment = src[start_byte:end_byte]
    return sum(1 for line in segment.splitlines() if is_code_line(line))


def node_name(node, src: bytes) -> str:
    decl = node.child_by_field_name("declarator")
    if decl is None:
        return "<lambda>" if node.type == "lambda_expression" else "<anon>"
    while decl is not None and decl.type not in ("identifier", "field_identifier"):
        nxt = decl.child_by_field_name("declarator")
        if nxt is None:
            break
        decl = nxt
    if decl is None:
        return "<anon>"
    return src[decl.start_byte : decl.end_byte].decode("utf-8", "replace")


def walk_functions(node, out):
    if node.type in FUNC_NODES:
        out.append(node)
    for child in node.children:
        walk_functions(child, out)


def scan(path: Path, limit: int):
    src = path.read_bytes()
    tree = make_parser().parse(src)
    funcs = []
    walk_functions(tree.root_node, funcs)
    rows = []
    for node in funcs:
        n = code_lines(src, node.start_byte, node.end_byte)
        if n > limit:
            rows.append(
                (
                    n,
                    node.start_point[0] + 1,
                    node.end_point[0] + 1,
                    node_name(node, src),
                )
            )
    return rows


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--limit", type=int, default=60)
    ap.add_argument("paths", nargs="*", default=[])
    args = ap.parse_args()

    roots = [Path(p) for p in args.paths] or [Path("src")]
    files = []
    for root in roots:
        if root.is_file() and root.suffix in SUFFIXES:
            files.append(root)
        elif root.is_dir():
            files.extend(
                f for f in root.rglob("*") if f.suffix in SUFFIXES and f.is_file()
            )

    total = 0
    all_rows = []
    for path in sorted(files):
        for n, s, e, name in scan(path, args.limit):
            all_rows.append((n, path, s, e, name))
            total += 1
    all_rows.sort(reverse=True)
    for n, path, s, e, name in all_rows:
        print(f"{n:>5}  {path}:{s}-{e}  {name}")
    print(f"\n{total} functions over {args.limit} code lines", file=sys.stderr)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
