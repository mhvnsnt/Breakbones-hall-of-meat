"""What MirrorsEdge.exe makes of a face: the curves (0x013bbdc0), the graph (0x013bdae0) and the bones (0x00d224f3 to
0x00d2358f, the additive half of 0x00d21f00), run in an x86 emulator.

    face_vectors.py --made OUT.inc                    a small face that this program makes up, for the public test
    face_vectors.py RIG.bin CLIPS.bin OUT.bin         an asset of the game; never into the repository (ME_FACE_PC)

The .bin files hold the bytes after the properties of the export, from the count on. The program is only read.
OUT is: 'FPC1', size and bytes of the rig, size and bytes of the clips, the number of frames, then for each frame the clip,
the time, the weight of each node, and for each bone the local transform before and after (rotation x, y, z, w, position).
"""
import math, os, pathlib, random, struct, sys
import unicorn
from unicorn import x86_const as ux

STACK, HEAP, STOP = 0x20000000, 0x30000000, 0x0F000000
ACOS = 0x1311908
pack = lambda f, *v: struct.pack('<' + f, *v)


class Pc:
    def __init__(self):
        exe = pathlib.Path(os.environ['PC_BENCH_EXE']).read_bytes()
        self.uc = uc = unicorn.Uc(unicorn.UC_ARCH_X86, unicorn.UC_MODE_32)
        head, = struct.unpack_from('<I', exe, 0x3c)
        base, size = (struct.unpack_from('<I', exe, head + 24 + at)[0] for at in (28, 56))
        image = bytearray(size)
        table = head + 24 + struct.unpack_from('<H', exe, head + 20)[0]
        for at in range(table, table + 40 * struct.unpack_from('<H', exe, head + 6)[0], 40):
            virtual, to, raw, offset = struct.unpack_from('<4I', exe, at + 8)
            image[to:to + min(raw, virtual)] = exe[offset:offset + min(raw, virtual)]
        uc.mem_map(base, len(image) + 0xfff & ~0xfff)
        uc.mem_write(base, bytes(image))
        for at, size in ((STACK, 0x100000), (HEAP, 0x1000000), (STOP, 0x1000)):
            uc.mem_map(at, size)
        self.next = HEAP + 16
        self.reached = set()
        uc.hook_add(unicorn.UC_HOOK_BLOCK, lambda uc, at, size, _: self.reached.add(at))
        # The exception frames of the functions go through fs, which has no segment here. They are stepped over.
        uc.hook_add(unicorn.UC_HOOK_CODE, self.no_fs)
        self.fs = {}
        # The arc cosine of the C library sits behind the copy protection: fstp [here], the answer, fld [here], ret.
        here = STOP + 0x800
        uc.mem_write(STOP + 0x100, b'\xdd\x1d' + pack('I', here) + b'\x90\xdd\x05' + pack('I', here) + b'\xc3')
        uc.mem_write(ACOS, b'\xe9' + pack('i', STOP + 0x100 - ACOS - 5))
        uc.hook_add(unicorn.UC_HOOK_CODE, lambda uc, at, size, _: uc.mem_write(
            here, pack('d', math.acos(struct.unpack('<d', uc.mem_read(here, 8))[0]))), begin=STOP + 0x106, end=STOP + 0x106)

    def no_fs(self, uc, at, size, _):
        if size in (6, 7) and at not in self.fs:
            self.fs[at] = uc.mem_read(at, 1)[0] == 0x64
        if size in (6, 7) and self.fs[at]:
            uc.reg_write(ux.UC_X86_REG_EIP, at + size)

    def put(self, data):
        at = self.next
        self.next += len(data) + 31 & ~15
        self.uc.mem_write(at, data)
        return at

    def run(self, start, end, this, args, sp_words=()):
        uc = self.uc
        sp = STACK + 0x80000
        uc.mem_write(sp, pack('I', STOP) + args)
        for off, word in sp_words:
            uc.mem_write(sp + off, pack('I', word))
        uc.reg_write(ux.UC_X86_REG_ESP, sp)
        uc.reg_write(ux.UC_X86_REG_ECX, this)
        uc.reg_write(ux.UC_X86_REG_ESI, this)
        uc.reg_write(ux.UC_X86_REG_FPCW, 0x27f)
        uc.reg_write(ux.UC_X86_REG_FPTAG, 0xffff)
        uc.reg_write(ux.UC_X86_REG_MXCSR, 0x1f80)
        uc.emu_start(start, end, count=5000000)
        assert uc.reg_read(ux.UC_X86_REG_EIP) == end, hex(uc.reg_read(ux.UC_X86_REG_EIP))

    def result(self):
        # The curve returns ST0, which it loads from this place of its frame: 0x3c under the return address, and the
        # stack is back where the argument ended.
        return self.floats(self.uc.reg_read(ux.UC_X86_REG_ESP) - 8 - 0x3c, 1)[0]

    def floats(self, at, n):
        return struct.unpack(f'<{n}f', self.uc.mem_read(at, 4 * n))


