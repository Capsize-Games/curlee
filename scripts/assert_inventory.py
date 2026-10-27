#!/usr/bin/env python3
"""Require every production C++ assert to match a reviewed invariant."""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import sys
from pathlib import Path

from quality_lex import code_mask

ASSERT = re.compile(r"(?<![\w])assert(?:[ \t]|\\\r?\n)*\(")
MARKER = re.compile(r"\s*// ASSERT_INVARIANT: ([a-z0-9.-]+)\s*")
SOURCE_SUFFIXES = {
    ".cc",
    ".cpp",
    ".cxx",
    ".h",
    ".hh",
    ".hpp",
    ".hxx",
    ".inc",
    ".inl",
    ".ipp",
}


def assert_expressions(mask: str, text: str, open_paren: int) -> tuple[str, str] | None:
    depth = 0
    for index in range(open_paren, len(mask)):
        if mask[index] == "(":
            depth += 1
        elif mask[index] == ")":
            depth -= 1
            if depth == 0:
                normalized = "".join(mask[open_paren + 1:index].split())
                exact = text[open_paren + 1:index].strip()
                return normalized, exact
    return None


def inspect(root: Path, inventory_path: Path) -> list[str]:
    try:
        inventory = json.loads(inventory_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        return [f"cannot read assert inventory: {error}"]
    if not isinstance(inventory, dict):
        return ["assert inventory must be a JSON object keyed by invariant ID"]

    seen: dict[str, tuple[str, int]] = {}
    errors: list[str] = []
    production_roots = [root / "src", root / "include"]
    missing_roots = [str(path) for path in production_roots if not path.is_dir()]
    if missing_roots:
        return [f"production source directory does not exist: {path}" for path in missing_roots]
    for production_root in production_roots:
        for path in sorted(production_root.rglob("*")):
            if not path.is_file() or path.suffix not in SOURCE_SUFFIXES:
                continue
            text = path.read_text(encoding="utf-8", errors="replace")
            mask = code_mask(text)
            lines = text.splitlines()
            relative = path.relative_to(root).as_posix()
            for match in ASSERT.finditer(mask):
                line = mask.count("\n", 0, match.start()) + 1
                marker_line = lines[line - 2] if line >= 2 else ""
                marker = MARKER.fullmatch(marker_line)
                if marker is None:
                    errors.append(
                        f"{relative}:{line}: assert lacks preceding ASSERT_INVARIANT marker"
                    )
                    continue
                invariant_id = marker.group(1)
                if invariant_id in seen:
                    previous_path, previous_line = seen[invariant_id]
                    errors.append(
                        f"{relative}:{line}: duplicate invariant ID {invariant_id} "
                        f"(also {previous_path}:{previous_line})"
                    )
                    continue
                seen[invariant_id] = (relative, line)
                open_paren = mask.find("(", match.start(), match.end())
                expressions = assert_expressions(mask, text, open_paren)
                if expressions is None:
                    errors.append(f"{relative}:{line}: unterminated assert expression")
                    continue
                expression, exact_expression = expressions
                record = inventory.get(invariant_id)
                if not isinstance(record, dict):
                    errors.append(f"{relative}:{line}: unreviewed assert ID {invariant_id}")
                    continue
                if record.get("file") != relative:
                    errors.append(
                        f"{relative}:{line}: {invariant_id} inventory file mismatch "
                        f"({record.get('file')!r})"
                    )
                if record.get("expression") != expression:
                    errors.append(
                        f"{relative}:{line}: {invariant_id} expression changed; "
                        f"inventory has {record.get('expression')!r}, source has {expression!r}"
                    )
                exact_hash = hashlib.sha256(exact_expression.encode("utf-8")).hexdigest()
                if record.get("sha256") != exact_hash:
                    errors.append(
                        f"{relative}:{line}: {invariant_id} exact condition changed; "
                        "refresh its reviewed sha256 after review"
                    )
                if not isinstance(record.get("justification"), str) or not record[
                    "justification"
                ].strip():
                    errors.append(f"{relative}:{line}: {invariant_id} lacks a justification")

    for invariant_id in sorted(set(inventory) - set(seen)):
        errors.append(f"inventory entry {invariant_id} has no matching production assert")
    return errors


def main() -> int:
    default_root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=default_root)
    parser.add_argument(
        "--inventory",
        type=Path,
        default=Path(__file__).resolve().with_name("assert_inventory.json"),
    )
    args = parser.parse_args()
    errors = inspect(args.root.resolve(), args.inventory.resolve())
    if errors:
        for error in errors:
            print(f"assert-inventory: {error}", file=sys.stderr)
        return 1
    print("assert-inventory: all production asserts match reviewed invariants")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
