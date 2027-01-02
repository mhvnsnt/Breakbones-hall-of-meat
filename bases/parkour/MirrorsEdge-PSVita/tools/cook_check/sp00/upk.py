# reviewer's reader, on top of the package walker of tools/me_audit.py
import sys, struct, functools
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from me_audit import read_package
from me_scene import Cursor

PL = Path(sys.argv[1]) / "plain"


@functools.lru_cache(None)
def pkg(n):
    p = read_package(PL / (n + ".upk"))
    p = p._replace(data=memoryview(bytes(p.data)))
    from me_unpack import Summary
    import io

    q = Summary(io.BytesIO(p.data)).export_at
    for i, e in enumerate(p.exports):
        (num,) = struct.unpack_from("<i", p.data, q + 16)
        if num:
            p.exports[i] = e._replace(name=e.name + "_%d" % (num - 1))
        (c,) = struct.unpack_from("<i", p.data, q + 40)
        q += 48 + 12 * c
        (k,) = struct.unpack_from("<i", p.data, q)
        q += 24 + 4 * k
    return p


def path(p, i):
    a = []
    while i > 0:
        e = p.at(i)
        a.append(e.name)
        i = e.outer
    if i < 0:
        a.append(ipath(p, i))
    return ".".join(reversed(a))


def rawimp(p):
    p = p._replace(data=memoryview(bytes(p.data)))
    from me_unpack import Summary
    import io

    s = Summary(io.BytesIO(p.data))
    return s.import_at


_im = {}


def imp(p, i):
    k = id(p)
    if k not in _im:
        _im[k] = rawimp(p)
    q = _im[k] + 28 * (-i - 1)
    v = struct.unpack_from("<7i", p.data, q)
    return dict(
        cls=p.names[v[2]],
        outer=v[4],
        name=p.names[v[5]] + ("" if not v[6] else "_%d" % (v[6] - 1)),
    )


def ipath(p, i):
    a = []
    while i < 0:
        x = imp(p, i)
        a.append(x["name"])
        i = x["outer"]
    if i > 0:
        a.append(path(p, i))
    return ".".join(reversed(a))


def ref(p, i):
    return None if not i else path(p, i) if i > 0 else ipath(p, i)


def tags(p, r, end=None):
    out = []
    while True:
        n, num = r.read("II")
        name = p.names[n]
        if name == "None" and not num:
            return out
        t, _, size, idx = r.read("4I")
        t = p.names[t]
        st = None
        if t == "StructProperty":
            st = p.names[r.read("II")[0]]
        b = r.read("I")[0] if t == "BoolProperty" else None
        d = bytes(r.take(size))
        out.append(
            (
                name + ("" if not num else "_%d" % (num - 1)),
                idx,
                t,
                st,
                b if b is not None else d,
            )
        )


def fields(p, e):
    r = Cursor(p.data[e.start : e.start + e.size], e.start)
    if e.flags & 0x0200000000000000:
        node, _, _, _, c = r.read("iiQII")
        r.take(c * 12 + (4 if node else 0))
    if p.class_name(e).endswith("Component"):
        q = r.p
        r.take(4)
    r.take(4)
    return tags(p, r), r


def val(p, f):
    n, i, t, st, d = f
    if t == "ObjectProperty" or t == "ComponentProperty":
        return ref(p, struct.unpack("<i", d)[0])
    if t == "BoolProperty":
        return bool(d)
    if t == "FloatProperty":
        return struct.unpack("<f", d)[0]
    if t == "IntProperty":
        return struct.unpack("<i", d)[0]
    if t in ("NameProperty", "ByteProperty") and len(d) == 8:
        a, b = struct.unpack("<II", d)
        return p.names[a] + ("" if not b else "_%d" % (b - 1))
    if t == "ByteProperty":
        return d[0]
    if t == "StrProperty":
        return d[4:].decode("latin1").rstrip("\0")
    if t == "StructProperty" and len(d) % 4 == 0 and len(d) <= 16:
        return st, struct.unpack("<%df" % (len(d) // 4), d)
    return d
