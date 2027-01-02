"""The marks of bullets: where a decal lies, and which faces it takes."""
import struct

from bench import F, bits
from cases import PC_SINES, SINES, case
from pcfn import Stub

PLANES = [f'planes+{4 * k}' for k in range(24)]
OUT = [f'self.{k}+{4 * n}' for k in ('HitLocation', 'HitNormal', 'HitTangent', 'HitBinormal') for n in range(3)]
case('decal_frame', 0xFC4EF0, 0xFC547A, 'src/core/me_decal_marks.cpp me_decal_frame', {'self': 'DecalComponent', 'owner': 'StaticMeshActor'},
     [*[F(f'self.Location+{4 * k}', 'f', -60000, 60000, edges=[0]) for k in range(3)], *[F(f'self.Orientation+{4 * k}', 'i', 0, 65535) for k in range(3)],
      F('self.DecalRotation', 'f', -360, 360, edges=[0, 90, 180]), F('self.Width', 'f', 2, 400), F('self.Height', 'f', 2, 400), F('self.NearPlane', 'f', -40, 0), F('self.FarPlane', 'f', 0, 300),
      F('self.bStaticDecal', 'b'), F('self.bFlipBackfaceDirection', 'b'), F('self.Owner', 'r:owner', choices=[0, 1]), *[F(f'owner.DrawScale3D+{4 * k}', 'f', choices=[bits(1.), bits(1.), bits(-1.), bits(2.)]) for k in range(3)]],
     [*[(k, 'f') for k in OUT], ('self.bFlipBackfaceDirection', 'b')], title='UDecalComponent, its place and its four sides (0x00fc4ef0)', args=[], host_args=[], near={k: 2e-16 for k in OUT[6:]}, blocks={'planes': 96},
     lists={'self.Planes': ('planes', 6)}, tables={SINES: PC_SINES}, scratch={'planes': 96}, code=[(0x4465B0, 0x446710), (0x1172060, 0x117208E), (0x4A0D70, 0x4A0F10)], ignored={'self.Planes+4': 'the six planes, ours makes them again for each face; decal_meets compares them'})

KEPT, ROOM = 0x1FFD448, 16  # the piece that FPoly::Split cuts off


def pieces(m):
    """The planes of this decal, from the PC, and room for the corners of the two polygons: their arrays never have to grow."""
    m.run(m.objects['self'], [], None, 0xFC4EF0)
    m.written.clear()  # each row writes the same places again
    m.allow(KEPT, 0x30)
    for at, label in ((m.spans_by_label['poly'], 'corners'), (KEPT, 'cut')):
        for n, (off, size) in enumerate(((0xC, 12), (0x18, 8), (0x24, 4))):
            count = 3 if label == 'corners' else 0
            m.uc.mem_write(at + off, struct.pack('<Iii', m.spans_by_label[label] + n * 0x100, count, ROOM))


def added(m, this, args):
    """TArray::Add"""
    count = struct.unpack('<i', m.uc.mem_read(this + 4, 4))[0]
    m.uc.mem_write(this + 4, struct.pack('<i', count + args[0]))
    return count


def copied(m, this, args):
    """FPoly::operator="""
    for off, size in ((0xC, 12), (0x18, 8), (0x24, 4)):
        source, count = struct.unpack('<Ii', m.uc.mem_read(args[0] + off, 8))
        m.uc.mem_write(struct.unpack('<I', m.uc.mem_read(this + off, 4))[0], bytes(m.uc.mem_read(source, size * count)) if count else b'')
        m.uc.mem_write(this + off + 4, struct.pack('<i', count))
    return this


def near(v, r):
    """A corner of the face lies near the decal, in three of four rows."""
    side = 200 if r.random() < .25 else 25
    for k in range(9):
        v[f'corners+{4 * k}'] = bits(r.uniform(-side, side) + (0, 0, 100)[k % 3])


case('decal_meets', 0xDB33F0, 0xDB34D8, 'src/core/me_decal_marks.cpp me_decal_meets', {'self': 'DecalComponent'},
     [*[F(f'self.Location+{4 * k}', 'f', choices=[bits(x)]) for k, x in enumerate((0., 0., 100.))], *[F(f'self.Orientation+{4 * k}', 'i', 0, 65535) for k in range(3)], F('self.DecalRotation', 'f', -360, 360),
      F('self.Width', 'f', 4, 60), F('self.Height', 'f', 4, 60), F('self.bStaticDecal', 'b', choices=[0]), F('self.bFlipBackfaceDirection', 'b', choices=[0]), F('self.NearPlane', 'f', -10, -2), F('self.FarPlane', 'f', 2, 10), *[F(f'corners+{4 * k}', 'f', -25, 25) for k in range(9)]],
     [('ret', 'b'), ('self.bFlipBackfaceDirection', 'b')], title='UDecalComponent, a face against the six planes (0x00db33f0)', shape=near, this='poly', args=['&list'], host_args=[], ret='b',
     blocks={'planes': 96, 'list': 12, 'poly': 0x40, 'corners': 0x300, 'cut': 0x300}, lists={'self.Planes': ('planes', 6), 'list': ('planes', 6)}, scratch={'planes': 96, 'poly': 0x40, 'corners': 0x300, 'cut': 0x300, KEPT: 0x30, 0: 4}, tables={SINES: PC_SINES},
     globals={0x1FFD478: 1, 0x1F78AA0: 0}, setup=pieces, readable=['planes', 'poly', 'corners', 'cut'], code=[(0xFC4EF0, 0xFC547A), (0x4465B0, 0x446710), (0x1172060, 0x117208E), (0x4A0D70, 0x4A0F10), (0xE05080, 0xE05188), (0xE046E0, 0xE04D30), (0x13111F0, 0x1311220), (0x01311180, 0x13111ab), (0x1310FF3, 0x1311002)],
     stubs={0x40ADC0: Stub('one more corner', 3, added), 0xE04D30: Stub('the piece that stays', 1, copied)}, ignored={f'self.{k}+{4 * n}': 'decal_frame compares it' for k in ('HitLocation', 'HitNormal', 'HitTangent', 'HitBinormal') for n in range(3)},
     note='the memory of the corners is given, nothing is allocated')
