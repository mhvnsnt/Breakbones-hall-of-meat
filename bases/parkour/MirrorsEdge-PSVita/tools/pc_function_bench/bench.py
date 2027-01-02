"""Compare one of our functions with the same function of the PC game, on chosen inputs.

    python bench.py [case ...] [--rows N] [--tsv FILE] [--expect red|green]

A case (cases.py) names the inputs, the outputs and the calls that are answered. The PC function runs in pcfn.Machine,
ours in host.cpp. Both sides get the same bits by the same field names. The comparison is of bits first; the size of a
difference is in units in the last place (ulp).
"""
import argparse, ctypes, functools, itertools, os, pathlib, random, re, struct, subprocess, sys, time
import numpy as np
import pcfn
from pcfn import BenchFailure, Machine, Image, Layout

HERE = pathlib.Path(__file__).resolve().parent
WORK = pathlib.Path(os.environ.get('PC_BENCH_WORK', HERE.parents[2] / 'pc-function-bench-work'))
if (WORK / 'estimate.dll').exists():
    pcfn.reference_estimate = ctypes.CDLL(str(WORK / 'estimate.dll')).estimate
    pcfn.reference_estimate.restype = ctypes.c_uint
HOST = os.environ.get('PC_BENCH_HOST', 'wsl -d alice-gates -- /home/gates/pc-function-bench/build/pc_function_host')
SEED = 20261224
PRESET = {'f': 0x42F68000, 'i': 0x5A5A5A5A, 'y': 0x5A, 'b': 0, 'r': 0}  # what an output holds before the call


def preset(key, kind):
    return 0 if key.startswith('event.') or key in ('traces', 'sweeps') else PRESET[kind[0]]


def bits(x):
    return struct.unpack('<I', struct.pack('<f', x))[0]


def real(b):
    return struct.unpack('<f', struct.pack('<I', b))[0]


def around(x):
    """The float of x and its two neighbours."""
    f = np.float32(x)
    return [float(np.nextafter(f, np.float32(-np.inf))), float(f), float(np.nextafter(f, np.float32(np.inf)))]


class F:
    """One input. `lo`..`hi` is what the game can give; the edges go outside it on purpose."""
    def __init__(self, key, kind='f', lo=0., hi=1., edges=(), choices=None, far=True, fixed=None):
        self.key, self.kind, self.lo, self.hi, self.choices = key, kind, lo, hi, choices
        self.given, self.far, self.edges = list(edges), far, []
        self.fixed = fixed is not None  # the same bits in every row: the data of a level
        if self.fixed:
            self.choices = [fixed]

    def prepare(self, constants):
        if self.choices is not None:
            self.edges = list(self.choices)
        elif self.kind == 'f':
            out = [0., -0., self.lo, self.hi, *around(self.lo), *around(self.hi)]
            for c in self.given:
                out += around(c)
            for c in constants:
                if np.isfinite(c) and abs(c) < 1e30:
                    out += around(c) + around(-c)
            if self.far:
                out += [1e-8, -1e-8, 1e6, -1e6, -self.hi, 2 * self.hi]
            else:
                out = [x for x in out if self.lo <= x <= self.hi]
            self.edges = [bits(x) for x in dict.fromkeys(out)]
        elif self.kind == 'i':
            out = [int(self.lo), int(self.hi)] + [int(c) + d for c in self.given for d in (-1, 0, 1)]
            if self.far:
                out += [0, 1, -1, 0x7FFF, 0x8000, 0xFFFF, 0x10000, -0x8000]
            self.edges = [x & 0xFFFFFFFF for x in dict.fromkeys(out)]
        elif self.kind == 'y':
            self.edges = list(range(int(self.lo), int(self.hi) + 1))
        else:
            self.edges = [0, 1]

    def draw(self, r):
        if self.choices is not None or self.kind in 'yb' or self.kind[0] == 'r':
            return r.choice(self.edges)
        if self.kind == 'i':
            return r.randint(int(self.lo), int(self.hi)) & 0xFFFFFFFF
        return bits(r.uniform(self.lo, self.hi))

    def natural(self, v):
        if self.kind == 'f' and self.choices is None:
            return self.lo <= real(v) <= self.hi
        if self.kind == 'i' and self.choices is None:
            return self.lo <= (v ^ 0x80000000) - 0x80000000 <= self.hi
        return True


