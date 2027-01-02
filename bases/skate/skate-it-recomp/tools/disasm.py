"""Debug helper: disassemble guest functions with llvm-mc.

usage: disasm.py <main.dol> <functions.json> <name|0xADDR> [...]
Branch targets are annotated with function names from functions.json.
"""
import json
import re
import subprocess
import sys

from dol import Dol


def main():
    dol = Dol(sys.argv[1])
    funcs = json.load(open(sys.argv[2]))["functions"]
    by_addr = {f["addr"]: f for f in funcs}
    by_name = {}
    for f in funcs:
        by_name.setdefault(f["name"], f)
    for q in sys.argv[3:]:
        f = by_addr.get(int(q, 16)) if q.startswith("0x") else by_name.get(q)
        if f is None:
            print(f"?? {q}")
            continue
        words = [dol.read32(f["addr"] + i * 4) for i in range(f["size"] // 4)]
        text = " ".join(f"0x{w >> 24:02x} 0x{(w >> 16) & 255:02x} 0x{(w >> 8) & 255:02x} 0x{w & 255:02x}"
                        for w in words)
        out = subprocess.run(["llvm-mc", "--disassemble", "-triple=powerpc-unknown-unknown", "-mcpu=750"],
                             input=text, capture_output=True, text=True).stdout
        lines = [l.strip() for l in out.splitlines() if l.strip() and not l.strip().startswith(".text")]
        print(f"== {f['name']} @ {f['addr']:08X} size {f['size']:X}")
        for i, w in enumerate(words):
            a = f["addr"] + i * 4
            s = lines[i] if i < len(lines) else "?"
            op = w >> 26
            note = ""
            if op == 18:
                li = w & 0x03FFFFFC
                if li & 0x02000000:
                    li -= 0x04000000
                t = (a + li) & 0xFFFFFFFF if not (w & 2) else li & 0xFFFFFFFF
                g = by_addr.get(t)
                note = f"-> {t:08X} {g['name'] if g else ''}"
            elif op == 16:
                bd = w & 0xFFFC
                if bd & 0x8000:
                    bd -= 0x10000
                note = f"-> {(a + bd) & 0xFFFFFFFF:08X}"
            print(f"  {a:08X}: {w:08X}  {s:40s} {note}")


if __name__ == "__main__":
    main()
