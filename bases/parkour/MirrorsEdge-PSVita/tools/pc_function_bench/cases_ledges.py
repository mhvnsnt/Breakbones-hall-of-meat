"""The ledges in front of Faith and under her feet. Read at the end of cases.py."""
from cases import *


# The ledges. Each ray is answered from the row, the same on both sides, in the order they are asked. Our trace turns a normal
# that looks along the ray, so the answer of the PC is turned too.
def ledge_ray(size):
    """`size`: 5 for the ray of a move (0x011f3f40), 7 for the one of the world (0x00c14910)."""
    def run(m, this, args):
        hit, end, start, extent, flags = args if size == 5 else (args[0], args[2], args[3], args[5], args[4])
        if size == 7 and (args[1] != m.objects['self'] or args[6]):
            raise BenchFailure('the ray has another source')
        given = m.log['values']
        n = 'ray'
        if 'wall1.hit' in given:
            n = 'room' if not flags & 8 else 'wall' if any(vector(m, extent)) else 'lip'
        k = m.log['asked ' + n] = m.log.get('asked ' + n, 0) + 1
        n += str(k)
        if n + '.hit' not in given:
            raise BenchFailure('more rays than the case answers')
        ends = {}
        for name, at in (('start', start), ('end', end), ('extent', extent)):
            ends[name] = vector(m, at)
            for k, v in enumerate(ends[name]):
                m.log[f'{n}.{name}+{4 * k}'] = v
        m.log[f'{n}.flags'] = flags | (0x400 if size == 5 else 0)
        if not given[f'{n}.hit']:
            m.uc.mem_write(hit + 0x20, struct.pack('<f', 1.))  # both do it: 0x00c149a6
            m.uc.mem_write(hit + 4, bytes(4))
            return 0
        normal = [real(given[f'{n}.normal+{4 * k}']) for k in range(3)]
        if sum(x * (real(e) - real(s)) for x, e, s in zip(normal, ends['end'], ends['start'])) > 0:
            normal = [-x for x in normal]
        m.uc.mem_write(hit + 8, struct.pack('<3I', *(given[f'{n}.location+{4 * k}'] for k in range(3))))
        m.uc.mem_write(hit + 0x14, struct.pack('<3f', *normal))
        m.uc.mem_write(hit + 0x20, struct.pack('<I', given[f'{n}.time']))
        if 'wall' in m.objects:
            m.uc.mem_write(hit + 4, struct.pack('<I', m.objects['wall']))
            m.uc.mem_write(hit + 0x30, struct.pack('<I', m.objects['part'] if given.get('part_hit') else 0))
        return 1
    return Stub('ray', size, run)


def ray_names(which):
    return [f'ray{n}' for n in range(1, which + 1)] if isinstance(which, int) else which


def ray_inputs(which):
    return [x for n in ray_names(which) for x in [F(f'{n}.hit', 'b'), F(f'{n}.time', 'f', 0, 1, far=False),
                                                  *axes(f'{n}.normal', -1, 1, far=False), *axes(f'{n}.location', -100, 100, far=False)]]


def ray_outputs(which):
    return [(f'{n}.{p}+{4 * k}', 'f') for n in ray_names(which) for p in ('start', 'end', 'extent') for k in range(3)] + \
        [(f'{n}.flags', 'i') for n in ray_names(which)]


def ray_near(which, most):
    return {f'{n}.{p}+{4 * k}': most for n in ray_names(which) for p in ('start', 'end') for k in range(3)}


def unit(r, *lean):
    """A wall (or a floor) as levels have them: mostly on an axis or at 45 degrees, sometimes leaning."""
    a, z = r.choice((0, 90, 180, 270, 45, 135, r.uniform(0, 360))) * math.pi / 180, r.choice(lean)
    f = math.sqrt(1 - z * z)
    return f * math.cos(a), f * math.sin(a), z


def set_vector(v, key, xyz):
    for k, x in enumerate(xyz):
        v[f'{key}+{4 * k}'] = bits(x)


