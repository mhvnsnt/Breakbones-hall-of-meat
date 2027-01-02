#!/usr/bin/env python3
"""Expand Alice's big-endian CookedPS3 packages for offline comparison.

Use a separate output directory. Sharing a package version does not imply
binary compatibility of platform-specific export bodies or texture caches.
"""
import argparse
from pathlib import Path
import struct
import zlib

from amr_unpack import TAG, read_fstring, summary_layout


BLOCK_SIZE = 65536
MAX_PACKAGE = 512 * 1024 * 1024


def append_chunk(raw, chunk, expected):
    if len(chunk) < 16:
        raise ValueError("truncated chunk")
    tag, block, packed, size = struct.unpack_from(">4I", chunk)
    if tag != TAG or block != BLOCK_SIZE or size != expected or not size:
        raise ValueError("invalid PS3 chunk header")
    count = (size + block - 1) // block
    start = pos = 16 + 8 * count
    if pos + packed != len(chunk):
        raise ValueError("chunk length mismatch")
    for i, (n, out) in enumerate(struct.iter_unpack(">II", chunk[16:start])):
        if not 0 < n <= out or out != min(block, size - i * block) or pos + n > len(chunk):
            raise ValueError("invalid block length")
        payload = chunk[pos:pos+n]
        pos += n
        if n == out:  # Incompressible blocks are stored verbatim.
            raw.extend(payload)
            continue
        decoder = zlib.decompressobj()
        try:
            data = decoder.decompress(payload, out + 1)
        except zlib.error as exc:
            raise ValueError(f"invalid zlib block {i}") from exc
        if len(data) != out or not decoder.eof or decoder.unused_data or decoder.unconsumed_tail:
            raise ValueError(f"zlib size or boundary mismatch in block {i}")
        raw.extend(data)
    if pos != len(chunk):
        raise ValueError("unaccounted chunk data")


def expand(data):
    try:
        offset, chunks = summary_layout(data)
    except struct.error as exc:
        raise ValueError("truncated package summary") from exc
    flags, = struct.unpack_from(">I", data, offset)
    if not flags and not chunks:
        return data
    if flags != 1 or not chunks:
        raise ValueError(f"expected a chunked PS3 zlib package, got flags {flags}")
    header = chunks[0][0]
    pos = header + 16 * len(chunks)
    if header < offset + 8 or pos > len(data):
        raise ValueError("invalid uncompressed header size")
    # Keep offsets as serialized. The table space in the cooked header is
    # consumed by the first decoded bytes, as for the Xenon runtime image.
    raw = bytearray(data[:header])
    struct.pack_into(">I", raw, offset, 0)
    for start, n, packed_offset, packed_size in chunks:
        if start != len(raw) or n <= 0 or start + n > MAX_PACKAGE:
            raise ValueError("invalid uncompressed range")
        if packed_offset != pos or packed_size <= 0 or pos + packed_size > len(data):
            raise ValueError("invalid compressed range")
        append_chunk(raw, memoryview(data)[pos:pos+packed_size], n)
        pos += packed_size
    return raw


def package_case(raw, stem):
    """Recover a disc filename's case from its own name table on case-sensitive hosts."""
    # A cooked FName can store the numeric suffix separately. Keep the digits
    # from the file, and never let a package choose a different output path.
    prefix, _, digits = stem.rpartition("_")
    numbered = digits.isascii() and digits.isdecimal()
    fallback = stem
    try:
        _, pos = read_fstring(raw, 12)
        count, pos = struct.unpack_from(">ii", raw, pos + 4)
        if pos < 0 or count < 0 or count > (len(raw) - pos) // 12:
            raise ValueError("invalid name table")
        for _ in range(count):
            entry, pos = read_fstring(raw, pos)
            pos += 8  # object flags
            if pos > len(raw):
                raise ValueError("truncated name flags")
            if not entry.isascii():
                continue
            if entry.lower() == stem.lower():
                return entry
            if numbered and entry.lower() == prefix.lower():
                fallback = entry + stem[len(prefix):]
    except struct.error as exc:
        raise ValueError("truncated name table") from exc
    return fallback


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cooked", type=Path)
    parser.add_argument("--out", type=Path, required=True, help="New directory for expanded UPKs")
    parser.add_argument("--names-from", type=Path, help="Match case to names in an existing UPK directory")
    args = parser.parse_args()
    names = {}
    if args.names_from:
        for path in args.names_from.iterdir():
            if path.suffix.lower() == ".upk" and path.is_file():
                names[path.stem.casefold()] = path.stem
    files = sorted(p for p in args.cooked.iterdir() if p.suffix.lower() == ".xxx" and p.is_file())
    if not files:
        parser.error("no .xxx packages found")
    args.out.mkdir(parents=True, exist_ok=False)
    total = 0
    for path in files:
        try:
            if path.stat().st_size > MAX_PACKAGE:
                raise ValueError("oversized package")
            raw = expand(path.read_bytes())
            name = names.get(path.stem.casefold()) or package_case(raw, path.stem)
        except ValueError as exc:
            raise ValueError(f"{path.name}: {exc}") from exc
        with (args.out / (name + ".upk")).open("xb") as output:
            output.write(raw)
        total += len(raw)
    print(f"{len(files)} PS3 packages, {total} expanded bytes")


if __name__ == "__main__":
    main()