class In:
    def __init__(self, data):
        self.d, self.p = data, 0

    def r(self, f):
        v = struct.unpack_from('<' + f, self.d, self.p)
        self.p += struct.calcsize('<' + f)
        return v if len(v) > 1 else v[0]

    def text(self):
        n = self.r('I')
        self.p += n
        return self.d[self.p - n:self.p].decode('latin1')

    def names(self):
        assert self.r('4s') == b'FACE' and self.r('I') == 1710
        self.text(), self.text(), self.r('IH')
        for _ in range(self.r('I')):
            self.r('II'), self.text(), self.r('H')
        return [self.text() for _ in range(self.r('I'))]


def read_rig(data):
    c = In(data)
    names = c.names()
    c.r('II')
    bones, nodes = [], []
    for _ in range(c.r('I')):
        name, *v = c.r('I3f4f3f4fIf')
        poses = [c.r('II3f4f3f') for _ in range(c.r('I'))]
        bones.append((names[name], v, poses))
    for _ in range(c.r('I')):
        kind, name, a, b, m, d, op = c.r('II4fI')
        links = []
        for _ in range(c.r('I')):
            node, function, n = c.r('III')
            links.append((node, function, [c.r('f') for _ in range(n)]))
        assert c.r('I') == 0
        nodes.append((names[name], kind, (a, b, m, d), op, links))
    return bones, nodes


def read_clips(data):
    c = In(data)
    names = c.names()
    c.r('III'), c.r('I')
    out = []
    for _ in range(c.r('I')):
        name = names[c.r('I')]
        curves = [(names[a], b) for a, b in (c.r('II') for _ in range(c.r('I')))]
        keys = [c.r('4f') for _ in range(c.r('I'))]
        counts = [c.r('I') for _ in range(c.r('I'))]
        c.r('2f'), c.r('I'), c.text(), c.text(), c.r('I')
        at = 0
        for i, n in enumerate(counts):
            curves[i] += (keys[at:at + n],)
            at += n
        out.append((name, curves))
    return out


def blob(names, body):
    text = lambda s: pack('I', len(s)) + s.encode()
    return b'FACE' + pack('I', 1710) + text('nobody') + text('test') + pack('IH', 0, 0) + pack('I', 0) + \
        pack('I', len(names)) + b''.join(map(text, names)) + body