def reasons(ignored):
    """Each reason once: the first field that has it, and how many have it."""
    words = list(ignored.values())
    return [(v, next(k for k in ignored if ignored[k] == v), words.count(v)) for v in dict.fromkeys(words)]


class Case:
    def __init__(self, name, pc, end, ours, objects, inputs, outputs, host=None, args=(), ret=None, refs=None, arrays=None,
                 blocks=None, readable=(), code=(), stubs=None, globals=None, scratch=None, title='', this='self', host_args=None, thresholds=(), shape=None,
                 note='', outer=None, ignored=None, tables=None, rows=None, elements=None, near=None, lists=None, turns=(), classes=None, same_estimate=False,
                 setup=None, sample=0, finish=None, read_after=(), edges=True, words=None, pointers=None, then=(), after=None, empty=(), missing='', once=None, eax=None):
        self.eax = eax  # the block that a function takes in EAX
        self.missing = missing  # what the case needs and this machine does not have: it cannot run, and is red
        self.sample = sample  # a slow case: this many of its inputs, drawn at random
        self.setup = setup  # called before each run of the PC with the machine: writes what the inputs cannot say, an octree
        self.once = once  # called one time with the machine, when all the memory of the case is there
        self.after = after  # called after each run of the PC with the machine: turns what it left in memory into records
        self.finish = finish  # the same with this side of the bench, which knows the arrays
        self.__dict__.update({k: v for k, v in locals().items() if k != 'self'})
        self.host, self.refs, self.arrays = host or name, refs or {}, arrays or {}
        # 'A:B' is a class A of the executable, for a class B that only the scripts know.
        self.objects = {k: v.split(':')[0] for k, v in objects.items()}
        self.host_objects = {k: v.split(':')[-1] for k, v in objects.items()}
        self.blocks, self.stubs, self.globals = blocks or {}, stubs or {}, globals or {}
        self.scratch = scratch or {}  # global memory, or a block, that the function may write, not compared
        self.outer, self.tables = outer or {}, tables or {}  # who owns an object; bytes of a table that the game fills
        self.elements = elements or {}  # array of structures: the name of the structure
        self.ignored = ignored or {}  # field that the PC writes and ours leaves on purpose: the reason, shown in the table
        self.lists = lists or {}  # an array of the PC side alone: where it is, its block and its count
        self.classes = classes or {}  # object: the global of the PC that holds its class (0: a class nobody asks for)
        self.words = words or {}  # a number in the memory of the case, the same on every row
        self.pointers = pointers or {}  # global that holds the address of a block
        self.near = near or {}  # output: the largest difference that is accepted; it is always shown
        self.note = '. '.join([x for x in [note] if x] + [f'not compared: {k if n == 1 else f"{k} and {n - 1} more"} ({v})' for v, k, n in reasons(self.ignored)])


