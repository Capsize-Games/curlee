"""The size auditor ignores braces inside literals and comments.

`quality_audit` counts braces to find function boundaries. A `{` or `}`
written inside a string or character literal must not unbalance that
count, or two real functions get merged into one fabricated blob.
"""
from pathlib import Path

from quality_audit import DEFAULT_THRESHOLDS, analyze_file

SNIPPET = """\
int first(int c)
{
    if (c == '{')
    {
        return 1;
    }
    return 0;
}

const char* second()
{
    return "a{b}";
}
"""


def test_braces_in_literals_do_not_merge_functions(tmp_path: Path) -> None:
    path = tmp_path / "snippet.cpp"
    path.write_text(SNIPPET, encoding="utf-8")
    metrics, _, _ = analyze_file(path, DEFAULT_THRESHOLDS)
    starts = sorted(fn["start_line"] for fn in metrics["functions"])
    assert starts == [1, 10]
    assert all(fn["loc"] < 20 for fn in metrics["functions"])
