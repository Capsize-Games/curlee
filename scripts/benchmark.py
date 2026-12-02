#!/usr/bin/env python3
"""Curlee benchmarks: `check` throughput and `run` interpreter envelope.

`check` mode (default) preserves the historical behavior: it times
`curlee check` over sample files.

`run` mode (issue #389) measures the interpreter path on a fixed fixture
set: wall time and deterministic `fuel_used` (via `--profile
--profile-format json`) per fixture, plus peak child RSS. `fuel_used` is
machine-independent, so `--check-baseline` gates on exact fuel match (a
drift means the cost model changed) while wall time uses a generous
smoke threshold to catch pathological slowdowns without flaking on
shared CI runners.
"""

from __future__ import annotations

import argparse
import json
import resource
import subprocess
import time
from pathlib import Path

# Fixed run-benchmark fixture set (issue #389). Every file must
# `curlee run` with exit 0 under the default fuel limit.
RUN_FIXTURES = [
    "addition.curlee",
    "array_vm.curlee",
    "break_loop.curlee",
    "call_return.curlee",
    "continue_loop.curlee",
    "float_arithmetic.curlee",
]

# Wall-time smoke factor for --check-baseline. Timing is advisory:
# shared runners are noisy, so only a large multiple fails the gate.
TIME_SMOKE_FACTOR = 5.0


def iter_samples(dirs: list[Path]) -> list[Path]:
    files: list[Path] = []
    for d in dirs:
        files.extend(sorted(d.glob("*.curlee")))
    return files


def positive_int(value: str) -> int:
    runs = int(value)
    if runs < 1:
        raise argparse.ArgumentTypeError("--runs must be at least 1")
    return runs


def run_check(curlee: Path, samples: list[Path], runs: int) -> float:
    total = 0.0
    for _ in range(runs):
        start = time.perf_counter()
        for sample in samples:
            subprocess.run(
                [str(curlee), "check", str(sample)],
                check=True,
                stdin=subprocess.DEVNULL,
            )
        total += time.perf_counter() - start
    return total / runs