def made():
    rnd = random.Random(1710)
    u = rnd.uniform
    def turn(near=None, by=.3):
        q = [u(-1, 1) for _ in range(4)] if near is None else [v + u(-by, by) for v in near]
        n = sum(v * v for v in q) ** .5
        return [v / n for v in q]
    node_names = ['open', 'smile', 'not_open', 'both', 'capped', 'wide', 'blink']
    bone_names = ['Jaw', 'LipLeft', 'LidUpper', 'Still']
    names = node_names + bone_names + ['clip_a', 'clip_b', 'group', 'unknown']
    body = pack('III', 0, 0, len(bone_names))
    for b, bone in enumerate(bone_names):
        rest = turn()
        back = [rest[0], -rest[1], -rest[2], -rest[3]]
        body += pack('I3f4f3f4fIf', names.index(bone), u(-9, 9), u(-9, 9), u(-9, 9), *rest, 1, 1, 1, *back, 0xffffffff, 1)
        poses = [] if bone == 'Still' else range(len(node_names) - b)
        body += pack('I', len(poses))
        for n in poses:
            # Some are far from the rest, for the other way to blend, and some have the other sign.
            q = turn() if n % 3 == 2 else turn(rest)
            if n % 2:
                q = [-v for v in q]
            body += pack('II3f4f3f', n, 1, u(-2, 2), u(-2, 2), u(-2, 2), *q, 0, 0, 0)
    links = [[], [], [(0, 5, [])], [(0, 1, [1.5, .25]), (1, 1, [-.75, .5])], [(1, 1, [3., 0.])], [(0, 1, [1., 0.]), (3, 1, [.5, 0.])], []]
    body += pack('I', len(node_names))
    for n, name in enumerate(node_names):
        lo, hi = (-1., 1.) if name in ('not_open', 'wide') else (0., 1.)
        body += pack('II4fI', 0 if n % 2 else 4, n, lo, lo, hi, hi, 1 if name == 'both' else 0) + pack('I', len(links[n]))
        for node, function, numbers in links[n]:
            body += pack('III', node, function, len(numbers)) + b''.join(pack('f', v) for v in numbers)
        body += pack('I', 0)
    rig = blob(names, body)
    body = pack('III', 0, 0, 1) + pack('II', names.index('group'), 2)
    for c, clip in enumerate(('clip_a', 'clip_b')):
        curves = ['open', 'smile', 'unknown', 'blink', 'wide'][:5 - 2 * c]
        keys, counts = [], []
        for i, _ in enumerate(curves):
            n = [7, 5, 2, 1, 0][i]
            times = sorted(u(-.4 if not c else .1, 2.) for _ in range(n))
            if n == 7:
                times[3] = times[2]  # two keys at one time
            keys += [(t, u(-.3, 1.2), u(-4, 4), u(-4, 4)) for t in times]
            counts.append(n)
        body += pack('II', names.index(clip), len(curves)) + b''.join(pack('II', names.index(n), 0) for n in curves)
        body += pack('I', len(keys)) + b''.join(pack('4f', *k) for k in keys) + pack('I', len(counts)) + b''.join(pack('I', n) for n in counts)
        body += pack('2fIIII', .16, .22, 0, 0, 0, 0xffffffff)
    return rig, blob(names, body)


