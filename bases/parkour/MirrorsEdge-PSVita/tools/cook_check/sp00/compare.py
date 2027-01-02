"""Compare all SP00 material slots with retail graph samples on their own triangles."""

import argparse, json, re, sys
import numpy as np
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
for name in ("data", "baseline", "candidate", "report"):
    parser.add_argument(name, type=Path)
args = parser.parse_args()
from ev import Cooked, MESHES, Mat, Skip

B = Cooked(str(args.baseline) + "/")
H = Cooked(str(args.candidate) + "/")


def check(k, N=3000, seed=1):
    S = H.s
    d = S.d[k]
    mi = S.m[d["mat"]]
    full = mi["name"].split("@")[0]
    lv = H.lv[k]["level"]
    rng = np.random.default_rng(seed)
    n = int(d["ic"])
    idx = S.tri(k)
    # find the retail mesh and channel
    order = idx.reshape(-1, 3)
    found = None
    cu = S.v["uv"]
    for pth, V, I, lm in MESHES(lv).get(n, []):
        # vertex id per first use
        _, first = np.unique(I, return_index=True)
        fo = I[np.sort(first)]
        if len(fo) != d["vc"]:
            continue
        got = cu[int(d["fv"]) : int(d["fv"]) + int(d["vc"])].astype(float)
        P = S.v["p"][int(d["fv"]) : int(d["fv"]) + int(d["vc"])].astype(float)
        X = V["p"][fo].astype(float)
        M, res, rk, _ = np.linalg.lstsq(np.c_[X, np.ones(len(X))], P, rcond=None)
        if np.abs(np.c_[X, np.ones(len(X))] @ M - P).max() > 0.6:
            continue
        for c in range(V["uv"].shape[1]):
            r = V["uv"][fo, c].astype(float)
            den = (r * r).sum(0)
            sc = np.where(den > 0, (r * got).sum(0) / np.where(den > 0, den, 1), 1)
            if np.abs(r * sc - got).max() <= 0.004 * max(1, np.abs(got).max()):
                if found is None or lm != c:
                    found = (pth, V, fo, c, sc, lm)
        if found:
            break
    if not found:
        return dict(k=k, name=full, err="no mesh / BSP")
    pth, V, fo, c, sc, lm = found
    p = S.v["p"][order].astype(float)
    area = np.linalg.norm(np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0]), axis=1)
    t = rng.choice(len(order), N, p=area / area.sum())
    b = rng.random((N, 2))
    f = b.sum(1) > 1
    b[f] = 1 - b[f]
    b = np.c_[1 - b.sum(1), b]
    tri = order[t]
    ruv = [
        (V["uv"][fo[tri - int(d["fv"])], q].astype(float) * b[..., None]).sum(1)
        for q in range(V["uv"].shape[1])
    ]
    try:
        m = Mat(lv, full, 256)
        x = m.diffuse(ruv)
        glow = None
        if "glow" in m.notes:
            glow = m.pin(m.f, "EmissiveColor", ruv)
            glow = np.broadcast_to(glow[:, :3], x.shape)
            if np.any(glow) or " irradiance=" in H.rules[d["mat"]][3]:
                # The cook represents D*L+E as base*(L+irradiance).
                # Compare both sides at the same reference illumination.
                x = x * 0.5 + glow
            else:
                glow = None
    except Skip as e:
        return dict(k=k, name=full, err="skip " + str(e))
    out = dict(
        k=k,
        name=full,
        level=lv,
        mesh=pth,
        uv=c,
        scale=sc.round(4).tolist(),
        used=sorted(m.used),
        notes=",".join(sorted(set(m.notes))),
        rule=H.rules[d["mat"]][3],
    )
    for nm, C in (("old", B), ("new", H)):
        y, u, mm, al = C.color(k, b, C.s.tri(k).reshape(-1, 3)[t])
        # MeAirlinerTrail uploads a white R111 view. Its BC1 is a pair
        # of opacity masks, never RGB. Verify the source before scoring it.
        if mm["name"] == "VH_BackdropVehicles.Airliner_01.M_AirlinerTrail" and mm["flags"] == 4:
            mask = Path(C.root) / C.s.tex[mm["tex"]]
            if mask.read_bytes() != (args.data / "sp00-vtex/Tutorial_LW-895.vtex").read_bytes():
                raise ValueError("unexpected source for the panned airliner mask")
            y = np.ones_like(y)
        if glow is not None:
            match = re.search(r" irradiance=([0-9.]+)", C.rules[C.s.d[k]["mat"]][3])
            y = y * (0.5 + (float(match[1]) if match else 0))
            out["emissive_mean"] = glow.mean(0).tolist()
        out[nm + "_mean"] = y.mean(0).round(6).tolist()
        out[nm + "_mae"] = (
            np.abs(y - x).mean(0).round(6).tolist()
        )
        out[nm + "_std"] = y.std(0).round(6).tolist()
        out[nm + "_flags"] = hex(mm["flags"])
    out["ref_std"] = x.std(0).round(6).tolist()
    out["ref_mean"] = x.mean(0).round(6).tolist()
    out["specular_mean"] = m.spec.mean(0).tolist() if m.spec is not None else None
    return out


if len(H.s.d) != 3669 or len(B.s.d) != len(H.s.d) or not np.array_equal(H.s.i, B.s.i):
    raise ValueError("SP00 draw order or geometry differs")
if not np.array_equal(H.s.v["p"], B.s.v["p"]):
    raise ValueError("SP00 vertex positions differ")
by = {}
for k, d in enumerate(H.s.d):
    by.setdefault(int(d["mat"]), []).append(k)
if set(by) != set(range(len(H.s.m))):
    raise ValueError("unreferenced or invalid SP00 slot")
bad = done = 0
# These bindings can disappear without changing a single scored pixel. Check
# the actual draw, since the default material also occurs on other meshes.
if H.s.m[H.s.d[752]["mat"]]["name"] != "EngineMaterials.DefaultMaterial":
    print("RED SP00 missing default material on draw 752")
    bad += 1
for k, layer in ((17, "slow-layer"), (2890, "second-UV"), (3129, "second-UV")):
    if " diagnostic=averaged-" + layer not in H.rules[H.s.d[k]["mat"]][3]:
        print("RED SP00 unreported averaging", k, layer)
        bad += 1
with open(args.report, "w", encoding="utf8") as out:
    for m, draws in sorted(by.items()):
        for k in draws[:3]:
            try:
                row = check(k, 1200)
            except Skip as e:
                row = dict(k=k, name=H.s.m[m]["name"], err=str(e))
            if "err" not in row:
                break
        row.update(mat=m, n=len(draws))
        if "err" not in row:
            done += 1
            delta = max(row["new_mae"]) - max(row["old_mae"])
            if k in (2889, 3128, 3138, 3150) and max(row["new_mae"]) >= 0.03:
                bad += 1
                print("RED SP00 paint wear", k, row["new_mae"])
            if not np.isfinite(delta) or delta > 0.02:
                bad += 1
                print(
                    "RED SP00 surface colour or pattern loss",
                    k,
                    row["name"],
                    round(delta, 3),
                    flush=True,
                )
        print(json.dumps(row, default=str), file=out, flush=True)
print(len(by), done, bad)
sys.exit(int(done < 563 or len(by) < 592 or bad > 0))
