"""Compare two traces tick by tick and report the first divergence.

    python diff.py A.csv B.csv --a-label forward --b-label forward [--tol 0.01]

Tick k of one trace is compared with tick k of the other; nothing is
realigned. Exit 0: no field over tolerance. Exit 1: divergence.
"""
import argparse, csv, sys

FIELDS = ("dt loc_x loc_y loc_z vel_x vel_y vel_z acc_x acc_y acc_z rot_yaw view_yaw physics move_state "
          "floor_x floor_y floor_z base input_forward input_strafe").split()
EXACT = {"physics", "move_state"}


def load(path, label):
    rows = [r for r in csv.DictReader(open(path, newline="")) if r["label"] == label]
    if not rows:
        sys.exit(f"{path}: no rows labelled {label}")
    return rows


def delta(field, a, b):
    """None when equal enough to skip, else a number or 'text'."""
    if field == "base":
        # Compare the object only: the package prefix differs between cooks.
        return None if a.split(".")[-1].lower() == b.split(".")[-1].lower() else "text"
    d = float(b) - float(a)
    if field.endswith("yaw"):
        d = (d + 32768) % 65536 - 32768
    return d


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("a"); ap.add_argument("b")
    ap.add_argument("--a-label", default="forward"); ap.add_argument("--b-label", default="forward")
    ap.add_argument("--tol", type=float, default=0.01, help="absolute, for every float field")
    ap.add_argument("--exact", action="store_true", help="compare the printed values bit for bit")
    ap.add_argument("--fields", help="comma separated subset")
    ap.add_argument("--table", action="store_true", help="print both positions for each tick")
    o = ap.parse_args()
    a, b = load(o.a, o.a_label), load(o.b, o.b_label)
    fields = o.fields.split(",") if o.fields else FIELDS
    first, worst = {}, {}
    for t, (x, y) in enumerate(zip(a, b)):
        if o.table:
            print(f"{t:3d} A y {float(x['loc_y']):10.3f} z {float(x['loc_z']):9.3f} vy {float(x['vel_y']):8.2f} nz {float(x['floor_z']):.3f} p{x['physics']} m{x['move_state']} |"
                  f" B y {float(y['loc_y']):10.3f} z {float(y['loc_z']):9.3f} vy {float(y['vel_y']):8.2f} nz {float(y['floor_z']):.3f} p{y['physics']} m{y['move_state']} |"
                  f" dz {float(y['loc_z']) - float(x['loc_z']):8.3f}")
        for f in fields:
            if x[f] == "" or y[f] == "" or x[f] == y[f]:
                continue
            d = delta(f, x[f], y[f])
            if d is None:
                continue
            bad = o.exact or d == "text" or f in EXACT or abs(d) > o.tol
            if bad and f not in first:
                first[f] = (t, x[f], y[f])
            if d != "text" and abs(d) > abs(worst.get(f, (0, 0))[1]):
                worst[f] = (t, d)
    print(f"A {o.a} [{o.a_label}] {len(a)} ticks\nB {o.b} [{o.b_label}] {len(b)} ticks")
    if len(a) != len(b):
        print("tick counts differ")
    if not first:
        print("no divergence" + (" (bit-identical text)" if not worst else f"; largest delta {max(worst.items(), key=lambda k: abs(k[1][1]))}"))
        return int(len(a) != len(b))
    order = sorted(first.items(), key=lambda k: (k[1][0], fields.index(k[0])))
    f, (t, x, y) = order[0]
    print(f"FIRST DIVERGENCE tick {t} field {f}: A {x}  B {y}")
    for f, (t, x, y) in order[1:]:
        print(f"  then {f} at tick {t}: A {x}  B {y}")
    for f, (t, d) in sorted(worst.items()):
        print(f"  max |delta| {f}: {d:.6g} at tick {t}")
    return 1


if __name__ == "__main__":
    sys.exit(main())