def in_front(v, r):
    at = [real(v[f'pawn.Location+{4 * k}']) for k in range(3)]
    for n, lean in ((1, (0., 0., .1, -.1)), (2, (1., .95))):
        v[f'ray{n}.hit'] = int(r.random() < .9)
        normal = unit(r, *lean)
        if n == 1:  # the wall faces her, up to 60 degrees aside: a ray along a wall does not hit it
            a, flat = v['pawn.Rotation+4'] * math.pi / 32768 + math.pi + r.uniform(-1.05, 1.05), math.hypot(*normal[:2])
            normal = (flat * math.cos(a), flat * math.sin(a), normal[2])
        set_vector(v, f'ray{n}.normal', normal)
        set_vector(v, f'ray{n}.location', [x + r.uniform(-80, 80) for x in at])


FLAGS_OF_WALL = [F(f'{o}.{f}', 'b') for o in ('wall', 'owner') for f in ('bExludeHandMoves', 'bExludeFootMoves')] + \
    [F(f'part.{f}', 'b') for f in ('bDenyHandMoves', 'bDenyFootMoves')]
FOUND = [('pawn.MovementActor', 'r:old'), ('pawn.MovementExclusionVolume', 'r:old'), ('pawn.bFoundLedgeExcludesHandMoves', 'b'),
         ('pawn.bFoundLedgeExcludesFootMoves', 'b')]
case('ledge_in_front', 0x12050F0, 0x1205391, 'src/core/me_parkour.cpp:2292',
     {'self': 'TdMove:TdMove_Walking', 'pawn': 'TdPlayerPawn', 'wall': 'StaticMeshActor', 'owner': 'StaticMeshActor',
      'part': 'StaticMeshComponent', 'old': 'TdMovementExclusionVolume'},
     [*axes('pawn.Location', -5000, 5000, far=False), F('pawn.Rotation+0', 'i', choices=[0]), F('pawn.Rotation+4', 'i', 0, 65535, far=False),
      F('pawn.Rotation+8', 'i', choices=[0]), F('pawn.LedgeFindDistance', 'f', 20, 200, far=False), F('pawn.LedgeFindDepth', 'f', 1, 10, far=False),
      F('pawn.LedgeFindExtent+0', 'f', 5, 40, far=False), F('pawn.LedgeFindExtent+4', 'f', 5, 40, far=False), F('pawn.LedgeFindExtent+8', 'f', 20, 100, far=False),
      F('pawn.MovementActor', 'r:old'), F('pawn.MovementExclusionVolume', 'r:old'), F('pawn.bFoundLedgeExcludesHandMoves', 'b'),
      F('pawn.bFoundLedgeExcludesFootMoves', 'b'), F('part_hit', 'b'), *FLAGS_OF_WALL, *ray_inputs(2)],
     [(f'{k}+{4 * n}', 'f') for k in ('location', 'up', 'normal') for n in range(3)] + [('ret', 'b')] + FOUND + ray_outputs(2),
     title='UTdMove::FindLedgeInFrontOfPlayer', ret='b', near={**ray_near(2, .002), **{f'location+{4 * k}': .002 for k in range(3)}}, args=['&location', '&up', '&normal'], host_args=[], shape=in_front,
     blocks={'location': 12, 'up': 12, 'normal': 12}, refs={'self.PawnOwner': 'pawn', 'part.Owner': 'owner'},
     code=[(0x11F4160, 0x11F47A0), (0x11F4050, 0x11F4158), (0x1172060, 0x1172130), (0x4A0D70, 0x4A0F10)], tables={SINES: SINE_TABLE},
     stubs={0x11F3F40: ledge_ray(5), 0x1205010: Stub('the volume there', 3, lambda m, this, args: 0)},
     note='with the search 0x011f4160. No exclusion volume at the ledge: a test in the level covers one')


