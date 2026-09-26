"""Run the Curlee quality checks; see docs/quality-checks.md.

Usage: python3 scripts/curlee_quality/check.py \
    {contracts,magic,sizes,all} [--report] [--write-debt] [--root DIR]
"""
import sys
from pathlib import Path


def run() -> int:
    """Put `scripts/` on the import path and run the command line."""
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
    from curlee_quality.cli import main

    return main()


if __name__ == "__main__":
    sys.exit(run())