class PcSide:
    """Places the memory of a case and runs its rows."""
    def __init__(self, case, layout, image):
        self.case = case
        if case.missing:
            raise BenchFailure(case.missing)
        m = self.m = Machine(layout, image, WORK / 'estimate.dll')
        m.same_estimate, m.kinds = case.same_estimate, case.objects
        # 'Class+0x16c' is the virtual function at that place of the class.
        virtual = lambda c, at: struct.unpack('<I', image.read(layout.of(c)[0]['vtable'] + int(at, 16), 4))[0]
        m.load(case.pc, case.end, case.code, {virtual(*k.split('+')) if isinstance(k, str) else k: v for k, v in case.stubs.items()})
        self.memory, self.arrays, self.rows_of, self.placed = {}, {}, {}, False
        for label, cls in case.objects.items():
            m.object(label, cls)
        for label, size in case.blocks.items():
            at = self.memory[label] = m.spans_by_label[label] = m.block(size, label)
            if label in case.read_after:  # written by the function, read by `finish` only
                m.compare(at, size)
            if label in case.readable:
                m.allow(at, size)
        for key, count in case.arrays.items():
            at, _, _ = self.address(key)
            stride = self.stride(key)
            if isinstance(count, tuple):  # an array of structures: (count, structure)
                count, self.rows_of[key] = count
                stride = layout.struct_fields(self.rows_of[key])[1]
            data = m.block(stride * count, key) if count else 0
            m.uc.mem_write(at, struct.pack('<Iii', data, count, count))
            m.allow(at, 12)
            self.arrays[key] = data
        for key, (label, count) in case.lists.items():
            at, _, _ = self.address(key)
            m.uc.mem_write(at, struct.pack('<Iii', self.memory[label], count, count))
            m.allow(at, 12)
        for key, label in case.refs.items():
            at, _, _ = self.address(key)
            m.uc.mem_write(at, struct.pack('<I', m.objects.get(label) or self.memory[label]))
            m.allow(at, 4)
        for key, value in case.words.items():
            at, _, _ = self.address(key)
            m.uc.mem_write(at, struct.pack('<I', value))
            m.allow(at, 4)
        for va, label in case.pointers.items():
            m.uc.mem_write(va, struct.pack('<I', self.memory[label]))
            m.allow(va, 4)
        for a, b in case.outer.items():
            at, _, _ = self.address(a + '.Outer')
            m.uc.mem_write(at, struct.pack('<I', m.objects[b]))
            m.allow(at, 4)
        if 0 in case.scratch:  # fs:[0], the list of handlers of a function that owns an array
            m.map_thread()
            m.allow(0, 4)
        same = {}
        for label, va in case.classes.items():
            at = same.setdefault(va or label, 0) or m.block(0x40, 'class of ' + label)
            same[va or label] = at
            m.uc.mem_write(m.objects[label] + 0x34, struct.pack('<I', at))
            m.allow(m.objects[label] + 0x34, 4)
            m.allow(at + 0x3C, 4)
            if va:
                m.uc.mem_write(va, struct.pack('<I', at))
                m.allow(va, 4)
        if case.once:
            case.once(m)
        for key in case.empty:  # 0, and only the PC has it
            m.allow(self.address(key)[0], 4)
        for key in case.ignored:
            at, size, _ = self.address(key)
            m.compare(at, size)
        for va, data in case.tables.items():
            data = data() if callable(data) else data
            m.uc.mem_write(va, data)
            m.allow(va, len(data))
        for va in case.globals:
            m.allow(va, 4)
        for va, size in case.scratch.items():
            m.compare(self.memory.get(va, va), size)
        self.noise = {}
        given = {f.key for f in case.inputs}
        self.columns = [(f.key, f.kind) for f in case.inputs] + [(k, t) for k, t in case.outputs if k not in given and self.stored(k)]
        self.inputs = len(case.inputs)
        self.where = {}
        for n, (key, kind) in enumerate(self.columns):
            if not self.stored(key):
                continue
            at, size, bit = self.where[key] = self.address(key)
            if kind == 'b':
                self.noise[at] = self.noise.get(at, 0) | 1 << bit
            if n < self.inputs:
                m.allow(at, size)
        for key, kind in case.outputs:
            if '=' in key and not key.startswith('ret=') or self.stored(key):
                at, size, _ = self.address(key.split('=')[0])
                m.compare(at, size)
        self.rng = random.Random(SEED + 1)
        self.log = {}
        self.numbers = {0: 0, **{m.objects[k]: n + 1 for n, k in enumerate(sorted(case.objects))}}

    def stride(self, key):
        return self.m.layout.structs[self.case.elements[key]]['size'] if key in self.case.elements else 4

    def stored(self, key):
        """In memory, and not an argument, the return or a record of a call."""
        return key[0] == '@' or '=' not in key and key.split('.')[0].split('[')[0].split('+')[0] in (*self.case.objects, *self.case.blocks)

    def address(self, key):
        if key[0] == '@':  # '@020563f4', a global variable of the PC; loose("@020563f4") for ours
            return int(key[1:], 16), 4, 0
        inner = re.match(r'(\w+\.\w+)(?:\[(\d+)\])?\.(\w+)(?:\+(\d+))?$', key)
        if inner and (inner[2] is None or inner[1] in self.rows_of):  # a field inside a structure: LABEL.Struct.Field or LABEL.Array[n].Field
            path, index, field, plus = inner.groups()
            if index is None:
                label, _, name = path.partition('.')
                off, _, kind, _ = self.m.layout.fields(self.case.objects[label])[name]
                at = self.m.objects[label] + off
            else:
                kind = self.rows_of[path]
                at = self.arrays[path] + int(index) * self.m.layout.struct_fields(kind)[1]
            fields = self.m.layout.struct_fields(kind)[0]
            if field not in fields:
                raise BenchFailure(f'{kind} has no field {field}')
            off, size, _, bit = fields[field]
            return at + off + int(plus or 0), 4 if size > 4 else size, bit
        path, _, plus = key.partition('+')
        path, _, index = path.partition('[')
        index, _, member = index.partition('].')
        if path in self.memory:
            return self.memory[path] + int(plus or 0), 4, 0
        label, _, field = path.partition('.')
        cls = self.case.objects[label]
        fields = self.m.layout.fields(cls)
        if field not in fields:
            raise BenchFailure(f'{cls} has no field {field}')
        off, size, kind, bit = fields[field]
        if index:
            n = int(index.rstrip(']'))
            if member:
                for off, size, _, _, name in self.m.layout.structs[self.case.elements[path]]['fields']:
                    bit = dict(re.findall(r'(\w+):(\d+)', name)).get(member)
                    if name == member or bit:
                        return self.arrays[path] + self.stride(path) * n + off + int(plus or 0), 4 if size > 4 else size, int(bit or 0)
                raise BenchFailure(f'{self.case.elements[path]} has no field {member}')
            if kind == 'FScriptArray':
                return self.arrays[path] + self.stride(path) * n + int(plus or 0), 4, 0
            return self.m.objects[label] + off + n, 1, 0
        return self.m.objects[label] + off + int(plus or 0), 4 if size > 4 else size, bit

    def run(self, row):
        m, case, uc = self.m, self.case, self.m.uc
        m.restore()
        for va, value in case.globals.items():
            if callable(value):
                continue
            # A text is the label of a block or of an object: the global points to it.
            value = (self.memory.get(value) or m.objects[value]) if isinstance(value, str) else value
            uc.mem_write(va, struct.pack('<I', value & 0xFFFFFFFF))
        for at, mask in self.noise.items():
            word = self.rng.getrandbits(32) & ~mask
            uc.mem_write(at, struct.pack('<I', word))
        values = {}
        for n, ((key, kind), v) in enumerate(zip(self.columns, row)):
            values[key] = v
            if key not in self.where or self.placed and n < self.inputs and kind != 'b' and case.inputs[n].fixed:
                continue
            at, size, bit = self.where[key]
            if kind == 'b':
                word = struct.unpack('<I', uc.mem_read(at, 4))[0]
                uc.mem_write(at, struct.pack('<I', word & ~(1 << bit) | (v & 1) << bit))
            elif kind[0] == 'r':
                uc.mem_write(at, struct.pack('<I', m.objects[kind[2:].split(',')[v - 1]] if v else 0))  # 'r:a,b': 1 is a, 2 is b
            else:
                uc.mem_write(at, v.to_bytes(4, 'little')[:size])
        before = {at: struct.unpack('<I', uc.mem_read(at, 4))[0] for at in self.noise}
        self.placed = True
        self.log = {'values': values}
        m.log = self.log
        if case.setup:
            case.setup(m)
        for va, value in case.globals.items():
            if callable(value):
                uc.mem_write(va, struct.pack('<I', value(m) & 0xFFFFFFFF))
        # ('flag', 'label'): the object when the flag is set, else None.
        args = [a(m) if callable(a) else (m.objects[a[1]] if values[a[0]] else 0) if isinstance(a, tuple) else values[a] if a in values else m.objects.get(a[1:], self.memory.get(a[1:])) if isinstance(a, str) else a
                for a in case.args]
        ret = m.run(m.objects.get(case.this) or self.memory.get(case.this, 0), args, case.ret and (case.ret if case.ret in ('f', 'xmm0') else 'i'), eax=self.memory.get(case.eax, 0xDEAD0001))
        for at in case.then if ret or not case.ret else ():  # what the engine calls on the same object when the answer is yes
            at, given = at if isinstance(at, tuple) else (at, ())
            m.run(m.objects[case.this], [self.where[a[1:]][0] for a in given], None, at)
        if case.after:
            case.after(m)
        for at, mask in self.noise.items():
            now = struct.unpack('<I', uc.mem_read(at, 4))[0]
            if (now ^ before[at]) & ~mask:
                raise BenchFailure(f'changes a flag of {m.place(at)} that the case does not name: {(now ^ before[at]) & ~mask:08x}')
        if case.finish:
            case.finish(self)
        out = []
        for key, kind in case.outputs:
            if key == 'ret':
                v = int(ret != 0) if kind == 'b' else ret & 0xFF if kind == 'y' else self.numbers.get(ret, 0xFFFFFFFF) if kind == 'r' else ret
            elif key.startswith('ret='):  # which object it returns
                v = int(ret == m.objects[key[4:]])
            elif '=' in key:  # this field holds this object
                at, _, _ = self.address(key.split('=')[0])
                v = int(struct.unpack('<I', uc.mem_read(at, 4))[0] == m.objects[key.split('=')[1]])
            elif not self.stored(key):
                v = self.log.get(key, preset(key, kind))
            else:
                at, size, bit = self.address(key)
                v = int.from_bytes(uc.mem_read(at, size), 'little')
                if kind == 'b':
                    v = v >> bit & 1
                elif kind == 'y':
                    v &= 0xFF
                elif kind[0] == 'r':
                    v = self.numbers.get(v, 0xFFFFFFFF)  # which object of the case
            out.append(v & 0xFFFFFFFF)
        return out