def over_edge(v, r):
    at = [real(v[f'self.Location+{4 * k}']) for k in range(3)]
    a, step = r.choice((0, 45, 90, 180, r.uniform(0, 360))) * math.pi / 180, r.uniform(.5, 20)
    set_vector(v, 'delta', (step * math.cos(a), step * math.sin(a), 0.))
    for n in range(1, 4):
        v[f'ray{n}.hit'] = int(r.random() < .5)
        set_vector(v, f'ray{n}.normal', unit(r, 1., 1., .95, .5))
    for n in (4, 5):
        v[f'ray{n}.hit'] = int(r.random() < .8)
        set_vector(v, f'ray{n}.normal', unit(r, 0., 0., .2, -.2))
        far = r.choice((10, 25, 40, 90))
        set_vector(v, f'ray{n}.location', [x + r.uniform(-far, far) for x in at[:2]] + [at[2] - 95])


case('check_ledge', 0x12B8A30, 0x12B9F71, 'src/core/me_parkour.cpp:2546',
     {'self': 'TdPlayerPawn', 'cylinder': 'CylinderComponent', 'move0': 'TdMove:TdMove_Walking'},
     [*axes('self.Location', -5000, 5000, far=False), *axes('cylinder.Translation', -20, 20, far=False), *axes('delta', -20, 20, far=False),
      F('cylinder.CollisionHeight', 'f', 40, 100, far=False), F('cylinder.CollisionRadius', 'f', 20, 40, far=False), F('self.EdgeCheckDistance', 'f', 5, 40, far=False),
      F('self.EdgeStopMinHeight', 'f', 50, 300, far=False), F('self.MaxStepHeight', 'f', 10, 40, far=False), F('self.WalkableFloorZ', 'f', choices=[bits(.7)]),
      F('self.EdgeCheckMaxSpeed', 'f', 100, 500, far=False), *axes('self.Velocity', -300, 300, far=False), F('self.MoveActionHint', 'y', 0, 6),
      F('timer', 'b'), F('self.bStatic', 'b', choices=[0]), F('self.MovementState', 'y', choices=[15]), F('move0.bAvoidLedges', 'b', choices=[1]), F('self.bAvoidLedges', 'b', choices=[1]), *ray_inputs(5)],
     [(f'move+{4 * k}', 'f') for k in range(3)] + ray_outputs(5),
     title='ATdPawn::CheckLedge', near=ray_near(5, .0005), args=['&move', 'delta+0', 'delta+4', 'delta+8', '&edge'], host_args=[], shape=over_edge,
     blocks={'move': 12, 'edge': 12}, arrays={'self.Moves': 16}, refs={'self.CylinderComponent': 'cylinder', 'self.CollisionComponent': 'cylinder', 'self.Moves[15]': 'move0'},
     globals={0x20567F4: 1, 0x20567F8: 0, 0x1FFBCA4: 0x3000},
     code=[(0x48DAB0, 0x48DB0D)], ignored={f'edge+{4 * k}': 'the place of the edge, an answer that ours does not give' for k in range(3)},
     stubs={0xC14910: ledge_ray(7), 0xEF0330: Stub('is the timer active', 3, lambda m, this, args: m.log['values']['timer']),
            0xEF36F0: Stub('set the timer', 5, lambda m, this, args: 0)})


def next_wall(v, r):
    """She hangs at one wall, the search finds another: both hands on the same wall, mostly."""
    v['self.TransferHint'] = v['pawn.MoveActionHint']
    for k in (0, 4, 8):
        v[f'view.Rotation+{k}'] = v[f'pawn.Rotation+{k}']
    old, new = unit(r, 0.), unit(r, 0., 0., 0., .1)
    # The new wall faces the search, up to 60 degrees aside.
    turn = {1: -16384, 2: 16384}.get(v['pawn.MoveActionHint'], 0)
    a, flat = (v['pawn.Rotation+4'] + turn) * math.pi / 32768 + math.pi + r.uniform(-1.05, 1.05), math.hypot(*new[:2])
    new = (flat * math.cos(a), flat * math.sin(a), new[2])
    set_vector(v, 'pawn.MoveNormal', old)
    at = [real(v[f'pawn.Location+{4 * k}']) + r.uniform(-60, 60) for k in range(3)]
    wide, high = r.uniform(10, 50), at[2] + r.uniform(0, 90)
    set_vector(v, 'pawn.MoveLedgeLocation', (at[0], at[1], at[2] + r.uniform(-30, 30)))
    for n, side in (('1', -1), ('2', 1)):
        v[f'room{n}.hit'], v[f'wall{n}.hit'], v[f'lip{n}.hit'] = 0, int(r.random() < .97), 1
        flat = math.hypot(new[0], new[1])
        set_vector(v, f'wall{n}.normal', new)
        set_vector(v, f'wall{n}.location', (at[0] - side * wide * new[1] / flat, at[1] + side * wide * new[0] / flat, at[2]))
        set_vector(v, f'lip{n}.normal', (0., 0., 1.))
        set_vector(v, f'lip{n}.location', (at[0], at[1], high))
        for k in ('room', 'wall', 'lip'):
            v[f'{k}{n}.time'] = bits(r.uniform(.1, .9))


