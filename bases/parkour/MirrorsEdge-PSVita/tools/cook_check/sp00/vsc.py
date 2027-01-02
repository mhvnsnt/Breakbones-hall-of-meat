import numpy as np, struct

V = np.dtype(
    [("p", "<f4", 3), ("uv", "<f2", 2), ("n", "u1", 3), ("r", "u1"), ("uv2", "<f2", 2)]
)
V8 = np.dtype([("p", "<f4", 3), ("uv", "<f2", 2), ("q", "u1", 8)])
D = np.dtype(
    [
        ("fi", "<u4"),
        ("ic", "<u4"),
        ("fv", "<u4"),
        ("vc", "<u4"),
        ("mat", "<i4"),
        ("fl", "<u4"),
        ("lm", "<i4"),
        ("b", "<u4"),
    ]
)


class Scene:
    def __init__(s, path):
        b = open(path, "rb").read()
        s.b = b
        h = struct.unpack_from("<24I", b, 0)
        s.v = np.frombuffer(b, V, h[3], h[14])
        s.i = np.frombuffer(b, "<u2", h[4], h[15])
        s.d = np.frombuffer(b, D, h[5], h[16])
        st = b[h[19] : h[19] + h[20]]
        cs = lambda o: st[o : st.index(b"\0", o)].decode("latin1")
        s.tex = [cs(x) for x in np.frombuffer(b, "<u4", h[7], h[18])]
        s.m = []
        for k in range(h[6]):
            t, f, n = struct.unpack_from("<iII", b, h[17] + k * 24)
            c = struct.unpack_from("<3f", b, h[17] + k * 24 + 12)
            s.m.append(dict(tex=t, flags=f, name=cs(n), tint=c))
        s.l = []
        for k in range(h[21]):
            p = h[22] + k * 56
            a = struct.unpack_from("<ii3f3f2f2fII", b, p)
            s.l.append(
                dict(
                    tex=a[0],
                    dir=a[1],
                    cs=a[2:5],
                    ds=a[5:8],
                    us=a[8:10],
                    ub=a[10:12],
                    fl=a[12],
                    name=cs(a[13]),
                )
            )

    def tri(s, k):
        d = s.d[k]
        return s.i[d["fi"] : d["fi"] + d["ic"]].astype(int) + int(d["fv"])