def make_rows(case, pc, count, sample=0):
    r = random.Random(SEED)
    constants = set(case.thresholds)
    for c in pc.m.codes:
        constants |= c.constants
    for f in case.inputs:
        f.prepare(sorted(constants))
    floats = [n for n, f in enumerate(case.inputs) if f.kind == 'f' and f.choices is None]
    rows = []
    for n, f in enumerate(case.inputs):
        for e in f.edges if case.edges and not f.fixed else ():
            for _ in range(3):
                row = [g.draw(r) for g in case.inputs]
                row[n] = e
                rows.append(row)
    count = case.rows or count
    while len(rows) < count:
        share = .15 if len(rows) % 2 else 0.  # every other row stays inside the range of the game
        row = [r.choice(f.edges) if r.random() < share else f.draw(r) for f in case.inputs]
        if share and len(floats) > 1 and r.random() < .1:
            a, b = r.sample(floats, 2)  # two fields that hold the same number
            if case.inputs[a].far:
                row[a] = row[b]
        rows.append(row)
    tail = [PRESET[k[0]] for _, k in pc.columns[pc.inputs:]]
    names = [f.key for f in case.inputs]
    if case.shape:
        for x in rows:
            values = dict(zip(names, x))
            case.shape(values, r)
            x[:] = [values[k] for k in names]
    sample = sample or case.sample
    if sample and sample < len(rows):
        rows = r.sample(rows, sample)
    return [x + tail for x in rows]


