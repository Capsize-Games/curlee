# Quality checks for Curlee source

`scripts/curlee_quality/` checks Curlee source (`.curlee` files) against three
standards, and file and line sizes for other source files. One
implementation serves this repository and any project that writes Curlee.
It needs Python 3.11 or later (it reads `quality.toml` with `tomllib`) and no
packages.

```
python3 scripts/curlee_quality/check.py {contracts,magic,sizes,all} \
    [--report] [--write-debt] [--root DIR]
```

`--root` is the repository to check (default: the current directory). Its
settings are in `quality.toml` at that root. The exit status is 1 if any
selected check fails.

## The checks

**contracts.** Every function under the scanned directories needs a contract:
a `requires`, `ensures` or `fuel` clause. A clause that says nothing, such as
`requires true` or `ensures result == result`, is not a contract: a function
whose clauses are all like that is listed in the ledger like one with no
contract, and such a clause next to a real one fails the check. Functions that
still have no contract are listed, one `path::function` per line, in the
contracts ledger. A function missing from that list needs a contract, and a
listed function that has one must be removed from the list. `--report` shows
the gaps by file and the clause texts that repeat on five or more functions.

**magic.** A numeric literal other than the allowed ones (0, 1 and 2) in a
function body or contract should be a named `const`. Each file that still has
such literals is listed with its count (`count path`) in the magic ledger. A
file may not go over its count, a new file has none, and a count that has
dropped must be lowered. `--report` shows the files with the most literals and
the numbers used most.

**sizes.** A function body may span at most 20 lines (braces included). A
source file may have at most 150 lines, and a line at most 79 characters. What
is over today is listed in the sizes ledger: `function path::name lines`,
`file path lines`, and `long-lines path count`. An item may not grow past its
entry, a new item has none, and an entry whose item has shrunk must be lowered
or removed. Function sizes are measured for Curlee functions; file and line
sizes for every file whose suffix is listed in `quality.toml`. `--report` shows
the largest items.

Each ledger only shrinks. Never add to a ledger to make new code pass. After
you improve code, `--write-debt` rewrites the ledgers of the selected checks
from the tree; review the diff before committing it.

A file that does not parse (an unclosed bracket or brace) fails every check
and is named in the error. List such files under `exclude`.

## quality.toml

Every key is optional. This is the file of this repository, with the
defaults spelled out:

```toml
[scan]
dirs = ["stdlib", "examples", "tests"]   # default: ["."]
suffixes = [".curlee"]                    # size and line-width checks
exclude = ["tests/fixtures", "tests/codegen"]  # and others, see below
[limits]
function_lines = 20
file_lines = 150
line_chars = 79
allowed_literals = [0, 1, 2]
[ledgers]                                 # paths from the repository root
contracts = "scripts/quality/contracts_debt.txt"
magic = "scripts/quality/magic_numbers_debt.txt"
sizes = "scripts/quality/size_debt.txt"
[hooks]
curlee_root = "../curlee"                 # path from the repository root
```

`exclude` lists directory names (skipped wherever they occur) and paths from
the root (a file or a directory). The default is `.git`, `.venv`, `build`,
`tmp` and `__pycache__`; setting the key replaces that list. The default
ledgers are `quality/contracts_debt.txt`, `quality/magic_numbers_debt.txt`
and `quality/size_debt.txt`.

The retro engine, a project with Curlee, C and Python sources, uses:

```toml
[scan]
dirs = ["engine", "games", "platform", "tools", "tests"]
suffixes = [".curlee", ".c", ".h", ".py"]
exclude = [".venv", "build", "tmp", "__pycache__"]

[ledgers]
contracts = "tools/contracts_debt.txt"
magic = "tools/magic_numbers_debt.txt"
sizes = "tools/size_debt.txt"
```

In this repository the `exclude` entries are `tests/fixtures`, `tests/codegen`,
`tests/fuzz_regressions`, `tests/contracts`, `tests/correct_samples`, and
`tests/external_proofs`. They hold inputs for the compiler tests, including
programs that do not parse, `requires true` contracts that the tests read as
written, generated samples, and external-proof fixtures; the other `tests/`
directories, `stdlib/`, and `examples/` are checked.

## Commit hooks

`scripts/hooks/pre-commit` runs `check.py all` on the repository being
committed when the staged files include Curlee, C, header, Python, Makefile or
`quality.toml` files. `scripts/hooks/commit-msg` rejects a message with AI
attribution: a `Co-Authored-By` trailer naming an AI, a "Generated with"
footer or a session link.

The hooks find the Curlee checkout that holds `scripts/curlee_quality` in the
environment variable `CURLEE_ROOT`, then in `curlee_root` under `[hooks]` in
the repository's `quality.toml`, then in the repository itself. If none has
it, the pre-commit hook does nothing.

To install them in a repository, run this from inside it:

```
sh path/to/curlee/scripts/install-hooks.sh          # thin wrappers
sh path/to/curlee/scripts/install-hooks.sh --copy   # copies of the hooks
```

Either writes to `curlee-hooks` in the repository's git directory (nothing
enters the working tree) and sets `core.hooksPath` to it, so the hooks apply to
every worktree of the clone. The wrappers run the hooks of the checkout the
script came from, so they follow it when it updates. `git commit --no-verify`
skips the hooks; CI must not.

## Tests

```
python3 -m pip install pytest
python3 -m pytest scripts/curlee_quality/tests
```

The tests include one that checks each committed ledger against the tree.
CI runs the tests and `check.py all` in the `quality-checks` job.
