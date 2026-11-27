# SPDX-License-Identifier: Apache-2.0
"""Direct tests for helpers extracted from quality_audit, coverage_gate
and assert_inventory (happy/sad/bad)."""
from __future__ import annotations

import hashlib
import json
import sys
from pathlib import Path
from types import SimpleNamespace

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import assert_inventory as ai  # noqa: E402
import coverage_gate as cg  # noqa: E402
import quality_audit as qa  # noqa: E402

TH = dict(qa.DEFAULT_THRESHOLDS)


# --- quality_audit helpers -------------------------------------------

def test_file_loc_violation_boundary() -> None:
    assert qa._file_loc_violation(TH["max_file_loc"], TH) == []
    over = qa._file_loc_violation(TH["max_file_loc"] + 1, TH)
    assert over[0].rule == "file.loc"


def test_line_violations_all_kinds() -> None:
    lines = [
        "x" * 130,  # hard
        "y" * 90,  # soft
        "code(); ",  # trailing whitespace (sad)
        "// TODO fix this",  # todo without issue
        "// TODO #123 fix this",  # with issue: clean
        "using namespace std;",
    ]
    violations, hard, soft = qa._line_violations(lines, TH)
    rules = [v.rule for v in violations]
    assert (hard, soft) == (1, 1)
    assert rules == [
        "line.length.hard", "line.length.soft",
        "line.trailing_whitespace", "comment.todo_without_issue",
        "namespace.using_std",
    ]


def test_line_violations_clean_input() -> None:
    violations, hard, soft = qa._line_violations(["int x;"], TH)
    assert violations == [] and (hard, soft) == (0, 0)


def test_function_and_class_scan() -> None:
    lines = [
        "int f()", "{", "    return 1;", "}", "",
        "class Big", "{", "    int x;", "};",
    ]
    masked = qa.code_mask("\n".join(lines)).splitlines()
    fns, fv = qa._function_scan(lines, masked, TH)
    classes, cv = qa._class_scan(lines, masked, TH)
    assert [f["start_line"] for f in fns] == [1]
    assert [c["start_line"] for c in classes] == [6]
    assert fv == [] and cv == []


def test_function_scan_unterminated_header_is_skipped() -> None:
    lines = ["int f()"]
    fns, violations = qa._function_scan(lines, lines, TH)
    assert fns == [] and violations == []


def test_class_scan_unterminated_is_skipped() -> None:
    lines = ["class Big"]
    classes, violations = qa._class_scan(lines, lines, TH)
    assert classes == [] and violations == []


def test_scan_files_empty_repo(tmp_path: Path) -> None:
    import subprocess
    subprocess.run(["git", "init", "-q"], cwd=tmp_path, check=True)
    entries, norms, by_rule = qa._scan_files(tmp_path, TH)
    assert entries == [] and norms == {} and dict(by_rule) == {}


def test_function_end_and_violations() -> None:
    masked = ["int f()", "{", "return 1;", "}"]
    assert qa._function_end(masked, 0) == 4
    assert qa._function_end(["int f()"], 0) is None  # sad: no brace
    assert qa._function_end(["int f()", "x {"], 0) is None  # bad shape
    over = qa._function_violations(1, 99, 61, 16, TH)
    assert [v.rule for v in over] == [
        "function.loc", "function.complexity"]
    assert qa._function_violations(1, 2, 1, 1, TH) == []


def test_counted_line_violations_empty() -> None:
    assert qa._counted_line_violations([], [], [], [], TH) == []
    found = qa._counted_line_violations([1], [], [2], [], TH)
    assert [v.rule for v in found] == [
        "line.length.hard", "line.trailing_whitespace"]


def test_function_end_brace_on_next_line_and_big_class() -> None:
    assert qa._function_end(["int f()", "{", "return 1;", "}"], 0) == 4
    big = ["class Big", "{"] + ["    int x;"] * 5 + ["};"]
    th = dict(TH)
    th["max_class_loc"] = 2
    classes, violations = qa._class_scan(big, big, th)
    assert classes[0]["loc"] > 2
    assert [v.rule for v in violations] == ["class.loc"]


def test_bulk_candidates_and_create() -> None:
    import quality_bulk_issues as bulk
    report = {"files": [
        {"path": "b.cpp", "violations": [{"rule": "r"}]},
        {"path": "", "violations": [{"rule": "r"}]},  # sad: skipped
        {"path": "a.cpp", "violations": []},  # sad: skipped
        {"path": "a.cpp", "violations": [{"rule": "r"}]},
    ]}
    assert [p for p, _ in bulk._candidates(report, 0)] == ["a.cpp", "b.cpp"]
    assert [p for p, _ in bulk._candidates(report, 1)] == ["a.cpp"]
    args = SimpleNamespace(apply=False, parent_issue=None, label=[])
    created, skipped = bulk._create_issues(
        args, Path("."), bulk._candidates(report, 0),
        {"[quality-refactor] b.cpp"})
    assert (created, skipped) == (0, 1)  # dry-run creates nothing