def run_host(case, pc, rows):
    lines = [f'fn {case.host}']
    lines += [f'obj {a} {b}' for a, b in case.host_objects.items()]
    lines += [f'arr {a} {n[0]} watched' if isinstance(n, tuple) else f'arr {a} {n}' for a, n in case.arrays.items()]
    lines += [f'ref {a} {b}' for a, b in case.refs.items() if b not in case.blocks]  # a block belongs to the PC only
    lines += [f'outer {a} {b}' for a, b in case.outer.items()]
    for a in case.host_args if case.host_args is not None else [a for a in case.args if a != '&ret' and not isinstance(a, int) and not callable(a)]:
        lines.append(f'arg {a}')
    lines += [f'in {k} {t}' for k, t in pc.columns]
    lines += [f'out {k} {t}' for k, t in case.outputs]
    data = np.array(rows, dtype='<u4')
    head = '\n'.join(lines + [f'rows {len(rows)}', '']).encode()
    got = subprocess.run(HOST.split(), input=head + data.tobytes(), capture_output=True)
    if got.returncode:
        raise BenchFailure('host: ' + got.stderr.decode(errors='replace').strip()[-400:])
    notes = [x[5:].strip() for x in got.stderr.decode(errors='replace').splitlines() if x.startswith('note:')]
    return np.frombuffer(got.stdout, dtype='<u4').reshape(len(rows), len(case.outputs)), notes


