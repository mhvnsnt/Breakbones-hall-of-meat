# Reviewer's own evaluation of retail UE3 material graphs. Nothing of tools/me_diffuse_material.h is used.
import csv, struct, functools
import numpy as np
from upk import PL, pkg, fields, tags, val, path, Cursor

from vsc import Scene
from me_scene import mesh_lod0
import me_scene

GAME = PL.parent / "game/TdGame/CookedPC"
OWN = {}
for f in GAME.rglob("*.upk"):
    OWN[f.stem.lower()] = f


def bc(data, w, h, fmt):
    bw, bh = (w + 3) // 4, (h + 3) // 4
    n = bw * bh
    if fmt == "PF_A8R8G8B8":
        a = (
            np.frombuffer(data, "u1").reshape(h, w, 4).astype(float)[..., [2, 1, 0, 3]]
            / 255
        )
        return a
    s = 8 if fmt == "PF_DXT1" else 16
    b = np.frombuffer(data, "u1")[: n * s].reshape(n, s)
    c = b[:, s - 8 :]
    c0 = c[:, 0].astype(int) | c[:, 1].astype(int) << 8
    c1 = c[:, 2].astype(int) | c[:, 3].astype(int) << 8
    rgb = lambda v: np.stack([(v >> 11) / 31, ((v >> 5) & 63) / 63, (v & 31) / 31], -1)
    p = np.zeros((n, 4, 4))
    p[:, 0, :3] = rgb(c0)
    p[:, 1, :3] = rgb(c1)
    p[..., 3] = 1
    four = (c0 > c1) | (s == 16)
    f = four[:, None]
    p[:, 2, :3] = np.where(
        f, (2 * p[:, 0, :3] + p[:, 1, :3]) / 3, (p[:, 0, :3] + p[:, 1, :3]) / 2
    )
    p[:, 3, :3] = np.where(f, (p[:, 0, :3] + 2 * p[:, 1, :3]) / 3, 0)
    p[:, 3, 3] = np.where(four, 1, 0)
    bits = np.frombuffer(c[:, 4:].tobytes(), "<u4")
    ix = (bits[:, None] >> (2 * np.arange(16))) & 3
    px = p[np.arange(n)[:, None], ix]
    if fmt == "PF_DXT5":
        a0, a1 = b[:, 0].astype(float), b[:, 1].astype(float)
        t = np.zeros((n, 8))
        t[:, 0] = a0
        t[:, 1] = a1
        for i in range(1, 7):
            t[:, i + 1] = np.where(
                a0 > a1,
                ((7 - i) * a0 + i * a1) / 7,
                ((5 - i) * a0 + i * a1) / 5 if i < 5 else (0 if i == 5 else 255),
            )
        q = np.zeros(n, "u8")
        for i in range(6):
            q |= b[:, 2 + i].astype("u8") << np.uint64(8 * i)
        ia = ((q[:, None] >> np.arange(0, 48, 3).astype("u8")) & np.uint64(7)).astype(
            int
        )
        px[..., 3] = t[np.arange(n)[:, None], ia] / 255
    if fmt == "PF_DXT3":
        q = np.frombuffer(b[:, :8].tobytes(), "<u8")
        px[..., 3] = (
            (q[:, None] >> np.arange(0, 64, 4).astype("u8")) & np.uint64(15)
        ).astype(float) / 15
    im = px.reshape(bh, bw, 4, 4, 4).transpose(0, 2, 1, 3, 4).reshape(bh * 4, bw * 4, 4)
    return im[:h, :w]


def srgb(x):
    return np.where(
        x <= 0.04045, x / 12.92, ((np.maximum(x, 0) + 0.055) / 1.055) ** 2.4
    )


