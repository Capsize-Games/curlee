"""The size check: the limits, the ceiling and the CLI."""
from pathlib import Path

from curlee_quality.config import Config, load_config
from curlee_quality.contracts.parser import parse_source
from curlee_quality.contracts.tree import parse_tree
from curlee_quality.size.ceiling import (
    load_ceiling,
    problems,
    write_ceiling,
)
from curlee_quality.size.measure import (
    function_sizes,
    long_lines,
    oversize,
    source_files,
)

from .helpers import REPO_ROOT, project, run

LEDGER = "size_debt.txt"
DEFAULT = Config(dirs=("engine", "tools"), suffixes=(".curlee", ".c", ".py"))


def function_of(lines: int) -> str:
    body = "".join("  x = 1;\n" for _ in range(lines - 2))
    return f"fn big() -> Unit\n{{\n{body}}}\n"


def test_the_default_limits_are_the_owners_standards() -> None:
    config = Config()
    assert config.function_lines == 20
    assert config.file_lines == 150
    assert config.line_chars == 79


def test_body_lines_count_from_the_brace_to_the_brace() -> None:
    (func,) = parse_source("fn f() {\n  a;\n  b;\n}\n")
    assert func.body_lines == 4
    (short,) = parse_source("fn f() { return; }\n")
    assert short.body_lines == 1
    (extern,) = parse_source("extern fn e() -> Int;\n")
    assert extern.body_lines == 0


def test_the_function_limit_is_twenty_lines() -> None:
    ok, over = function_of(20), function_of(21)
    assert function_sizes({"a.curlee": parse_source(ok)}, DEFAULT) == {}
    assert function_sizes({"a.curlee": parse_source(over)}, DEFAULT) == {
        "function a.curlee::big": 21
    }


def test_the_file_limit_is_a_hundred_and_fifty_lines(tmp_path: Path) -> None:
    (tmp_path / "engine").mkdir()
    for name, lines in (("ok", 150), ("big", 151)):
        path = tmp_path / "engine" / f"{name}.curlee"
        path.write_text("// c\n" * lines, encoding="utf-8")
    tree = parse_tree(tmp_path, DEFAULT)
    assert oversize(tmp_path, tree, DEFAULT) == {"file engine/big.curlee": 151}


def test_lines_over_the_width_are_counted_per_file(tmp_path: Path) -> None:
    (tmp_path / "tools").mkdir()
    text = ("x" * 79 + "\n") + ("x" * 80 + "\n")
    (tmp_path / "tools" / "a.py").write_text(text * 2, encoding="utf-8")
    assert long_lines(tmp_path, DEFAULT) == {"long-lines tools/a.py": 2}


def test_suffixes_and_excluded_paths_decide_what_is_measured(
    tmp_path: Path,
) -> None:
    names = ("engine/a.c", "tools/b.py", "tools/d.txt", "tools/.venv/e.py",
             "tools/build/f.py", "engine/x/g.curlee", "engine/gen/h.c",
             "engine/skip.c", "other/i.c")
    for name in names:
        path = tmp_path / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("x\n", encoding="utf-8")
    config = Config(
        dirs=("engine", "tools", "missing"),
        suffixes=(".c", ".py", ".curlee"),
        exclude=frozenset({".venv", "build", "engine/gen", "engine/skip.c"}),
    )
    found = {p.relative_to(tmp_path).as_posix()
             for p in source_files(tmp_path, config)}
    assert found == {"engine/a.c", "tools/b.py", "engine/x/g.curlee"}


def test_ceiling_problems() -> None:
    ledger = Path("l.txt")
    assert problems({"f": 30}, {"f": 30}, ledger) == []
    assert len(problems({"f": 31}, {"f": 30}, ledger)) == 1
    assert len(problems({"f": 25}, {"f": 30}, ledger)) == 1
    assert len(problems({"new": 21}, {}, ledger)) == 1
    assert len(problems({}, {"gone": 30}, ledger)) == 1
    assert "l.txt" in problems({"f": 25}, {"f": 30}, ledger)[0]


def test_the_ceiling_file_round_trips(tmp_path: Path) -> None:
    path = tmp_path / "size.txt"
    write_ceiling(path, {"function b.curlee::g": 40, "file a.curlee": 300})
    assert path.read_text("utf-8") == (
        "file a.curlee 300\nfunction b.curlee::g 40\n"
    )
    assert load_ceiling(path)["function b.curlee::g"] == 40
    assert load_ceiling(tmp_path / "missing.txt") == {}


def test_the_cli_enforces_the_ceiling(tmp_path: Path) -> None:
    entry = "function engine/m.curlee::big"
    cases = ((f"{entry} 29\n", 1), (f"{entry} 30\n", 0),
             (f"{entry} 31\n", 1), ("", 1))
    for index, (ceiling, expected) in enumerate(cases):
        root = project(
            tmp_path / str(index), function_of(30), ceiling, LEDGER
        )
        assert run("sizes", root) == expected


def test_write_debt_then_check_passes(tmp_path: Path) -> None:
    root = project(tmp_path, function_of(30), None, LEDGER)
    assert run("sizes", root, "--write-debt") == 0
    ledger = load_ceiling(root / load_config(root).sizes_ledger)
    assert ledger == {"function engine/m.curlee::big": 30}
    assert run("sizes", root, "--report") == 0


def test_the_committed_ceiling_is_the_tree() -> None:
    assert run("sizes", REPO_ROOT) == 0
    config = load_config(REPO_ROOT)
    tree = parse_tree(REPO_ROOT, config)
    assert load_ceiling(REPO_ROOT / config.sizes_ledger) == oversize(
        REPO_ROOT, tree, config
    )
