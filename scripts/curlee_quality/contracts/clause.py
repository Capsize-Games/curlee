"""One clause of a Curlee contract."""
from dataclasses import dataclass

CLAUSE_KINDS = ("requires", "ensures", "fuel")


@dataclass(frozen=True)
class ContractClause:
    """A `requires`, `ensures` or `fuel` clause and its text."""

    kind: str
    text: str
