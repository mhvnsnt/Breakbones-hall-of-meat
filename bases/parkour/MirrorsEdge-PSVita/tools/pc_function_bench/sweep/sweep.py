"""Our sweeps against those of the PC, on the levels of the game.

  sweep.py --host PC_SWEEP_HOST --packages DIR --work DIR --levels A,B [--rows N] [--mode move|trace|any|ray|surface|point|spot] [--complex] [--near X,Y,Z,R]
           [--only NAME or KIND] [--show N] [--expect red|green]
  sweep.py --host ... --packages ... --work ... --levels A --rounds N     N rows against upright cylinders
  sweep.py --host ... --packages ... --work ... --levels A,B --rays FILE --rows N     N of the lines that a run of the game asked
  sweep.py --host ... --packages ... --work ... --places     the places of PLACES, where the game showed a difference

Each row is one box and one move, near a face of a thing that blocks. Two questions: one component alone, and all of them
(the first contact). Counted apart: the same bits, near (less than .001 unit and .001 of the normal), another answer.
The estimate of a root is that of the processor of the recordings, on both sides (src/core/inverse_sqrt_table.h)."""
import argparse, collections, math, pathlib, random, subprocess, sys, zlib
import numpy as np
from pc_sweep import Pc, MOVE, f32, bits

ROW = np.dtype([('component', '<i4'), ('mode', '<u4'), ('start', '<f4', 3), ('end', '<f4', 3), ('extent', '<f4', 3)])
ANSWER = np.dtype([('hit', '<i4'), ('raw', '<f4'), ('time', '<f4'), ('location', '<f4', 3), ('normal', '<f4', 3), ('inside', '<i4'), ('component', '<i4'), ('source', '<i4'), ('material', '<i4'), ('physical', '<i4')])
ROUND = np.dtype([('center', '<f4', 3), ('radius', '<f4'), ('half', '<f4'), ('point', '<i4'), ('start', '<f4', 3), ('end', '<f4', 3), ('extent', '<f4', 3)])
RAY = np.dtype([('start', '<f4', 3), ('end', '<f4', 3), ('kind', '<i4'), ('purpose', '<i4'), ('complex', '<i4'), ('simple', '<i4'), ('material', '<i4')])
CONTACT = np.dtype([('hit', '<i4'), ('time', '<f4'), ('location', '<f4', 3), ('normal', '<f4', 3)])
TRACE = 0x24CE  # UTdMove's own check 0x011f3f40, when the script asks for the closest
ANY = 0x26CE  # the same when it does not: the first hull that is met, then the first thing (0x200)
POINT = 0x22C6  # UWorld::SinglePointCheck 0x00c13b00
MODES = {'point': (0, 0), 'spot': (0, 0), 'move': (0, MOVE), 'trace': (TRACE, TRACE), 'any': (ANY, ANY), 'ray': (TRACE, TRACE),
         'surface': (TRACE | 0x800, TRACE | 0x800)}  # a line that wants the material: TRACE_Material
# Boxes at places where a recording of the PC and our game parted.
PLACES = {
    'after a vault, deep in the roof': ('Escape_R1', 'move', (8550.6, 38166.55, 3882.16), (24.6, 5.8, 0), (30, 30, 90)),
    'slope slide, tick 373: at the wall behind her': ('Edge_Pt1', 'move', (-1331.1012, -2209.09814, 5949.21387), (-2.752, -.092, -32.883), (30, 30, 90)),
    'slope slide, tick 373: after the first contact': ('Edge_Pt1', 'move', (-1331.91821, -2209.1254, 5939.473), (0, -.065, -23.141), (30, 30, 90)),
    'the wall with the beam: a trace': ('Escape_Off', 'trace', (4097.3, 1990, 13180), (0, 100, 0), (30, 30, 30)),
    'the wall with the beam: a move': ('Escape_Off', 'move', (4097.3, 2000, 13100), (0, 60, 0), (30, 30, 90)),
    'the seam of two boxes, straight on': ('Escape_R1', 'move', (7950, 31826.75, 2781.15), (-14.6, 0, 0), (30, 30, 90)),
    'the seam of two boxes, a little aside': ('Escape_R1', 'move', (7950, 31826.75, 2781.15), (-14.6, .1, 0), (30, 30, 90)),
}
BOXES = [(30, 30, 90), (30, 30, 90), (30, 30, 61), (30, 30, 30), (2, 2, 2), (10, 10, 10), (24, 24, 44)]