@functools.lru_cache(None)
def texture(pn, i, limit):
    p = pkg(pn)
    e = p.at(i)
    f, r = fields(p, e)
    d = {a[0]: val(p, a) for a in f}
    fmt = d.get("Format")
    r.read("3I")
    r.u32()
    n = r.u32()
    out = None
    for l in range(n):
        fl, size, stored, offs = r.read("4I")
        pay = None
        ext = fl == 17
        if not ext:
            pay = r.take(stored)
        w, h = r.read("II")
        if max(w, h) <= limit or l == n - 1:
            if ext:
                o = e
                while o.outer:
                    o = p.at(o.outer)
                with OWN[o.name.lower()].open("rb") as s:
                    s.seek(offs)
                    pay = b"".join(me_scene.blocks(s.read(stored), size))
            out = bc(bytes(pay), w, h, fmt)
            break
    if d.get("SRGB", True):
        out = out.copy()
        out[..., :3] = srgb(out[..., :3])
    return out, d


def bil(im, uv, cu=False, cv=False):
    h, w = im.shape[:2]
    x = uv[:, 0] * w - 0.5
    y = uv[:, 1] * h - 0.5
    x0 = np.floor(x)
    y0 = np.floor(y)
    fx = (x - x0)[:, None]
    fy = (y - y0)[:, None]

    def ix(a, n, c):
        a = a.astype(np.int64)
        return np.clip(a, 0, n - 1) if c else a % n

    X0, X1, Y0, Y1 = ix(x0, w, cu), ix(x0 + 1, w, cu), ix(y0, h, cv), ix(y0 + 1, h, cv)
    return (im[Y0, X0] * (1 - fx) + im[Y0, X1] * fx) * (1 - fy) + (
        im[Y1, X0] * (1 - fx) + im[Y1, X1] * fx
    ) * fy


DIR = np.array(
    [
        [0, 0.81649658, 0.57735027],
        [-0.70710678, -0.40824829, 0.57735027],
        [0.70710678, -0.40824829, 0.57735027],
    ]
)


def cosdirs(n=4096):
    i = np.arange(n)
    z = np.sqrt(1 - (i + 0.5) / n)
    f = np.sqrt(1 - z * z)
    t = i * 2.39996323
    return np.stack([f * np.cos(t), f * np.sin(t), z], -1)


CD = cosdirs()


def hl(p):
    return (np.maximum(0, CD @ DIR.T) ** (p + 1)).sum(1).mean()


class Skip(Exception):
    pass


def arr(p, d):  # array of tagged structs
    n = struct.unpack_from("<i", d)[0]
    r = Cursor(d[4:])
    return [{a[0]: val(p, a) for a in tags(p, r)} for _ in range(n)]


def edge(p, a):
    r = Cursor(a[4])
    f = {x[0]: x for x in tags(p, r)}
    if "Expression" not in f:
        return None
    j = struct.unpack("<i", f["Expression"][4])[0]
    g = lambda k: bool(val(p, f[k])) if k in f else False
    return (
        (j, [g("MaskR"), g("MaskG"), g("MaskB"), g("MaskA")] if g("Mask") else None)
        if j
        else None
    )


PK = [
    "Tutorial_p",
    "Tutorial_Art",
    "Tutorial_Bac",
    "Tutorial_LW",
    "Tutorial_Spt",
    "Tutorial_lgts",
    "TdGame",
    "Engine",
]


def find(pn, full):
    for q in [pn] + PK:
        i = NAMES(q).get(full)
        if i:
            return q, i
    raise Skip("nowhere " + str(full))


