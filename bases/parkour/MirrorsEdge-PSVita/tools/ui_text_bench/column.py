"""Compares the columns behind the menus with the PC game: the compiled program of its shader cache, run here step by
step, and the graph of the material, worked out from its nodes. Random parameters, time and pixels.

    python column.py <RefShaderCache-PC-D3D-SM3.upk> <graph.json> [--rows N] [--seed S]

graph.json holds the nodes of M_MainMenuStick_01 by name, each with its class (`kind`) and its properties.
UI_IMAGE_HOST is the command of our side, ui_image_host. Needs Windows, for its own disassembler of shaders.
"""
import argparse, ctypes, json, os, random, re, struct, subprocess

f32 = lambda v: struct.unpack('<f', struct.pack('<f', v))[0]
clamp = lambda v: min(1.0, max(0.0, v))


def programs(path):
    """The texts of the compiled programs that hold the colour of the shadow and read four textures."""
    data, out, at = open(path, 'rb').read(), {}, -1
    key = struct.pack('<3f', -.1, -.2, -.4)
    lib = ctypes.WinDLL('d3dcompiler_47.dll')
    while (at := data.find(key, at + 1)) >= 0:
        code = data[data.rfind(b'CTAB', 0, at) - 8:at + 4000]  # the version, a comment, its table of names
        blob = ctypes.c_void_p()
        if code[:4] != b'\x00\x03\xff\xff' or lib.D3DDisassemble(code, ctypes.c_size_t(len(code)), 0, None, ctypes.byref(blob)):
            continue
        table = ctypes.cast(ctypes.cast(blob, ctypes.POINTER(ctypes.c_void_p))[0], ctypes.POINTER(ctypes.c_void_p))
        text = ctypes.string_at(ctypes.WINFUNCTYPE(ctypes.c_void_p, ctypes.c_void_p)(table[3])(blob)).decode('latin1')
        out.setdefault(text, at)
    return list(out)


class Program:
    def __init__(self, text):
        self.names = {m[1]: m[2] for m in re.finditer(r'^//\s+(Uniform\w+)\s+(c\d+)', text, re.M)}
        self.fixed, self.code = {}, []
        self.fog = re.findall(r'dcl_texcoord\d_pp (v\d)', text)  # no fog: what is added is 0, the last one's w is 1
        for line in re.findall(r'^    (\w.*)$', text, re.M):
            op, _, rest = line.partition(' ')
            args = [a.strip() for a in rest.split(',')]
            if op == 'def':
                self.fixed[args[0]] = [float(v) for v in args[1:]]
            elif not op.startswith(('ps_', 'dcl')):
                self.code.append((op, args))

    def run(self, constants, uv, sample):
        """`sample` gives the four channels of a texture at a place, by the number of the sampler."""
        reg = dict(self.fixed, v0=[*uv, 0, 0], **constants)
        reg.update({v: [0, 0, 0, float(v == self.fog[-1])] for v in self.fog})

        def read(a):
            sign = -1 if a[0] == '-' else 1
            name, _, order = a.lstrip('-').partition('.')
            order = (order or 'xyzw').ljust(4, order[-1:] or 'w')
            return [sign * reg[name]['xyzw'.index(c)] for c in order]
        for op, args in self.code:
            base = op.split('_')[0]
            if base == 'texld':
                got = sample(int(args[2][1:]), read(args[1])[:2])
            else:
                v = [read(a) for a in args[1:]]
                got = {'mov': lambda a: a, 'add': lambda a, b: a + b, 'mul': lambda a, b: a * b,
                       'mad': lambda a, b, c: a * b + c}[base]
                got = [got(*p) for p in zip(*v)]
            if '_sat' in op:
                got = [clamp(x) for x in got]
            name, _, mask = args[0].partition('.')
            to = reg.setdefault(name, [0.0] * 4)
            reg[name] = [f32(got[i]) if c in (mask or 'xyzw') else to[i] for i, c in enumerate('xyzw')]
        return reg['oC0']


class Graph:
    def __init__(self, nodes, parameters, seconds, uv, sample):
        self.n, self.p, self.time, self.uv, self.sample, self.done = nodes, parameters, seconds, uv, sample, {}

    def input(self, node, key):
        link = self.n[node].get(key) or {}
        if not link.get('Expression'):
            return None
        v = self.value(link['Expression'])
        channels = [v[i] for i, c in enumerate('RGBA') if link.get('Mask' + c) and i < len(v)]
        return channels if link.get('Mask') and channels else v

    def value(self, name):
        if name not in self.done:
            self.done[name] = self.work(name)
        return self.done[name]

    def work(self, name):
        d = self.n[name]
        kind = d['kind'].replace('MaterialExpression', '')
        get = lambda k: self.input(name, k)

        def each(f, *v):
            n = max(map(len, v))
            return [f(*(x[i] if len(x) > 1 else x[0] for x in v)) for i in range(n)]
        if kind == 'ScalarParameter' or kind == 'VectorParameter':
            return self.p[d['ParameterName']]
        if kind.startswith('Constant') and kind != 'ConstantClamp':
            return [d.get(c, 0.0) for c in 'RGBA'[:{'Constant': 1, 'Constant2Vector': 2, 'Constant3Vector': 3}[kind]]]
        if kind == 'Time':
            return [self.time]
        if kind == 'TextureCoordinate':
            return list(self.uv)
        if kind == 'Panner':
            return [a + get('Time')[0] * d.get(k, 0.0) for a, k in zip(get('Coordinate'), ('SpeedX', 'SpeedY'))]
        if kind == 'TextureSample':
            at = get('Coordinates')
            return self.sample(d['Texture'].split('.')[-1], at if len(at) > 1 else at * 2)
        if kind == 'ComponentMask':
            return [v for v, c in zip(get('Input'), 'RGBA') if d.get(c)]
        if kind == 'AppendVector':
            return get('A') + get('B')
        if kind == 'OneMinus':
            return [1 - v for v in get('Input')]
        if kind == 'ConstantClamp':
            return [clamp(v) for v in get('Input')]
        if kind == 'LinearInterpolate':
            return each(lambda a, b, t: a + t * (b - a), get('A'), get('B'), get('Alpha'))
        return each({'Add': lambda a, b: a + b, 'Subtract': lambda a, b: a - b, 'Multiply': lambda a, b: a * b}[kind],
                    get('A'), get('B'))