class Host:
    def __init__(self, program, packages, work, levels):
        self.scene = str(work / f'{levels[0]}.{len(levels)}.{zlib.crc32(" ".join(levels).encode()):08x}')
        self.work = work
        self.child = subprocess.Popen([program, self.scene, packages, *levels], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.wait('ready')

    def wait(self, word):
        for line in self.child.stdout:
            if line.startswith(word):
                return line
        raise SystemExit('the host stopped')

    def ask(self, rows, order='sweep', answer=ANSWER):
        a, b = self.work / f'rows.{self.child.pid}', self.work / f'answers.{self.child.pid}'
        rows.tofile(a)
        self.child.stdin.write(f'{order} {a} {b}\n')
        self.child.stdin.flush()
        self.wait('done')
        got = np.fromfile(b, answer)
        a.unlink(), b.unlink()
        assert len(got) == len(rows)
        return got


class Scene:
    def __init__(self, pc):
        self.pc, self.rows = pc, pc.scene['components']
        self.low, self.high, self.faces = {}, {}, {}
        for n, c in enumerate(self.rows):
            if not pc.stops_player(c):
                continue
            tri = self.triangles(n)
            if tri is None or not len(tri):
                continue
            m = pc.matrix(n)
            tri = tri @ m[:3, :3] + m[3, :3]
            self.faces[n] = tri
            self.low[n], self.high[n] = tri.min((0, 1)), tri.max((0, 1))
        self.ids = sorted(self.faces)
        self.lows, self.highs = np.array([self.low[n] for n in self.ids]), np.array([self.high[n] for n in self.ids])

    def triangles(self, n):
        c = self.rows[n]
        m = self.pc.scene['meshes'][c['mesh']] if 'mesh' in c else None
        convex = [h for h in (m or c)['convex'] if 'VertexData' in h]
        if m and m['box_tag'] == 0:
            v = np.frombuffer(self.pc.raw(m['vertices']), '<f4').reshape(-1, 3)
            return v[np.frombuffer(self.pc.raw(m['triangles']), '<u2').reshape(-1, 4)[:, :3]]
        out = []
        for h in convex:
            v = np.frombuffer(self.pc.raw(h['VertexData']), '<f4').reshape(-1, 3)
            out.append(v[np.frombuffer(self.pc.raw(h['FaceTriData']), '<i4').reshape(-1, 3)])
        for h in (m or c)['convex']:
            if h.get('other') != 'BoxElems':
                continue
            for e in np.frombuffer(self.pc.raw(h['elements']), '<f4').reshape(-1, 20):
                corners = np.array([[x, y, z] for x in (-.5, .5) for y in (-.5, .5) for z in (-.5, .5)], '<f4') * e[16:19]
                v = corners @ e[:16].reshape(4, 4)[:3, :3] + e[12:15]
                out.append(v[np.array([(0, 1, 3), (0, 3, 2), (4, 7, 5), (4, 6, 7), (0, 5, 1), (0, 4, 5), (2, 3, 7), (2, 7, 6), (0, 2, 6), (0, 6, 4), (1, 7, 3), (1, 5, 7)])].astype('<f4'))
        return np.concatenate(out) if out else None

    def kind(self, n):
        c = self.rows[n]
        if 'mesh' not in c:
            return 'volume'
        m = self.pc.scene['meshes'][c['mesh']]
        boxes = any(h.get('other') == 'BoxElems' for h in m['convex'])
        return 'mesh by its triangles' if 0 in (m['box_tag'], m['line_tag']) else 'mesh with boxes' if boxes else 'mesh by its hulls'

    def near(self, start, end, extent):
        lo, hi = np.minimum(start, end) - extent - 2, np.maximum(start, end) + extent + 2
        return [self.ids[k] for k in np.flatnonzero(((self.lows <= hi) & (self.highs >= lo)).all(1))]


def unit(v):
    n = math.sqrt(float(np.dot(v, v)))
    return v / n if n > 1e-12 else v


def one(scene, ids, r, mode, near):
    """One row: a box near a point of a face, most often about to touch it."""
    n = r.choice(ids)
    faces = scene.faces[n]
    t = faces[r.randrange(len(faces))]
    if near:  # of forty faces the one that is closest to the place
        t = min((faces[r.randrange(len(faces))] for _ in range(40)), key=lambda f: float(np.abs(f.mean(0) - near[:3]).max()))
    normal = unit(np.cross(t[2] - t[0], t[1] - t[0]).astype(float))
    if scene.rows[n].get('mesh') is not None and r.random() < .3:
        normal = -normal
    a, b = r.random(), r.random()
    if a + b > 1:
        a, b = 1 - a, 1 - b
    spot = (t[0] + a * (t[1] - t[0]) + b * (t[2] - t[0])).astype(float)
    if near:
        spot = near[:3] + np.array([r.uniform(-near[3], near[3]) for _ in range(3)])
    extent = np.zeros(3) if mode in ('ray', 'surface') else np.array(r.choice(BOXES), float)
    reach = float(np.abs(normal) @ extent)
    k = r.random()
    gap = r.uniform(-.05, .15) if k < .45 else r.choice((0., .01, -.01, .0625, .1, .1, 1.)) if k < .6 else r.uniform(-3, 3) if k < .7 else -r.uniform(0, 40) if k < .8 else r.uniform(0, 60)
    side = unit(np.cross(normal, [r.uniform(-1, 1) for _ in range(3)])) * r.choice((22., 3., .3, 200., r.uniform(0, 30)))
    if r.random() < .15:
        side = side * 0
    k = r.random()
    towards = 0. if k < .15 else r.uniform(-.012, .012) if k < .3 else -r.uniform(0, 40) if k < .85 else r.uniform(0, 30)
    start = (spot if near else spot + normal * (reach + gap)) .astype('<f4')
    if near:
        start = near[:3].astype('<f4') + np.array([r.uniform(-near[3], near[3]) for _ in range(3)], '<f4')
    move = side + normal * towards
    k = r.random()
    if k < .1:
        move = np.array([0, 0, r.choice((-1, 1)) * r.uniform(.5, 60)])
    elif k < .3:
        move = np.array([move[0], move[1], 0])
    if not move.any():
        move = np.array([0, 0, -1.])
    return n, start, (start + move.astype('<f4')).astype('<f4'), extent.astype('<f4')


def compare(pc, ours, length):
    """'same', 'near', or what is different."""
    if not ours['hit'] and pc is None:
        return 'same'
    if pc is None:
        return 'ours alone hits'
    if not ours['hit']:
        return 'PC alone hits' + (', starts inside' if pc.inside else ', starts close' if pc.close else '')
    if bits(pc.time) == int(ours['time'].view('<u4')) and f32(*pc.location) == ours['location'].tobytes() and f32(*pc.normal) == ours['normal'].tobytes():
        return 'same'
    if abs(pc.time - float(ours['time'])) * length < .001:
        return 'near' if np.abs(np.array(pc.normal) - ours['normal']).max() < .001 else 'another normal'
    return 'later' if float(ours['time']) > pc.time else 'sooner'


def wears(pc, ours):
    """What the hit says of the material: the element of the mesh, the body, or the reference of a surface of the BSP."""
    if pc.material == ours['material'] and pc.physical == ours['physical']:
        return 'nothing named' if not (pc.material or pc.physical) else 'same body' if pc.physical else 'same element' if pc.material >> 24 == 0x50 else 'same surface'
    return 'PC alone names it' if not (ours['material'] or ours['physical']) else 'ours alone names it' if not (pc.material or pc.physical) else 'ANOTHER material'


def compare_place(pc, ours):
    if not ours['hit'] and pc is None:
        return 'same'
    if pc is None or not ours['hit']:
        return 'ours alone hits' if pc is None else 'PC alone hits'
    if f32(*pc.location) == ours['location'].tobytes() and f32(*pc.normal) == ours['normal'].tobytes():
        return 'same'
    return 'near' if max(np.abs(np.array(pc.normal) - ours['normal']).max(), np.abs(np.array(pc.location) - ours['location']).max()) < .002 else 'another way out'


def thing(scene, n):
    return f"{scene.rows[n]['level']}.{scene.rows[n]['name']}" if n >= 0 else 'BSP'


def told(scene, want, got):
    print('     PC  ', want and (want.time, want.location, want.normal, thing(scene, want.component), 'inside' * want.inside, 'close' * want.close))
    print('     ours', bool(got['hit']) and (float(got['time']), got['location'].tolist(), got['normal'].tolist(), thing(scene, got['component'])))


def places(a):
    red, worlds = 0, {}
    for name, (level, mode, start, move, extent) in PLACES.items():
        if level not in worlds:
            host = Host(a.host, a.packages, pathlib.Path(a.work), [level])
            worlds[level] = host, Scene(Pc(host.scene))
        host, scene = worlds[level]
        start, move, extent = (np.array(v, '<f4') for v in (start, move, extent))
        end = start + move
        want, _ = scene.pc.world(start.tobytes(), end.tobytes(), extent.tobytes(), MODES[mode][1])
        got = host.ask(np.array([(-1, MODES[mode][0], start, end, extent)], ROW))[0]
        say = compare(want, got, float(np.linalg.norm(move)))
        red += say != 'same'
        print(f'{name}: {say}')
        told(scene, want, got)
    for host, _ in worlds.values():
        host.child.stdin.close()
    print(f'{red} of {len(PLACES)} places are red')
    return red


def rounds(host, pc, count, show, seed):
    """An upright cylinder (a policeman, a trigger) against a box or a line that comes near it."""
    r, rows = random.Random(seed), np.zeros(count, ROUND)
    for k in range(count):
        row = rows[k]
        row['center'] = [r.uniform(-20000, 20000) for _ in range(3)]
        row['radius'], row['half'] = r.choice(((30, 90), (40, 80), (22, 44), (45, 88), (r.uniform(5, 300), r.uniform(5, 300))))
        row['point'] = r.random() < .3
        row['extent'] = r.choice(BOXES) if r.random() < .8 else (0, 0, 0)
        wide, high = float(row['radius'] + row['extent'][0]), float(row['half'] + row['extent'][2])
        turn, beside = r.uniform(0, 2 * math.pi), r.choice((wide, wide + r.uniform(-.02, .02), wide * r.uniform(0, 1.5)))
        up = r.choice((high, -high, r.uniform(-high, high), r.uniform(-high, high), high * r.uniform(-1.4, 1.4)))
        row['start'] = row['center'] + np.array([math.cos(turn) * beside, math.sin(turn) * beside, up], '<f4')
        inward = row['center'] - row['start']
        move = inward * r.uniform(-.5, 2) if r.random() < .6 else np.array([r.uniform(-60, 60) for _ in range(3)])
        move[2] = r.choice((0, move[2], r.uniform(-200, 200)))
        if r.random() < .15:
            move[:2] = 0
        row['end'] = row['start'] + move.astype('<f4')
    got = host.ask(rows, 'cylinder', CONTACT)
    red = 0
    for point, name in ((0, 'a sweep against a cylinder'), (1, 'a point in a cylinder')):
        bad, wrong, hits, mine = 0, 0, 0, np.flatnonzero(rows['point'] == point)
        for k in mine:
            row = rows[k]
            want = pc.cylinder(row['center'].tobytes(), row['radius'].tobytes(), row['half'].tobytes(), row['start'].tobytes(), row['end'].tobytes(), row['extent'].tobytes(), point)
            hits += want is not None
            wrong += (want is not None) != bool(got[k]['hit'])
            one = bool(got[k]['hit']), got[k]['location'].tobytes(), got[k]['normal'].tobytes(), b'' if point else got[k]['time'].tobytes()
            if (want is not None) != one[0] or want and one[1:] != (f32(*want.location), f32(*want.normal), b'' if point else f32(want.time)):
                bad += 1
                if bad <= show:
                    print('  ', row, '\n     PC  ', want and (want.time, want.location, want.normal), '\n     ours', got[k])
        red += bad
        print(f'{name}: {len(mine)} rows, the PC hits {hits}; DIFFERENT bits {bad}, {wrong} of them hit or miss')
    return red


def places_checked(host, pc, scene, ids, a, near):
    """Does a box that stands still touch anything: one component, the BSP, and the check of the world."""
    r, rows, wants = random.Random(a.seed), [], []
    for _ in range(a.rows):
        n, place, _, extent = one(scene, ids, r, 'move', near)
        flags = POINT | (0x20000 if a.complex else 0)
        box = place.tobytes(), extent.tobytes()
        rows += [(k, flags, place, place, extent) for k in (n, -2, -1)]
        wants += [pc.point(n, *box, flags), pc.solid_point(*box), pc.world_point(*box, flags & ~0x200)]  # with 0x200 it stops at the first; here all that it touches
    kinds = ['BSP alone' if row[0] == -2 else 'the world' if row[0] == -1 else 'one ' + scene.kind(row[0]) for row in rows]
    rows = np.array(rows, ROW)
    got, red = host.ask(rows, 'point'), 0
    for name in sorted(set(kinds)):
        count, shown, hits, mine = collections.Counter(), collections.Counter(), 0, [k for k, v in enumerate(kinds) if v == name]
        for k in mine:
            want = wants[k]
            if name == 'the world':  # nobody reads more than yes or no; ours must name one of the PC's things
                want, all_of = want
                ours = int(got[k]['component'])
                say = compare_place(want, got[k]) if want is None or not got[k]['hit'] else 'same' if ours in [h.component for h in all_of] else 'a thing the PC does not touch'
            else:
                say = compare_place(want, got[k])
            hits += want is not None
            count[say] += 1
            if say not in ('same', 'near') and shown[say] < a.show:
                shown[say] += 1
                print(f"  {say}: row {k} {thing(scene, rows[k]['component']) if rows[k]['component'] >= 0 else ''} place {rows[k]['start'].tolist()} box {rows[k]['extent'].tolist()}")
                told(scene, want, got[k])
        differ = sum(count.values()) - count['same'] - count['near']
        red += differ
        print(f'point, {name}: {len(mine)} rows, the PC hits {hits}; same bits {count["same"]}, near {count["near"]}, DIFFERENT {differ}: ' +
              ', '.join(f'{v} {k}' for k, v in count.most_common() if k not in ('same', 'near')))
    return red


def spots(host, pc, scene, ids, a, near):
    """UWorld::FindSpot: a free place near one that is taken, as at a checkpoint or a jump of a script."""
    r, rows, wants = random.Random(a.seed), [], []
    for _ in range(a.rows):
        n, place, _, extent = one(scene, ids, r, 'move', near)
        rows.append((n, 0x20000 if a.complex else 0, place, place, extent))
        wants.append(pc.spot(place.tobytes(), extent.tobytes(), int(a.complex)))
    rows, count, shown = np.array(rows, ROW), collections.Counter(), collections.Counter()
    got = host.ask(rows, 'spot')
    for k, (found, at) in enumerate(wants):
        apart = float(np.abs(np.frombuffer(at, '<f4') - got[k]['location']).max())
        say = ('PC' if found else 'ours') + ' alone finds one' if found != bool(got[k]['hit']) else 'same' if at == got[k]['location'].tobytes() or not found else 'near' if apart < .001 else 'another place'
        count[say] += 1
        if say not in ('same', 'near') and shown[say] < a.show:
            shown[say] += 1
            print(f"  {say}: row {k} place {rows[k]['start'].tolist()} box {rows[k]['extent'].tolist()} PC {found} {np.frombuffer(at, '<f4').tolist()} ours {got[k]['hit']} {got[k]['location'].tolist()}")
    moved = sum(1 for k, (found, at) in enumerate(wants) if found and at != rows[k]['start'].tobytes())
    print(f'spot: {len(rows)} rows, the PC finds {sum(f for f, _ in wants)}, {moved} of them elsewhere; same bits {count["same"]}, near {count["near"]}, DIFFERENT {len(rows) - count["same"] - count["near"]}: ' +
          ', '.join(f'{v} {k}' for k, v in count.most_common() if k not in ('same', 'near')))
    return len(rows) - count['same'] - count['near']


PURPOSES = ('sight', 'visibility', 'obstruction', 'line of sight', 'ground', 'reach', 'route')


def rays(host, pc, scene, a):
    """The lines of a run: a recording of our game, asked again of both. 'blocked' lines want yes or no, the others the contact."""
    all_of = np.unique(np.fromfile(a.rays, RAY))
    order = np.random.default_rng(a.seed).permutation(len(all_of))
    names = np.array([PURPOSES[q['purpose']] if q['kind'] == 9 else 'a shot (triangles)' if q['complex'] else 'the simple shape' if q['simple'] else 'neither asked' for q in all_of])
    red = 0
    for name in sorted(set(names)):
        mine = [k for k in order if names[k] == name][:a.rows]
        yes = all_of[mine[0]]['kind'] == 9
        flags = [(ANY if yes else TRACE) | (0x20000 if q['complex'] else 0) for q in all_of[mine]]
        rows = np.array([(-1, f | (1 << 30 if yes else 0) | (0 if q['simple'] or q['complex'] else 1 << 31), q['start'], q['end'], (0, 0, 0)) for f, q in zip(flags, all_of[mine])], ROW)
        got, count, hits, shown = host.ask(rows), collections.Counter(), 0, collections.Counter()
        for row, f, ours in zip(rows, flags, got):
            want, equal = pc.world(row['start'].tobytes(), row['end'].tobytes(), row['extent'].tobytes(), f)
            hits += want is not None
            if yes:
                say = 'same' if (want is not None) == bool(ours['hit']) else 'ours alone hits' if want is None else 'PC alone hits'
            else:
                say = compare(want, ours, float(np.linalg.norm(row['end'].astype(float) - row['start'])))
                if len(equal) > 1 and say == 'another normal':
                    say = 'another of equal times'
            count[say] += 1
            if say not in ('same', 'near') and shown[say] < a.show:
                shown[say] += 1
                print(f"  {say}: {name} start {row['start'].tolist()} end {row['end'].tolist()}")
                told(scene, want, ours)
        differ = sum(count.values()) - count['same'] - count['near']
        red += differ
        print(f'{name}: {len(mine)} of {int((names == name).sum())} rays, the PC hits {hits}; same bits {count["same"]}, near {count["near"]}, DIFFERENT {differ}: ' +
              ', '.join(f'{v} {k}' for k, v in count.most_common() if k not in ('same', 'near')), flush=True)
    return red


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--host', required=True), p.add_argument('--packages', required=True), p.add_argument('--work', required=True), p.add_argument('--levels'), p.add_argument('--places', action='store_true'), p.add_argument('--complex', action='store_true')
    p.add_argument('--rows', type=int, default=2000), p.add_argument('--mode', choices=MODES, default='move'), p.add_argument('--near'), p.add_argument('--only')
    p.add_argument('--rounds', type=int, default=0), p.add_argument('--rays')
    p.add_argument('--show', type=int, default=0), p.add_argument('--seed', type=int, default=1), p.add_argument('--expect', choices=('red', 'green'))
    a = p.parse_args()
    if a.places:
        red = places(a)
        sys.exit(0 if not a.expect or (red > 0) == (a.expect == 'red') else 1)
    host = Host(a.host, a.packages, pathlib.Path(a.work), a.levels.split(','))
    pc = Pc(host.scene)
    if a.rounds:
        red = rounds(host, pc, a.rounds, a.show, a.seed)
        sys.exit(0 if not a.expect or (red > 0) == (a.expect == 'red') else 1)
    scene, r = Scene(pc), random.Random(a.seed)
    if a.rays:
        red = rays(host, pc, scene, a)
        sys.exit(0 if not a.expect or (red > 0) == (a.expect == 'red') else 1)
    near = np.array([float(x) for x in a.near.split(',')]) if a.near else None
    ids = scene.ids
    if a.only:
        ids = [n for n in ids if a.only in (scene.rows[n]['name'], scene.kind(n))]
    if near is not None:
        ids = [n for n in ids if n in scene.near(near[:3], near[:3], near[3] + 100)]
    print(f'{len(scene.ids)} things block a box, {len(ids)} chosen')
    if a.mode in ('point', 'spot'):
        red = (places_checked if a.mode == 'point' else spots)(host, pc, scene, ids, a, near)
        sys.exit(0 if not a.expect or (red > 0) == (a.expect == 'red') else 1)
    ours_mode, flags = (f | (0x20000 if a.complex else 0) for f in MODES[a.mode])
    rows, wants = [], []
    for _ in range(a.rows):
        n, start, end, extent = one(scene, ids, r, a.mode, near)
        rows += [(n, ours_mode, start, end, extent), (-1, ours_mode, start, end, extent)]
        box = start.tobytes(), end.tobytes(), extent.tobytes(), flags
        wants += [(pc.check(n, *box), []), pc.world(*box)]
        if pc.scene['bsp']:
            rows.append((-2, ours_mode, start, end, extent))
            wants.append((pc.solid(*box), []))
    kinds = np.array(['BSP alone' if row[0] == -2 else 'the first contact' if row[0] == -1 else 'one ' + scene.kind(row[0]) for row in rows])
    rows = np.array(rows, ROW)
    got = host.ask(rows)
    red = 0
    for name in sorted(set(kinds)):
        count, shown, ties, worn = collections.Counter(), collections.Counter(), 0, collections.Counter()
        mine = np.flatnonzero(kinds == name)
        for k in mine:
            want, equal = wants[k]
            length = float(np.linalg.norm(rows[k]['end'].astype(float) - rows[k]['start']))
            say = compare(want, got[k], length)
            if len(equal) > 1:
                ties += 1
                if say == 'another normal':
                    say = 'another of equal times'  # the PC has several at the same time
            count[say] += 1
            if a.mode != 'move' and want and say in ('same', 'near') and want.component == got[k]['component']:
                dress = wears(want, got[k])
                worn[dress] += 1
                if (dress.startswith('ANOTHER') or 'alone' in dress) and shown[dress] < a.show:
                    shown[dress] += 1
                    print(f"  {dress}: row {k} {thing(scene, want.component)} start {rows[k]['start'].tolist()} move {(rows[k]['end'] - rows[k]['start']).tolist()} PC {want.material:x} {want.physical:x} ours {got[k]['material']:x} {got[k]['physical']:x}")
            if say not in ('same', 'near') and shown[say] < a.show:
                shown[say] += 1
                print(f"  {say}: row {k} {thing(scene, rows[k]['component']) if rows[k]['component'] >= 0 else ''} start {rows[k]['start'].tolist()} move {(rows[k]['end'] - rows[k]['start']).tolist()} box {rows[k]['extent'].tolist()}")
                told(scene, want, got[k])
        total = sum(count.values())
        differ = total - count['same'] - count['near']
        astray = sum(v for k, v in worn.items() if 'alone' in k or k.startswith('ANOTHER'))
        red += differ + astray
        hits = sum(1 for k in mine if wants[k][0])
        if worn:
            print(f'{a.mode}, {name}: materials WRONG {astray}: ' + ', '.join(f'{v} {k}' for k, v in worn.most_common()))
        print(f'{a.mode}, {name}: {total} rows, the PC hits {hits}, {ties} ties; same bits {count["same"]}, near {count["near"]}, DIFFERENT {differ}: ' +
              ', '.join(f'{v} {k}' for k, v in count.most_common() if k not in ('same', 'near')))
    host.child.stdin.close()
    if a.expect:
        sys.exit(0 if (red > 0) == (a.expect == 'red') else 1)


if __name__ == '__main__':
    main()