HANDS = [k + n for k in ('room', 'wall', 'lip') for n in '12']
case('grab_transfer', 0x1208060, 0x1208513, 'src/core/me_parkour.cpp:1319',
     {'self': 'TdMove_GrabTransfer', 'pawn': 'TdPlayerPawn', 'view': 'TdPlayerController', 'grab': 'TdMove_Grab', 'round': 'CylinderComponent', 'usual': 'TdPlayerPawn',
      'wall': 'StaticMeshActor', 'owner': 'StaticMeshActor', 'part': 'StaticMeshComponent'},
     [*axes('pawn.Location', -5000, 5000, far=False), F('pawn.Rotation+0', 'i', choices=[0]), F('pawn.Rotation+4', 'i', 0, 65535, far=False), F('pawn.Rotation+8', 'i', choices=[0]),
      *[F(f'view.Rotation+{k}', 'i', 0, 65535, far=False) for k in (0, 4, 8)], *axes('pawn.MoveNormal', -1, 1, far=False), *axes('pawn.MoveLedgeLocation', -100, 100, far=False),
      F('pawn.MoveActionHint', 'y', 0, 3), F('pawn.Class', 'i', choices=[0]), F('self.TransferHint', 'y', 0, 3), F('pawn.MovementState', 'y', choices=[14]),
      F('round.CollisionRadius', 'f', choices=[bits(30.), bits(34.)]), F('round.CollisionHeight', 'f', choices=[bits(92.), bits(94.)]),
      F('self.Allowed2DTransferDistance', 'f', 50, 300, far=False), F('self.AllowedZTransferDistance', 'f', 50, 200, far=False),
      F('self.HandPlantExtentCheckWidth', 'f', 5, 20, far=False), F('self.HandPlantExtentCheckHeight', 'f', 10, 60, far=False), F('self.HandPlantCheckHeight', 'f', 90, 200, far=False),
      F('self.bCheckForEdgeInVelDir', 'b', choices=[0]), F('self.TransferMove', 'y', choices=[14]), F('pawn.LedgeFindDepth', 'f', 1, 10, far=False), F('pawn.bIllegalLedgeTimer', 'f', choices=[0]),
      *axes('grab.GrabDesiredLedgeOffset', -120, 120, far=False), F('grab.GrabType', 'y', choices=[0]), F('pawn.bFoundLedge', 'b'), F('part_hit', 'b'),
      *[F(f'{o}.{f}', 'b', choices=[0]) for o in ('wall', 'owner') for f in ('bExludeHandMoves', 'bExludeFootMoves')], *[F(f'part.{f}', 'b', choices=[0]) for f in ('bDenyHandMoves', 'bDenyFootMoves')],
      *ray_inputs(HANDS)],
     [(f'{k}+{4 * n}', 'f') for k in ('location', 'normal', 'edge', 'up') for n in range(3)] + [('ret', 'b'), ('pawn.bFoundLedge', 'b'), ('pawn.MovementActor', 'r'), ('pawn.MovementExclusionVolume', 'r'), ('pawn.bFoundLedgeExcludesHandMoves', 'b'), ('pawn.bFoundLedgeExcludesFootMoves', 'b')],
     title='TdMove_GrabTransfer, the next ledge', ret='b', args=['&location', '&normal', '&edge', '&up'], host_args=[], shape=next_wall,
     blocks={k: 12 for k in ('location', 'normal', 'edge', 'up')}, arrays={'pawn.Moves': 4},
     refs={'self.PawnOwner': 'pawn', 'part.Owner': 'owner', 'pawn.Controller': 'view', 'pawn.Moves[3]': 'grab', 'pawn.CylinderComponent': 'round', 'usual.CylinderComponent': 'round'},
     code=[(0x11F3C40, 0x11F3F40), (0xEEDC30, 0xEEDC93), (0x12053A0, 0x12062C0), (0x11F47A0, 0x11F4FF0), (0x11F4050, 0x11F4158), (0x1172060, 0x1172130), (0x4A0D70, 0x4A0F10)],
     tables={SINES: SINE_TABLE},
     stubs={0x11F3F40: ledge_ray(5), 0x1205010: Stub('the volume there', 3, lambda m, this, args: 0), 0x10FC960: Stub('the usual pawn', 1, lambda m, this, args: m.objects['usual']),
            0x11C3390: Stub('as a pawn', 0, lambda m, this, args: m.objects['usual']), 0x1206A90: Stub('as the grab', 0, lambda m, this, args: m.objects['grab'])},
     near={f'{k}+{4 * n}': .002 for k in ('location', 'edge') for n in range(2)},
     note='with the search of the hands 0x012053a0. TransferMove is 14 before: the PC writes it in the caller 0x0120c1a0, ours in here')


