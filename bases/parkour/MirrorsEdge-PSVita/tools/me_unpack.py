"""Expand GOG 41238 UE3 packages offline, preserving their logical offsets."""
import argparse
import ctypes as ct
import ctypes.util
import functools
import os
import struct
import sys
import tempfile
from pathlib import Path


TAG = 0x9E2A83C1
LZO = 2


def check(ok, message):
    if not ok:
        raise ValueError(message)


class Summary:
    def __init__(self, f):
        def words(n):
            return struct.unpack(f"<{n}I", f.read(4 * n))

        tag, version, self.header, length = words(4)
        check(tag == TAG, f"unexpected tag {tag:#x}")
        self.version = version & 65535, version >> 16
        check(self.version == (536, 43), f"unsupported version {self.version}")
        check(length <= 65536, "unexpected folder string")
        f.seek(length, 1)
        self.flags_at = f.tell()
        (self.flags, self.names, self.name_at, self.exports, self.export_at,
         self.imports, self.import_at, self.depends_at) = words(8)
        f.seek(16, 1)
        generations, = words(1)
        check(generations <= 1024, "bad generation count")
        f.seek(12 * generations, 1)
        self.engine, self.cooker, self.compression, count = words(4)
        self.compression_at = f.tell() - 8
        check(count <= 65536 and self.compression in (0, LZO)
              and bool(count) == bool(self.compression), "invalid compression table")
        self.chunks = [words(4) for _ in range(count)]


@functools.lru_cache(maxsize=1)
def decoder():
    if sys.platform == 'darwin' and getattr(sys, 'frozen', False):
        path = str(Path(sys.executable).parent / 'cook-tools/liblzo2.dylib')
    else:
        path = ctypes.util.find_library("lzo2") or next(filter(os.path.exists, ["/opt/homebrew/lib/liblzo2.dylib"]), None)
    if not path:
        raise RuntimeError("Install liblzo2 (Ubuntu: liblzo2-2)")
    decode = ct.CDLL(path).lzo1x_decompress_safe
    decode.argtypes = [ct.c_char_p, ct.c_size_t, ct.c_void_p, ct.POINTER(ct.c_size_t), ct.c_void_p]
    decode.restype = ct.c_int
    return decode


def blocks(data, size):
    tag, block, packed, raw = struct.unpack_from("<4I", data)
    check(tag == TAG and block == 131072 and raw == size and raw, "invalid chunk header")
    count = (raw + block - 1) // block
    pos = 16 + 8 * count
    check(pos + packed == len(data), "chunk length mismatch")
    decode = decoder()
    buf = ct.create_string_buffer(block)
    for i in range(count):
        n, m = struct.unpack_from("<II", data, 16 + i * 8)
        check(m == min(block, raw) and n and pos + n <= len(data), "bad LZO block size")
        length = ct.c_size_t(m)
        rc = decode(data[pos:pos + n], n, buf, ct.byref(length), None)
        check(rc == 0 and length.value == m, f"LZO decode failed ({rc})")
        yield buf.raw[:m]
        pos += n
        raw -= m
    check(pos == len(data) and not raw, "block total mismatch")


def expand(f, out):
    s = Summary(f)
    f.seek(0)
    if not s.chunks:
        out.write(f.read())
        return
    # The chunk array only exists in the compressed file. The remaining
    # summary (including package source) must move back before the name map.
    start = s.chunks[0][0]
    end = s.chunks[0][2]
    check(start == s.name_at and end == start + 16 * len(s.chunks)
          and s.compression_at + 8 <= start <= 1 << 24, "bad summary extent")
    header = bytearray(f.read(end))
    check(len(header) == end, "truncated summary")
    struct.pack_into("<I", header, s.flags_at, s.flags & ~0x02000000)
    struct.pack_into("<II", header, s.compression_at, 0, 0)
    del header[s.compression_at + 8:s.compression_at + 8 + 16 * len(s.chunks)]
    out.write(header)
    for offset, size, packed_at, packed_size in s.chunks:
        check(out.tell() == offset and f.tell() == packed_at, "non-contiguous chunks")
        check(16 <= packed_size <= 1 << 29, "bad packed size")
        data = f.read(packed_size)
        check(len(data) == packed_size, "truncated chunk")
        for buf in blocks(data, size):
            out.write(buf)
    check(not f.read(1), "unaccounted trailing data")


def unpack(source, directory):
    directory = directory.resolve()
    check(not directory.is_relative_to(Path(__file__).resolve().parents[1]),
          "output must be outside the repository")
    target = directory / (source.stem + ".upk")
    check(source.resolve() != target.resolve(), "refusing to overwrite source")
    directory.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=directory, delete=False) as out:
        tmp = Path(out.name)
    try:
        with source.open("rb") as f, tmp.open("wb") as out:
            expand(f, out)
        os.replace(tmp, target)
    finally:
        tmp.unlink(missing_ok=True)
    return target


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("-o", "--output", type=Path, required=True)
    parser.add_argument("packages", nargs="+", type=Path)
    args = parser.parse_args()
    seen = set()
    for path in args.packages:
        check(path.stem.lower() not in seen, f"duplicate package name: {path.stem}")
        seen.add(path.stem.lower())
        target = unpack(path, args.output)
        print(f"{path.name}: {path.stat().st_size} -> {target.stat().st_size}")


if __name__ == "__main__":
    main()