def vectors(rig, clips, frames):
    """frames: how many of each clip."""
    pc, rnd = Pc(), random.Random(20)
    bones, nodes = read_rig(rig)
    names = {n[0]: i for i, n in enumerate(nodes)}
    rows = []
    for number, (_, curves) in enumerate(read_clips(clips)):
        if not curves:
            continue
        ends = [k[2][i][0] for k in curves if k[2] for i in (0, -1)]
        first, last = min(ends), max(ends)
        some = [k[2][len(k[2]) // 2][0] for k in curves if k[2]][:1]  # exactly on a key
        for time in [first, last] + some + [rnd.uniform(first, last) for _ in range(frames - 2 - len(some))]:
            pc.next = HEAP + 16
            time, = struct.unpack('<f', pack('f', time))
            track = [0.] * len(nodes)
            for name, _, keys in curves:
                if name not in names:
                    continue
                data = pc.put(b''.join(pack('5f', *k, 0) for k in keys) or bytes(4))
                curve = pc.put(pack('8I', 0, 0, 0, data, 0, len(keys), 0xffffffff, 0))
                pc.run(0x13bbdc0, STOP, curve, pack('f', time))
                track[names[name]] = pc.result()
            table = bytearray()
            for i, (_, kind, (lo, a, hi, b), op, links) in enumerate(nodes):
                rows_ = b''.join(pack('5I', n, f, pc.put(b''.join(pack('f', v) for v in p) or bytes(4)), 0, len(p)) for n, f, p in links)
                node = bytearray(0x48)
                struct.pack_into('<2I4f3f2I', node, 0, kind, 0, lo, a, hi, b, track[i], 0, 0, op, 3)
                struct.pack_into('<3I', node, 0x30, pc.put(rows_ or bytes(4)), 0, len(links))
                table += node
            table = pc.put(bytes(table))
            graph = pc.put(pack('4I', table, 0, len(nodes), 0))
            register = bytearray(0x30)
            struct.pack_into('<2IB', register, 0x24, 3, 0xffffffff, 1)
            registers = pc.put(pack('3I', pc.put(bytes(register) * len(nodes)), 0, len(nodes)))
            pc.run(0x13bdae0, STOP, graph, pack('fII', time, registers, pc.put(bytes(4))))
            weights = [pc.floats(table + 0x48 * i + 0x20, 1)[0] for i in range(len(nodes))]
            before, here = [], b''
            for i, (_, v, poses) in enumerate(bones):
                rows_ = b''.join(pack('3I3f4f3f', n, 1, 0, *p) for n, _, *p in poses)
                bone = bytearray(0x58)
                struct.pack_into('<7f', bone, 8, *v[:7])
                struct.pack_into('<4f', bone, 0x30, *v[10:14])
                struct.pack_into('<I', bone, 0x40, i)
                struct.pack_into('<3I', bone, 0x4c, pc.put(rows_ or bytes(4)), 0, len(poses))
                here += bytes(bone)
                q = [rnd.uniform(-1, 1) for _ in range(4)]
                n = sum(x * x for x in q) ** .5
                before.append(struct.unpack('<7f', pack('7f', *[x / n for x in q], *[rnd.uniform(-20, 20) for _ in range(3)])))
            actor = bytearray(0x80)
            struct.pack_into('<3I', actor, 0x10, pc.put(here), 0, len(bones))
            struct.pack_into('<3I', actor, 0x3c, table, 0, len(nodes))
            actor = pc.put(bytes(actor))
            component = bytearray(0x460)
            component[0x445] = 1  # FXBM_Additive
            struct.pack_into('<I', component, 0x448, pc.put(pack('4I', 0, 0, actor, 0)))
            component = pc.put(bytes(component))
            local = pc.put(b''.join(pack('8f', *b, 1.) for b in before))
            atoms = pc.put(pack('3I', local, len(bones), len(bones)))
            pc.run(0xd224f3, 0xd2358f, component, b'', [(0x24, actor), (0x48, component), (0x34c, atoms)])
            after = [pc.floats(local + 32 * i, 7) for i in range(len(bones))]
            rows.append(pack('If', number, time) + b''.join(pack('f', w) for w in weights) +
                        b''.join(pack('14f', *a, *b) for a, b in zip(before, after)))
    far, near = 0xd22866 in pc.reached, 0xd2280a in pc.reached
    print(f'{len(rows)} frames, {len(bones)} bones, {len(nodes)} nodes; both ways to blend: {far and near}; '
          f'a changed sign: {0xd22752 in pc.reached}; set to length one: {0xd22b74 in pc.reached}')
    return b'FPC1' + pack('I', len(rig)) + rig + pack('I', len(clips)) + clips + pack('I', len(rows)) + b''.join(rows)


if __name__ == '__main__':
    if sys.argv[1] == '--made':
        data = vectors(*made(), 6)
        data += bytes(-len(data) % 4)
        words = struct.unpack(f'<{len(data) // 4}I', data)
        lines = [' '.join(f'0x{w:x},' for w in words[i:i + 12]) for i in range(0, len(words), 12)]
        pathlib.Path(sys.argv[2]).write_text('// Made by tools/pc_function_bench/face_vectors.py --made\n' + '\n'.join(lines) + '\n')
    else:
        rig, clips = (pathlib.Path(p).read_bytes() for p in sys.argv[1:3])
        cut = lambda d: d[4:4 + struct.unpack_from('<I', d)[0]]
        pathlib.Path(sys.argv[3]).write_bytes(vectors(cut(rig), cut(clips), 40))