@functools.cache
def our_sines():
    """The sine table of our program. The case sine_table compares it with the one of the PC: another case must not find the same difference again."""
    head = '\n'.join(['fn sine_table', *[f'out table+{4 * i} f' for i in range(16384)], 'rows 1', ''])
    got = subprocess.run(HOST.split(), input=head.encode(), capture_output=True)
    if got.returncode or len(got.stdout) != 65536:
        raise BenchFailure('host: no sine table')
    return got.stdout


def ulps(a, b):
    """Distance in the order of the floats. Two NaN are the same."""
    x, y = real(a), real(b)
    if x != x or y != y:
        return 0 if x != x and y != y else 1 << 32
    order = lambda v: v if v < 0x80000000 else 0x80000000 - v
    return abs(order(a) - order(b))


def show(kind, v):
    return f'{real(v):.9g}' if kind == 'f' else str((v ^ 0x80000000) - 0x80000000)


class Result:
    pass


def nearer_sign(case, p, o):
    """A quaternion and its opposite are one rotation. `turns` names the first number of each."""
    keys = [k for k, _ in case.outputs]
    for first in case.turns:
        n = keys.index(first)
        if sum(real(a) * real(b) for a, b in zip(p[n:n + 4], o[n:n + 4])) < 0:
            o[n:n + 4] = [v ^ 0x80000000 for v in o[n:n + 4]]


def run_case(case, layout, image, count, sample=0):
    out = Result()
    out.case, t0 = case, time.time()
    pc = PcSide(case, layout, image)
    out.library = sorted({n for c in pc.m.codes for _, n in c.library})
    rows = make_rows(case, pc, count, sample)
    pc_rows = [pc.run(x) for x in rows]
    out.pc_seconds = time.time() - t0
    out.edges, out.reached = pc.m.edges, pc.m.reached
    ours, out.notes = run_host(case, pc, rows)
    ours = ours.tolist()
    out.rows, out.worst, out.first, out.bad, out.natural_bad, out.natural = len(rows), {}, None, 0, 0, 0
    out.near = {}
    out.guessed = GUESSED if pc.m.guessed else ''
    if case.same_estimate and not pcfn.reference_estimate and pc.m.has_reciprocal():
        out.guessed = SAME_ESTIMATE
    for x, p, o in zip(rows, pc_rows, ours):
        nearer_sign(case, p, o)
        natural = all(f.natural(v) for f, v in zip(case.inputs, x))
        out.natural += natural
        differs = []
        for (key, kind), a, b in zip(case.outputs, p, o):
            if a == b or kind == 'f' and ulps(a, b) == 0 and real(a) != real(a):
                continue
            size = ulps(a, b) if kind == 'f' else 1 << 32
            gap = abs(real(a) - real(b)) if kind == 'f' else abs((int(a) - int(b) + (1 << 31)) % (1 << 32) - (1 << 31))
            if key in case.near and gap <= case.near[key]:
                n, most = out.near.get(key, (0, 0))
                out.near[key] = n + 1, max(most, gap)
                continue
            differs.append((key, kind, a, b))
            w = out.worst.setdefault(key, [0, 0, 0., 0])
            w[0] += 1
            w[1], w[2], w[3] = max(w[1], size), max(w[2], gap if gap == gap else float('inf')), w[3] + natural
        if differs:
            out.bad += 1
            out.natural_bad += natural
            if out.first is None or natural and not out.first[0]:
                out.first = natural, x[:len(case.inputs)], differs
    out.seconds = time.time() - t0
    return out


