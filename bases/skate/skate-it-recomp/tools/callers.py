"""Debug helper: list callers of guest functions. usage: callers.py <dol> <functions.json> name|0xADDR..."""
import bisect, json, sys
from dol import Dol

d = Dol(sys.argv[1])
fs = json.load(open(sys.argv[2]))["functions"]
al = [f["addr"] for f in fs]
want = {}
for q in sys.argv[3:]:
    for f in fs:
        if (q.startswith("0x") and f["addr"] == int(q, 16)) or f["name"] == q:
            want[f["addr"]] = f["name"] or hex(f["addr"])
for a, w in d.text_words():
    if w >> 26 == 18:
        off = w & 0x03FFFFFC
        if off & 0x02000000:
            off -= 0x04000000
        t = (a + off) & 0xFFFFFFFF
        if t in want:
            f = fs[bisect.bisect_right(al, a) - 1]
            print(f"{want[t]} <- {a:08X} {f['name'] or hex(f['addr'])}")
