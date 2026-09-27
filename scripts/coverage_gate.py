#!/usr/bin/env python3
"""Coverage ratchet: reject changes that lower coverage.

Runs scripts/coverage.sh, reads the gcovr summary JSON it writes, and
compares the totals against a committed baseline. A metric may only stay
level or rise. The measurement itself is reused, never re-implemented.
"""
from __future__ import annotations

import argparse
import json
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_BASELINE = ROOT / "scripts" / "quality" / "coverage_baseline.json"
DEFAULT_REPORT = "build/coverage/coverage-summary.json"
METRICS = ("line", "function", "branch")
EPSILON = 1e-9


def percent(data: dict, metric: str) -> float | None:
    value = data.get(f"{metric}_percent")
    return float(value) if isinstance(value, (int, float)) else None


def read_percents(path: Path) -> dict[str, float | None]:
    if not path.exists():
        return {metric: None for metric in METRICS}
    data = json.loads(path.read_text(encoding="utf-8"))
    return {metric: percent(data, metric) for metric in METRICS}


def run_coverage(preset: str, out_dir: str) -> int:
    script = ROOT / "scripts" / "coverage.sh"
    command = [
        "bash", str(script), "--no-fail",
        "--preset", preset, "--out", out_dir,
    ]
    return subprocess.run(command, cwd=ROOT, check=False).returncode


def write_baseline(path: Path, values: dict[str, float | None]) -> None:
    payload = {f"{metric}_percent": value for metric, value in values.items()}
    path.parent.mkdir(parents=True, exist_ok=True)
    text = json.dumps(payload, indent=2, sort_keys=True) + "\n"
    path.write_text(text, encoding="utf-8")


def regressions(
    baseline: dict[str, float | None],
    current: dict[str, float | None],
    metrics: tuple[str, ...],
    tolerance: float,
) -> list[tuple[str, float, float]]:
    found: list[tuple[str, float, float]] = []
    for metric in metrics:
        was = baseline.get(metric)
        now = current.get(metric)
        if was is None or now is None:
            continue
        if now < was - tolerance - EPSILON:
            found.append((metric, was, now))
    return found


def show(
    metrics: tuple[str, ...],
    baseline: dict[str, float | None],
    current: dict[str, float | None],
) -> None:
    print(f"{'metric':<9}{'baseline':>10}{'current':>10}{'delta':>9}")
    for metric in metrics:
        was = baseline.get(metric)
        now = current.get(metric)
        was_text = f"{was:.1f}" if was is not None else "n/a"
        now_text = f"{now:.1f}" if now is not None else "n/a"
        delta = (now - was) if (was is not None and now is not None) else 0.0
        print(f"{metric:<9}{was_text:>10}{now_text:>10}{delta:>+9.1f}")


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Reject changes that lower measured coverage."
    )
    parser.add_argument("--baseline", default=str(DEFAULT_BASELINE))
    parser.add_argument("--report", default="")
    parser.add_argument("--preset", default="linux-debug-coverage")
    parser.add_argument("--out", default="build/coverage")
    parser.add_argument("--tolerance", type=float, default=0.0)
    parser.add_argument("--metrics", default="line,function,branch")
    parser.add_argument(
        "--no-run",
        action="store_true",
        help="Read an existing report instead of running coverage.",
    )
    parser.add_argument("--update-baseline", action="store_true")
    parser.add_argument("--require-baseline", action="store_true")
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    baseline_path = Path(args.baseline)
    metrics = tuple(m.strip() for m in args.metrics.split(",") if m.strip())

    if not baseline_path.exists() and not args.update_baseline:
        print(f"coverage-gate: no baseline at {baseline_path}")
        if args.require_baseline:
            return 1
        print("coverage-gate: establish it once with --update-baseline")
        return 0

    if not args.no_run:
        code = run_coverage(args.preset, args.out)
        if code == 2:
            print("coverage-gate: no gcovr/lcov; skipping")
            return 1 if args.require_baseline else 0
        if code != 0:
            print("coverage-gate: coverage run failed")
            return 1

    report_path = Path(args.report) if args.report else Path(args.out)
    if not args.report:
        report_path = report_path / "coverage-summary.json"
    current = read_percents(report_path)

    if args.update_baseline:
        write_baseline(baseline_path, current)
        show(metrics, {}, current)
        print(f"coverage-gate: baseline updated at {baseline_path}")
        return 0

    baseline = read_percents(baseline_path)
    show(metrics, baseline, current)
    found = regressions(baseline, current, metrics, args.tolerance)
    for metric, was, now in found:
        print(f"coverage-gate: {metric} coverage fell {was:.1f}% -> {now:.1f}%")
    if found:
        print("coverage-gate: coverage decreased; add tests or update baseline")
        return 1
    print("coverage-gate: coverage did not decrease")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
