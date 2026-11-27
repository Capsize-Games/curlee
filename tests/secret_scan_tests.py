# SPDX-License-Identifier: Apache-2.0
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
import secret_scan


class SecretScanTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def write(self, name, text):
        p = self.root / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)
        return p

    # happy: clean tree scans clean
    def test_clean_file_no_findings(self):
        p = self.write("a.txt", "hello world\n")
        self.assertEqual(secret_scan.scan_file(p), [])

    # sad: placeholder shapes are allowed, not flagged
    def test_placeholder_not_flagged(self):
        p = self.write("a.txt", 'token = "example-placeholder-000000000000"\n')
        self.assertEqual(secret_scan.scan_file(p), [])

    # bad: credential-shaped strings are flagged without leaking the value
    def test_github_token_flagged(self):
        secret = "ghp_" + "A" * 36
        p = self.write("a.txt", f"k = {secret}\n")
        hits = secret_scan.scan_file(p)
        self.assertEqual(len(hits), 1)
        self.assertEqual(hits[0][2], "github-token")
        self.assertNotIn(secret, str(hits))

    def test_private_key_flagged(self):
        marker = "-----BEGIN " + "RSA PRIVATE KEY-----\n"
        p = self.write("k.pem", marker)
        self.assertEqual(secret_scan.scan_file(p)[0][2], "private-key")

    def test_missing_dir_is_error_exit_2(self):
        self.assertEqual(secret_scan.main(["x", str(self.root / "nope")]), 2)

    def test_main_clean_tree_exit_0(self):
        self.write("a.txt", "clean\n")
        self.assertEqual(secret_scan.main(["x", str(self.root)]), 0)


if __name__ == "__main__":
    unittest.main()
