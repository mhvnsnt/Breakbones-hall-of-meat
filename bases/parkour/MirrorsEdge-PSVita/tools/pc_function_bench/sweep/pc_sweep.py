"""The sweeps of MirrorsEdge.exe against placed things, in an x86 emulator. The objects hold the numbers of the packages
(host_scene.cpp), and the PC's own functions work out where each thing stands. Addresses and offsets only, no code."""
import json, math, os, pathlib, struct, sys
import numpy as np
import unicorn
from unicorn import x86_const as ux
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
from pcfn import measured_root

EXE = pathlib.Path(os.environ.get('PC_BENCH_EXE', 'E:/PSVita/Mirrors-Edge/MirrorsEdge-Data/game/Binaries/MirrorsEdge.exe'))
STACK, HEAP, HEAP_SIZE, SMALL = 0x20000000, 0x30000000, 0x8000000, 0x0E000000
RETURN, HIT = SMALL + 0x100, SMALL + 0x800
MOVE = 0x2086  # flags of a check that stands for a move; 0x200 (any hit) and 0x20100 (triangles) are the ones the shapes read
HIT_WORDS = 0x4C
ELEMENT, BODY = 0x50000000, 0x51000000  # what stands for a material of a mesh and for the physical material of a body


def f32(*v):
    return struct.pack(f'<{len(v)}f', *v)


def words(*v):
    return struct.pack(f'<{len(v)}I', *(x & 0xFFFFFFFF for x in v))


def bits(x):
    return struct.unpack('<I', struct.pack('<f', x))[0]


RECIPROCAL = (  # rcpss of a Ryzen 5800X, the processor of the recordings (src/core/natives_core.cpp, matrix_reciprocal)
    (120, 15, (8190, 8158, 8127, 8095, 8065, 8034, 8003, 7973, 7943, 7913, 7883, 7854, 7825, 7796, 7767, 7738)),
    (108, 3, (7708, 7680, 7652, 7625, 7597, 7570, 7543, 7516, 7489, 7462, 7436, 7410, 7384, 7358, 7332, 7307)),
    (95, 3, (7280, 7255, 7230, 7205, 7181, 7156, 7132, 7108, 7084, 7060, 7037, 7013, 6990, 6967, 6944, 6921)),
    (86, 11, (6897, 6875, 6852, 6830, 6808, 6786, 6764, 6742, 6721, 6699, 6678, 6657, 6636, 6615, 6594, 6574)),
    (78, 7, (6552, 6532, 6512, 6492, 6472, 6452, 6432, 6413, 6393, 6374, 6354, 6335, 6316, 6297, 6278, 6260)),
    (71, 49, (6241, 6223, 6204, 6186, 6168, 6150, 6132, 6114, 6096, 6079, 6061, 6044, 6026, 6009, 5992, 5975)),
    (68, 3, (5957, 5940, 5924, 5907, 5890, 5874, 5858, 5841, 5825, 5809, 5793, 5777, 5761, 5746, 5730, 5714)),
    (63, 5, (5698, 5683, 5667, 5652, 5637, 5622, 5607, 5592, 5577, 5562, 5548, 5533, 5519, 5504, 5490, 5475)),
    (55, 25, (5461, 5447, 5432, 5418, 5405, 5391, 5377, 5363, 5350, 5336, 5322, 5309, 5296, 5282, 5269, 5256)),
    (52, 15, (5242, 5229, 5216, 5203, 5191, 5178, 5165, 5152, 5140, 5127, 5115, 5102, 5090, 5078, 5065, 5053)),
    (47, 37, (5041, 5029, 5017, 5005, 4993, 4981, 4969, 4958, 4946, 4934, 4923, 4911, 4900, 4888, 4877, 4866)),
    (44, 23, (4854, 4843, 4832, 4821, 4810, 4799, 4788, 4777, 4766, 4755, 4744, 4734, 4723, 4713, 4702, 4691)),
    (40, 15, (4680, 4670, 4660, 4649, 4639, 4629, 4619, 4609, 4598, 4588, 4578, 4568, 4559, 4549, 4539, 4529)),
    (39, 18, (4519, 4510, 4500, 4490, 4481, 4471, 4462, 4452, 4443, 4433, 4424, 4415, 4406, 4396, 4387, 4378)),
    (36, 3, (4368, 4359, 4350, 4341, 4332, 4323, 4315, 4306, 4297, 4288, 4279, 4271, 4262, 4253, 4245, 4236)),
    (36, 7, (4228, 4219, 4211, 4202, 4194, 4186, 4177, 4169, 4161, 4153, 4144, 4136, 4128, 4120, 4112, 4104)),
)


