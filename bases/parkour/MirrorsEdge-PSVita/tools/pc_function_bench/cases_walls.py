"""Moves of TdMove that meet a wall: they need the answers of the world that cases_td.py holds."""
import math
from bench import Case, F, bits, real
from pcfn import Stub
import cases_td as td
from cases_moves import FLIGHT, angles, axes, off


# The same flight with a wall in the way: what physFlying does after the blow.
STEP_REPAIRED = True  # True when me/pawn-functions cc301b7b is merged: it holds stepUp on a wall that leans, and the last bits between two walls


def against(values, r):
    """Walls, ramps and floors before her. A blow that makes her step up is the last one: the step has its own case."""
    v = [real(values[f'self.Velocity+{4 * k}']) for k in range(3)]
    if r.random() < .5:
        v[2] = r.uniform(-60, 60)
        values['self.Velocity+8'] = bits(v[2])
    turn = math.atan2(-v[1], -v[0])
    for n in range(4):
        up = r.choice([0., 0., r.uniform(-.19, .19), r.uniform(-1, 1)])
        off, side = r.uniform(-1.5, 1.5), math.sqrt(1 - up * up)
        values.update({f'm{n}.normal+{4 * k}': bits(x) for k, x in enumerate((side * math.cos(turn + off), side * math.sin(turn + off), up))})
        values[f'm{n}.time'] = bits(r.choice([0., r.random(), r.random()]))
        values[f'm{n}.hit'] = int(r.random() < .8)
    if not STEP_REPAIRED:
        values['m1.hit'] = 0
        if values['m0.hit'] and .07 < abs(real(values['m0.normal+8'])) < .21:
            values['m0.normal+8'] = 0
    if values['m0.hit'] and abs(real(values['m0.normal+8'])) < .21:
        for n in range(1, 4):
            values[f'm{n}.hit'] = 0


def renamed(fields):
    """The inputs of a flight, where the pawn is the object that the function belongs to."""
    return [F(f.key.replace('self.', 'move.').replace('pawn.', 'self.'), f.kind, f.lo, f.hi, f.given, f.choices, f.far) for f in fields]


BLOWN = [('self.' + n, 'f') for n in (f'{k}+{4 * i}' for k in ('Location', 'Velocity', 'Floor', 'Acceleration', 'RMVelocity') for i in range(3))]
CASES = [Case('flight_blows', 0xF00C30, 0xF0150C, 'src/core/movement.cpp:2918', {'self': 'TdPlayerPawn', 'move': 'TdMove:TdMove_Grab', 'cylinder': 'CylinderComponent', 'volume': 'PhysicsVolume'},
                  [F('dt', 'f', .004, .1, far=False), *axes('self.Location', -3000, 3000, far=False), *axes('self.Velocity', -600, 600, far=False), *renamed([f for f in FLIGHT if f.key != 'dt' and f.key.split('+')[0] not in ('pawn.Location', 'pawn.Velocity', 'pawn.MovementState', 'pawn.bCollideWorld', 'pawn.bCollideActors')]), F('self.bCollideWorld', 'b', choices=[1]), F('self.bCollideActors', 'b', choices=[1]), F('self.MovementState', 'y', choices=[3]),
                   F('move.bUsePreciseLocation', 'b'), *angles('self.Rotation', far=False), F('self.MaxStepHeight', 'f', 20, 40, far=False), F('self.WalkableFloorZ', 'f', .6, .8, far=False),
                   *off(*[f'cylinder.Translation+{4 * k}' for k in range(3)], kind='f'), F('cylinder.CollisionRadius', 'f', 20, 40, far=False), F('cylinder.CollisionHeight', 'f', 40, 95, far=False),
                   *[f for n in range(4) for f in (F(f'm{n}.hit', 'b'), F(f'm{n}.time', 'f', 0, 1, far=False), *axes(f'm{n}.normal', -1, 1, far=False))]],
                  [*BLOWN, ('self.bForceMaxAccelOneFrame', 'b'), ('self.bJustTeleported', 'b'), ('event.HitWall', 'i'), ('event.moves', 'i'), ('event.traces', 'i'), *[(f'm{n}.delta+{4 * k}', 'f') for n in range(4) for k in range(3)]],
                  title='APawn::physFlying, with walls', args=['dt', 0], host='flight_blows', shape=against, same_estimate=True, arrays={'self.Moves': 4},
                  refs={'self.Moves[3]': 'move', 'self.CylinderComponent': 'cylinder', 'self.CollisionComponent': 'cylinder', 'self.PhysicsVolume': 'volume'}, globals={0x1FFBCA4: 0x3000},
                  code=[(0x12B3050, 0x12B3E4C), (0x12B4870, 0x12B48B4), (0x11FAAD0, 0x11FAAD4), (0x12B7860, 0x12B8A24), (0xEF9AA0, 0xEF9DC4)],
                  stubs={0xC12050: Stub('MoveActor', 5, td.moved), 0xC14910: Stub('SingleLineCheck', 7, td.looked), 0xB93830: Stub('the box of the pawn', 1, td.cylinder), 0xEFE520: Stub('the blow', 5, td.told('HitWall'))},
                  note='the world answers from the case. With STEP_REPAIRED off she meets one wall, and none that leans a little. After a step nothing more is in the way: ATdPawn::stepUp has its own case')]
