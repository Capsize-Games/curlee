"""The command line: `check.py {contracts,magic,sizes,all}`."""
import argparse
import sys
from collections.abc import Callable
from pathlib import Path

from .config import Config, load_config
from .contracts import check as contracts
from .magic import check as magic
from .size import check as sizes

Check = Callable[[Path, Config, bool, bool], int]
CHECKS: dict[str, Check] = {
    "contracts": contracts.run,
    "magic": magic.run,
    "sizes": sizes.run,
}


def parse_args(argv: list[str] | None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Check Curlee source: contracts, magic numbers, sizes."
    )
    parser.add_argument("check", choices=[*CHECKS, "all"])
    parser.add_argument("--report", action="store_true")
    parser.add_argument("--write-debt", action="store_true")
    parser.add_argument("--root", type=Path, default=Path.cwd())
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    """Run the chosen check (or all); the exit status is 1 if any fails."""
    args = parse_args(argv)
    root = args.root.resolve()
    config = load_config(root)
    names = list(CHECKS) if args.check == "all" else [args.check]
    try:
        codes = [
            CHECKS[name](root, config, args.report, args.write_debt)
            for name in names
        ]
    except ValueError as error:
        print(f"cannot parse: {error}", file=sys.stderr)
        return 1
    return 1 if any(codes) else 0
