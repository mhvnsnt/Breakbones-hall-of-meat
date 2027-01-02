"""Synthetic GOG chunk regressions; no install or game data required."""
import io
import struct
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from me_unpack import Summary, blocks, expand


def chunk():
    # A literal run followed by the LZO1X end marker.
    stream = b"\x16HELLO\x11\x00\x00"
    return struct.pack("<6I", 0x9E2A83C1, 131072, len(stream), 5, len(stream), 5) + stream


class PcChunks(unittest.TestCase):
    def test_physical_table_removed_before_name_map(self):
        data = chunk()
        header = struct.pack("<12I", 0x9E2A83C1, (43 << 16) | 536, 92, 0,
                             0x02800009, 0, 92, 0, 92, 0, 92, 92)
        header += bytes(16) + struct.pack("<5I", 0, 3716, 60, 2, 1)
        source = struct.pack("<II", 0xABCD, 0)
        physical = header + struct.pack("<4I", 92, 5, 108, len(data)) + source + data
        out = io.BytesIO()
        expand(io.BytesIO(physical), out)
        out.seek(0)
        summary = Summary(out)
        self.assertEqual(summary.flags, 0x00800009)
        self.assertEqual(summary.compression, 0)
        self.assertEqual(summary.chunks, [])
        self.assertEqual(out.read(8), source)
        self.assertEqual(out.tell(), summary.name_at)
        self.assertEqual(out.read(), b"HELLO")
        with self.assertRaisesRegex(ValueError, "truncated chunk"):
            expand(io.BytesIO(physical[:-1]), io.BytesIO())

    def test_block_sizes_and_codec_errors_are_not_silently_accepted(self):
        for offset, value in ((0, 1), (4, 0), (8, 100), (12, 6), (16, 12), (20, 4)):
            with self.subTest(offset=offset):
                buf = bytearray(chunk())
                struct.pack_into("<I", buf, offset, value)
                with self.assertRaises(ValueError):
                    list(blocks(bytes(buf), 5))
        with self.assertRaisesRegex(ValueError, "LZO decode failed"):
            list(blocks(chunk()[:-3] + bytes(3), 5))


if __name__ == "__main__":
    unittest.main()
