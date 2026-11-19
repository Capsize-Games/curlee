import shutil
import subprocess
from pathlib import Path

import pytest


@pytest.fixture
def run_coverage(tmp_path):
    bin_dir = tmp_path / "bin"
    bin_dir.mkdir()
    for name in ("awk", "cat", "dirname", "mkdir", "rm", "tee"):
        (bin_dir / name).symlink_to(shutil.which(name))
    for name, body in {
        "cmake": "exit 0\n",
        "ctest": "exit 0\n",
        "genhtml": "exit 0\n",
        # Isolate inventory/build cleanup; their checks have separate tests.
        "python3": "exit 0\n", "find": "exit 0\n",
        "lcov": 'if [ "$1" = "--summary" ]; then printf "%s\\n" "$LCOV_SUMMARY"; fi\n',
    }.items():
        tool = bin_dir / name
        tool.write_text("#!/bin/sh\n" + body)
        tool.chmod(0o755)
    script = Path(__file__).resolve().parents[2] / "coverage.sh"

    def run(summary):
        env = {"PATH": str(bin_dir), "LCOV_SUMMARY": summary}
        command = ["/bin/bash", str(script), "--out", str(tmp_path / "out")]
        return subprocess.run(command, env=env, capture_output=True, text=True,
                              check=False)
    return run


def summary(missing=None, low_metric=None, rounded_metric=None):
    rows = {
        "lines": "lines......",
        "functions": "functions..",
        "branches": "branches...",
    }

    def row(key, label):
        if key == rounded_metric:
            pct, covered, total = 100, 9999, 10000
        elif key == low_metric:
            pct, covered, total = 99, 99, 100
        else:
            pct, covered, total = 100, 100, 100
        return f"{label}: {pct}% ({covered} of {total} units)"

    return "\n".join(row(key, label) for key, label in rows.items() if key != missing)


def test_complete_coverage_passes(run_coverage):
    assert run_coverage(summary()).returncode == 0


def test_coverage_script_records_exclusion_markers(tmp_path):
    bin_dir = tmp_path / "bin"
    bin_dir.mkdir()
    for name in ("awk", "cat", "dirname", "mkdir", "rm", "tee"):
        (bin_dir / name).symlink_to(shutil.which(name))
    for name, body in {
        "cmake": "exit 0\n",
        "ctest": "exit 0\n",
        "genhtml": "exit 0\n",
        "find": "exit 0\n",
        "lcov": (
            'if [ "$1" = "--summary" ]; '
            'then printf "%s\\n" "$LCOV_SUMMARY"; fi\n'
        ),
        "python3": 'for arg in "$@"; do echo "$arg"; done >> "$ARGV_LOG"\n',
    }.items():
        tool = bin_dir / name
        tool.write_text("#!/bin/sh\n" + body)
        tool.chmod(0o755)
    script = Path(__file__).resolve().parents[2] / "coverage.sh"
    out_dir = tmp_path / "out"
    env = {
        "PATH": str(bin_dir),
        "LCOV_SUMMARY": summary(),
        "ARGV_LOG": str(tmp_path / "argv.log"),
    }
    subprocess.run(
        ["/bin/bash", str(script), "--out", str(out_dir)],
        env=env,
        capture_output=True,
        text=True,
        check=False,
    )

    logged = (tmp_path / "argv.log").read_text(encoding="utf-8").split()
    assert "--json-out" in logged
    assert str(out_dir / "exclusion-markers.json") in logged


@pytest.mark.parametrize("metric", ["lines", "functions", "branches"])
def test_missing_metric_fails(run_coverage, metric):
    result = run_coverage(summary(missing=metric))
    label = {"lines": "line", "functions": "function", "branches": "branch"}[
        metric
    ]
    assert result.returncode != 0
    assert "FAIL:" in result.stderr and label in result.stderr


@pytest.mark.parametrize("metric", ["lines", "functions", "branches"])
def test_sub_100_metric_fails(run_coverage, metric):
    result = run_coverage(summary(low_metric=metric))
    label = {"lines": "line", "functions": "function", "branches": "branch"}[
        metric
    ]
    assert result.returncode != 0
    assert f"FAIL: {label} coverage 99% < 100%" in result.stderr


@pytest.mark.parametrize("metric", ["lines", "functions", "branches"])
def test_rounded_100_with_uncovered_counts_fails(run_coverage, metric):
    result = run_coverage(summary(rounded_metric=metric))
    assert result.returncode != 0 and "not all counts covered" in result.stderr
