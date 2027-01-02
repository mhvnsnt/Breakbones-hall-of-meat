"""Synthetic big-endian UE3 summaries and zlib blocks. No disc data required."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

TOOLS = Path(__file__).resolve().parents[2] / "tools"
sys.path.insert(0, str(TOOLS))
import amr_unpack_ps3 as ps3


def header(flags, count):
    # Folder "None", a single generation and the PS3 engine/cooker versions.
    return (struct.pack(">4I", ps3.TAG, 690, 0, 5) + b"None\0" + bytes(64)
            + struct.pack(">8I", 1, 0, 0, 0, 6759, 107, flags, count))


def chunk(*blocks):
    payload = b"".join(packed for packed, _ in blocks)
    table = b"".join(struct.pack(">II", len(packed), size) for packed, size in blocks)
    size = sum(n for _, n in blocks)
    return struct.pack(">4I", ps3.TAG, ps3.BLOCK_SIZE, len(payload), size) + table + payload


def package(*chunks):
    buf = header(1, len(chunks))
    start = len(buf)
    offset = start + len(chunks) * 16
    for data in chunks:
        size, = struct.unpack_from(">I", data, 12)
        buf += struct.pack(">4I", start, size, offset, len(data))
        start += size
        offset += len(data)
    return buf + b"".join(chunks)


class CookedPS3(unittest.TestCase):
    def test_self_named_packages_include_numbered_and_wide_names(self):
        data = bytearray(header(0, 0))
        struct.pack_into(">ii", data, 25, 3, len(data))
        for name in ("../../Example", "Example", "Example_12"):
            data += struct.pack(">i", -len(name)-1) + (name + "\0").encode("utf-16-be") + bytes(8)
        self.assertEqual(ps3.package_case(data, "EXAMPLE"), "Example")
        self.assertEqual(ps3.package_case(data, "EXAMPLE_12"), "Example_12")
        self.assertEqual(ps3.package_case(data, "EXAMPLE_023"), "Example_023")
        self.assertEqual(ps3.package_case(data, "EXAMPLE_OTHER"), "EXAMPLE_OTHER")
        struct.pack_into(">i", data, 29, -1)
        with self.assertRaisesRegex(ValueError, "name table"):
            ps3.package_case(data, "EXAMPLE")

    def test_cli_without_any_other_edition(self):
        data = bytearray(header(0, 0))
        struct.pack_into(">ii", data, 25, 1, len(data))
        data += struct.pack(">i", 8) + b"DemoMap\0" + bytes(8)
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "DEMOMAP_42.XXX").write_bytes(data)
            subprocess.run([sys.executable, "-B", str(TOOLS / "amr_unpack_ps3.py"), str(root),
                            "--out", str(root / "out")], check=True, capture_output=True)
            self.assertEqual([p.name for p in (root / "out").iterdir()], ["DemoMap_42.upk"])

    def test_multi_chunk_raw_tail_and_disc_padding(self):
        block = b"A" * ps3.BLOCK_SIZE
        last = b"B" * 1234
        data = package(chunk((zlib.compress(block), len(block)), (b"tail", 4)),
                       chunk((zlib.compress(last), len(last))))
        self.assertEqual(ps3.expand(data + bytes(120)), header(0, 2) + block + b"tail" + last)

    def test_plain_preserved_and_foreign_format_rejected(self):
        data = header(0, 0) + b"plain"
        self.assertEqual(ps3.expand(data), data)
        for malformed in (header(1, 0), header(4, 0), header(0, 1) + bytes(16),
                          bytes(8), b"", data[:90], data[:12] + b"\x7f\xff\xff\xff",
                          data[:85] + b"\xff" * 4 + data[89:], header(1, 0x7fffffff)):
            with self.assertRaises(ValueError):
                ps3.expand(malformed)

    def test_chunk_offsets_and_sizes(self):
        data = package(chunk((b"tail", 4)))
        start = len(header(1, 1))
        for offset, new_value in ((0, 24), (4, 0), (4, ps3.MAX_PACKAGE), (8, start),
                                  (12, 1), (16, 0), (20, 33), (24, 3), (32, 2), (36, 1)):
            malformed = bytearray(data)
            struct.pack_into(">I", malformed, start + offset, new_value)
            with self.subTest(offset=offset), self.assertRaises(ValueError):
                ps3.expand(malformed)
        with self.assertRaises(ValueError):
            ps3.expand(data[:-1])

    def test_stream_must_end_at_block_boundary(self):
        compressed = zlib.compress(b"x" * 512)
        for payload, n in ((compressed[:-1], 512), (compressed + b"\0", 512),
                           (compressed, 511), (compressed, 513), (b"bad", 512)):
            with self.assertRaises(ValueError):
                ps3.expand(package(chunk((payload, n))))

    def test_cli_matches_names_and_refuses_existing_destination(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "ABC.XXX").write_bytes(header(0, 0))
            (root / "AbC.upk").write_bytes(b"untouched")
            cmd = [sys.executable, "-B", str(TOOLS / "amr_unpack_ps3.py"), str(root),
                   "--names-from", str(root), "--out", str(root / "out")]
            subprocess.run(cmd, check=True, capture_output=True)
            self.assertEqual([p.name for p in (root / "out").iterdir()], ["AbC.upk"])
            dest = root / "out/AbC.upk"
            self.assertEqual(dest.read_bytes(), header(0, 0))
            dest.write_bytes(b"existing")
            self.assertNotEqual(subprocess.run(cmd, capture_output=True).returncode, 0)
            self.assertEqual(dest.read_bytes(), b"existing")
            self.assertEqual((root / "AbC.upk").read_bytes(), b"untouched")


if __name__ == "__main__":
    unittest.main()
