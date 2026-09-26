"""Small projects on disk for the tests, and a way to run a check."""
from pathlib import Path

from curlee_quality.cli import main

REPO_ROOT = Path(__file__).resolve().parents[3]

CONFIG = """[scan]
dirs = ["engine", "tools"]
suffixes = [".curlee", ".c", ".py"]

[ledgers]
contracts = "tools/contracts_debt.txt"
magic = "tools/magic_numbers_debt.txt"
sizes = "tools/size_debt.txt"
"""


def run(check: str, root: Path, *flags: str) -> int:
    return main([check, *flags, "--root", str(root)])


def project(root: Path, source: str, ledger: str | None, name: str) -> Path:
    """A repository with one Curlee file and, if given, one ledger."""
    (root / "engine").mkdir(parents=True)
    (root / "engine" / "m.curlee").write_text(source, encoding="utf-8")
    (root / "tools").mkdir()
    (root / "quality.toml").write_text(CONFIG, encoding="utf-8")
    if ledger is not None:
        (root / "tools" / name).write_text(ledger, encoding="utf-8")
    return root
