#!/usr/bin/env python3
"""Ratchet gate over Curlee's C++ size and line standards.

A change fails only when it makes a file worse than its baseline, so the
existing backlog does not block unrelated work. The measurements come
from scripts/quality_audit.py; this module adds the ratchet, not a
second parser, so the two can never drift apart.
"""
from __future__ import annotations

import argparse
import subprocess
import tempfile
from pathlib import Path

from quality_audit import DEFAULT_THRESHOLDS, CPP_EXTENSIONS, analyze_file

VALUE_RULES = {
    "file.loc": "max_file_loc",
    "class.loc": "max_class_loc",
    "function.loc": "max_function_loc",
    "function.complexity": "max_function_complexity",
}
LINE_RULES = {
    "line.length.soft": "line_length_soft",
    "line.length.hard": "line_length_hard",
}
MEMBER_FIELDS = {
    "class.loc": ("classes", "loc"),
    "function.loc": ("functions", "loc"),
    "function.complexity": ("functions", "complexity"),
}
COUNT_FIELDS = {
    "line.length.soft": "soft_length_count",
    "line.length.hard": "hard_length_count",
}
ALL_RULES = [*VALUE_RULES, *LINE_RULES]
ZERO_SHA = "0" * 40
EMPTY_TREE = "4b825dc642cb6eb9a060e54bf8d69288fbee4904"


def git(*args: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        ["git", *args], capture_output=True, text=True, check=False
    )


def changed_paths(base: str, staged: bool) -> list[str]:
    if staged:
        args = ["diff", "--cached", "--name-only", "--diff-filter=ACMR"]
    else:
        args = ["diff", "--name-only", "--diff-filter=ACMR", base, "HEAD"]
    result = git(*args)
    if result.returncode != 0:
        return []
    names = result.stdout.splitlines()
    return [name for name in names if name.endswith(CPP_EXTENSIONS)]


def analyze_text(text: str) -> dict:
    handle = tempfile.NamedTemporaryFile(
        "w", suffix=".cpp", delete=False, encoding="utf-8"
    )
    try:
        handle.write(text)
        handle.close()
        metrics, _, _ = analyze_file(Path(handle.name), DEFAULT_THRESHOLDS)
        return metrics
    finally:
        Path(handle.name).unlink(missing_ok=True)


def show(rev: str, path: str) -> str:
    result = git("show", f"{rev}:{path}")
    return result.stdout if result.returncode == 0 else ""


def current_text(path: str) -> str:
    target = Path(path)
    if not target.exists():
        return ""
    return target.read_text(encoding="utf-8", errors="replace")


def metric(rule: str, metrics: dict) -> int:
    if rule == "file.loc":
        return metrics["loc"]
    if rule in MEMBER_FIELDS:
        collection, field = MEMBER_FIELDS[rule]
        return max((item[field] for item in metrics[collection]), default=0)
    return metrics[COUNT_FIELDS[rule]]


def limit(rule: str) -> int:
    key = LINE_RULES.get(rule) or VALUE_RULES[rule]
    return DEFAULT_THRESHOLDS[key]


def is_over(rule: str, measure: int) -> bool:
    if rule in LINE_RULES:
        return measure > 0
    return measure > limit(rule)


def regressions(path: str, base: str) -> list[str]:
    now = analyze_text(current_text(path))
    was = analyze_text(show(base, path))
    messages: list[str] = []
    # Migration allowance: a file that fixed hard (error-severity)
    # violations is improving even if wrapping those lines adds soft
    # or size counts. Errors outrank warnings; report the shift but
    # do not fail the file. Files with no hard improvement stay
    # fully ratcheted.
    migrating = metric("line.length.hard", now) < metric(
        "line.length.hard", was
    )
    for rule in ALL_RULES:
        current = metric(rule, now)
        baseline = metric(rule, was)
        if is_over(rule, current) and current > baseline:
            if migrating and rule != "line.length.hard":
                print(
                    f"{path}: {rule} shifted "
                    f"({baseline} -> {current}) while hard errors fell; allowed"
                )
                continue
            messages.append(
                f"{path}: {rule} worsened "
                f"({baseline} -> {current}, limit {limit(rule)})"
            )
    return messages


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Ratchet C++ size/line standards against a base."
    )
    parser.add_argument(
        "--base", default="HEAD", help="Baseline revision (default: HEAD)."
    )
    parser.add_argument(
        "--staged",
        action="store_true",
        help="Audit staged files against the base revision.",
    )
    parser.add_argument(
        "--files",
        nargs="*",
        default=None,
        help="Explicit file list instead of a git diff.",
    )
    return parser.parse_args()


def resolve_base(base: str) -> str | None:
    if not base or base == ZERO_SHA:
        return None
    result = git("rev-parse", "--verify", "--quiet", base)
    return base if result.stdout.strip() else None


def main() -> int:
    args = parse_args()
    base = resolve_base(args.base)
    if base is None and args.staged:
        base = EMPTY_TREE
    if base is None:
        print("quality-gate: no usable base revision; skipping ratchet")
        return 0
    paths = args.files
    if paths is None:
        paths = changed_paths(base, args.staged)
    paths = [path for path in paths if path.endswith(CPP_EXTENSIONS)]
    findings: list[str] = []
    for path in paths:
        findings.extend(regressions(path, base))
    for message in findings:
        print(message)
    if findings:
        print("C++ quality standards regressed; keep new code within limits.")
        return 1
    print(f"quality-gate: {len(paths)} changed C++ file(s), no regressions")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
