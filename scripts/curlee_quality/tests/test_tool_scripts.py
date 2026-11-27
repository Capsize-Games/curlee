# SPDX-License-Identifier: Apache-2.0
"""Edge cases for the standalone scripts/ tools (benchmark, bulk issues,
sample generator). Happy/sad/bad per the testing standard."""
from __future__ import annotations

import subprocess
import sys
from pathlib import Path

import pytest

SCRIPTS = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(SCRIPTS))

from quality_bulk_issues import format_issue_body  # noqa: E402


def run_script(name: str, *args: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, str(SCRIPTS / name), *args],
        capture_output=True, text=True, check=False,
    )


def fake_curlee(tmp_path: Path) -> Path:
    binary = tmp_path / "curlee"
    binary.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
    binary.chmod(0o755)
    sample_dir = tmp_path / "samples"
    sample_dir.mkdir()
    (sample_dir / "a.curlee").write_text(
        "fn main() -> Int { return 1; }\n", encoding="utf-8"
    )
    return binary


# --- benchmark.py: --runs must be a positive count ---------------------

def test_benchmark_happy_path(tmp_path: Path) -> None:
    binary = fake_curlee(tmp_path)
    result = run_script(
        "benchmark.py", "--curlee", str(binary),
        "--dirs", str(tmp_path / "samples"), "--runs", "2",
    )
    assert result.returncode == 0
    assert "samples=1 runs=2" in result.stdout


def test_benchmark_zero_runs_is_rejected_not_a_crash(tmp_path: Path) -> None:
    binary = fake_curlee(tmp_path)
    result = run_script(
        "benchmark.py", "--curlee", str(binary),
        "--dirs", str(tmp_path / "samples"), "--runs", "0",
    )
    assert result.returncode != 0
    assert "ZeroDivisionError" not in result.stderr
    assert "runs" in result.stderr


def test_benchmark_negative_runs_is_rejected(tmp_path: Path) -> None:
    binary = fake_curlee(tmp_path)
    result = run_script(
        "benchmark.py", "--curlee", str(binary),
        "--dirs", str(tmp_path / "samples"), "--runs", "-2",
    )
    assert result.returncode != 0
    assert "runs" in result.stderr


# --- quality_bulk_issues.format_issue_body: malformed entries ----------

def test_format_issue_body_happy_path() -> None:
    body = format_issue_body(
        "src/x.cpp", [{"rule": "file.loc", "message": "too long", "line": 3}], 152
    )
    assert "**file.loc** (line 3): too long" in body
    assert "#152" in body


def test_format_issue_body_tolerates_missing_fields() -> None:
    body = format_issue_body("src/x.cpp", [{}], None)
    assert "src/x.cpp" in body


def test_format_issue_body_tolerates_partial_fields() -> None:
    body = format_issue_body("src/x.cpp", [{"rule": "file.loc"}], None)
    assert "file.loc" in body


# --- generate_correct_samples.py: --count must not be negative ---------

def test_generate_samples_negative_count_is_rejected(tmp_path: Path) -> None:
    result = run_script(
        "generate_correct_samples.py", "--count", "-1",
        "--out", str(tmp_path / "out"), "--training", str(tmp_path / "t.txt"),
    )
    assert result.returncode != 0
    assert "count" in result.stderr


def test_generate_samples_zero_count_writes_header_only(tmp_path: Path) -> None:
    out = tmp_path / "out"
    training = tmp_path / "t.txt"
    result = run_script(
        "generate_correct_samples.py", "--count", "0",
        "--out", str(out), "--training", str(training),
    )
    assert result.returncode == 0
    assert "# count=0" in training.read_text(encoding="utf-8")
