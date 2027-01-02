#!/usr/bin/env python3
"""Build the native rows of docs/UE3_COMPATIBILITY_MATRIX.md and tests/golden/compat_matrix.csv.

Joins, per script native:
  tests/golden/native_inventory.csv   declaration and static call counts (from the game's packages)
  tests/golden/native_closures.csv    recompiled function and closure size (spike E map)
  the UE3 reference tree              whether an exec<Name> implementation exists there, and where
  src/core/natives_*.cpp              whether the runtime implements it

Correspondence status (never MATCH from a name alone):
  GAME_CUSTOM   declared in AliceGame (Spicy Horse code, absent from any engine source)
  THIRD_PARTY   Kynapse (middleware) and GFxUI (Scaleform bridge)
  PARTIAL_MATCH an exec function of that name exists in the reference for that class; behaviour
                not yet compared with the recompiled target
  NOT_FOUND     no exec function of that name for that class in the reference
  MATCH         reserved for natives whose behaviour was compared with the target (none yet)

Only names, paths and numbers are written; no reference or game code.
Python 3.9, stdlib only.
"""
import argparse
import csv
import os
import re

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)


def reference_execs(root):
    """Map (class without prefix, function) -> relative file for every exec definition."""
    out = {}
    pats = [
        re.compile(r"\b([AU])([A-Za-z0-9_]+)::exec([A-Za-z0-9_]+)\s*\("),
        re.compile(r"(?:AUTOGENERATE|IMPLEMENT)_FUNCTION\s*\(\s*([AU])([A-Za-z0-9_]+)\s*,\s*[-A-Za-z0-9_]+\s*,\s*exec([A-Za-z0-9_]+)\s*\)"),
    ]
    for dirpath, _, files in os.walk(root):
        for fn in files:
            if not fn.endswith((".cpp", ".h", ".inl")):
                continue
            path = os.path.join(dirpath, fn)
            try:
                text = open(path, encoding="latin-1").read()
            except OSError:
                continue
            for pat in pats:
                for m in pat.finditer(text):
                    out.setdefault((m.group(2), m.group(3)), os.path.relpath(path, root))
    return out


def implemented():
    names = set()
    src = os.path.join(REPO, "src", "core")
    for fn in os.listdir(src):
        if fn.startswith("natives_") and fn.endswith(".cpp"):
            text = open(os.path.join(src, fn)).read()
            owner = "Core.Object" if fn == "natives_core.cpp" else None
            for m in re.finditer(r"\bE\(([A-Za-z0-9_]+)\)", text):
                if owner:
                    names.add(owner + "." + m.group(1))
            for m in re.finditer(r'register_native\("([A-Za-z0-9_.]+)"', text):
                names.add(m.group(1))
    return names


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--reference", default=os.path.normpath(os.path.join(
        REPO, "..", "reference", "ue3-coderedmodding-10897", "Development", "Src")))
    ap.add_argument("--csv", default=os.path.join(REPO, "tests", "golden", "compat_matrix.csv"))
    a = ap.parse_args()

    execs = reference_execs(a.reference)
    impl = implemented()
    closures = {}
    with open(os.path.join(REPO, "tests", "golden", "native_closures.csv")) as f:
        for r in csv.DictReader(f):
            closures[(r["package"], r["class"], r["function"])] = r

    rows = []
    with open(os.path.join(REPO, "tests", "golden", "native_inventory.csv")) as f:
        for r in csv.DictReader(f):
            pkg, cls, fn = r["package"], r["class"], r["function"]
            calls = sum(int(r[k] or 0) for k in ("index_calls", "final_calls", "virtual_name_calls"))
            clo = closures.get((pkg, cls, fn), {})
            short = cls.split(".")[-1]
            if pkg == "AliceGame":
                status, ref = "GAME_CUSTOM", "-"
            elif pkg in ("Kynapse", "GFxUI"):
                status, ref = "THIRD_PARTY", execs.get((short, fn), "-")
            elif (short, fn) in execs:
                status, ref = "PARTIAL_MATCH", execs[(short, fn)]
            else:
                status, ref = "NOT_FOUND", "-"
            path = "%s.%s" % (cls if "." in cls else pkg + "." + cls, fn)
            done = path in impl or ("%s.%s.%s" % (pkg, short, fn)) in impl
            if pkg == "Core" or calls >= 100:
                prio = "P0"
            elif calls >= 10:
                prio = "P1"
            elif calls > 0:
                prio = "P2"
            else:
                prio = "P3"
            rows.append({
                "symbol": "%s.%s.%s" % (pkg, short, fn),
                "subsystem": pkg,
                "ue3_source": ref,
                "target_evidence": clo.get("sym", "") or "unmapped",
                "closure_bytes": clo.get("closure_bytes", ""),
                "static_calls": calls,
                "version_compat": status,
                "implementation": "implemented" if done else "missing",
                "priority": prio,
                "tests": "unit (synthetic)" if done else "-",
                "confidence": "medium" if done else "low",
            })
    rows.sort(key=lambda x: (x["priority"], -int(x["static_calls"]), x["symbol"]))
    with open(a.csv, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        w.writeheader()
        w.writerows(rows)

    from collections import Counter
    by = Counter((r["subsystem"], r["version_compat"]) for r in rows)
    pri = Counter((r["priority"], r["implementation"]) for r in rows)
    print("reference exec definitions:", len(execs))
    print("natives:", len(rows))
    for k in sorted(by):
        print("  %-14s %-14s %5d" % (k[0], k[1], by[k]))
    for k in sorted(pri):
        print("  %s %-12s %5d" % (k[0], k[1], pri[k]))
    print("top P0/P1 missing:")
    n = 0
    for r in rows:
        if r["implementation"] == "missing" and r["priority"] in ("P0", "P1"):
            print("  %-60s %5s %-14s %s" % (r["symbol"], r["static_calls"], r["version_compat"],
                                            r["target_evidence"]))
            n += 1
            if n >= 40:
                break


if __name__ == "__main__":
    main()
