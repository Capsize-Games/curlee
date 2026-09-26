"""A Curlee function declaration and its contract."""
from dataclasses import dataclass

from .clause import ContractClause


@dataclass(frozen=True)
class Function:
    """A function declaration with the clauses of its contract."""

    name: str
    line: int
    is_extern: bool
    clauses: list[ContractClause]
    body: str = ""

    @property
    def body_lines(self) -> int:
        """Physical lines from the `{` to the `}`, both included."""
        return self.body.count("\n") + 1 if self.body else 0

    @property
    def has_contract(self) -> bool:
        return bool(self.clauses)