def report(r):
    c = r.case
    print(f'{c.name}  PC {c.pc:08x} {c.title}  ours {c.ours}')
    print(f'  inputs {r.rows} ({r.natural} inside the range of the game), branches {len(r.reached)}/{len(r.edges)}, {r.seconds:.1f} s')
    for a, b in sorted(r.edges - r.reached):
        print(f'  never reached: {a:08x} -> {b:08x}')
    if r.library:
        print(f'  x87 library instructions, computed by the emulator and not by a processor: {" ".join(r.library)}')
    if r.guessed:
        print('  ' + r.guessed)
    if c.note:
        print(f'  {c.note}')
    for n in r.notes:
        print(f'  RED: {n}')
    for n in near_text(r):
        print('  ' + n)
    if not r.bad:
        print('  same results on the inputs of the case' if r.notes else '  SAME, but for the accepted differences' if r.near else
              '  SAME, bit for bit')
        return
    print(f'  DIFFERS on {r.bad} inputs, {r.natural_bad} inside the range of the game')
    for key, (n, size, gap, natural) in largest(r):
        print(f'    {key}: {n} inputs ({natural} in range), largest {size if size < 1 << 32 else "not comparable"} ulp, {gap:.6g}')
    if len(r.worst) > LISTED:
        print(f'    {len(r.worst)} of {len(c.outputs)} values differ, the {LISTED} largest are listed')
    print('  first: ' + first_text(r))


def near_text(r):
    return [f'accepted, at most {r.case.near[k]:g}: {k} differs by {most:.3g} or less on {n} inputs' for k, (n, most) in r.near.items()]


LISTED = 12
SAME_ESTIMATE = 'rcpss gives both sides our own rounded number: its real last bits are not compared'
GUESSED = 'rcpss computed with 12 bits, not asked of the reference processor'


def largest(r):
    if len(r.worst) <= LISTED:
        return r.worst.items()
    return sorted(r.worst.items(), key=lambda x: -x[1][2])[:LISTED]


def first_text(r):
    _, row, differs = r.first
    given = ' '.join(f'{f.key}={show(f.kind, v)}' for f, v in zip(r.case.inputs, row) if not f.fixed)
    return f'{given} => ' + ', '.join(f'{k}: PC {show(t, a)} ours {show(t, b)}' for k, t, a, b in differs[:LISTED])


COLUMNS = 'address name ours inputs branches verdict largest_difference first_failing_input note'.split()


def table_row(r):
    c = r.case
    worst = '; '.join(f'{k} {w[1] if w[1] < 1 << 32 else "-"} ulp {w[2]:.6g} on {w[0]} ({w[3]} in range)' for k, w in largest(r))
    return [f'0x{c.pc:08x}', c.title, c.ours, str(r.rows), f'{len(r.reached)}/{len(r.edges)}',
            'differs' if r.bad else 'hidden input' if r.notes else 'near' if r.near else 'same',
            worst or '0', first_text(r) if r.first else '', '. '.join(x for x in [c.note, r.guessed, *r.notes, *near_text(r)] if x)]


def main():
    from cases import CASES
    ap = argparse.ArgumentParser()
    ap.add_argument('names', nargs='*')
    ap.add_argument('--rows', type=int, default=4000)
    ap.add_argument('--sample', type=int, default=0, help='only this number of the inputs, while a case is written; no verdict')
    ap.add_argument('--tsv')
    ap.add_argument('--expect', choices=['red', 'green'], help='exit code 0 only if every case has this result')
    a = ap.parse_args()
    layout, image, table, ok = Layout(), Image(), [], True
    for case in CASES:
        if a.names and case.name not in a.names:
            continue
        try:
            r = run_case(case, layout, image, a.rows, a.sample)
            report(r)
            table.append(table_row(r))
            ok &= bool(r.bad or r.notes) == (a.expect == 'red')
        except BenchFailure as e:
            ok = False
            print(f'{case.name}  PC {case.pc:08x}  CANNOT RUN: {e}')
            table.append([f'0x{case.pc:08x}', case.title, case.ours, '0', '0/0', 'cannot run alone', '', '', str(e)])
    if len(table) < len(a.names):
        sys.exit('a named case does not exist')
    if a.tsv:
        pathlib.Path(a.tsv).write_text('\n'.join('\t'.join(x) for x in [COLUMNS] + table) + '\n', encoding='utf-8')
    sys.exit(0 if ok else 1)


if __name__ == '__main__':
    main()