class Mat:
    def __init__(s, pn, full, lim=256):
        s.pn = pn
        s.p = p = pkg(pn)
        s.lim = lim
        pn, i = find(pn, full)
        s.p = p = pkg(pn)
        s.pn = pn
        s.par = {}
        s.sw = []
        s.notes = []
        s.chain = []
        while p.class_name(p.at(i)).startswith("MaterialInstance"):
            f, r = fields(p, p.at(i))
            s.chain.append(i)
            par = None
            st = False
            for a in f:
                if a[0] in (
                    "VectorParameterValues",
                    "ScalarParameterValues",
                    "TextureParameterValues",
                ):
                    for v in arr(p, a[4]):
                        if v.get("ParameterValue") is not None:
                            s.par.setdefault(
                                (a[0][0], v.get("ParameterName", "None")),
                                v["ParameterValue"],
                            )
                if a[0] == "Parent":
                    par = struct.unpack("<i", a[4])[0]
                if a[0] == "bHasStaticPermutationResource":
                    st = a[4]
            if st:
                s.sw.append(bytes(r.data[r.p :]))
            if not par or par < 0:
                raise Skip("parent import")
            i = par
        s.base = i
        s.f = {a[0]: a for a in fields(p, p.at(i))[0]}
        s.reg = {}

    @functools.lru_cache(None)
    def node(s, j):
        return {a[0]: a for a in fields(s.p, s.p.at(j))[0]}

    def v(s, n, k, df=None):
        return val(s.p, n[k]) if k in n else df

    def switch(s, n):
        nm = n.get("ParameterName")
        g = n.get("ExpressionGUID")
        if nm and g:
            for t in s.sw:
                at = t.find(g[4])
                while at >= 0:
                    if t[at - 16 : at - 8] == nm[4]:
                        va, ov = struct.unpack_from("<2I", t, at - 8)
                        if va < 2 and ov < 2:
                            if ov:
                                return bool(va)
                            break
                    at = t.find(g[4], at + 1)
        return bool(s.v(n, "DefaultValue", False))

    def pin(s, n, k, uv, df=0.0):
        e = edge(s.p, n[k]) if k in n else None
        if e is None:
            return np.full((len(uv[0]), 1), df)
        x = s.ev(e[0], uv)
        if e[1]:
            if x.shape[1] == 1:
                x = np.repeat(x, 4, 1)
            x = x[:, [i for i in range(4) if e[1][i] and i < x.shape[1]]]
        return x

    def ev(s, j, uv):
        if j in s.reg:
            return s.reg[j]
        s.reg[j] = r = s._ev(j, uv)
        return r

    def two(s, n, uv, a="A", b="B"):
        x, y = s.pin(n, a, uv), s.pin(n, b, uv)
        if x.shape[1] != y.shape[1]:
            k = (
                min(x.shape[1], y.shape[1])
                if min(x.shape[1], y.shape[1]) > 1
                else max(x.shape[1], y.shape[1])
            )
            x = x[:, :k] if x.shape[1] > 1 else x
            y = y[:, :k] if y.shape[1] > 1 else y
        return x, y

    def tex(s, n):
        if "ParameterName" in n or "Parameter" in n.get("_c", ""):
            t = s.par.get(("T", s.v(n, "ParameterName", "None")))
            if t:
                return t
        return s.v(n, "Texture")

    def _ev(s, j, uv):
        p = s.p
        n = s.node(j)
        c = p.class_name(p.at(j)).replace("MaterialExpression", "")
        N = len(uv[0])
        one = lambda x: np.tile(np.atleast_1d(np.array(x, float)), (N, 1))
        F = lambda k, d=0.0: s.v(n, k, d)
        if c == "Constant":
            return one(F("R"))
        if c == "Constant2Vector":
            return one([F("R"), F("G")])
        if c == "Constant3Vector":
            return one([F("R"), F("G"), F("B")])
        if c == "Constant4Vector":
            return one([F("R"), F("G"), F("B"), F("A")])
        if c == "ScalarParameter":
            k = s.v(n, "ParameterName", "None")
            if k.lower() == "loi_strength":
                return one(0.0)
            return one(s.par.get(("S", k), F("DefaultValue")))
        if c == "VectorParameter":
            x = s.par.get(
                ("V", s.v(n, "ParameterName", "None")),
                F("DefaultValue", ("", (0, 0, 0, 1))),
            )
            return one(x[1])
        if c == "TextureCoordinate":
            k = int(F("CoordinateIndex", 0))
            s.used.add(k)
            u = uv[k] if k < len(uv) else uv[len(uv) - 1]
            t = F("Tiling", None)
            a = b = 1.0
            if "UTiling" in n:
                a = F("UTiling")
            if "VTiling" in n:
                b = F("VTiling")
            if t:
                a = b = t
            return u * np.array([a, b])
        if c in ("TextureSample", "TextureSampleParameter2D"):
            t = n.get("Texture")
            full = None
            if c != "TextureSample":
                full = s.par.get(("T", s.v(n, "ParameterName", "None")))
            full = full or s.v(n, "Texture")
            tp, ti = find(s.pn, full)
            k = pkg(tp).class_name(pkg(tp).at(ti))
            if "Cube" in k:
                return s.cube(tp, ti, N)
            if k != "Texture2D":
                raise Skip(k)
            im, d = texture(tp, ti, s.lim)
            e = edge(p, n["Coordinates"]) if "Coordinates" in n else None
            co = s.pin(n, "Coordinates", uv) if e else uv[0]
            if not e:
                s.used.add(0)
            if "UnpackMin" in d or "UnpackMax" in d:
                s.notes.append("unpack")
            return bil(
                im,
                co[:, :2],
                d.get("AddressX") == "TA_Clamp",
                d.get("AddressY") == "TA_Clamp",
            )
        if c == "TextureSampleParameterCube":
            full = s.par.get(("T", s.v(n, "ParameterName", "None"))) or s.v(
                n, "Texture"
            )
            return s.cube(*find(s.pn, full), N)
        if c in ("Multiply", "Add", "Subtract", "Divide"):
            x, y = s.two(n, uv)
            return {
                "Multiply": lambda: x * y,
                "Add": lambda: x + y,
                "Subtract": lambda: x - y,
                "Divide": lambda: x / y,
            }[c]()
        if c == "LinearInterpolate":
            x, y = s.two(n, uv)
            a = s.pin(n, "Alpha", uv)
            a = a if a.shape[1] in (1, x.shape[1]) else a[:, : max(1, x.shape[1])]
            return x + (y - x) * a
        if c == "OneMinus":
            return 1 - s.pin(n, "Input", uv)
        if c == "Abs":
            return abs(s.pin(n, "Input", uv))
        if c == "Ceil":
            return np.ceil(s.pin(n, "Input", uv))
        if c == "Floor":
            return np.floor(s.pin(n, "Input", uv))
        if c == "Frac":
            x = s.pin(n, "Input", uv)
            return x - np.floor(x)
        if c == "SquareRoot":
            return np.sqrt(np.maximum(0, s.pin(n, "Input", uv)))
        if c == "Power":
            return (
                np.maximum(0, s.pin(n, "Base", uv)) ** s.pin(n, "Exponent", uv)[:, :1]
            )
        if c == "ConstantClamp":
            return np.clip(s.pin(n, "Input", uv), F("Min", 0.0), F("Max", 1.0))
        if c == "Clamp":
            return np.minimum(
                np.maximum(s.pin(n, "Input", uv), s.pin(n, "Min", uv, 0.0)),
                s.pin(n, "Max", uv, 1.0),
            )
        if c == "ComponentMask":
            x = s.pin(n, "Input", uv)
            return x[
                :, [i for i, k in enumerate("RGBA") if F(k, False) and i < x.shape[1]]
            ]
        if c == "StaticComponentMaskParameter":
            x = s.pin(n, "Input", uv)
            bits = None
            nm = n["ParameterName"][4]
            g = n["ExpressionGUID"][4]
            for t in s.sw:
                at = t.find(g)
                while at >= 0 and bits is None:
                    if t[at - 28 : at - 20] == nm:
                        *q, ov = struct.unpack_from("<5I", t, at - 20)
                        if ov and max(q) < 2:
                            bits = q
                    at = t.find(g, at + 1)
                if bits:
                    break
            if bits is None:
                bits = [F("Default" + k, False) for k in "RGBA"]
            return x[:, [i for i in range(4) if bits[i] and i < x.shape[1]]]
        if c == "AppendVector":
            return np.concatenate([s.pin(n, "A", uv), s.pin(n, "B", uv)], 1)
        if c == "DotProduct":
            x, y = s.two(n, uv)
            return (x * y).sum(1, keepdims=True)
        if c == "Desaturation":
            x = s.pin(n, "Input", uv)[:, :3]
            q = s.pin(n, "Percent", uv)
            l = (x * np.array([0.3, 0.59, 0.11])).sum(1, keepdims=True)
            return x + (l - x) * q
        if c == "StaticSwitchParameter":
            return s.pin(n, "A" if s.switch(n) else "B", uv)
        if c == "Fresnel":
            if edge(p, n["Normal"]) if "Normal" in n else None:
                s.notes.append("fresnel-normal")
            s.notes.append("fresnel")
            e = F("Exponent", 3.0)
            return one(((1 - CD[:, 2]) ** e).mean())
        raise Skip(c)

    def cube(s, tp, ti, N):
        if "cm_genericoutdoor" in pkg(tp).at(ti).name.lower():
            tp, ti = find("Tutorial_p", "M_GenericCubemaps.SP00.CM_SP00")
            s.notes.append("sky-cube")
        p = pkg(tp)
        d = {
            a[0]: struct.unpack("<i", a[4])[0]
            for a in fields(p, p.at(ti))[0]
            if a[0].startswith("Face")
        }
        x, y, z = (
            CD.T
        )  # mean over the half space in front of a wall is orientation dependent on the PC; same assumption as declared by the port: normal=+Z frame
        ax, ay, az = abs(x), abs(y), abs(z)
        out = np.zeros((len(x), 3))
        for key, m, ma, sc, tc in [
            ("FacePosX", (ax >= ay) & (ax >= az) & (x > 0), ax, -z, -y),
            ("FaceNegX", (ax >= ay) & (ax >= az) & (x <= 0), ax, z, -y),
            ("FacePosY", (ay > ax) & (ay >= az) & (y > 0), ay, x, z),
            ("FaceNegY", (ay > ax) & (ay >= az) & (y <= 0), ay, x, -z),
            ("FacePosZ", (az > ax) & (az > ay) & (z > 0), az, x, -y),
            ("FaceNegZ", (az > ax) & (az > ay) & (z <= 0), az, -x, -y),
        ]:
            if m.any():
                out[m] = bil(
                    texture(tp, d[key], 64)[0],
                    np.stack([sc[m] / ma[m] / 2 + 0.5, tc[m] / ma[m] / 2 + 0.5], 1),
                    True,
                    True,
                )[:, :3]
        s.notes.append("cube")
        return np.tile(np.append(out.mean(0), 1), (N, 1))

    def diffuse(s, uv, spec=True):
        s.used = set()
        s.reg = {}
        if "DiffuseColor" in s.f and edge(s.p, s.f["DiffuseColor"]):
            x = s.pin(s.f, "DiffuseColor", uv)
            lit = True
        elif "EmissiveColor" in s.f and edge(s.p, s.f["EmissiveColor"]):
            x = s.pin(s.f, "EmissiveColor", uv)
            lit = False
            s.notes.append("emissive")
        else:
            if (s.v(s.f, "LightingModel") == "MLM_Unlit" and "Opacity" in s.f
                    and edge(s.p, s.f["Opacity"])):
                s.spec = None
                return np.zeros((len(uv[0]), 3))
            raise Skip("no colour")
        x = np.repeat(x, 3, 1) if x.shape[1] == 1 else x[:, :3]
        if (
            lit
            and spec
            and s.v(s.f, "LightingModel") in (None, "MLM_Phong")
            and "SpecularColor" in s.f
            and edge(s.p, s.f["SpecularColor"])
        ):
            q = s.pin(s.f, "SpecularColor", uv)
            q = np.repeat(q, 3, 1) if q.shape[1] == 1 else q[:, :3]
            pw = (
                float(np.median(s.pin(s.f, "SpecularPower", uv, 15.0)[:, 0]))
                if "SpecularPower" in s.f and edge(s.p, s.f["SpecularPower"])
                else 15.0
            )
            s.spec = q * hl(pw)
            x = x + s.spec
        else:
            s.spec = None
        if lit and "EmissiveColor" in s.f and edge(s.p, s.f["EmissiveColor"]):
            s.notes.append("glow")
        return x