def looks_aside(v, r):
    """She looks along the wall or up, often near the limits of a hint."""
    next_wall(v, r)
    v['view.Rotation+4'] = (v['pawn.Rotation+4'] + r.choice((0, r.randint(-32768, 32767), *(a + b for a in (-16384, -8192, 8192, 16384) for b in (-1, 0, 1))))) & 0xFFFF
    v['view.Rotation+0'] = r.choice((0, 0, 4096, 4097, 9000, 60000))


INNER = next(c for c in CASES if c.name == 'grab_transfer')
case('grab_transfer_hint', 0x120C1A0, 0x120C35B, 'src/core/me_parkour.cpp:grab_transfer', INNER.objects,
     [F('pawn.MoveActionHint', 'y', 0, 4), F('pawn.MovementState', 'y', choices=[14, 14, 21]), F('grab.GrabType', 'y', 0, 2), F('grab.bSlopedLedge', 'b'), F('pawn.bDeleteMe', 'b', choices=[0]),
      *[f for f in INNER.inputs if f.key not in ('pawn.MoveActionHint', 'pawn.MovementState', 'grab.GrabType')]],
     [*INNER.outputs, ('self.TransferHint', 'y'), ('self.TransferMove', 'y')], title='UTdMove_GrabTransfer::CheckContextMove, with the search', ret='b', args=INNER.args, host='grab_transfer', host_args=[], shape=looks_aside, blocks=INNER.blocks,
     arrays=INNER.arrays, refs=INNER.refs, code=[*INNER.code, (0x1208060, 0x1208513), (0x11F2E90, 0x11F2EA9)], tables={SINES: SINE_TABLE}, stubs={**INNER.stubs, 0x1208520: Stub('the search of ladders', 3, zero)}, near=INNER.near,
     note='no ladder is near: the search of ladders is another function')
case('relative_extent', 0x11F3C40, 0x11F3F40, 'src/core/me_parkour.cpp:941', {'self': 'TdMove:TdMove_IntoGrab', 'pawn': 'TdPlayerPawn'},
     [F('base', 'f', 10, 60, far=False), *axes('pawn.MoveNormal', -1, 1), F('pawn.Rotation+0', 'i', choices=[0]), F('pawn.Rotation+4', 'i', 0, 65535, far=False), F('pawn.Rotation+8', 'i', choices=[0])],
     [('ret', 'f')], title='UTdMove::CalculateRelativeExtent', near={'ret': 2e-5}, ret='f', args=['base'], host='native:CalculateRelativeExtent', refs={'self.PawnOwner': 'pawn'},
     code=[(0x1172060, 0x1172130), (0x4A0D70, 0x4A0F10)], tables={SINES: SINE_TABLE})
