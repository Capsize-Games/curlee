from __future__ import annotations

import json
import subprocess
import sys
from collections import Counter
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from coverage_gate import missing_metrics, percent, read_state, read_total
from coverage_exclusions import (
    count_markers,
    merge_counts,
    plain_marker_errors,
    report_payload,
    unpaired_marker_errors,
    write_report,
)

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


def test_percent_rejects_a_boolean_value() -> None:
    # bool is an int subclass; a JSON `true` percent is not 1.0.
    assert percent({"line_percent": True}, "line") is None
    assert percent({"line_percent": 42.5}, "line") == 42.5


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


def test_count_markers_finds_every_marker_kind() -> None:
    text = (
        "a(); // GCOVR_EXCL_LINE: reason\n"
        "b(); // GCOVR_EXCL_BR_LINE: reason\n"
        "// GCOVR_EXCL_START\n"
        "c();\n"
        "// GCOVR_EXCL_STOP\n"
    )

    found = count_markers(text)

    assert found["GCOVR_EXCL_LINE"] == 1
    assert found["GCOVR_EXCL_BR_LINE"] == 1
    assert found["GCOVR_EXCL_START"] == 1
    assert found["GCOVR_EXCL_STOP"] == 1
    assert sum(found.values()) == 4


def test_merge_counts_totals_occurrences_per_file() -> None:
    markers: Counter[str] = Counter()
    files: Counter[str] = Counter()

    merge_counts(
        markers,
        files,
        "a.cpp",
        count_markers(
            "x(); // GCOVR_EXCL_LINE\ny(); // GCOVR_EXCL_LINE\n"
        ),
    )

    assert markers["GCOVR_EXCL_LINE"] == 2
    assert files["a.cpp"] == 2


def test_report_payload_totals_markers_and_files() -> None:
    payload = report_payload(
        Counter({"GCOVR_EXCL_LINE": 2, "GCOVR_EXCL_STOP": 1}),
        Counter({"b.cpp": 1, "a.cpp": 2}),
    )

    assert payload["total"] == 3
    assert payload["by_marker"] == {
        "GCOVR_EXCL_LINE": 2,
        "GCOVR_EXCL_STOP": 1,
    }
    assert payload["by_file"] == {"a.cpp": 2, "b.cpp": 1}


def test_write_report_round_trips_json(tmp_path: Path) -> None:
    target = tmp_path / "nested" / "exclusion-markers.json"

    write_report(
        target,
        Counter({"GCOVR_EXCL_LINE": 2}),
        Counter({"a.cpp": 2}),
    )

    data = json.loads(target.read_text(encoding="utf-8"))
    assert data["total"] == 2
    assert data["by_marker"] == {"GCOVR_EXCL_LINE": 2}
    assert data["by_file"] == {"a.cpp": 2}


def test_read_total_accepts_non_negative_int(tmp_path: Path) -> None:
    path = tmp_path / "markers.json"
    path.write_text(json.dumps({"total": 7}), encoding="utf-8")

    assert read_total(path, "total") == 7


@pytest.mark.parametrize(
    "body",
    ["{}", "[]", "not json", '{"total": true}', '{"total": -1}'],
)
def test_read_total_rejects_missing_or_bad_values(
    tmp_path: Path,
    body: str,
) -> None:
    path = tmp_path / "markers.json"
    path.write_text(body, encoding="utf-8")

    assert read_total(path, "total") is None


def test_read_total_rejects_missing_file(tmp_path: Path) -> None:
    assert read_total(tmp_path / "absent.json", "total") is None


def write_markers(tmp_path: Path, total: int) -> None:
    (tmp_path / "exclusion-markers.json").write_text(
        json.dumps({"total": total}), encoding="utf-8"
    )


def test_gate_rejects_growing_marker_total(tmp_path: Path) -> None:
    baseline = coverage_summary()
    baseline["exclusion_total"] = 5
    write_markers(tmp_path, 6)

    result = run_gate(tmp_path, coverage_summary(), baseline)

    assert result.returncode == 1
    assert "exclusion markers rose 5 -> 6" in result.stdout


def test_gate_accepts_shrinking_marker_total(tmp_path: Path) -> None:
    baseline = coverage_summary()
    baseline["exclusion_total"] = 6
    write_markers(tmp_path, 5)

    result = run_gate(tmp_path, coverage_summary(), baseline)

    assert result.returncode == 0
    assert "no additional uncovered code" in result.stdout


def test_gate_skips_marker_ratchet_without_marker_data(
    tmp_path: Path,
) -> None:
    result = run_gate(tmp_path, coverage_summary(), coverage_summary())

    assert result.returncode == 0
    assert "exclusion markers" not in result.stdout


def test_update_baseline_pins_marker_total(tmp_path: Path) -> None:
    write_markers(tmp_path, 9)

    result = run_gate(
        tmp_path, coverage_summary(), None, "--update-baseline"
    )

    assert result.returncode == 0
    pinned = json.loads(
        (tmp_path / "baseline.json").read_text(encoding="utf-8")
    )
    assert pinned["exclusion_total"] == 9