def run_one_fixture(curlee: Path, fixture: Path, fuel: int) -> dict:
    """Run one fixture once; return seconds, fuel_used, ok."""
    start = time.perf_counter()
    proc = subprocess.run(
        [
            str(curlee),
            "run",
            "--fuel",
            str(fuel),
            "--profile",
            "--profile-format",
            "json",
            str(fixture),
        ],
        check=False,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    seconds = time.perf_counter() - start
    if proc.returncode != 0:
        raise RuntimeError(
            f"benchmark fixture failed: {fixture} exit={proc.returncode}\n"
            f"{proc.stderr[-2000:]}"
        )
    fuel_used = None
    for line in proc.stdout.splitlines():
        line = line.strip()
        if line.startswith('{"kind":"profile"'):
            try:
                fuel_used = int(json.loads(line)["fuel_used"])
            except (ValueError, KeyError, TypeError):
                fuel_used = None
    if fuel_used is None:
        raise RuntimeError(f"no profile JSON in run output for {fixture}")
    return {"seconds": seconds, "fuel_used": fuel_used}


def run_bench(
    curlee: Path, run_dir: Path, runs: int, fuel: int
) -> dict:
    fixtures = [run_dir / name for name in RUN_FIXTURES]
    missing = [str(p) for p in fixtures if not p.is_file()]
    if missing:
        raise SystemExit(f"benchmark fixtures missing: {', '.join(missing)}")
    per_fixture: dict[str, dict] = {}
    for fixture in fixtures:
        times = []
        fuel_used = None
        for _ in range(runs):
            result = run_one_fixture(curlee, fixture, fuel)
            times.append(result["seconds"])
            fuel_used = result["fuel_used"]
        assert fuel_used is not None
        avg = sum(times) / len(times)
        per_fixture[fixture.name] = {
            "seconds_avg": avg,
            "fuel_used": fuel_used,
            "fuel_per_sec": fuel_used / avg if avg > 0 else 0.0,
        }
    peak_rss_kb = resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss
    total_seconds = sum(v["seconds_avg"] for v in per_fixture.values())
    total_fuel = sum(v["fuel_used"] for v in per_fixture.values())
    return {
        "mode": "run",
        "runs": runs,
        "fuel_limit": fuel,
        "fixtures": per_fixture,
        "total_seconds_avg": total_seconds,
        "total_fuel_used": total_fuel,
        "total_fuel_per_sec": total_fuel / total_seconds
        if total_seconds > 0
        else 0.0,
        "peak_child_rss_kb": peak_rss_kb,
    }


def check_baseline(report: dict, baseline: dict, tolerance_note: str = "") -> int:
    base_fixtures = baseline.get("fixtures", {})
    rep_fixtures = report.get("fixtures", {})
    if set(rep_fixtures) != set(base_fixtures):
        print(
            "baseline fixture set mismatch: "
            f"report={sorted(rep_fixtures)} baseline={sorted(base_fixtures)}"
        )
        return 1
    failures = 0
    for name, base in base_fixtures.items():
        rep = rep_fixtures[name]
        if rep["fuel_used"] != base["fuel_used"]:
            print(
                f"REGRESSION {name}: fuel_used={rep['fuel_used']} "
                f"baseline={base['fuel_used']} (deterministic: must match)"
            )
            failures += 1
        limit = base["seconds_avg"] * TIME_SMOKE_FACTOR
        if rep["seconds_avg"] > limit:
            print(
                f"SLOWDOWN {name}: seconds_avg={rep['seconds_avg']:.4f} "
                f"baseline={base['seconds_avg']:.4f} "
                f"(limit {TIME_SMOKE_FACTOR}x){tolerance_note}"
            )
            failures += 1
    if failures:
        print(f"benchmark gate failed: {failures} finding(s)")
        return 1
    print(
        f"benchmark gate passed: {len(base_fixtures)} fixtures, "
        f"fuel_used identical, wall time within {TIME_SMOKE_FACTOR}x"
    )
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--curlee", type=Path, default=Path("build/linux-debug/curlee"))
    parser.add_argument("--runs", type=positive_int, default=1)
    parser.add_argument("--dirs", nargs="*", type=Path, default=[Path("tests/run")])
    parser.add_argument("--mode", choices=["check", "run"], default="check")
    parser.add_argument("--fuel", type=positive_int, default=10000)
    parser.add_argument("--save-baseline", type=Path, default=None)
    parser.add_argument("--check-baseline", type=Path, default=None)
    args = parser.parse_args(argv)

    curlee = args.curlee
    if not curlee.exists():
        raise SystemExit(f"curlee binary not found: {curlee}")

    if args.mode == "check":
        samples = iter_samples(args.dirs)
        if not samples:
            raise SystemExit("no samples found")
        avg = run_check(curlee, samples, args.runs)
        print(f"samples={len(samples)} runs={args.runs} avg_seconds={avg:.4f}")
        return 0

    run_dir = args.dirs[0] if args.dirs else Path("tests/run")
    report = run_bench(curlee, run_dir, args.runs, args.fuel)
    print(
        f"fixtures={len(report['fixtures'])} runs={args.runs} "
        f"total_seconds_avg={report['total_seconds_avg']:.4f} "
        f"total_fuel_used={report['total_fuel_used']} "
        f"total_fuel_per_sec={report['total_fuel_per_sec']:.1f} "
        f"peak_child_rss_kb={report['peak_child_rss_kb']}"
    )
    for name in sorted(report["fixtures"]):
        entry = report["fixtures"][name]
        print(
            f"  {name}: seconds_avg={entry['seconds_avg']:.4f} "
            f"fuel_used={entry['fuel_used']} "
            f"fuel_per_sec={entry['fuel_per_sec']:.1f}"
        )
    if args.save_baseline is not None:
        args.save_baseline.write_text(json.dumps(report, indent=2) + "\n")
        print(f"baseline saved: {args.save_baseline}")
    if args.check_baseline is not None:
        baseline = json.loads(args.check_baseline.read_text())
        return check_baseline(report, baseline)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