def test_bulk_create_apply_uses_gh(monkeypatch) -> None:  # type: ignore[no-untyped-def]
    import quality_bulk_issues as bulk
    calls: list = []
    monkeypatch.setattr(
        bulk.subprocess, "run",
        lambda cmd, **kw: calls.append((cmd, kw)))
    args = SimpleNamespace(
        apply=True, parent_issue=7, label=["b", "a", "a"])
    created, skipped = bulk._create_issues(
        args, Path("."), [("x.cpp", [{"rule": "r"}])], set())
    assert (created, skipped) == (1, 0)
    cmd, kw = calls[0]
    assert cmd[:4] == ["gh", "issue", "create", "--title"]
    assert cmd[cmd.index("--label") + 1] == "a"  # labels sorted/deduped
    assert kw["input"]  # body passed on stdin


def test_emit_prints_without_out(capsys) -> None:  # type: ignore[no-untyped-def]
    qa._emit("rendered-text", "", Path("."))
    assert capsys.readouterr().out == "rendered-text\n"


def test_attach_duplicates_build_report_and_emit(tmp_path: Path) -> None:
    from collections import Counter
    window = ["x();"] * 6
    norms = {"a.cpp": window, "b.cpp": window}
    entries = [{"path": "a.cpp", "violations": []},
               {"path": "b.cpp", "violations": []}]
    th = dict(TH)
    th["max_cross_file_duplicate_windows"] = 0
    by_rule: Counter = Counter()
    # joined window <80 chars: no duplicates attached (sad path)
    qa._attach_duplicates(entries, norms, th, by_rule)
    assert entries[0]["violations"] == []
    long_window = ["call_something_long();"] * 6
    norms = {"a.cpp": long_window, "b.cpp": long_window}
    qa._attach_duplicates(entries, norms, th, by_rule)
    assert by_rule["dry.cross_file_duplicate_windows"] == 2
    report = qa._build_report(tmp_path, TH, entries, by_rule)
    assert report["summary"]["files_scanned"] == 2
    assert report["summary"]["total_violations"] == 2
    qa._emit("hi", "out/r.txt", tmp_path)
    assert (tmp_path / "out" / "r.txt").read_text(
        encoding="utf-8") == "hi\n"
    qa._emit("hi", str(tmp_path / "abs.txt"), tmp_path)
    assert (tmp_path / "abs.txt").read_text(encoding="utf-8") == "hi\n"


# --- coverage_gate helpers -------------------------------------------

def test_parse_metrics() -> None:
    assert cg._parse_metrics("line, branch") == ("line", "branch")
    assert cg._parse_metrics("") is None  # sad: empty
    assert cg._parse_metrics("line,nope") is None  # bad: unknown


def _args(**kw: object) -> SimpleNamespace:
    base = {"update_baseline": False, "require_baseline": False,
            "no_run": True, "preset": "p", "out": "o"}
    base.update(kw)
    return SimpleNamespace(**base)


def test_check_baseline_present(tmp_path: Path) -> None:
    missing = tmp_path / "nope.json"
    assert cg._check_baseline_present(missing, _args()) == 0
    assert cg._check_baseline_present(
        missing, _args(require_baseline=True)) == 1
    present = tmp_path / "b.json"
    present.write_text("{}", encoding="utf-8")
    assert cg._check_baseline_present(present, _args()) is None
    assert cg._check_baseline_present(
        missing, _args(update_baseline=True)) is None


def test_run_coverage_step(monkeypatch) -> None:  # type: ignore[no-untyped-def]
    assert cg._run_coverage_step(_args(no_run=True)) is None
    monkeypatch.setattr(cg, "run_coverage", lambda p, o: 2)
    assert cg._run_coverage_step(_args(no_run=False)) == 0
    assert cg._run_coverage_step(
        _args(no_run=False, require_baseline=True)) == 1
    monkeypatch.setattr(cg, "run_coverage", lambda p, o: 3)
    assert cg._run_coverage_step(_args(no_run=False)) == 1
    monkeypatch.setattr(cg, "run_coverage", lambda p, o: 0)
    assert cg._run_coverage_step(_args(no_run=False)) is None


def _summary(path: Path) -> Path:
    data = {}
    for m in cg.METRICS:
        data[f"{m}_total"] = 10
        data[f"{m}_covered"] = 10
        data[f"{m}_percent"] = 100.0
    path.write_text(json.dumps(data), encoding="utf-8")
    return path