@functools.lru_cache(None)
def NAMES(pn):
    p = pkg(pn)
    return {path(p, i): i for i in range(1, len(p.exports) + 1)}


@functools.lru_cache(None)
def MESHES(pn):
    p = pkg(pn)
    by = {}
    for i, e in enumerate(p.exports, 1):
        if p.class_name(e) != "StaticMesh":
            continue
        try:
            b, nv, nt, _ = mesh_lod0(p, e)
        except (ValueError, RuntimeError, IndexError, struct.error):
            continue
        nv, ni, ns, ch, lm = struct.unpack_from("<4Ii", b)
        o = 20
        sec = []
        for _ in range(ns):
            sec.append(struct.unpack_from("<iII", b, o))
            o += 12
        V = np.frombuffer(
            b,
            np.dtype([("p", "<f4", 3), ("t", "u1", 12), ("uv", "<f2", (ch, 2))]),
            nv,
            o,
        )
        I = np.frombuffer(b, "<u2", ni, o + nv * V.itemsize)
        for m, f, c in sec:
            if c:
                by.setdefault(3 * c, []).append(
                    (path(p, i), V, I[f : f + 3 * c].astype(int), lm)
                )
    return by


def vtex(path):
    d = open(path, "rb").read()
    ver, fmt = struct.unpack("<HB", d[4:7])
    mips, nl = struct.unpack("<HH", d[12:16])
    o, size, w, h, _ = struct.unpack_from("<IIHHI", d, 24 + nl)
    raw = d[o : o + size]
    b = (w + 3) // 4 * ((h + 3) // 4)
    f = (
        "PF_A8R8G8B8"
        if len(raw) >= w * h * 4
        else "PF_DXT1" if len(raw) <= b * 8 else None
    )
    if not f:
        f = {2: "PF_DXT3", 3: "PF_DXT5"}.get(fmt, "PF_DXT5")
    return bc(raw, w, h, f), fmt