def reciprocal(det):
    mantissa, exp = math.frexp(abs(float(det)))
    n = int(mantissa * 8192) - 4096
    slope, bias, base = RECIPROCAL[n >> 8]
    seed = np.float32(math.copysign(math.ldexp(base[(n >> 4) & 15] - ((slope * (n & 15) + bias) >> 6), -12 - exp), det))
    return (seed + seed) - det * (seed * seed)


def inverse(m):
    """D3DXMatrixInverse of d3dx10_35.dll, its SSE path. `m` holds np.float32, so each step is rounded."""
    adj = np.zeros((4, 4), np.float32)
    for i in range(4):
        b, c, d = m[i ^ 1], m[i ^ 2], m[i ^ 3]
        adj[0][i] = c[1] * (b[3] * d[2]) - c[1] * (d[3] * b[2]) + c[3] * (d[1] * b[2]) - c[3] * (b[1] * d[2]) + c[2] * (b[1] * d[3]) - c[2] * (d[1] * b[3])
        adj[1][i] = c[0] * (d[3] * b[2]) - c[0] * (b[3] * d[2]) - c[2] * (d[3] * b[0]) + c[2] * (b[3] * d[0]) + c[3] * (b[0] * d[2]) - c[3] * (d[0] * b[2])
        minor = c[0] * (b[1] * d[3]) - c[0] * (d[1] * b[3])
        adj[2][i] = c[3] * (b[1] * d[0]) - (c[3] * (d[1] * b[0]) + minor) + c[1] * (d[3] * b[0]) - c[1] * (b[3] * d[0])
        minor = c[0] * (d[1] * b[2]) - c[0] * (b[1] * d[2])
        adj[3][i] = c[2] * (d[1] * b[0]) - minor - c[2] * (b[1] * d[0]) - c[1] * (b[0] * d[2]) + c[1] * (d[0] * b[2])
    det = (m[1][0] * adj[0][1] + m[3][0] * adj[0][3]) + (m[0][0] * adj[0][0] + m[2][0] * adj[0][2])
    return None if det == 0 or not np.isfinite(det) else adj * reciprocal(det)


