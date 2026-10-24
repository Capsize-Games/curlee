#!/usr/bin/env python3
"""Mutation checks for the production assert inventory gate."""
from __future__ import annotations

import hashlib
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
GATE = ROOT / "scripts" / "assert_inventory.py"


class AssertInventoryTests(unittest.TestCase):
    def setUp(self) -> None:
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.source = self.root / "src" / "sample.cpp"
        self.source.parent.mkdir()
        (self.root / "include").mkdir()
        self.inventory = self.root / "inventory.json"
        self.inventory.write_text(
            json.dumps(
                {
                    "test.value-nonzero": {
                        "file": "src/sample.cpp",
                        "expression": "value!=0",
                        "sha256": hashlib.sha256(b"value != 0").hexdigest(),
                        "justification": "The test fixture value is initialized before use.",
                    }
                }
            ),
            encoding="utf-8",
        )
        self.source.write_text(
            "// ASSERT_INVARIANT: test.value-nonzero\n"
            "assert(value != 0);\n",
            encoding="utf-8",
        )

    def tearDown(self) -> None:
        self.temp.cleanup()

    def run_gate(self) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [
                sys.executable,
                str(GATE),
                "--root",
                str(self.root),
                "--inventory",
                str(self.inventory),
            ],
            capture_output=True,
            text=True,
            check=False,
        )

    def test_reviewed_assert_passes(self) -> None:
        result = self.run_gate()
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_new_unreviewed_assert_fails_closed(self) -> None:
        with self.source.open("a", encoding="utf-8") as source:
            source.write("assert(input_value);\n")
        result = self.run_gate()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("lacks preceding ASSERT_INVARIANT marker", result.stderr)

    def test_unreviewed_backslash_newline_assert_fails_closed(self) -> None:
        with self.source.open("a", encoding="utf-8") as source:
            source.write("assert \\\n  (input_value);\n")
        result = self.run_gate()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("lacks preceding ASSERT_INVARIANT marker", result.stderr)

    def test_changed_condition_requires_review(self) -> None:
        self.source.write_text(
            "// ASSERT_INVARIANT: test.value-nonzero\n"
            "assert(value >= 0);\n",
            encoding="utf-8",
        )
        result = self.run_gate()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("expression changed", result.stderr)

    def test_duplicate_review_id_fails(self) -> None:
        with self.source.open("a", encoding="utf-8") as source:
            source.write(
                "// ASSERT_INVARIANT: test.value-nonzero\n"
                "assert(value != 0);\n"
            )
        result = self.run_gate()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("duplicate invariant ID", result.stderr)

    def test_assert_text_in_comment_or_string_is_ignored(self) -> None:
        with self.source.open("a", encoding="utf-8") as source:
            source.write('// assert(unreviewed);\nconst char* text = "assert(nope)";\n')
        result = self.run_gate()
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_include_header_assert_fails_closed(self) -> None:
        header = self.root / "include" / "sample.h"
        header.write_text("assert(unreviewed_header_condition);\n", encoding="utf-8")
        result = self.run_gate()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("include/sample.h", result.stderr)

    def test_literal_mutation_is_detected(self) -> None:
        self.source.write_text(
            '// ASSERT_INVARIANT: test.string-equality\n'
            'assert(value == "b");\n',
            encoding="utf-8",
        )
        record = {
            "file": "src/sample.cpp",
            "expression": "value==",
            "sha256": hashlib.sha256(b'value == "a"').hexdigest(),
            "justification": "The equality condition is reviewed.",
        }
        self.inventory.write_text(
            json.dumps({"test.string-equality": record}), encoding="utf-8"
        )
        result = self.run_gate()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("exact condition changed", result.stderr)

    def test_missing_and_invalid_inventory_fail_closed(self) -> None:
        self.inventory.unlink()
        missing = self.run_gate()
        self.assertNotEqual(missing.returncode, 0)
        self.assertIn("cannot read assert inventory", missing.stderr)
        self.inventory.write_text("{invalid", encoding="utf-8")
        invalid = self.run_gate()
        self.assertNotEqual(invalid.returncode, 0)
        self.assertIn("cannot read assert inventory", invalid.stderr)

    def test_plain_newline_before_condition_is_detected(self) -> None:
        with self.source.open("a", encoding="utf-8") as source:
            source.write("assert\n(unreviewed);\n")
        result = self.run_gate()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("lacks preceding ASSERT_INVARIANT marker", result.stderr)

    def test_stale_inventory_entry_fails(self) -> None:
        self.source.write_text("int no_asserts;\n", encoding="utf-8")
        result = self.run_gate()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("has no matching production assert", result.stderr)


if __name__ == "__main__":
    unittest.main()
