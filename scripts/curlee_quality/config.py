"""The settings of a repository, read from its `quality.toml`."""
import tomllib
from dataclasses import dataclass, replace
from pathlib import Path

CONFIG_FILE = "quality.toml"
DEFAULT_EXCLUDE = (".git", ".venv", "build", "tmp", "__pycache__")


@dataclass(frozen=True)
class Config:
    """Where to look, what to measure and where the ledgers are."""

    dirs: tuple[str, ...] = (".",)
    suffixes: tuple[str, ...] = (".curlee",)
    exclude: frozenset[str] = frozenset(DEFAULT_EXCLUDE)
    function_lines: int = 20
    file_lines: int = 150
    line_chars: int = 79
    allowed: frozenset[int] = frozenset({0, 1, 2})
    contracts_ledger: Path = Path("quality") / "contracts_debt.txt"
    magic_ledger: Path = Path("quality") / "magic_numbers_debt.txt"
    sizes_ledger: Path = Path("quality") / "size_debt.txt"


def is_excluded(rel: Path, exclude: frozenset[str]) -> bool:
    """Whether a path from the root has an excluded directory name, or is
    an excluded file or directory given as a path from the root."""
    posix = rel.as_posix()
    return bool(exclude & set(rel.parts)) or any(
        posix == entry or posix.startswith(entry + "/") for entry in exclude
    )


def _section(data: dict[str, object], name: str) -> dict[str, object]:
    section = data.get(name, {})
    return section if isinstance(section, dict) else {}


def _text_list(value: object, default: tuple[str, ...]) -> tuple[str, ...]:
    if isinstance(value, list) and all(isinstance(v, str) for v in value):
        return tuple(value)
    return default


def _number(value: object, default: int) -> int:
    # `type(...) is int`, not isinstance: TOML booleans are Python bools,
    # an int subclass, and must not become a limit of 0/1.
    return value if type(value) is int else default


def _ledger(value: object, default: Path) -> Path:
    return Path(value) if isinstance(value, str) else default


def _limits(config: Config, data: dict[str, object]) -> Config:
    limits = _section(data, "limits")
    literals = limits.get("allowed_literals", sorted(config.allowed))
    allowed = [v for v in literals if type(v) is int]
    return replace(
        config,
        function_lines=_number(
            limits.get("function_lines"), config.function_lines
        ),
        file_lines=_number(limits.get("file_lines"), config.file_lines),
        line_chars=_number(limits.get("line_chars"), config.line_chars),
        allowed=frozenset(allowed),
    )


def load_config(root: Path) -> Config:
    """The settings in `root/quality.toml`; missing keys use defaults."""
    path = root / CONFIG_FILE
    base = Config()
    if not path.exists():
        return base
    data = tomllib.loads(path.read_text(encoding="utf-8"))
    scan, ledgers = _section(data, "scan"), _section(data, "ledgers")
    scanned = Config(
        dirs=_text_list(scan.get("dirs"), base.dirs),
        suffixes=_text_list(scan.get("suffixes"), base.suffixes),
        exclude=frozenset(_text_list(scan.get("exclude"), DEFAULT_EXCLUDE)),
        contracts_ledger=_ledger(
            ledgers.get("contracts"), base.contracts_ledger
        ),
        magic_ledger=_ledger(ledgers.get("magic"), base.magic_ledger),
        sizes_ledger=_ledger(ledgers.get("sizes"), base.sizes_ledger),
    )
    return _limits(scanned, data)
