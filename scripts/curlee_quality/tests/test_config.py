"""quality.toml: defaults, overrides and the `all` command."""
from pathlib import Path

from curlee_quality.config import Config, is_excluded, load_config

from .helpers import CONFIG, project, run


def test_a_missing_file_gives_the_defaults(tmp_path: Path) -> None:
    config = load_config(tmp_path)
    assert config == Config()
    assert config.allowed == {0, 1, 2}
    assert config.dirs == (".",)
    assert config.suffixes == (".curlee",)


def test_missing_keys_use_the_defaults(tmp_path: Path) -> None:
    (tmp_path / "quality.toml").write_text(
        '[limits]\nfile_lines = 300\n', encoding="utf-8"
    )
    config = load_config(tmp_path)
    assert config.file_lines == 300
    assert config.function_lines == 20
    assert config.line_chars == 79


def test_every_key_can_be_set(tmp_path: Path) -> None:
    (tmp_path / "quality.toml").write_text(
        '[scan]\ndirs = ["a"]\nsuffixes = [".x"]\nexclude = ["b"]\n'
        "[limits]\nfunction_lines = 5\nfile_lines = 6\nline_chars = 7\n"
        "allowed_literals = [0, 10]\n"
        '[ledgers]\ncontracts = "c.txt"\nmagic = "m.txt"\nsizes = "s.txt"\n',
        encoding="utf-8",
    )
    assert load_config(tmp_path) == Config(
        dirs=("a",),
        suffixes=(".x",),
        exclude=frozenset({"b"}),
        function_lines=5,
        file_lines=6,
        line_chars=7,
        allowed=frozenset({0, 10}),
        contracts_ledger=Path("c.txt"),
        magic_ledger=Path("m.txt"),
        sizes_ledger=Path("s.txt"),
    )


def test_a_directory_name_or_a_path_excludes() -> None:
    exclude = frozenset({"build", "a/b", "c/d.curlee"})
    assert is_excluded(Path("x/build/y.c"), exclude)
    assert is_excluded(Path("a/b/y.c"), exclude)
    assert is_excluded(Path("c/d.curlee"), exclude)
    assert not is_excluded(Path("a/bc/y.c"), exclude)
    assert not is_excluded(Path("c/e.curlee"), exclude)


def test_a_boolean_is_not_a_number(tmp_path: Path) -> None:
    # TOML `true` parses to Python bool, which isinstance() accepts as int;
    # it must fall back to the defaults, not become a limit of 1.
    (tmp_path / "quality.toml").write_text(
        "[limits]\nfunction_lines = true\nfile_lines = 5.5\n"
        'line_chars = "wide"\nallowed_literals = [true, 3, 2.5, "x"]\n',
        encoding="utf-8",
    )
    config = load_config(tmp_path)
    assert config.function_lines == 20
    assert config.file_lines == 150
    assert config.line_chars == 79
    assert config.allowed == {3}


def test_all_runs_every_check(tmp_path: Path) -> None:
    source = "fn f() -> Int { return 7; }\n"
    root = project(tmp_path, source, None, "unused.txt")
    assert (root / "quality.toml").read_text("utf-8") == CONFIG
    assert run("all", root) == 1
    assert run("all", root, "--write-debt") == 0
    assert run("all", root) == 0
    for name in ("contracts_debt", "magic_numbers_debt", "size_debt"):
        assert (root / "tools" / f"{name}.txt").exists()
