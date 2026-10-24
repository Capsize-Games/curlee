#!/usr/bin/env python3
"""Report coverage exclusion markers in production C++ sources."""

from __future__ import annotations

import re
import subprocess
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SOURCE_SUFFIXES = {".h", ".hpp", ".hh", ".hxx", ".ipp", ".c", ".cc", ".cpp", ".cxx"}
MARKER = re.compile(
    r"GCOVR_EXCL_(?:LINE|BR_LINE|BRANCH|START|STOP|BR_START|BR_STOP)\b"
)
RANGE_MARKERS = {
    "GCOVR_EXCL_START": "GCOVR_EXCL_STOP",
    "GCOVR_EXCL_BR_START": "GCOVR_EXCL_BR_STOP",
}


def unpaired_marker_errors(path: str, text: str) -> list[str]:
    stacks: dict[str, list[int]] = {marker: [] for marker in RANGE_MARKERS}
    stops = {stop: start for start, stop in RANGE_MARKERS.items()}
    errors: list[str] = []
    for line_number, line in enumerate(text.splitlines(), start=1):
        for match in MARKER.finditer(line):
            marker = match.group()
            if marker in stacks:
                stacks[marker].append(line_number)
            elif marker in stops:
                start = stops[marker]
                if stacks[start]:
                    stacks[start].pop()
                else:
                    errors.append(f"{path}:{line_number}: {marker} without {start}")
    for marker, lines in stacks.items():
        stop = RANGE_MARKERS[marker]
        errors.extend(f"{path}:{line}: {marker} without {stop}" for line in lines)
    return errors


def inventory() -> tuple[Counter[str], Counter[str], list[str]]:
    markers: Counter[str] = Counter()
    files: Counter[str] = Counter()
    errors: list[str] = []
    tracked = subprocess.run(
        ["git", "ls-files", "--", "src", "include"],
        cwd=ROOT,
        capture_output=True,
        check=True,
        text=True,
    )
    for name in tracked.stdout.splitlines():
        path = ROOT / name
        if path.suffix not in SOURCE_SUFFIXES:
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        found = MARKER.findall(text)
        markers.update(found)
        if found:
            files[name] += len(found)
            errors.extend(unpaired_marker_errors(name, text))
    return markers, files, errors


def main() -> int:
    markers, files, errors = inventory()
    print(f"Coverage exclusion markers: {sum(markers.values())} across {len(files)} files")
    for marker, count in sorted(markers.items()):
        print(f"  {marker}: {count}")
    for path, count in sorted(files.items()):
        print(f"  {path}: {count}")
    if errors:
        for error in errors:
            print(f"Unpaired marker: {error}")
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
