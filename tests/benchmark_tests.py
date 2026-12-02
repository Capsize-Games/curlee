# SPDX-License-Identifier: Apache-2.0
"""Tests for scripts/benchmark.py run mode (issue #389)."""
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))

import benchmark

REPO = Path(__file__).resolve().parent.parent
CURLEE = REPO / "build" / "linux-debug" / "curlee"
RUN_DIR = REPO / "tests" / "run"

NEEDS_BINARY = not CURLEE.exists()


@unittest.skipIf(NEEDS_BINARY, "linux-debug curlee binary not built")
class RunBenchmarkTests(unittest.TestCase):
    def test_happy_run_mode_reports_all_fixtures(self):
        report = benchmark.run_bench(CURLEE, RUN_DIR, runs=1, fuel=10000)
        self.assertEqual(
            sorted(report["fixtures"]), sorted(benchmark.RUN_FIXTURES)
        )
        for entry in report["fixtures"].values():
            self.assertGreater(entry["seconds_avg"], 0.0)
            self.assertGreater(entry["fuel_used"], 0)
            self.assertGreater(entry["fuel_per_sec"], 0.0)
        self.assertGreater(report["peak_child_rss_kb"], 0)

    def test_happy_fuel_used_is_deterministic(self):
        first = benchmark.run_bench(CURLEE, RUN_DIR, runs=1, fuel=10000)
        second = benchmark.run_bench(CURLEE, RUN_DIR, runs=1, fuel=10000)
        for name in benchmark.RUN_FIXTURES:
            self.assertEqual(
                first["fixtures"][name]["fuel_used"],
                second["fixtures"][name]["fuel_used"],
                f"fuel_used for {name} must be deterministic",
            )

    def test_happy_baseline_gate_passes_on_self(self):
        report = benchmark.run_bench(CURLEE, RUN_DIR, runs=1, fuel=10000)
        self.assertEqual(benchmark.check_baseline(report, report), 0)

    def test_bad_baseline_fuel_drift_fails_gate(self):
        report = benchmark.run_bench(CURLEE, RUN_DIR, runs=1, fuel=10000)
        baseline = json.loads(json.dumps(report))
        first = sorted(baseline["fixtures"])[0]
        baseline["fixtures"][first]["fuel_used"] += 1
        self.assertEqual(benchmark.check_baseline(report, baseline), 1)

    def test_bad_baseline_fixture_set_mismatch_fails(self):
        report = benchmark.run_bench(CURLEE, RUN_DIR, runs=1, fuel=10000)
        baseline = {"fixtures": {}}
        self.assertEqual(benchmark.check_baseline(report, baseline), 1)

    def test_bad_fixture_failure_raises(self):
        with tempfile.TemporaryDirectory() as tmp:
            bad = Path(tmp) / "bad.curlee"
            bad.write_text("this is not curlee\n")
            with self.assertRaises(RuntimeError):
                benchmark.run_one_fixture(CURLEE, bad, 10000)


class BenchmarkCliTests(unittest.TestCase):
    def test_sad_empty_dirs_exits_with_message(self):
        with tempfile.TemporaryDirectory() as tmp:
            proc = subprocess.run(
                [sys.executable, str(REPO / "scripts" / "benchmark.py"),
                 "--dirs", tmp],
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(proc.returncode, 0)
            self.assertIn("no samples found", proc.stdout + proc.stderr)

    def test_bad_missing_binary_exits_with_message(self):
        proc = subprocess.run(
            [sys.executable, str(REPO / "scripts" / "benchmark.py"),
             "--curlee", "/nonexistent/curlee"],
            capture_output=True,
            text=True,
        )
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("curlee binary not found", proc.stdout + proc.stderr)


if __name__ == "__main__":
    unittest.main()
