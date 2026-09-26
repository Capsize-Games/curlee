"""Find Curlee functions and the clauses of their contracts."""
import re
from pathlib import Path

from .clause import CLAUSE_KINDS, ContractClause
from .function import Function

_DECL = re.compile(
    r"^[ \t]*((?:ghost[ \t]+|extern[ \t]+)?)fn[ \t]+(\w+)[ \t]*\(", re.M
)
_BLANKABLE = re.compile(r'//[^\n]*|"(?:\\.|[^"\\\n])*"')


def mask(text: str) -> str:
    """Blank out comments and string literals, keeping every offset."""
    return _BLANKABLE.sub(
        lambda m: re.sub(r"[^\n]", " ", m.group()), text
    )


def _match(masked: str, at: int, opening: str, closing: str) -> int:
    """Offset just past the closer of the opener at `at`."""
    depth = 0
    for i in range(at, len(masked)):
        if masked[i] in opening:
            depth += 1
        elif masked[i] in closing:
            depth -= 1
            if depth == 0:
                return i + 1
    raise ValueError(f"unclosed {opening} at offset {at}")


def _close(masked: str, at: int) -> int:
    """Offset just past the bracket that closes the one at `at`."""
    return _match(masked, at, "([", ")]")


def _close_brace(masked: str, at: int) -> int:
    """Offset just past the `}` that closes the `{` at `at`."""
    return _match(masked, at, "{", "}")


def _skip_space(masked: str, at: int) -> int:
    while at < len(masked) and masked[at].isspace():
        at += 1
    return at


def _skip_return_type(masked: str, at: int) -> int:
    """Offset of the contract `[`, the body `{` or the `;` after `at`."""
    at = _skip_space(masked, at)
    if not masked.startswith("->", at):
        return at
    at = _skip_space(masked, at + 2)
    if masked[at] == "[":
        return _skip_space(masked, _close(masked, at))
    while masked[at] not in "[{;":
        at += 1
    return at


def _clause(text: str) -> ContractClause | None:
    words = " ".join(text.split()).split(" ", 1)
    if words[0] not in CLAUSE_KINDS:
        return None
    return ContractClause(words[0], words[1] if len(words) > 1 else "")


def _clauses(contract: str) -> list[ContractClause]:
    """Split a contract at the `;` that are not inside brackets."""
    found: list[ContractClause] = []
    depth = 0
    start = 0
    for i, char in enumerate(contract):
        if char in "([":
            depth += 1
        elif char in ")]":
            depth -= 1
        elif char == ";" and depth == 0:
            clause = _clause(contract[start:i])
            found.extend([clause] if clause else [])
            start = i + 1
    return found


def _contract(masked: str, at: int) -> tuple[list[ContractClause], int]:
    """The clauses of the contract at `at` and the offset after it."""
    if masked[at] != "[":
        return [], at
    close = _close(masked, at)
    return _clauses(masked[at + 1 : close - 1]), _skip_space(masked, close)


def _function(text: str, masked: str, match: re.Match[str]) -> Function:
    end = _close(masked, match.end() - 1)
    clauses, at = _contract(masked, _skip_return_type(masked, end))
    body = masked[at : _close_brace(masked, at)] if masked[at] == "{" else ""
    return Function(
        name=match.group(2),
        line=text.count("\n", 0, match.start()) + 1,
        is_extern="extern" in match.group(1),
        clauses=clauses,
        body=body,
    )


def parse_source(text: str) -> list[Function]:
    """All function declarations in Curlee source text."""
    masked = mask(text)
    return [_function(text, masked, m) for m in _DECL.finditer(masked)]


def parse_curlee_file(path: Path) -> list[Function]:
    """All function declarations in a Curlee source file."""
    try:
        return parse_source(path.read_text(encoding="utf-8"))
    except ValueError as error:
        raise ValueError(f"{path}: {error}") from error
