"""Sweeps of a box against convex hulls, for the case box_hull.

The hulls come from a private file that `HULLS` names (points, face directions and edge directions of the collision
bodies of the game). Without the file, boxes and wedges are made here.
"""
import math, pathlib, struct

HULLS = pathlib.Path('E:/PSVita/Mirrors-Edge/MirrorsEdge-Data/pc-oracle/hulls-tutorial.txt')
MOST = (32, 44, 64)  # points, faces, edges; the PC reads four numbers for each direction


def word(x):
    return struct.unpack('<I', struct.pack('<f', x))[0]


def number(b):
    return struct.unpack('<f', struct.pack('<I', b))[0]


def unit(v):
    n = math.sqrt(sum(x * x for x in v)) or 1.
    return [x / n for x in v]


def dot(a, b):
    return sum(x * y for x, y in zip(a, b))


def cross(a, b):
    return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]


def read_hulls():
    out = []
    if HULLS.is_file():
        for line in HULLS.read_text().splitlines():
            _, *rest = line.split()
            counts = [int(x) for x in rest[:3]]
            v = [number(int(x, 16)) for x in rest[3:]]
            v = [v[k:k + 3] for k in range(0, len(v), 3)]
            a, b = counts[0], counts[0] + counts[1]
            out.append((v[:a], v[a:b], v[b:]))
        return out
    for n in range(40):
        x, y, z, lean = 8. + 13 * n, 400. - 9 * n, 20. + 7 * n, (n % 4) * .2
        up = unit([-lean, 0, 1])
        n = 4 if lean else 3  # a straight box has three pairs of sides
        out.append(([[sx * x, sy * y, z + lean * sx * x if sz > 0 else -z] for sx in (-1, 1) for sy in (-1, 1) for sz in (-1, 1)],
                    [[1, 0, 0], [0, 1, 0], [0, 0, 1], up][:n], [[1, 0, 0], [0, 1, 0], [0, 0, 1], unit([1, 0, lean])][:n]))
    return out


def turned(r):
    """The axes of the box in the space of the hull, one row each."""
    kind = r.random()
    if kind < .4:
        return [[1., 0., 0.], [0., 1., 0.], [0., 0., 1.]]
    a = r.choice((math.pi / 2, math.pi / 4, r.uniform(-math.pi, math.pi)))
    c, s = math.cos(a), math.sin(a)
    m = [[c, s, 0.], [-s, c, 0.], [0., 0., 1.]]
    if kind > .75:
        b = r.uniform(-1.5, 1.5)
        c, s = math.cos(b), math.sin(b)
        m = [m[0], [c * y + s * z for y, z in zip(m[1], m[2])], [c * z - s * y for y, z in zip(m[1], m[2])]]
    if kind > .85:  # a hull with a scale
        scale = [r.uniform(.4, 2.5) for _ in range(3)] if kind > .92 else [r.uniform(.4, 2.5)] * 3
        m = [[x * k for x, k in zip(row, scale)] for row in m]
    return m


def sweep(v, r, hulls=[]):
    """Fills the inputs of one sweep: near a side of a hull most of the time."""
    if not hulls:
        hulls += read_hulls()
    simple = [h for h in hulls if len(h[1]) <= 3] if r.random() < .3 else hulls
    points, faces, edges = r.choice(simple)
    for name, rows, most in zip(('points', 'faces', 'edges'), (points, faces, edges), MOST):
        for k in range(most):
            for n in range(3):
                v[f'{name}+{12 * k + 4 * n}'] = word(rows[k][n]) if k < len(rows) else 0
    # The PC reads the points four by four: four x, four y, four z. The order of the points is free, the last one fills up.
    for k in range(MOST[0]):
        p = points[min(k, len(points) - 1)]
        for n in range(3):
            v[f'planes+{k // 4 * 48 + n * 16 + k % 4 * 4}'] = word(p[n])
    v['hull+4'], v['hull+52'], v['hull+40'] = len(points), len(faces), len(edges)
    v['hull+16'] = (len(points) + 3) // 4 * 3
    axes = turned(r)
    half = r.choice(([30., 30., 92.], [30., 30., 57.5], [30., 30., 30.], [1., 1., 1.], [r.uniform(.5, 60) for _ in range(3)]))
    n = list(r.choice(faces or [[0., 0., 1.]]))
    if r.random() < .5:
        n = [-x for x in n]
    if r.random() < .15 and edges:  # over an edge
        n = unit(cross(r.choice(axes), r.choice(edges)))
    middle = [sum(p[k] for p in points) / len(points) for k in range(3)]
    size = [max(p[k] for p in points) - min(p[k] for p in points) for k in range(3)]
    top = max(dot(p, n) for p in points) + sum(abs(dot(a, n)) * h for a, h in zip(axes, half))
    kind = r.random()
    gap = r.uniform(-.05, .05) if kind < .45 else r.choice((0., .01, -.01, .005, .0625, 2.15, 1.)) if kind < .6 else \
        r.uniform(-3, 3) if kind < .75 else r.uniform(0, 60)
    creeps = r.random() < .15  # the rule of a start less than .01 away
    if creeps:
        gap = r.uniform(-.002, .012)
    start = [m + r.uniform(-.6, .6) * s for m, s in zip(middle, size)]
    away = top + gap - dot(start, n)
    if any(n):
        start = [x + away * y for x, y in zip(start, n)]
    side = cross(n, [r.uniform(-1, 1) for _ in range(3)])
    step = r.choice((22., 3., .3, 400., r.uniform(0, 30)))
    side = [x * step for x in unit(side)] if any(side) else [0., 0., 0.]
    kind = r.random()
    towards = 0. if kind < .15 else r.uniform(-.012, .012) if kind < .4 else r.uniform(-30, 5) if kind < .8 else r.uniform(-5, 30)
    if creeps:
        towards = r.uniform(-.012, .012)
    if r.random() < .15:
        side = [0., 0., 0.]
    end = [a + b + towards * c for a, b, c in zip(start, side, n)]
    for key, value in (('start', start), ('end', end), ('extent', half)):
        for k in range(3):
            v[f'{key}+{4 * k}'] = word(value[k])
    for a in range(3):
        for k in range(3):
            v[f'axes+{16 * a + 4 * k}'] = word(axes[a][k])
    v['hit+32'] = word(1. if r.random() < .8 else r.uniform(0, 1))