def xg(x):
    x = np.clip(x, 0, 1)
    return np.maximum(
        np.maximum(x * 255 / 1023, x * 510 / 1023 - 64 / 1023),
        np.maximum(
            x * 387 * 255 / (96 * 1023) - 259 / 1023,
            x * (508 * 255 / (63 * 1023)) + (1 - 508 * 255 / (63 * 1023)),
        ),
    )


class Cooked:
    def __init__(s, root):
        s.root = root
        s.s = Scene(root + "SP00.vsc")
        s.rules = [
            l.rstrip("\n").split("\t")
            for l in open(root + "materials.tsv", encoding="utf-8")
        ][1:]
        s.lv = list(csv.DictReader(open(root + "source-map.csv")))

    def color(s, k, b, tri):
        S = s.s
        m = S.m[S.d[k]["mat"]]
        fl = m["flags"]
        full = (fl & 0xFF000000) == 0xFF000000 and not fl & 0x40
        g = (fl >> 16 & 255) / 100 or 1.0
        vl = bool(fl & 0x20)
        uv = S.v["uv"][tri].astype(float)
        u = (uv * b[..., None]).sum(1)
        tint = np.array(m["tint"]) if full else np.ones(3)
        if m["tex"] < 0:
            return np.tile(tint, (len(b), 1)), u, m, None
        im, _ = vtex(s.root + S.tex[m["tex"]])
        im = im.copy()
        a = im[..., 3].copy()
        # decode per texel as the shader of the port, then filter
        c = np.clip(im[..., :3], 0, 1)
        q = c * g if vl else c
        lin = np.where(q <= 1, xg(q), q**2.2) * (1 if vl else g)
        im[..., :3] = lin
        o = bil(im, u)
        return o[:, :3] * tint, u, m, o[:, 3]
