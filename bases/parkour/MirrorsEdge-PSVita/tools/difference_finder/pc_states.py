"""Give each hidden function of the PC executable a state, from what it touches.

    python pc_states.py hidden.tsv DECOMPILED_DIR --out states.tsv

A decompiled hidden function names the reflected fields it reads and writes and the script events it
fires. A field or an event that no file of src/core names is one our engine never touches. States:

  answered  our source quotes the address of the function
  absent    our source names nothing of what it touches
  part      our source names some of it; `missing` lists the rest
  named     our source names all of it; only a comparison tells whether it does the same
  opaque    it touches no reflected field and fires no event

`answered` is a claim in our source, not a proof of equal behaviour. A reviewed state in topics.tsv wins.
"""
import argparse, csv, re
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
NOISE = re.compile(r"vtable$|vf_|Flags_|field_|PrivateStaticClass|Data$|Num$|Max$|Index$|Number$|[XYZ]$|Linker$|Outer$|Class$|Name$|ObjectFlags")


def touched(text):
    fields = {m for m in re.findall(r"->\s*([A-Z]\w+)", text) if not NOISE.match(m)}
    events = set(re.findall(r"FName_(\w+)\.Index", text))
    return fields, events


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("hidden", type=Path)
    ap.add_argument("decompiled", type=Path)
    ap.add_argument("--out", type=Path, required=True)
    a = ap.parse_args()
    words = set()
    for f in (ROOT / "src/core").glob("*"):
        if f.suffix in (".cpp", ".h", ".inl") and f.name != "me_native_gaps.cpp":
            words |= set(re.findall(r"\w+", f.read_text(encoding="utf-8", errors="replace")))
    counts, cache = Counter(), {}
    with open(a.hidden, encoding="utf-8") as i, open(a.out, "w", encoding="utf-8", newline="\n") as o:
        o.write("class\tslot\tname\taddress\tstate\tmissing\tnamed_too\n")
        for r in csv.DictReader(i, delimiter="\t"):
            if r["use"] not in ("play", "type") or r["body"] != "real":
                continue
            source = a.decompiled / (r["address"] + ".c")
            if r["address"] not in cache:
                cache[r["address"]] = touched(source.read_text(encoding="utf-8", errors="replace")) if source.exists() else None
            found = cache[r["address"]]
            if found is None and not int(r["quoted"]):
                continue
            fields, events = found or (set(), set())
            every = fields | {e + "()" for e in events}
            missing = sorted(n for n in every if n.rstrip("()") not in words)
            state = ("answered" if int(r["quoted"]) else "opaque" if not every else "absent" if len(missing) == len(every)
                     else "part" if missing else "named")
            counts[state] += 1
            o.write("\t".join((r["class"], r["slot"], r["name"], r["address"], state, " ".join(missing), " ".join(sorted(every - set(missing))))) + "\n")
    print(dict(counts))


if __name__ == "__main__":
    main()
