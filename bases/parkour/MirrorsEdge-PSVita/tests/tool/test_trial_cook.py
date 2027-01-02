"""Fail-closed ME recook comparisons."""
import hashlib
import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools/deploy"))
import trial_cook as tc


def blob(rev, data=b"body", version=2):
    head = bytearray(236)
    struct.pack_into("<4sI", head, 0, b"AMB1", version)
    head[8:136] = rev + b"c" * 64
    struct.pack_into("<II", head, 152, len(head), len(head) + len(data))
    struct.pack_into("<I", head, 172, zlib.crc32(head))
    return head + data


def sample(rev, row=b"d" * 128):
    return row + hashlib.sha256(b"ME-ALC-SAMPLES-1:" + rev + row).hexdigest().encode() + b"\n"


class CookCheck(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.old = Path(folder.name, "old")
        self.new = Path(folder.name, "new")
        self.a, self.b = b"a"*64, b"b"*64
        for root, rev in ((self.old, self.a), (self.new, self.b)):
            root.mkdir()
            (root / "c.amb").write_bytes(blob(rev))
            (root / "l.alc").write_bytes(b"ALC3example")
            (root / "alc3.sources").write_bytes(sample(rev))

    def check(self):
        return tc.compare(self.old, self.new, self.a, self.b)

    def test_revision_and_derived_integrity_fields_only(self):
        (self.new / "alc3.sources").write_bytes(b"@" + self.b + b"\n" + sample(self.b))
        self.assertEqual(self.check(), {"AMB1": 1, "ALC": 1, "indices": 1})
        for name, changes in {
                "c.amb": [blob(self.b, b"bods"), blob(self.a), blob(self.b)[:172] + bytes(64)],
                "l.alc": [b"ALC3examplf"],
                "alc3.sources": [sample(self.a), sample(self.b, b"e"*128),
                                 b"@" + self.a + b"\n" + sample(self.b), b""]}.items():
            for content in changes:
                path = self.new / name
                original = path.read_bytes()
                path.write_bytes(content)
                with self.assertRaisesRegex(tc.Refused, name):
                    self.check()
                path.write_bytes(original)

    def test_snapshot_needs_a_full_recook(self):
        (self.new / "c.amb").write_bytes(blob(self.b, version=3))
        with self.assertRaisesRegex(tc.Refused, "c.amb"):
            self.check()
        (self.old / "c.amb").write_bytes(blob(self.a, version=3))
        self.assertEqual(self.check()["AMB1"], 1)
        (self.new / "c.amb").write_bytes(blob(self.b, version=4))
        with self.assertRaisesRegex(tc.Refused, "c.amb"):
            self.check()

    def test_missing_extra_or_unsupported(self):
        for root in (self.old, self.new):
            for name in ("extra.alc", "extra.acc", "extra.nrm"):
                path = root / name
                path.touch()
                with self.assertRaisesRegex(tc.Refused, name):
                    self.check()
                path.unlink()


if __name__ == "__main__":
    unittest.main()
