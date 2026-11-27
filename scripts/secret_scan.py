#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Working-tree secret scan (gitleaks-style patterns, no dependencies).

Scans tracked files (or files under given roots) for credential-shaped
strings. Exit 0 = clean, 1 = findings, 2 = usage/IO error.
Findings print file:line and rule id only -- never the matched secret.

History scanning is a separate launch gate (this script is tree-only):
  gitleaks git --config .gitleaks.toml --redact --verbose .
  gitleaks dir  --config .gitleaks.toml --redact --verbose .
Do not rewrite git history on a finding; rotate the credential first.
"""
import re
import subprocess
import sys
from pathlib import Path

RULES = [
    ("aws-access-key", re.compile(r"AKIA[0-9A-Z]{16}")),
    ("github-token", re.compile(r"(ghp|gho|ghu|ghs|ghr)_[A-Za-z0-9]{36}")),
    ("github-pat", re.compile(r"github_pat_[A-Za-z0-9_]{20,}")),
    ("private-key", re.compile(r"-----BEGIN [A-Z ]*PRIVATE KEY-----")),
    ("slack-token", re.compile(r"xox[bpas]-[A-Za-z0-9-]{10,}")),
    ("generic-api-key", re.compile(
        r"(?i)(api[_-]?key|secret|password|passwd|token)\s*[:=]\s*"
        r"['\"][A-Za-z0-9_./+=-]{16,}['\"]")),
]
# Known-safe shapes: all-zero / example / test-fixture placeholders.
ALLOW = re.compile(r"(0{16,}|example|placeholder|changeme|xxxx|redacted)", re.I)
SKIP_SUFFIXES = {".png", ".jpg", ".jpeg", ".gif", ".ico", ".pdf", ".zip",
                 ".gz", ".elf", ".o", ".a", ".so"}


def scan_file(path: Path):
    if path.suffix.lower() in SKIP_SUFFIXES:
        return []
    try:
        text = path.read_text(errors="ignore")
    except OSError:
        return []
    out = []
    for lineno, line in enumerate(text.splitlines(), 1):
        if ALLOW.search(line):
            continue
        for rule_id, pat in RULES:
            if pat.search(line):
                out.append((str(path), lineno, rule_id))
    return out


def tracked_files(root: Path):
    try:
        out = subprocess.run(
            ["git", "ls-files", "--cached", "--others", "--exclude-standard"],
            cwd=root, capture_output=True, text=True, check=True)
        return [root / p for p in out.stdout.splitlines() if p]
    except (OSError, subprocess.CalledProcessError):
        return [p for p in root.rglob("*") if p.is_file()
                and ".git" not in p.parts]


def main(argv):
    root = Path(argv[1]).resolve() if len(argv) > 1 else Path.cwd()
    if not root.is_dir():
        print(f"secret_scan: not a directory: {root}", file=sys.stderr)
        return 2
    findings = []
    for f in tracked_files(root):
        findings.extend(scan_file(f))
    for path, lineno, rule_id in findings:
        print(f"{path}:{lineno}: {rule_id}")
    print(f"secret_scan: {len(findings)} finding(s)")
    return 1 if findings else 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