def test_read_current_branches(tmp_path: Path) -> None:
    assert cg._read_current(tmp_path / "absent.json", cg.METRICS) == 1
    bad = tmp_path / "bad.json"
    bad.write_text("not json", encoding="utf-8")
    assert cg._read_current(bad, cg.METRICS) == 1  # bad input
    empty = tmp_path / "empty.json"
    empty.write_text("{}", encoding="utf-8")
    assert cg._read_current(empty, cg.METRICS) == 1  # sad: missing
    ok = _summary(tmp_path / "ok.json")
    result = cg._read_current(ok, cg.METRICS)
    assert isinstance(result, dict) and result["line"]["uncovered"] == 0


def test_read_baseline_branches(tmp_path: Path) -> None:
    bad = tmp_path / "bad.json"
    bad.write_text("not json", encoding="utf-8")
    assert cg._read_baseline(bad, cg.METRICS) == 1
    empty = tmp_path / "empty.json"
    empty.write_text("{}", encoding="utf-8")
    assert cg._read_baseline(empty, cg.METRICS) == 1
    ok = _summary(tmp_path / "ok.json")
    assert isinstance(cg._read_baseline(ok, cg.METRICS), dict)


def test_update_baseline_marker_fallback(tmp_path: Path) -> None:
    target = tmp_path / "sub" / "baseline.json"
    state = {"line": {"total": 10.0, "covered": 9.0,
                      "uncovered": 1.0, "percent": 90.0}}
    assert cg._update_baseline(
        target, state, ("line",), 4, None) == 0  # falls back to base
    data = json.loads(target.read_text(encoding="utf-8"))
    assert data["exclusion_total"] == 4
    assert cg._update_baseline(
        target, state, ("line",), 4, 7) == 0  # prefers current
    data = json.loads(target.read_text(encoding="utf-8"))
    assert data["exclusion_total"] == 7


# --- assert_inventory helpers -----------------------------------------

def _tree(tmp_path: Path, source: str, inventory: dict) -> list[str]:
    (tmp_path / "src").mkdir(exist_ok=True)
    (tmp_path / "include").mkdir(exist_ok=True)
    (tmp_path / "src" / "a.cpp").write_text(source, encoding="utf-8")
    inv = tmp_path / "inv.json"
    inv.write_text(json.dumps(inventory), encoding="utf-8")
    return ai.inspect(tmp_path, inv)


def _record(expr: str, exact: str, **over: object) -> dict:
    rec = {"file": "src/a.cpp", "expression": expr,
           "sha256": hashlib.sha256(exact.encode()).hexdigest(),
           "justification": "reviewed"}
    rec.update(over)
    return rec


def test_inspect_happy(tmp_path: Path) -> None:
    src = "// ASSERT_INVARIANT: inv-1\nassert(x > 0);\n"
    assert _tree(tmp_path, src, {"inv-1": _record("x>0", "x > 0")}) == []


def test_inspect_missing_marker_and_unreviewed(tmp_path: Path) -> None:
    errors = _tree(tmp_path, "assert(x);\n", {})
    assert any("lacks preceding" in e for e in errors)
    src = "// ASSERT_INVARIANT: inv-9\nassert(x);\n"
    errors = _tree(tmp_path, src, {})
    assert any("unreviewed" in e for e in errors)


def test_inspect_duplicate_unterminated_and_stale(tmp_path: Path) -> None:
    src = ("// ASSERT_INVARIANT: inv-1\nassert(x);\n"
           "// ASSERT_INVARIANT: inv-1\nassert(y);\n")
    errors = _tree(tmp_path, src, {"inv-1": _record("x", "x")})
    assert any("duplicate" in e for e in errors)
    errors = _tree(
        tmp_path, "// ASSERT_INVARIANT: i\nassert(x;\n",
        {"stale-1": _record("x", "x")})
    assert any("unterminated" in e for e in errors)
    assert any("no matching" in e for e in errors)


def test_inspect_mismatch_and_bad_inventory(tmp_path: Path) -> None:
    src = "// ASSERT_INVARIANT: inv-1\nassert(x);\n"
    rec = _record("z", "z", file="src/other.cpp", justification=" ")
    errors = _tree(tmp_path, src, {"inv-1": rec})
    joined = "\n".join(errors)
    assert "file mismatch" in joined
    assert "expression changed" in joined
    assert "exact condition changed" in joined
    assert "lacks a justification" in joined


def test_inspect_bad_files(tmp_path: Path) -> None:
    inv = tmp_path / "inv.json"
    inv.write_text("[]", encoding="utf-8")
    assert ai.inspect(tmp_path, inv) == [
        "assert inventory must be a JSON object keyed by invariant ID"]
    assert ai.inspect(tmp_path, tmp_path / "absent.json")[0].startswith(
        "cannot read assert inventory")
    inv.write_text("{}", encoding="utf-8")
    errors = ai.inspect(tmp_path, inv)
    assert errors and all(
        "does not exist" in e for e in errors)  # sad: no src/include