class Pc:
    def __init__(self, scene):
        self.scene = json.loads(pathlib.Path(scene + '.json').read_text())
        self.blobs = pathlib.Path(scene + '.bin').read_bytes()
        d = EXE.read_bytes()
        uc = self.uc = unicorn.Uc(unicorn.UC_ARCH_X86, unicorn.UC_MODE_32)
        pe = struct.unpack_from('<I', d, 0x3C)[0]
        count, optional = struct.unpack_from('<H', d, pe + 6)[0], struct.unpack_from('<H', d, pe + 20)[0]
        base, size = struct.unpack_from('<I', d, pe + 24 + 28)[0], struct.unpack_from('<I', d, pe + 24 + 56)[0]
        uc.mem_map(base, (size + 0xFFF) & ~0xFFF)
        for i in range(count):
            vs, va, rs, ro = struct.unpack_from('<IIII', d, pe + 24 + optional + 40 * i + 8)
            uc.mem_write(base + va, d[ro:ro + min(vs, rs)])
        # The emulator has an exact rsqrtss. Each one stops here and takes the answer of the processor of the recordings.
        text = bytes(uc.mem_read(base + 0x1000, struct.unpack_from('<I', d, pe + 24 + optional + 8)[0]))
        self.roots, at = {}, text.find(b'\xf3\x0f\x52')
        while at >= 0:
            self.roots[base + 0x1000 + at] = text[at + 3]
            uc.mem_write(base + 0x1000 + at, b'\xcc')
            at = text.find(b'\xf3\x0f\x52', at + 1)
        uc.hook_add(unicorn.UC_HOOK_INTR, self.on_root)
        for at, n in ((0, 0x1000), (STACK, 0x100000), (HEAP, HEAP_SIZE), (SMALL, 0x10000)):
            uc.mem_map(at, n)
        uc.mem_write(RETURN, b'\xf4')
        uc.mem_write(SMALL + 0x110, b'\x31\xc0\xc2\x04\x00')  # GetMaterial: none
        uc.mem_write(SMALL + 0x1000, words(*[SMALL + 0x110] * 0x100))  # a table of functions that holds only this one
        uc.mem_write(SMALL + 0x180, b'\x8b\x44\x24\x04\x0d\x00\x00\x00\x50\xc2\x04\x00')  # GetMaterial of a mesh: ELEMENT and the number asked for
        uc.mem_write(SMALL + 0x1000 + 0x210, words(SMALL + 0x180))
        self.at = HEAP
        # Static data that the game fills when it starts: the axes, the table of sines (0x0116e630).
        uc.mem_write(0x1F69338, f32(1, 0, 0, 0, 1, 0, 0, 0, 1))
        uc.mem_write(0x1F734E0, f32(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1))
        sines = [math.sin(i * 2 * math.pi / 16384) for i in range(16384)]
        sines[8192] = float.fromhex('0x1.1a6p-53')  # what the fsin of a real processor leaves of pi (docs/engine/rule-sine-table.md)
        uc.mem_write(0x2028088, f32(*sines))
        uc.hook_add(unicorn.UC_HOOK_MEM_INVALID, self.invalid)
        uc.hook_add(unicorn.UC_HOOK_CODE, self.on_inverse, begin=0x148E49C, end=0x148E49C)
        self.inverses = {}
        self.why = None
        self.meshes = {}
        self.placed = {}
        self.models = {}
        self.names = {}
        self.tree = None

    def invalid(self, uc, access, at, size, value, user):
        self.why = f'touches {at:08x} at {uc.reg_read(ux.UC_X86_REG_EIP):08x}'
        return False

    def on_root(self, uc, number, _):
        at = uc.reg_read(ux.UC_X86_REG_EIP) - 1
        form = self.roots.get(at, 0)
        if number != 3 or form >> 6 != 3:
            self.why = f'interrupt {number} at {at:08x}'
            return uc.emu_stop()
        into, source = ux.UC_X86_REG_XMM0 + (form >> 3 & 7), ux.UC_X86_REG_XMM0 + (form & 7)
        old = uc.reg_read(into)
        uc.reg_write(into, old >> 32 << 32 | measured_root(uc.reg_read(source) & 0xFFFFFFFF))
        uc.reg_write(ux.UC_X86_REG_EIP, at + 4)

    def on_inverse(self, uc, at, size, _):
        sp = uc.reg_read(ux.UC_X86_REG_ESP)
        back, out, det, given = struct.unpack('<4I', uc.mem_read(sp, 16))
        raw = bytes(uc.mem_read(given, 64))
        if raw not in self.inverses:
            got = inverse(np.frombuffer(raw, '<f4').reshape(4, 4))
            self.inverses[raw] = got.tobytes() if got is not None else None
        if self.inverses[raw]:
            uc.mem_write(out, self.inverses[raw])
        uc.reg_write(ux.UC_X86_REG_EAX, out if self.inverses[raw] else 0)
        uc.reg_write(ux.UC_X86_REG_ESP, sp + 16)
        uc.reg_write(ux.UC_X86_REG_EIP, back)

    def room(self, size):
        at, self.at = self.at, (self.at + size + 0x3F) & ~0xF
        if self.at > HEAP + HEAP_SIZE:
            raise MemoryError('the heap of the emulator is full')
        return at

    def blob(self, entry):
        at, n, _ = entry
        where = self.room(n + 16)
        self.uc.mem_write(where, self.blobs[at:at + n])
        return where

    def raw(self, entry):
        return self.blobs[entry[0]:entry[0] + entry[1]]

    def array(self, entry):
        return words(self.blob(entry) if entry[2] else 0, entry[2], entry[2])

    def call(self, address, this, args, count=20_000_000):
        uc, sp = self.uc, STACK + 0xF0000
        uc.mem_write(sp, words(RETURN, *args))
        uc.reg_write(ux.UC_X86_REG_ESP, sp)
        uc.reg_write(ux.UC_X86_REG_ECX, this)
        uc.reg_write(ux.UC_X86_REG_FPCW, 0x027F)  # 53 bits, like the game
        uc.reg_write(ux.UC_X86_REG_FPTAG, 0xFFFF)
        uc.reg_write(ux.UC_X86_REG_FPSW, 0)
        uc.reg_write(ux.UC_X86_REG_MXCSR, 0x1F80)
        self.why = None
        try:
            uc.emu_start(address, RETURN, count=count)
        except unicorn.UcError as e:
            raise RuntimeError(f'{address:08x}: {self.why or e} at {uc.reg_read(ux.UC_X86_REG_EIP):08x}')
        if uc.reg_read(ux.UC_X86_REG_EIP) != RETURN:
            raise RuntimeError(f'{address:08x} did not come back: {uc.reg_read(ux.UC_X86_REG_EIP):08x}')
        return uc.reg_read(ux.UC_X86_REG_EAX)

    # The shapes.
    def aggregate(self, convex):
        """KAggregateGeom: balls, boxes, capsules of 0x50 bytes each, and at +0x24 its ConvexElems, 0x64 bytes each."""
        hulls = [h for h in convex if 'VertexData' in h]
        at = self.room(0x64 * len(hulls) + 16)
        for k, h in enumerate(hulls):
            data = b''.join(self.array(h[n]) for n in ('VertexData', 'PermutedVertexData', 'FaceTriData', 'EdgeDirections', 'FaceNormalDirections'))
            # A package holds W before X, Y and Z: a Plane writes its own field before those of Vector.
            planes = np.frombuffer(self.raw(h['FacePlaneData']), '<f4').reshape(-1, 4)[:, [1, 2, 3, 0]].tobytes()
            where = self.room(len(planes) + 16)
            self.uc.mem_write(where, planes)
            data += words(where if planes else 0, len(planes) // 16, len(planes) // 16)
            self.uc.mem_write(at + 0x64 * k, data + self.raw(h['ElemBox']))
        out = b''
        for name in ('SphereElems', 'BoxElems', 'SphylElems'):
            found = [h['elements'] for h in convex if h.get('other') == name]
            assert not found or found[0][1] == 0x50 * found[0][2]
            out += self.array(found[0]) if found else bytes(12)
        return out + words(at, len(hulls), len(hulls))

    def mesh(self, n):
        if n not in self.meshes:
            m = self.scene['meshes'][n]
            at, body, lod, lods = self.room(0x100), self.room(0xD0), self.room(0x80), self.room(16)
            self.uc.mem_write(lod + 0x30, words(SMALL + 0x1000))
            self.uc.mem_write(lod + 0x30 + 0x1C, words(self.blob(m['vertices']), 12, m['vertices'][2]))
            self.uc.mem_write(lods, words(lod))
            self.uc.mem_write(at + 0x3C, words(lods, 1, 1))
            self.uc.mem_write(at + 0x74, self.array(m['nodes']) + self.array(m['triangles']))
            self.uc.mem_write(at + 0xC4, words(m['line_tag'] != 0, m['box_tag'] != 0))
            if m['body']:
                self.uc.mem_write(at + 0x8C, words(body))
                self.uc.mem_write(body + 0x48, self.aggregate(m['convex']))
                self.uc.mem_write(body + 0x8C, words(BODY | m['body']))
            self.meshes[n] = at
        return self.meshes[n]

    def component(self, n):
        """The component as it stands in the level: AActor::LocalToWorld 0x00b5f1f0, then 0x00d36810."""
        if n in self.placed:
            return self.placed[n]
        row = self.scene['components'][n]
        c = row['component']
        actor, at = self.room(0x1C0), self.room(0x210)
        for name, offset in (('Location', 0xE8), ('Rotation', 0xF4), ('DrawScale', 0x154), ('DrawScale3D', 0x158), ('PrePivot', 0x164)):
            self.uc.mem_write(actor + offset, words(*row[name]))
        self.uc.mem_write(at, words(SMALL + 0x1000))
        self.uc.mem_write(at + 0x4C, words(actor))
        for name, offset in (('Translation', 0x180), ('Rotation', 0x18C), ('Scale', 0x198), ('Scale3D', 0x19C)):
            self.uc.mem_write(at + offset, words(*c[name]))
        self.uc.mem_write(at + 0x1A8, words(c['AbsoluteTranslation'] | c['AbsoluteRotation'] << 1 | c['AbsoluteScale'] << 2))
        if self.call(0xB5F1F0, actor, [at + 0x140]) is None:
            raise RuntimeError
        self.call(0xD36810, at, [])
        if 'mesh' in row:
            self.uc.mem_write(at + 0x1D0, words(self.mesh(row['mesh'])))
        else:
            self.uc.mem_write(at + 0x1C0, self.aggregate(row['convex']))
        self.placed[n] = at
        self.names[at] = n
        return at

    def matrix(self, n):
        return np.frombuffer(self.uc.mem_read(self.component(n) + 0x70, 64), '<f4').reshape(4, 4)

    def check(self, n, start, end, extent, flags=MOVE):
        """LineCheck of one component: 0x00dbaef0 for a mesh, 0x00f0dbd0 for a brush. None is a miss."""
        at = self.component(n)
        self.uc.mem_write(HIT, bytes(HIT_WORDS) + bytes(64))
        self.uc.mem_write(HIT + 0x20, f32(1.))
        self.uc.mem_write(HIT + 0x100, start)
        self.uc.mem_write(HIT + 0x110, end)
        self.uc.mem_write(HIT + 0x120, extent)
        args = [HIT, HIT + 0x110, HIT + 0x100, HIT + 0x120, flags]
        missed = self.call(0xDBAEF0, at, args + [0]) if 'mesh' in self.scene['components'][n] else self.call(0xF0DBD0, at, args)
        if missed:
            return None
        return Hit(bytes(self.uc.mem_read(HIT, HIT_WORDS)), n)

    def cylinder(self, center, radius, half, start, end, extent, point):
        """UCylinderComponent: LineCheck 0x00d33630, or PointCheck 0x00d33260 of the place `start`. None is a miss."""
        if 'round' not in self.placed:
            at = self.placed['round'] = self.room(0x210)
            self.uc.mem_write(at + 0x4C, words(SMALL + 0x2000))
        at = self.placed['round']
        self.uc.mem_write(at + 0xA0, center)
        self.uc.mem_write(at + 0x1BC, half + radius)
        self.uc.mem_write(HIT, bytes(HIT_WORDS))
        self.uc.mem_write(HIT + 0x20, f32(1.))
        for offset, v in ((0x100, start), (0x110, end), (0x120, extent)):
            self.uc.mem_write(HIT + offset, v)
        missed = self.call(0xD33260, at, [HIT, HIT + 0x100, HIT + 0x120, 0]) if point else self.call(0xD33630, at, [HIT, HIT + 0x110, HIT + 0x100, HIT + 0x120, 0])
        return None if missed else Hit(bytes(self.uc.mem_read(HIT, HIT_WORDS)), -1)

    def model(self, n):
        if n not in self.models:
            row = self.scene['bsp'][n]
            at = self.models[n] = self.room(0x580)
            self.uc.mem_write(at + 0x40, self.array(row['nodes']))
            self.uc.mem_write(at + 0x50, self.array(row['corners']))
            self.uc.mem_write(at + 0x70, self.array(row['points']))
            self.uc.mem_write(at + 0x80, self.array(row['surfaces']))
            self.uc.mem_write(at + 0x90, self.array(row['hulls']))
            self.uc.mem_write(at + 0x578, words(row['outside']))
        return self.models[n]

    def solid(self, start, end, extent, flags=MOVE):
        """The BSP of the levels: UModel::LineCheck 0x00f0c3b0 for each, the first that is earlier stays (0x00c10440)."""
        best = None
        for n, row in enumerate(self.scene['bsp']):
            if not row['nodes'][2]:
                continue
            self.uc.mem_write(HIT, bytes(HIT_WORDS))
            self.uc.mem_write(HIT + 0x20, f32(1.))
            args = struct.unpack('<9I', end + start + extent)
            if self.call(0xF0C3B0, self.model(n), [HIT, 0, 0, *args, flags]):
                continue
            hit = Hit(bytes(self.uc.mem_read(HIT, HIT_WORDS)), -1)
            if best is None or hit.time < best.time:
                best = hit
        return best

    def point(self, n, place, extent, flags):
        """PointCheck of one component: 0x00dbb710 for a mesh, 0x00f0dd30 for a brush. None: the place is free."""
        at = self.component(n)
        self.uc.mem_write(HIT, bytes(HIT_WORDS))
        self.uc.mem_write(HIT + 0x20, f32(1.))
        self.uc.mem_write(HIT + 0x100, place)
        self.uc.mem_write(HIT + 0x120, extent)
        if self.call(0xDBB710 if 'mesh' in self.scene['components'][n] else 0xF0DD30, at, [HIT, HIT + 0x100, HIT + 0x120, flags]):
            return None
        return Hit(bytes(self.uc.mem_read(HIT, HIT_WORDS)), n)

    def solid_point(self, place, extent):
        """UModel::PointCheck 0x00f0ad30, the levels one after the other until one hits (0x00c106e0)."""
        for n, row in enumerate(self.scene['bsp']):
            if not row['nodes'][2]:
                continue
            self.uc.mem_write(HIT, bytes(HIT_WORDS))
            self.uc.mem_write(HIT + 0x20, f32(1.))
            if not self.call(0xF0AD30, self.model(n), [HIT, 0, 0, *struct.unpack('<6I', place + extent)]):
                return Hit(bytes(self.uc.mem_read(HIT, HIT_WORDS)), -1)
        return None

    def world_point(self, place, extent, flags):
        """UWorld::MultiPointCheck 0x00c10d10. Returns what SinglePointCheck 0x00c13b00 takes, the first, and all."""
        world = self.grown()
        uc = self.uc
        uc.mem_write(SMALL + 0xA00, words(self.memory, self.memory + 0x40000))
        uc.mem_write(HIT + 0x100, place)
        uc.mem_write(HIT + 0x120, extent)
        at = self.call(0xC10D10, world, [SMALL + 0xA00, HIT + 0x100, HIT + 0x120, flags])
        hits = self.chain(at)
        return (hits[0], hits) if hits else (None, [])

    def spot(self, place, extent, complex):
        """UWorld::FindSpot 0x00c14ea0. Returns whether it found one, and the place it is left with."""
        world = self.grown()
        self.crowded = False
        self.uc.mem_write(0x20186E0, words(self.memory, self.memory + 0x40000, 0x40000, SMALL + 0xA40))  # GMem
        self.uc.mem_write(HIT + 0x200, extent)
        self.uc.mem_write(HIT + 0x210, place)
        found = self.call(0xC14EA0, world, [HIT + 0x200, HIT + 0x210, complex])
        return bool(found), bytes(self.uc.mem_read(HIT + 0x210, 12))

    def chain(self, at):
        hits = []
        while at:
            raw = bytes(self.uc.mem_read(at, HIT_WORDS))
            at, = struct.unpack_from('<I', raw)
            hits.append(Hit(raw, self.names.get(struct.unpack_from('<I', raw, 0x30)[0], -1)))
        return hits

    @staticmethod
    def stops_player(row, line=False):
        """line: also what lets a box through and stops a line."""
        c = row['component']
        return bool(row['class'] != 'TdAIPawnBlockingVolume' and row['bCollideActors'] and row['bBlockActors'] and
                    c['CollideActors'] and c['BlockActors'] and (c['BlockNonZeroExtent'] or line and c['BlockZeroExtent']))

    def grown(self):
        """The world with its levels and its octree. The PC's own functions add the things (0x0102e700), level after level in
        the order of their actors, as at the start of a level."""
        if self.tree is not None:
            return self.tree
        uc = self.uc
        # A memory that only grows: get, resize, free (the table of FMalloc); the actor says that anything may meet it.
        uc.mem_write(SMALL + 0x120, b'\xf4')
        uc.mem_write(SMALL + 0x130, b'\xf4')
        uc.mem_write(SMALL + 0x140, b'\xc2\x04\x00')
        uc.mem_write(SMALL + 0x150, b'\xb8\x01\x00\x00\x00\xc2\x0c\x00')
        uc.mem_write(SMALL + 0x160, words(SMALL + 0x170))
        uc.mem_write(SMALL + 0x170, words(0, SMALL + 0x120, SMALL + 0x130, SMALL + 0x140))
        uc.mem_write(0x2018708, words(SMALL + 0x160))
        uc.hook_add(unicorn.UC_HOOK_CODE, self.on_memory, begin=SMALL + 0x120, end=SMALL + 0x130)
        uc.hook_add(unicorn.UC_HOOK_CODE, self.on_sort, begin=0x10F2DA0, end=0x10F2DA0)
        for at in (0x131110C, 0x10F2C90):  # memcpy, memmove
            uc.hook_add(unicorn.UC_HOOK_CODE, self.on_copy, begin=at, end=at)
        # Eight new nodes come from the C library too. Their memory is zero already, which is what 0x0102c140 leaves.
        uc.hook_add(unicorn.UC_HOOK_CODE, lambda uc, at, size, _: self.back(0, 5), begin=0x1311112, end=0x1311112)
        uc.mem_write(SMALL + 0x3000 + 0x19C, words(SMALL + 0x150))
        for at, check in ((0x4000, 0xDB9D40), (0x5000, 0xF0DBD0)):  # a mesh asks 0x00dbaef0 through its table
            uc.mem_write(SMALL + at, words(*[SMALL + 0x110] * 0x100))
            uc.mem_write(SMALL + at + 0x210, words(SMALL + 0x180))
            uc.mem_write(SMALL + at + 0x21C, words(0xDBAEF0))
            uc.mem_write(SMALL + at + 0x178, words(check))
            uc.mem_write(SMALL + at + 0x174, words(0xDBB710 if at == 0x4000 else 0xF0DD30))
        # GWorld, whose first actor says that the play has begun: what can move goes into one node only.
        world, level, first, tree = self.room(0x200), self.room(0x100), self.room(0x200), self.room(0x200)
        uc.mem_write(0x1FFBCA4, words(world))
        uc.mem_write(world + 0x50, words(level))
        uc.mem_write(level + 0x3C, words(self.room(16), 1, 1))
        uc.mem_write(struct.unpack('<I', uc.mem_read(level + 0x3C, 4))[0], words(first))
        uc.mem_write(first + 0x1D0, words(0x200))
        uc.mem_write(tree, words(0x1CB779C, self.room(0x40)))
        uc.mem_write(world + 0x11C, words(tree))
        levels = []
        for n, row in enumerate(self.scene['bsp']):
            if row['nodes'][2]:
                levels.append(self.room(0x100))
                uc.mem_write(levels[-1] + 0x90, words(self.model(n)))
        at = self.room(4 * len(levels) + 4)
        uc.mem_write(at, words(*levels))
        uc.mem_write(world + 0x44, words(at, len(levels), len(levels)))
        rows, order, names = self.scene['components'], self.scene['order'], self.scene['levels']
        for n in sorted(range(len(rows)), key=lambda n: (names.index(rows[n]['level']), order[n], n)):
            row = rows[n]
            if not self.bounds(n):
                continue
            at = self.component(n)
            actor, = struct.unpack('<I', uc.mem_read(at + 0x4C, 4))
            uc.mem_write(actor, words(SMALL + 0x3000))
            uc.mem_write(actor + 0x3C, words(8 if row['bStatic'] else 0, 0x40000000 if self.stops_player(row, True) else 0))
            uc.mem_write(at, words(SMALL + (0x4000 if 'mesh' in row else 0x5000)))
            uc.mem_write(at + 0x10C, words(0x04 | (0x20 if row['component']['BlockNonZeroExtent'] else 0) | (0x10 if row['component']['BlockZeroExtent'] else 0)))
            self.call(0x102E700, tree, [at])
        self.memory = self.room(0x40000)
        self.tree = world
        return world

    def bounds(self, n):
        """What the octree goes by. A mesh: UpdateBounds 0x00be6df0, its own box and that of its hulls, and one unit more. A
        brush: 0x00f0e2d0, the box of its faces; the corners of its hulls stand for them here. False: it has none."""
        row, at = self.scene['components'][n], self.component(n)
        if 'mesh' in row:
            self.uc.mem_write(self.mesh(row['mesh']) + 0x90, self.raw(self.scene['meshes'][row['mesh']]['bounds']))
            self.call(0xBE6DF0, at, [])
            return True
        points = [np.frombuffer(self.raw(h['VertexData']), '<f4').reshape(-1, 3) for h in row['convex'] if 'VertexData' in h]
        if not points:
            return False
        points = np.concatenate(points)
        middle, half = (points.min(0) + points.max(0)) / 2, (points.max(0) - points.min(0)) / 2
        m = self.matrix(n)
        self.uc.mem_write(at + 0xCC, (middle @ m[:3, :3] + m[3, :3]).astype('<f4').tobytes() + (half @ np.abs(m[:3, :3])).astype('<f4').tobytes())
        return True

    def back(self, value, args):
        """Leaves a function of the C kind (args 0) or one that takes its arguments off the stack."""
        uc, sp = self.uc, self.uc.reg_read(ux.UC_X86_REG_ESP)
        uc.reg_write(ux.UC_X86_REG_EIP, struct.unpack('<I', uc.mem_read(sp, 4))[0])
        uc.reg_write(ux.UC_X86_REG_ESP, sp + 4 + 4 * args)
        uc.reg_write(ux.UC_X86_REG_EAX, value)

    def on_memory(self, uc, at, size, _):
        a, b = struct.unpack('<2I', uc.mem_read(uc.reg_read(ux.UC_X86_REG_ESP) + 4, 8))
        if at == SMALL + 0x120:
            return self.back(self.room(a), 2)
        where = self.room(b)
        if a:
            uc.mem_write(where, bytes(uc.mem_read(a, min(b, HEAP + HEAP_SIZE - a))))
        self.back(where, 3)

    def on_copy(self, uc, at, size, _):
        to, start, count = struct.unpack('<3I', uc.mem_read(uc.reg_read(ux.UC_X86_REG_ESP) + 4, 12))
        uc.mem_write(to, bytes(uc.mem_read(start, count)))
        self.back(to, 0)

    def on_sort(self, uc, at, size, _):
        """qsort comes from the C library, which is not here. Up to eight rows it looks for the latest and swaps it with the
        last. Equal rows change places that way. For more it cuts in parts first: such a row does not count (`crowded`)."""
        base, count, wide = struct.unpack('<3I', uc.mem_read(uc.reg_read(ux.UC_X86_REG_ESP) + 4, 12))
        rows = [bytes(uc.mem_read(base + k * wide, wide)) for k in range(count)]
        times = [struct.unpack_from('<f', r, 0x20)[0] for r in rows]
        self.crowded = count > 8
        for last in range(count - 1, 0, -1):
            top = 0
            for k in range(1, last + 1):
                if times[k] > times[top]:
                    top = k
            rows[top], rows[last], times[top], times[last] = rows[last], rows[top], times[last], times[top]
        uc.mem_write(base, b''.join(rows))
        self.back(0, 0)

    def world(self, start, end, extent, flags=MOVE):
        """UWorld::MultiLineCheck 0x00c10f70. Returns the first contact and all that come at that time."""
        world = self.grown()
        uc = self.uc
        self.crowded = False
        uc.mem_write(SMALL + 0xA00, words(self.memory, self.memory + 0x40000))
        uc.mem_write(HIT + 0x100, start)
        uc.mem_write(HIT + 0x110, end)
        uc.mem_write(HIT + 0x120, extent)
        at = self.call(0xC10F70, world, [SMALL + 0xA00, HIT + 0x110, HIT + 0x100, HIT + 0x120, flags, SMALL + 0xA40, 0])
        hits = self.chain(at)
        return (hits[0], [h for h in hits if h.time == hits[0].time]) if hits else (None, [])


class Hit:
    def __init__(self, raw, component):
        self.raw, self.component = raw, component
        self.location, self.normal = struct.unpack_from('<3f', raw, 8), struct.unpack_from('<3f', raw, 0x14)
        self.time, self.item, self.material, self.physical = struct.unpack_from('<f3i', raw, 0x20)
        self.inside, self.close = struct.unpack_from('<2I', raw, 0x44)
