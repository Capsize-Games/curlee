#!/usr/bin/env python3
"""Coverage ratchet: reject changes that leave more code uncovered.

Runs scripts/coverage.sh, reads the gcovr summary JSON it writes, and
compares UNCOVERED line/function/branch counts against a committed
baseline. Counting uncovered code rather than a percentage keeps the gate
stable under refactors that move covered code between files, while still
rejecting any change that adds untested code.
"""
from __future__ import annotations

import argparse
import json
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_BASELINE = ROOT / "scripts" / "quality" / "coverage_baseline.json"
DEFAULT_OUT = "build/coverage"
METRICS = ("line", "function", "branch")


def percent(data: dict, metric: str) -> float | None:
    value = data.get(f"{metric}_percent")
    return float(value) if isinstance(value, (int, float)) else None


def counts(data: dict, metric: str) -> tuple[int, int] | None:
    total = data.get(f"{metric}_total")
    covered = data.get(f"{metric}_covered")
    if type(total) is int and type(covered) is int:
        return total, covered
    return None


def read_state(path: Path) -> dict[str, dict[str, float]]:
    if not path.exists():
        return {}
    data = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(data, dict):
        raise ValueError("coverage summary must be a JSON object")
    state: dict[str, dict[str, float]] = {}
    for metric in METRICS:
        pair = counts(data, metric)
        if pair is None:
            continue
        total, covered = pair
        if total <= 0 or covered < 0 or covered > total:
            raise ValueError(f"invalid {metric} coverage counts: {covered}/{total}")
        state[metric] = {
            "total": total,
            "covered": covered,
            "uncovered": total - covered,
            "percent": percent(data, metric) or 0.0,
        }
    return state


def missing_metrics(
    state: dict[str, dict[str, float]],
    metrics: tuple[str, ...],
) -> list[str]:
    return [metric for metric in metrics if metric not in state]


def run_coverage(preset: str, out_dir: str) -> int:
    script = ROOT / "scripts" / "coverage.sh"
    command = [
        "bash", str(script), "--no-fail",
        "--preset", preset, "--out", out_dir,
    ]
    return subprocess.run(command, cwd=ROOT, check=False).returncode


def write_baseline(path: Path, state: dict[str, dict[str, float]]) -> None:
    payload: dict[str, object] = {}
    for metric, values in state.items():
        payload[f"{metric}_total"] = values["total"]
        payload[f"{metric}_covered"] = values["covered"]
        payload[f"{metric}_percent"] = values["percent"]
    path.parent.mkdir(parents=True, exist_ok=True)
    text = json.dumps(payload, indent=2, sort_keys=True) + "\n"
    path.write_text(text, encoding="utf-8")


def regressions(
    base: dict[str, dict[str, float]],
    current: dict[str, dict[str, float]],
    metrics: tuple[str, ...],
) -> list[tuple[str, int, int]]:
    found: list[tuple[str, int, int]] = []
    for metric in metrics:
        was = base.get(metric)
        now = current.get(metric)
        if was is None or now is None:
            continue
        if now["uncovered"] > was["uncovered"]:
            found.append((metric, int(was["uncovered"]), int(now["uncovered"])))
    return found


def show(
    metrics: tuple[str, ...],
    base: dict[str, dict[str, float]],
    current: dict[str, dict[str, float]],
) -> None:
    head = f"{'metric':<9}{'uncov(base)':>13}{'uncov(now)':>12}{'cover%':>9}"
    print(head)
    for metric in metrics:
        was = base.get(metric)
        now = current.get(metric)
        was_text = str(int(was["uncovered"])) if was else "n/a"
        now_text = str(int(now["uncovered"])) if now else "n/a"
        pct = f"{now['percent']:.1f}" if now else "n/a"
        print(f"{metric:<9}{was_text:>13}{now_text:>12}{pct:>9}")


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Reject changes that leave more code uncovered."
    )
    parser.add_argument("--baseline", default=str(DEFAULT_BASELINE))
    parser.add_argument("--report", default="")
    parser.add_argument("--preset", default="linux-debug-coverage")
    parser.add_argument("--out", default=DEFAULT_OUT)
    parser.add_argument("--metrics", default="line,function,branch")
    parser.add_argument(
        "--no-run",
        action="store_true",
        help="Read an existing report instead of running coverage.",
    )
    parser.add_argument("--update-baseline", action="store_true")
    parser.add_argument("--require-baseline", action="store_true")
    return parser.parse_args()


def summary_path(args: argparse.Namespace) -> Path:
    if args.report:
        return Path(args.report)
    return Path(args.out) / "coverage-summary.json"


def main() -> int:
    args = parse_args()
    baseline_path = Path(args.baseline)
    metrics = tuple(m.strip() for m in args.metrics.split(",") if m.strip())
    if not metrics or any(metric not in METRICS for metric in metrics):
        print(f"coverage-gate: metrics must be selected from: {', '.join(METRICS)}")
        return 2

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

    report_path = summary_path(args)
    if not report_path.is_file():
        print(f"coverage-gate: coverage report missing at {report_path}")
        return 1

    try:
        current = read_state(report_path)
    except (OSError, ValueError) as error:
        print(f"coverage-gate: cannot read coverage report {report_path}: {error}")
        return 1

    missing = missing_metrics(current, metrics)
    if missing:
        print(f"coverage-gate: report is missing metrics: {', '.join(missing)}")
        return 1

    if args.update_baseline:
        write_baseline(baseline_path, current)
        show(metrics, {}, current)
        print(f"coverage-gate: baseline updated at {baseline_path}")
        return 0

    try:
        baseline = read_state(baseline_path)
    except (OSError, ValueError) as error:
        print(f"coverage-gate: cannot read baseline {baseline_path}: {error}")
        return 1
    missing = missing_metrics(baseline, metrics)
    if missing:
        print(f"coverage-gate: baseline is missing metrics: {', '.join(missing)}")
        return 1
    show(metrics, baseline, current)
    found = regressions(baseline, current, metrics)
    for metric, was, now in found:
        print(f"coverage-gate: {metric} uncovered rose {was} -> {now}")
    if found:
        print("coverage-gate: more code is uncovered; add tests")
        return 1
    print("coverage-gate: no additional uncovered code")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
