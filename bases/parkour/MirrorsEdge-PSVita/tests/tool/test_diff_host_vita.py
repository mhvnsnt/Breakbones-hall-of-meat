#!/usr/bin/env python3
"""Controls for explicit bit-scope coverage without weakening full-log checks."""
import importlib.util
import io
from contextlib import redirect_stdout
from pathlib import Path
import subprocess
import sys
import unittest

TOOL = Path(__file__).resolve().parents[2] / "tools/diff_host_vita.py"
spec = importlib.util.spec_from_file_location("diff_host_vita", TOOL)
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)

def row(frame, x="00000000"):
    return ("bits f%d loc %s 00000000 00000000 vel 00000000 00000000 00000000 "
            "acc 00000000 00000000 00000000 rot 0 -32768 0 ctrl 0 -32768 0 "
            "stop 0 dx 00000000 dy 00000000 dist 00000000") % (frame, x)

class BitScopeTests(unittest.TestCase):
    def compare(self, host, vita, expected=None):
        with redirect_stdout(io.StringIO()) as output:
            result = module.compare_bits_only(host, vita, expected)
        return result, output.getvalue()

    def test_exact_frames_and_scope_label(self):
        result, output = self.compare([row(1), row(2)], [row(1), row(2)], 2)
        self.assertEqual(result, 0)
        self.assertIn("other log state unchecked", output)

    def test_empty_dump_is_failure(self):
        self.assertEqual(self.compare([], [row(1)])[0], 1)
        self.assertEqual(self.compare([row(1)], [])[0], 1)

    def test_expected_count_detects_common_truncation(self):
        self.assertEqual(self.compare([row(1)], [row(1)], 900)[0], 1)

    def test_mismatched_count_is_failure(self):
        self.assertEqual(self.compare([row(1), row(2)], [row(1)])[0], 1)

    def test_bit_mutation_and_signed_zero_are_not_normalized(self):
        for value in ("00000001", "80000000"):
            self.assertEqual(self.compare([row(1)], [row(1, value)])[0], 1)

    def test_duplicate_missing_reordered_or_noninitial_frames_fail(self):
        for rows in ([row(1), row(1)], [row(1), row(3)], [row(2), row(1)], [row(2)]):
            self.assertEqual(self.compare(rows, rows)[0], 1)

    def test_malformed_equal_rows_are_not_proof(self):
        for text in ("bits f1 garbage", row(1).replace("00000000", "not-a-float", 1),
                     row(1).replace(" dist 00000000", "")):
            self.assertEqual(self.compare([text], [text])[0], 1)

    def test_only_explicit_scope_ignores_other_state(self):
        host = ["pose floor 0.000", row(1)]
        vita = ["pose floor -0.000", row(1)]
        self.assertEqual(self.compare(host, vita)[0], 0)
        self.assertNotEqual(module.reference_lines(host), module.reference_lines(vita))

    def test_cli_rejects_expected_count_without_explicit_scope(self):
        result = subprocess.run([sys.executable, str(TOOL), "unused", "unused",
                                 "--expect-bit-frames", "900"], capture_output=True, text=True)
        self.assertEqual(result.returncode, 2)

if __name__ == "__main__":
    unittest.main()
