#!/usr/bin/env python3
"""Inspect a v690 Xbox 360 package's chunk table and LZX block framing.

Read-only diagnostic for tools/amr_unpack.py. Prints every chunk and block so
a decode failure can be attributed to a truncated file, a short block table or
a block header that the LZX framing reads differently. Python 3.9, stdlib only.
"""
import argparse
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from amr_unpack import TAG, summary_layout  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("package", help="compressed .xxx file")
    a = ap.parse_args()
    d = open(a.package, "rb").read()
    print("file %s %d B" % (a.package, len(d)))
    first, second = struct.unpack_from(">II", d, 0)
    print("tag %08X second %08X" % (first, second))
    if first == TAG and second in (0x20000, 0x10000):
        print("single fully compressed chunk")
        chunks = [(0, len(d), 0, 0)]
    else:
        comp_off, chunks = summary_layout(d)
        flags = struct.unpack_from(">I", d, comp_off)[0]
        print("summary compression flags %08X at %d, %d chunks" %
              (flags, comp_off, len(chunks)))
    total_c = total_u = 0
    for i, (uoff, usize, coff, _) in enumerate(chunks):
        tag, block, csize, cusize = struct.unpack_from(">IiiI", d, coff)
        p = coff + 16
        blocks = []
        cs = us = 0
        while cs < csize and us < cusize:
            c, u = struct.unpack_from(">ii", d, p)
            p += 8
            blocks.append((c, u))
            cs += c
            us += u
        end = coff + 16 + 8 * len(blocks) + csize
        print("chunk %2d uoff %9d usize %8d coff %9d csize %8d cusize %8d "
              "tag %08X blocks %d comp_end %d%s" %
              (i, uoff, usize, coff, csize, cusize, tag, len(blocks), end,
               "  TRUNCATED" if end > len(d) else ""))
        if i < 2 or end > len(d):
            for j, (c, u) in enumerate(blocks):
                bp = p + sum(x for x, _ in blocks[:j])
                head = d[bp:bp + 5].hex()
                print("   block %2d c %6d u %6d at %9d head %s%s" %
                      (j, c, u, bp, head,
                       "  short" if bp + c > len(d) else ""))
        total_c += csize
        total_u += usize
    print("total compressed %d uncompressed %d" % (total_c, total_u))


if __name__ == "__main__":
    main()
