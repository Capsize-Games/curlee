#!/usr/bin/env python3
"""Report coverage exclusion markers in production C++ sources."""

from __future__ import annotations

import argparse
import json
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
# Line markers that must carry a reason (`GCOVR_EXCL_LINE: <why>`).
# A bare marker hides *why* the line is uncountable and is almost
# always a copy-pasted non-code-line marker. Existing bare markers
# are grandfathered per file by count (the dict below); any new bare
# marker, or one in a file not listed here, is rejected. To add a
# legitimate exclusion, write the reason instead of growing this list.
_LINE_MARKERS = ("GCOVR_EXCL_LINE", "GCOVR_EXCL_BR_LINE")
PLAIN_MARKER_ALLOWLIST: dict[str, int] = {
    "include/curlee/cli/dependency_id.h": 1,
    "include/curlee/parser/ast_helpers.h": 1,
    "include/curlee/vm/value.h": 10,
    "src/bundle/bundle.cpp": 6,
    "src/cli/cli_argument_helpers.h": 1,
    "src/cli/cli_impl.ipp": 99,
    "src/codegen/codegen.cpp": 43,
    "src/codegen/codegen_control_flow.h": 2,
    "src/codegen/codegen_helpers.h": 1,
    "src/compiler/emitter.cpp": 12,
    "src/compiler/emitter_array.cpp": 73,
    "src/compiler/emitter_call.cpp": 33,
    "src/compiler/emitter_expr.cpp": 56,
    "src/compiler/emitter_function.cpp": 13,
    "src/compiler/emitter_internal.h": 2,
    "src/compiler/emitter_operators.cpp": 24,
    "src/compiler/emitter_stmt.cpp": 33,
    "src/frontend/module_scope.h": 1,
    "src/interop/npy_reader.cpp": 1,
    "src/interop/python_runner_main_impl.ipp": 4,
    "src/lexer/lexer.cpp": 1,
    "src/lsp/lsp.cpp": 1,
    "src/lsp/lsp_handlers.ipp": 1,
    "src/lsp/lsp_json_writer.cpp": 2,
    "src/parser/parser.cpp": 263,
    "src/resolver/ingest.cpp": 16,
    "src/resolver/resolver.cpp": 11,
    "src/types/type_check.cpp": 401,
    "src/verification/checker.cpp": 913,
    "src/verification/cost_model.cpp": 115,
    "src/verification/cost_model_helpers.h": 44,
    "src/verification/ghost_unfold.cpp": 1,
    "src/verification/predicate_lowering.cpp": 18,
    "src/verification/solver.cpp": 1,
    "src/verification/static_frames.cpp": 9,
    "src/vm/chunk_codec.cpp": 1,
    "src/vm/vm.cpp": 10,
    "src/vm/vm_helpers.h": 3,
    "src/vm/vm_process_runner.ipp": 31,
}


def plain_marker_errors(
    path: str,
    text: str,
    allowlist: dict[str, int] | None = None,
) -> list[str]:
    """Bare line markers beyond the per-file grandfathered count."""
    allowed = (PLAIN_MARKER_ALLOWLIST if allowlist is None else allowlist).get(
        path, 0
    )
    errors: list[str] = []
    bare = 0
    for line_number, line in enumerate(text.splitlines(), start=1):
        for match in MARKER.finditer(line):
            if match.group() not in _LINE_MARKERS:
                continue
            rest = line[match.end() :].strip()
            reasoned = rest.startswith(":") and bool(rest[1:].strip())
            bare += 0 if reasoned else 1
            if not reasoned:
                if bare > allowed:
                    errors.append(
                        f"{path}:{line_number}: {match.group()} without a "
                        "reason (use 'GCOVR_EXCL_LINE: <why>'); bare markers "
                        "are grandfathered only up to the allowlisted count "
                        f"({allowed} for {path})"
                    )
    return errors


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


def count_markers(text: str) -> Counter[str]:
    """All exclusion markers found in one source text."""
    return Counter(MARKER.findall(text))


def merge_counts(
    markers: Counter[str],
    files: Counter[str],
    name: str,
    found: Counter[str],
) -> None:
    """Fold one file's marker counts into the running totals."""
    markers.update(found)
    if found:
        files[name] += sum(found.values())


def report_payload(
    markers: Counter[str],
    files: Counter[str],
) -> dict[str, object]:
    """JSON-serializable marker report for the coverage report dir."""
    return {
        "total": sum(markers.values()),
        "by_marker": dict(sorted(markers.items())),
        "by_file": {path: files[path] for path in sorted(files)},
    }


def write_report(
    path: str | Path,
    markers: Counter[str],
    files: Counter[str],
) -> None:
    """Write the marker count next to the coverage summary (issue #249)."""
    target = Path(path)
    target.parent.mkdir(parents=True, exist_ok=True)
    text = json.dumps(report_payload(markers, files), indent=2)
    target.write_text(text + "\n", encoding="utf-8")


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
        found = count_markers(text)
        merge_counts(markers, files, name, found)
        if found:
            errors.extend(unpaired_marker_errors(name, text))
            errors.extend(plain_marker_errors(name, text))
    return markers, files, errors


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Report coverage exclusion markers."
    )
    parser.add_argument(
        "--json-out",
        default="",
        help="Write the marker count report to this path.",
    )
    args = parser.parse_args()
    markers, files, errors = inventory()
    print(f"Coverage exclusion markers: {sum(markers.values())} across {len(files)} files")
    for marker, count in sorted(markers.items()):
        print(f"  {marker}: {count}")
    for path, count in sorted(files.items()):
        print(f"  {path}: {count}")
    if args.json_out:
        write_report(args.json_out, markers, files)
    if errors:
        for error in errors:
            print(f"{error}")
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
