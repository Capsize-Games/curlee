"""The contract check: vacuity rules, the debt list and the CLI."""
from pathlib import Path

import pytest
from curlee_quality.config import load_config
from curlee_quality.contracts.clause import ContractClause
from curlee_quality.contracts.debt import load_debt, uncovered, write_debt
from curlee_quality.contracts.tree import parse_tree
from curlee_quality.contracts.vacuity import vacuity

from .helpers import REPO_ROOT, project, run

WITH = "fn a(x: Int) -> Int [ requires x >= 0; ensures result >= 0; ] {}\n"
WITHOUT = "fn b(x: Int) -> Int { return x; }\n"
LEDGER = "contracts_debt.txt"


@pytest.mark.parametrize(
    ("kind", "text", "vacuous"),
    [
        ("requires", "true", True),
        ("ensures", "true", True),
        ("ensures", "result == result", True),
        ("ensures", "result >= result", True),
        ("requires", "", True),
        ("fuel", "1000000", True),
        ("fuel", "3 * n + 10", False),
        ("requires", "0 <= i && i < 16", False),
        ("ensures", "result >= 0", False),
    ],
)
def test_vacuity(kind: str, text: str, vacuous: bool) -> None:
    assert (vacuity(ContractClause(kind, text)) is not None) is vacuous


def test_the_debt_file_is_sorted_and_ignores_comments(tmp_path: Path) -> None:
    path = tmp_path / "debt.txt"
    write_debt(path, {"b.curlee::z", "a.curlee::y"})
    assert path.read_text("utf-8") == "a.curlee::y\nb.curlee::z\n"
    path.write_text("# note\n\na.curlee::y\n", encoding="utf-8")
    assert load_debt(path) == {"a.curlee::y"}
    assert load_debt(tmp_path / "missing.txt") == set()


def test_a_function_without_a_contract_needs_a_debt_entry(
    tmp_path: Path,
) -> None:
    source = WITH + WITHOUT
    assert run("contracts", project(tmp_path / "a", source, "", LEDGER)) == 1
    listed = "engine/m.curlee::b\n"
    root = project(tmp_path / "b", source, listed, LEDGER)
    assert run("contracts", root) == 0


def test_a_debt_entry_for_a_covered_function_is_stale(tmp_path: Path) -> None:
    root = project(tmp_path, WITH, "engine/m.curlee::a\n", LEDGER)
    assert run("contracts", root) == 1


def test_only_vacuous_clauses_are_no_contract(tmp_path: Path) -> None:
    source = "fn f() -> Int [ requires true; ] { return 0; }\n"
    root = project(tmp_path / "a", source, "", LEDGER)
    assert run("contracts", root) == 1
    listed = "engine/m.curlee::f\n"
    root = project(tmp_path / "b", source, listed, LEDGER)
    assert run("contracts", root) == 0


def test_a_vacuous_clause_next_to_a_real_one_fails(tmp_path: Path) -> None:
    source = (
        "fn f() -> Int [ requires true; ensures result >= 0; ] "
        "{ return 0; }\n"
    )
    root = project(tmp_path, source, "", LEDGER)
    assert run("contracts", root) == 1


def test_write_debt_then_check_passes(tmp_path: Path) -> None:
    root = project(tmp_path, WITH + WITHOUT, None, LEDGER)
    assert run("contracts", root, "--write-debt") == 0
    ledger = root / load_config(root).contracts_ledger
    assert load_debt(ledger) == {"engine/m.curlee::b"}
    assert run("contracts", root, "--report") == 0


def test_a_file_that_does_not_parse_fails_the_check(tmp_path: Path) -> None:
    root = project(tmp_path, "fn f() {\n", "", LEDGER)
    assert run("contracts", root) == 1


def test_the_committed_debt_list_is_the_tree() -> None:
    assert run("contracts", REPO_ROOT) == 0
    config = load_config(REPO_ROOT)
    ledger = load_debt(REPO_ROOT / config.contracts_ledger)
    assert ledger == uncovered(parse_tree(REPO_ROOT, config))


def test_every_curlee_file_in_the_tree_parses() -> None:
    tree = parse_tree(REPO_ROOT, load_config(REPO_ROOT))
    assert sum(len(funcs) for funcs in tree.values()) > 100
    assert all(f.name for funcs in tree.values() for f in funcs)