SCALARS = ('StickWidth', 'MovementOffset', 'MovementAmount', 'LeftSideOffset', 'RightSideOffset', 'SelectTop',
           'SelectBottom', 'SelectOpacity')
MASKS = {'T_StickMovementTimeline_01': 0, 'T_StickMaskRight_01': 1, 'T_StickMaskRightShadow_01': 2, 'T_StickMaskLeft_01': 3}


def main():
    a = argparse.ArgumentParser()
    a.add_argument('cache'), a.add_argument('graph')
    a.add_argument('--rows', type=int, default=500), a.add_argument('--seed', type=int, default=1)
    a = a.parse_args()
    nodes, rnd = json.load(open(a.graph, encoding='utf-8')), random.Random(a.seed)
    top = next(n for n, d in nodes.items() if d['kind'] == 'Material')
    texts = programs(a.cache)
    pc = [Program(t) for t in texts]
    print(f'{len(pc)} compiled programs of the material, {len({tuple(map(str, p.code)) for p in pc})} different')
    rows = []
    for _ in range(a.rows):
        p = {n: [f32(rnd.random())] for n in SCALARS}
        p['SelectColor'], p['StickColor'] = ([f32(rnd.random()) for _ in range(3)] for _ in range(2))
        rows.append((p, f32(rnd.uniform(0, 900)), [f32(rnd.random()) for _ in range(2)], [f32(rnd.random()) for _ in range(4)]))
    bits = lambda v: '%08x' % struct.unpack('<I', struct.pack('<f', v))[0]
    lines = ['C ' + ' '.join(map(bits, [p[n][0] for n in SCALARS] + p['SelectColor'] + p['StickColor'] + [t] + uv + m))
             for p, t, uv, m in rows]
    ours = subprocess.run(os.environ['UI_IMAGE_HOST'].split(), input='\n'.join(lines) + '\n', capture_output=True, text=True,
                          check=True).stdout.splitlines()
    worst = {'graph': [0.0] * 4, 'program': [0.0] * 4}  # place of the masks, place of the timeline, colour, alpha
    for (p, t, uv, m), line in zip(rows, ours):
        o = [struct.unpack('<f', struct.pack('<I', int(w, 16)))[0] for w in line.split()]
        want = {0: [o[0], o[0]], 3: o[1:3], 1: o[3:5], 2: [o[3] - .5, o[4]]}

        def see(kind, sampler, at):
            i = 1 if sampler == 0 else 0
            worst[kind][i] = max(worst[kind][i], *(abs(x - y) for x, y in zip(at, want[sampler])))
            return [m[sampler]] * 4

        def colour(kind, c, alpha):
            worst[kind][2] = max(worst[kind][2], *(abs(x - y) for x, y in zip(c, o[5:8])))
            worst[kind][3] = max(worst[kind][3], abs(alpha - o[8]))
        g = Graph(nodes, p, t, uv, lambda name, at: see('graph', MASKS[name], at))
        colour('graph', g.input(top, 'EmissiveColor')[:3], g.input(top, 'Opacity')[0])
        # The numbers that the PC works out once a draw: the parts of the graph without a pixel in them.
        v = lambda name: g.value('MaterialExpression' + name)[0]
        down = lambda name: [0.0, g.input('MaterialExpression' + name, 'Time')[0] * nodes['MaterialExpression' + name]['SpeedY'], 0, 0]
        numbers = {'UniformVector_0': [0.0] * 4, 'UniformVector_1': p['SelectColor'] + [1], 'UniformVector_2': p['StickColor'] + [1],
                   'UniformVector_3': down('Panner_2'), 'UniformVector_4': down('Panner_3'),
                   'UniformScalar_1': [v('Multiply_9')], 'UniformScalar_3': [v('Multiply_13')], 'UniformScalar_5': [v('OneMinus_15')],
                   'UniformScalar_13': [v('Multiply_8')], 'UniformScalar_17': [v('Add_15')], 'UniformScalar_18': p['MovementAmount'],
                   'UniformScalar_26': [v('OneMinus_3')]}
        for one in pc:
            got = one.run({one.names[k]: (x * 4 if len(x) == 1 else x) for k, x in numbers.items() if k in one.names}, uv,
                          lambda s, at: see('program', s, at))
            colour('program', got[:3], got[3])
    for kind, w in worst.items():
        print(f'{kind}: {len(rows)} pixels, worst difference: masks {w[0]:.2g}, timeline {w[1]:.2g}, colour {w[2]:.2g}, alpha {w[3]:.2g}')


if __name__ == '__main__':
    main()
