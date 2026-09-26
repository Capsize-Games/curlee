"""Rules for contract clauses that say nothing."""
import re

from .clause import ContractClause

HUGE_FUEL = 1_000_000
_SELF_COMPARE = re.compile(r"^result\s*(==|>=|<=)\s*result$")


def vacuity(clause: ContractClause) -> str | None:
    """Why the clause says nothing, or None if it says something."""
    text = " ".join(clause.text.split())
    if not text:
        return "empty clause"
    if clause.kind in ("requires", "ensures") and text == "true":
        return "always true"
    if clause.kind == "ensures" and _SELF_COMPARE.match(text):
        return "compares the result with itself"
    if clause.kind == "fuel" and text.isdigit():
        if int(text) >= HUGE_FUEL:
            return "the bound is too large to be a bound"
    return None
