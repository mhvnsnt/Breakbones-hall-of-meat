"""static_growth.py EBOOT: the bytes that this program holds outside the heap (code, data, bss) more than the program of reference.tsv."""
import struct
import sys

REFERENCE = 6_848_760  # MEASURED: segments in memory of the eboot of 1469779a, the program of the console play


def static_bytes(path):
    with open(path, "rb") as f:
        head = f.read(8192)
    if head[:4] != b"SCE\0":
        raise SystemExit(f"{path}: not an eboot")
    elf, table = struct.unpack_from("<QQ", head, 64)
    count = struct.unpack_from("<H", head, elf + 44)[0]
    rows = [struct.unpack_from("<8I", head, table + 32 * i) for i in range(count)]
    return sum(r[5] for r in rows if r[0] == 1)


if __name__ == "__main__":
    print(max(0, static_bytes(sys.argv[1]) - REFERENCE))
