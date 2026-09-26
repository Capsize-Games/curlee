"""The commit hooks: quality checks before a commit, no AI attribution."""
import os
import shutil
import subprocess
from pathlib import Path

import pytest

from .helpers import REPO_ROOT

SCRIPTS = REPO_ROOT / "scripts"
GOOD = "fn f(x: Int) -> Int [ ensures result >= 0 - 1; ] { return x; }\n"
BAD = "fn g(x: Int) -> Int { return x; }\n"
CONFIG = '[scan]\ndirs = ["engine"]\n[hooks]\ncurlee_root = "../curlee"\n'


def git(root: Path, *args: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        ["git", *args], cwd=root, capture_output=True, text=True
    )


@pytest.fixture
def curlee(tmp_path: Path) -> Path:
    """A stand-in Curlee checkout with the package and the hooks."""
    target = tmp_path / "curlee" / "scripts"
    shutil.copytree(
        SCRIPTS / "curlee_quality",
        target / "curlee_quality",
        ignore=shutil.ignore_patterns("__pycache__", "tests"),
    )
    shutil.copytree(SCRIPTS / "hooks", target / "hooks")
    shutil.copy(SCRIPTS / "install-hooks.sh", target)
    return target.parent


@pytest.fixture
def repo(tmp_path: Path, curlee: Path) -> Path:
    root = tmp_path / "consumer"
    root.mkdir()
    (root / "quality.toml").write_text(CONFIG, encoding="utf-8")
    for command in (["init", "-q"], ["config", "user.name", "t"],
                    ["config", "user.email", "t@example.com"]):
        git(root, *command)
    installed = subprocess.run(
        ["sh", str(curlee / "scripts" / "install-hooks.sh")],
        cwd=root, capture_output=True, text=True,
    )
    assert installed.returncode == 0, installed.stderr
    return root


def commit(
    root: Path, path: str, text: str
) -> subprocess.CompletedProcess[str]:
    target = root / path
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(text, encoding="utf-8")
    git(root, "add", "-A")
    return git(root, "commit", "-q", "-m", "Add a file")


def test_a_clean_change_commits(repo: Path) -> None:
    assert commit(repo, "engine/a.curlee", GOOD).returncode == 0


def test_a_function_without_a_contract_blocks_the_commit(repo: Path) -> None:
    done = commit(repo, "engine/a.curlee", GOOD + BAD)
    assert done.returncode != 0
    assert "no contract" in done.stderr


def test_a_change_to_other_files_skips_the_checks(repo: Path) -> None:
    commit(repo, "engine/a.curlee", GOOD)
    assert commit(repo, "notes.md", "text\n").returncode == 0


def test_the_hooks_skip_quietly_without_a_curlee_checkout(
    repo: Path, curlee: Path
) -> None:
    shutil.rmtree(curlee / "scripts" / "curlee_quality")
    (repo / "quality.toml").write_text('[scan]\ndirs = ["engine"]\n', "utf-8")
    assert commit(repo, "engine/a.curlee", BAD).returncode == 0


def test_the_environment_names_the_checkout(
    repo: Path, curlee: Path, tmp_path: Path
) -> None:
    moved = tmp_path / "elsewhere"
    curlee.rename(moved)
    (repo / "quality.toml").write_text('[scan]\ndirs = ["engine"]\n', "utf-8")
    (repo / "engine").mkdir()
    (repo / "engine" / "a.curlee").write_text(BAD, encoding="utf-8")
    git(repo, "add", "-A")
    hook = moved / "scripts" / "hooks" / "pre-commit"
    env = {**os.environ, "CURLEE_ROOT": str(moved)}
    done = subprocess.run(
        [str(hook)], cwd=repo, env=env, capture_output=True, text=True
    )
    assert done.returncode != 0
    assert "no contract" in done.stderr


def message(root: Path, text: str) -> subprocess.CompletedProcess[str]:
    (root / "msg.txt").write_text(text, encoding="utf-8")
    hooks = Path(git(root, "config", "core.hooksPath").stdout.strip())
    return subprocess.run(
        [str(hooks / "commit-msg"), str(root / "msg.txt")],
        capture_output=True, text=True,
    )


@pytest.mark.parametrize("text", [
    "Add x\n\nCo-Authored-By: Claude <noreply@anthropic.com>\n",
    "Add x\n\nCo-authored-by: an AI assistant\n",
    "Add x\n\nGenerated with Claude Code\n",
    "Add x\n\nSee https://claude.ai/code/session_1\n",
])
def test_ai_attribution_is_rejected(repo: Path, text: str) -> None:
    assert message(repo, text).returncode != 0


@pytest.mark.parametrize("text", [
    "Add the AI Runner client\n",
    "Add x\n\nCo-Authored-By: Jo Doe <jo@example.com>\n",
    "Count generated files\n",
])
def test_ordinary_messages_pass(repo: Path, text: str) -> None:
    assert message(repo, text).returncode == 0


def test_copy_mode_copies_the_hooks(curlee: Path, tmp_path: Path) -> None:
    root = tmp_path / "copy"
    root.mkdir()
    git(root, "init", "-q")
    subprocess.run(
        ["sh", str(curlee / "scripts" / "install-hooks.sh"), "--copy"],
        cwd=root, check=True, capture_output=True,
    )
    hooks = Path(git(root, "config", "core.hooksPath").stdout.strip())
    assert "CURLEE_ROOT" not in (hooks / "commit-msg").read_text("utf-8")
    assert (hooks / "curlee-root.sh").exists()
