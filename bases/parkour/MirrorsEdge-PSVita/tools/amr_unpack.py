#!/usr/bin/env python3
"""Write an uncompressed copy of Xbox 360 UE3 (v690) packages for the runtime.

The runtime reads plain packages only; LZX stays offline. Two layouts exist on
the Alice disc:

* fully compressed: the file is one chunk (tag, block size, sizes, block
  table, LZX blocks) and the package summary is inside it;
* chunked: a plain summary whose chunk table maps file ranges to LZX chunks.

The output keeps every byte at its uncompressed offset and sets the summary's
CompressionFlags to 0. The chunk table is left in place so the summary's size
does not change; the runtime ignores it when CompressionFlags is 0.

LZX decoding is delegated to an external program with the interface
`<dec> <in> <out> <window_bits> <out_len>` (one UE3 block at a time). The
default is the decoder built in the Brief D probe from UE Viewer's bundled
libmspack lzxd.c (LGPL-2.1). It is not part of this repository.

Python 3.9, stdlib only. Game data never enters the repository: write the
output outside it (default ../amr-data).
"""
import argparse
import hashlib
import os
import struct
import subprocess
import sys
import tempfile

TAG = 0x9E2A83C1
DEFAULT_DEC = os.path.normpath(os.path.join(
    os.path.dirname(os.path.abspath(__file__)), "..", "..",
    "assets-probe", "tool-src", "lzxtool", "lzxdec2"))


def read_fstring(d, p):
    n = struct.unpack_from(">i", d, p)[0]
    p += 4
    if (n if n >= 0 else -2 * n) > len(d) - p:
        raise ValueError("truncated folder name")
    if n < 0:
        return d[p:p - 2 * n].decode("utf-16-be").rstrip("\0"), p - 2 * n
    return d[p:p + n].decode("latin-1").rstrip("\0"), p + n


def summary_layout(d):
    """Return (compression_flags_offset, chunk list) for a v690 BE summary."""
    tag, ver = struct.unpack_from(">II", d, 0)
    if tag != TAG:
        raise ValueError("bad tag %08X" % tag)
    if ver & 0xFFFF != 690:
        raise ValueError("package version %d, expected 690" % (ver & 0xFFFF))
    p = 12
    _, p = read_fstring(d, p)
    p += 4 + 4 * 7 + 4 * 4 + 16  # flags, name..depends, 3 guid fields, thumb, guid
    gens = struct.unpack_from(">i", d, p)[0]
    if gens < 0 or 12 * gens + 20 > len(d) - p:
        raise ValueError("invalid generation count")
    p += 4 + 12 * gens + 8  # generations, engine, cooker
    comp_off = p
    nchunks = struct.unpack_from(">i", d, p + 4)[0]
    if nchunks < 0 or 16 * nchunks > len(d) - p - 8:
        raise ValueError("invalid chunk count")
    chunks = [struct.unpack_from(">iiii", d, p + 8 + 16 * i) for i in range(nchunks)]
    return comp_off, chunks


def decode_chunk(d, coff, dec, tmp, window):
    tag, block, csize, usize = struct.unpack_from(">IiiI", d, coff)
    if tag != TAG:
        raise ValueError("chunk tag %08X at %d" % (tag, coff))
    p = coff + 16
    blocks = []
    cs = us = 0
    while cs < csize and us < usize:
        c, u = struct.unpack_from(">ii", d, p)
        p += 8
        blocks.append((c, u))
        cs += c
        us += u
    out = bytearray()
    bin_, bout = os.path.join(tmp, "b.in"), os.path.join(tmp, "b.out")
    for c, u in blocks:
        if c == u:
            # UE3 stores a block verbatim when LZX cannot shrink it. Such a
            # block has no 2-byte sub-block framing, so feeding it to the LZX
            # decoder reads a zero-length first sub-block and fails with a
            # read error (Chapter1_W1_VoT_06b chunk 10, last 35 bytes).
            out += d[p:p + c]
        else:
            with open(bin_, "wb") as f:
                f.write(d[p:p + c])
            r = subprocess.run([dec, bin_, bout, str(window), str(u)],
                               capture_output=True, text=True)
            if r.returncode != 0:
                raise RuntimeError("LZX block failed: %s" % r.stderr.strip())
            with open(bout, "rb") as f:
                blob = f.read()
            if len(blob) != u:
                raise RuntimeError("LZX block size %d != %d", len(blob), u)
            out += blob
        p += c
    if len(out) != usize:
        raise RuntimeError("chunk size %d != %d" % (len(out), usize))
    return bytes(out)


def unpack(src, dst, dec, window=17):
    with open(src, "rb") as f:
        d = f.read()
    with tempfile.TemporaryDirectory() as tmp:
        first, second = struct.unpack_from(">II", d, 0)
        if first == TAG and second in (0x20000, 0x10000):
            raw = bytearray(decode_chunk(d, 0, dec, tmp, window))
            comp_off, _ = summary_layout(raw)
        else:
            comp_off, chunks = summary_layout(d)
            flags = struct.unpack_from(">I", d, comp_off)[0]
            if flags == 0 or not chunks:
                raw = bytearray(d)
            else:
                end = max(u + n for u, n, _, _ in chunks)
                raw = bytearray(end)
                raw[:chunks[0][0]] = d[:chunks[0][0]]
                for uoff, usize, coff, _ in chunks:
                    blob = decode_chunk(d, coff, dec, tmp, window)
                    if len(blob) != usize:
                        raise RuntimeError("chunk at %d: %d != %d" % (coff, len(blob), usize))
                    raw[uoff:uoff + usize] = blob
    struct.pack_into(">I", raw, comp_off, 0)
    os.makedirs(os.path.dirname(os.path.abspath(dst)), exist_ok=True)
    with open(dst, "wb") as f:
        f.write(raw)
    return len(raw), hashlib.sha256(raw).hexdigest()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("cooked_dir", help="AliceGame/CookedXenon of the user's own copy")
    ap.add_argument("packages", nargs="+", help="package names without extension")
    ap.add_argument("--out", default=os.path.normpath(os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "..", "..", "amr-data", "packages")))
    ap.add_argument("--lzxdec", default=os.environ.get("AMR_LZXDEC", DEFAULT_DEC))
    a = ap.parse_args()
    if not os.access(a.lzxdec, os.X_OK):
        sys.exit("LZX decoder not found: %s (set AMR_LZXDEC)" % a.lzxdec)
    for name in a.packages:
        src = os.path.join(a.cooked_dir, name + ".xxx")
        dst = os.path.join(a.out, name + ".upk")
        size, digest = unpack(src, dst, a.lzxdec)
        print("%-28s %10d B  sha256 %s" % (name, size, digest))


if __name__ == "__main__":
    main()
