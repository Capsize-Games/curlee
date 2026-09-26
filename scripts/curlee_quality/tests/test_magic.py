"""The magic-number check: what it counts, the ceiling and the CLI."""
from pathlib import Path

import pytest
from curlee_quality.config import load_config
from curlee_quality.contracts.parser import parse_source
from curlee_quality.contracts.tree import parse_tree
from curlee_quality.magic.debt import load_debt, problems, write_debt
from curlee_quality.magic.scan import count_by_file, literals, value

from .helpers import REPO_ROOT, project, run

ALLOWED = frozenset({0, 1, 2})
LEDGER = "magic_numbers_debt.txt"


def found(source: str, allowed: frozenset[int] = ALLOWED) -> list[str]:
    return literals(parse_source(source)[0], allowed)


def test_zero_one_and_two_are_allowed() -> None:
    assert found("fn f() -> Int { return 0 + 1 + 2; }\n") == []


def test_the_allowed_numbers_are_configurable() -> None:
    source = "fn f() -> Int { return 0 + 1 + 2; }\n"
    assert found(source, frozenset({0})) == ["1", "2"]


def test_other_numbers_in_a_body_are_counted_in_any_base() -> None:
    source = "fn f() -> Int { return 3 + 0x10 + 1_000; }\n"
    assert found(source) == ["3", "0x10", "1_000"]


def test_contract_clauses_count_too() -> None:
    source = "fn f(x: Int) -> Int [ requires x < 16; ] { return x; }\n"
    assert found(source) == ["16"]


def test_loop_ranges_and_array_repeat_counts_count() -> None:
    source = "fn f() { let a: [Int; 8] = [0; 8]; for (i in 0..8) { } }\n"
    assert found(source) == ["8", "8"]


def test_numbers_in_names_comments_strings_and_consts_do_not() -> None:
    source = (
        "const LIMIT: Int = 16;\n"
        "// 5 is not counted\n"
        'fn f4(x3: Int) -> Int { let s: Int = "7"; return x3 + LIMIT; }\n'
    )
    assert found(source) == []


def test_a_body_ends_at_its_own_brace() -> None:
    source = "fn a() { if (x) { } }\nfn b() -> Int { return 9; }\n"
    first, second = parse_source(source)
    assert literals(first, ALLOWED) == []
    assert literals(second, ALLOWED) == ["9"]


@pytest.mark.parametrize(
    ("text", "number"), [("0x1F", 31), ("1_000", 1000), ("007", 7)]
)
def test_value(text: str, number: int) -> None:
    assert value(text) == number


def test_ceiling_problems() -> None:
    ledger = Path("l.txt")
    assert problems({"a": 3}, {"a": 3}, ledger) == []
    assert len(problems({"a": 4}, {"a": 3}, ledger)) == 1
    assert len(problems({"a": 2}, {"a": 3}, ledger)) == 1
    assert len(problems({"new": 1}, {}, ledger)) == 1
    assert len(problems({}, {"gone": 2}, ledger)) == 1
    assert "l.txt" in problems({"a": 2}, {"a": 3}, ledger)[0]


def test_the_ceiling_file_round_trips(tmp_path: Path) -> None:
    path = tmp_path / "debt.txt"
    write_debt(path, {"b.curlee": 2, "a.curlee": 9})
    assert path.read_text("utf-8") == "9 a.curlee\n2 b.curlee\n"
    assert load_debt(path) == {"a.curlee": 9, "b.curlee": 2}
    assert load_debt(tmp_path / "missing.txt") == {}


def test_the_cli_enforces_the_ceiling(tmp_path: Path) -> None:
    source = "fn f() -> Int { return 7 + 9; }\n"
    for ceiling, expected in (("1", 1), ("2", 0), ("3", 1)):
        entry = f"{ceiling} engine/m.curlee\n"
        root = project(tmp_path / ceiling, source, entry, LEDGER)
        assert run("magic", root) == expected


def test_write_debt_then_check_passes(tmp_path: Path) -> None:
    root = project(tmp_path, "fn f() -> Int { return 7; }\n", None, LEDGER)
    assert run("magic", root, "--write-debt") == 0
    ledger = root / load_config(root).magic_ledger
    assert load_debt(ledger) == {"engine/m.curlee": 1}
    assert run("magic", root, "--report") == 0


def test_the_committed_ceiling_is_the_tree() -> None:
    assert run("magic", REPO_ROOT) == 0
    config = load_config(REPO_ROOT)
    counts = count_by_file(parse_tree(REPO_ROOT, config), config.allowed)
    assert load_debt(REPO_ROOT / config.magic_ledger) == counts
