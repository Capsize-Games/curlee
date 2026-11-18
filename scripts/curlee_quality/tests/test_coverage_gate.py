from __future__ import annotations

import json
import subprocess
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from coverage_gate import missing_metrics, read_state
from coverage_exclusions import plain_marker_errors, unpaired_marker_errors

SCRIPT = Path(__file__).resolve().parents[2] / "coverage_gate.py"
METRICS = ("line", "function", "branch")


def coverage_summary(line_covered: int = 10) -> dict[str, int | float]:
    summary: dict[str, int | float] = {}
    for metric in METRICS:
        covered = line_covered if metric == "line" else 10
        summary[f"{metric}_covered"] = covered
        summary[f"{metric}_total"] = 10
        summary[f"{metric}_percent"] = covered * 10
    return summary


def run_gate(
    tmp_path: Path,
    report: str | dict[str, int | float] | None,
    baseline: str | dict[str, int | float] | None,
    *extra_args: str,
) -> subprocess.CompletedProcess[str]:
    report_path = tmp_path / "report.json"
    baseline_path = tmp_path / "baseline.json"
    if isinstance(report, dict):
        report_path.write_text(json.dumps(report), encoding="utf-8")
    elif isinstance(report, str):
        report_path.write_text(report, encoding="utf-8")
    if isinstance(baseline, dict):
        baseline_path.write_text(json.dumps(baseline), encoding="utf-8")
    elif isinstance(baseline, str):
        baseline_path.write_text(baseline, encoding="utf-8")
    return subprocess.run(
        [
            sys.executable,
            str(SCRIPT),
            "--no-run",
            "--report",
            str(report_path),
            "--baseline",
            str(baseline_path),
            *extra_args,
        ],
        capture_output=True,
        text=True,
        check=False,
    )


def test_missing_metrics_reports_only_requested_missing_metrics() -> None:
    state = {"line": {"total": 10, "covered": 10}}

    assert missing_metrics(state, ("line", "function", "branch")) == [
        "function",
        "branch",
    ]


def test_missing_metrics_accepts_complete_state() -> None:
    state = {metric: {} for metric in ("line", "function", "branch")}

    assert missing_metrics(state, ("line", "function", "branch")) == []


def test_read_state_rejects_boolean_coverage_counts(tmp_path: Path) -> None:
    report = tmp_path / "coverage.json"
    report.write_text(
        json.dumps({"line_covered": True, "line_total": 10}),
        encoding="utf-8",
    )

    assert read_state(report) == {}


def test_read_state_rejects_impossible_counts(tmp_path: Path) -> None:
    report = tmp_path / "coverage.json"
    report.write_text(
        json.dumps({"line_covered": 11, "line_total": 10}),
        encoding="utf-8",
    )

    with pytest.raises(ValueError, match="invalid line coverage counts"):
        read_state(report)


@pytest.mark.parametrize("report", [None, "{}", "not json"])
def test_gate_fails_when_report_is_missing_or_incomplete(
    tmp_path: Path,
    report: str | None,
) -> None:
    result = run_gate(tmp_path, report, coverage_summary())

    assert result.returncode == 1


def test_gate_fails_when_baseline_is_missing_a_metric(tmp_path: Path) -> None:
    baseline = {key: value for key, value in coverage_summary().items() if key.startswith("line_")}
    result = run_gate(tmp_path, coverage_summary(), baseline)

    assert result.returncode == 1
    assert "baseline is missing metrics" in result.stdout


@pytest.mark.parametrize("metrics", ["", "line,unexpected"])
def test_gate_rejects_empty_or_unknown_metric_selection(
    tmp_path: Path,
    metrics: str,
) -> None:
    result = run_gate(tmp_path, coverage_summary(), coverage_summary(), "--metrics", metrics)

    assert result.returncode == 2


def test_gate_accepts_equal_coverage(tmp_path: Path) -> None:
    summary = coverage_summary()

    result = run_gate(tmp_path, summary, summary)

    assert result.returncode == 0
    assert "no additional uncovered code" in result.stdout


def test_gate_rejects_coverage_regression(tmp_path: Path) -> None:
    result = run_gate(tmp_path, coverage_summary(line_covered=9), coverage_summary())

    assert result.returncode == 1
    assert "line uncovered rose 0 -> 1" in result.stdout


def test_gate_fails_on_invalid_baseline_json(tmp_path: Path) -> None:
    result = run_gate(tmp_path, coverage_summary(), "not json")

    assert result.returncode == 1
    assert "cannot read baseline" in result.stdout


def test_exclusion_ranges_must_be_paired_in_source_order() -> None:
    assert unpaired_marker_errors(
        "source.cpp",
        "// GCOVR_EXCL_START\nexcluded();\n// GCOVR_EXCL_STOP",
    ) == []
    assert unpaired_marker_errors(
        "source.cpp",
        "// GCOVR_EXCL_STOP\n// GCOVR_EXCL_START",
    ) == [
        "source.cpp:1: GCOVR_EXCL_STOP without GCOVR_EXCL_START",
        "source.cpp:2: GCOVR_EXCL_START without GCOVR_EXCL_STOP",
    ]


def test_plain_line_markers_need_a_reason() -> None:
    assert plain_marker_errors(
        "new.cpp",
        "excluded(); // GCOVR_EXCL_LINE: generated non-code",
        {},
    ) == []
    assert plain_marker_errors(
        "new.cpp",
        "excluded(); // GCOVR_EXCL_LINE:\n",
        {},
    ) != []


def test_plain_line_markers_rejected_beyond_allowlist() -> None:
    allowlist = {"known.cpp": 1}
    assert (
        plain_marker_errors(
            "known.cpp",
            "a(); // GCOVR_EXCL_LINE\n",
            allowlist,
        )
        == []
    )
    errors = plain_marker_errors(
        "known.cpp",
        "a(); // GCOVR_EXCL_LINE\nb(); // GCOVR_EXCL_LINE\n",
        allowlist,
    )
    assert len(errors) == 1
    assert "known.cpp:2" in errors[0]


def test_plain_line_markers_rejected_in_unlisted_file() -> None:
    assert (
        plain_marker_errors(
            "unlisted.cpp",
            "a(); // GCOVR_EXCL_BR_LINE\n",
            {"other.cpp": 5},
        )
        != []
    )
