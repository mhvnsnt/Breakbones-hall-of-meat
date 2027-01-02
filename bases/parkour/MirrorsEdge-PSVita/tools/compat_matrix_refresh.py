#!/usr/bin/env python3
"""Refresh the implementation status of tests/golden/compat_matrix.csv from the
runtime native registry.

tools/compat_matrix.py builds the base table (symbols, priorities, version
compatibility). This script overlays the runtime registry
(exchange/manifests/native-registry.csv) onto it and rewrites, per row:

  implementation  "implemented" when the registry lists the native with
                  implemented=yes; "missing" otherwise. Registry status
                  stub/partial still count as implemented (the native is
                  registered in the runtime); the distinction is kept in
                  runtime_status.
  runtime_status  the registry status (validated, implemented, partial, stub,
                  not_hit), "-" when the native is not registered.
  hit_levels      the registry levels column (levels the native was hit in),
                  "-" when the native is not registered.

All other columns, their values and the row order are left untouched. Rerun
this script after exporting a new registry to bring the table back in sync.
Python 3.9, stdlib only.
"""
import argparse
import collections
import csv
import os

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)

def find_registry(explicit):
    if explicit:
        return explicit
    # walk up from the repo root so both a regular checkout and a nested git
    # worktree find the sibling exchange/ directory
    root = os.path.abspath(REPO)
    for _ in range(5):
        root = os.path.dirname(root)
        cand = os.path.join(root, "exchange", "manifests", "native-registry.csv")
        if os.path.isfile(cand):
            return cand
    raise SystemExit("registry not found; pass --registry PATH")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--registry", help="path to native-registry.csv")
    ap.add_argument("--csv", default=os.path.join(REPO, "tests", "golden", "compat_matrix.csv"))
    a = ap.parse_args()

    registry_path = find_registry(a.registry)
    registry = {}
    with open(registry_path, newline="") as f:
        for r in csv.DictReader(f):
            registry[r["path"]] = r

    with open(a.csv, newline="") as f:
        reader = csv.DictReader(f)
        fieldnames = list(reader.fieldnames)
        rows = list(reader)

    for col in ("runtime_status", "hit_levels"):
        if col not in fieldnames:
            fieldnames.insert(fieldnames.index("implementation") + 1, col)

    changed = 0
    for row in rows:
        reg = registry.get(row["symbol"])
        if reg and reg["implemented"] == "yes":
            impl, status, levels = "implemented", reg["status"], reg["levels"] or "-"
        elif reg:
            impl, status, levels = "missing", reg["status"], reg["levels"] or "-"
        else:
            impl, status, levels = "missing", "-", "-"
        if row["implementation"] != impl:
            changed += 1
        row["implementation"] = impl
        row["runtime_status"] = status
        row["hit_levels"] = levels

    with open(a.csv, "w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=fieldnames)
        writer.writeheader()
        writer.writerows(rows)

    impl_count = collections.Counter(r["implementation"] for r in rows)
    pri = collections.Counter((r["priority"], r["implementation"]) for r in rows)
    status = collections.Counter(r["runtime_status"] for r in rows)
    print("registry:", os.path.normpath(registry_path))
    print("rows:", len(rows), "changed implementation:", changed)
    for k in sorted(impl_count):
        print("  %-12s %5d" % (k, impl_count[k]))
    for k in sorted(pri):
        print("  %s %-12s %5d" % (k[0], k[1], pri[k]))
    for k in sorted(status):
        print("  runtime_status %-10s %5d" % (k, status[k]))
    unmatched = set(registry) - set(r["symbol"] for r in rows)
    if unmatched:
        print("registry paths not present in the matrix (%d):" % len(unmatched))
        for p in sorted(unmatched):
            print("  ", p)


if __name__ == "__main__":
    main()
