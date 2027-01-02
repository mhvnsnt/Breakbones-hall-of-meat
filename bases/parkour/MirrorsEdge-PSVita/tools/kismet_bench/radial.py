"""SeqAct_CauseDamageRadial: the actors that the PC program hurts around random places, against ours.

The unit test me_radial_damage_for_the_pc_bench writes the actors of a map, the cases and our hits (ME_RADIAL). Here the
PC's own action 0x00e2a7a0 runs with the PC's own search 0x0102d620 over one node that holds the boxes of these actors, and
its calls of TakeDamage are compared: who, how much, the push, the place, who did it. The order is not compared: the PC
follows the nodes of its octree.

    python radial.py FILE    (environment as for graphs.py)
"""
import collections, pathlib, struct, sys

import graphs
from unicorn import UC_HOOK_CODE

ACTION, SEARCH, NODE, CHECKED, HASH, GRAB = 0xE2A7A0, 0x102D620, 0x102C540, 0x11090D0, 0x1CB779C, 0x8069E0
FIELDS = '<iI3I3II'  # damage, controller, place, push, type


class Pc(graphs.Pc):
    def run_script(self, a):
        self.hits.append((self.this(), self.read(a[1], FIELDS)))
        return 0


def main(path):
    pc, ran = Pc(), collections.Counter()
    pc.answer(CHECKED, 3, lambda a: 1, 12)
    pc.answer(GRAB, 4, lambda a: pc.alloc(a[0]), 0)
    for at in (ACTION, SEARCH, NODE):
        pc.uc.hook_add(UC_HOOK_CODE, lambda uc, at, size, _: ran.update([at]), begin=at, end=at)
    pc.hits, actors, number, boxes, cases = [], [], {}, [], []
    word, bit = None, None
    for row in pathlib.Path(path).read_text().splitlines():
        kind, *v = row.split('\t')
        if kind == 'actor':
            at, name = pc.make('Pawn')
            word, bit = pc.flag(name, 'bCollideActors')
            pc.write(at + 0xE8, '<3I', *map(int, v[1:4]))
            pc.write(at + word, '<I', 1 << bit)
            box = pc.alloc(0x140)
            pc.write(box + 0x4C, '<I', at)
            pc.write(box + 0xCC, '<6I', *map(int, v[4:10]))
            pc.write(box + 0x10C, '<I', 4)
            number[at] = len(actors)
            actors.append(at)
            boxes.append(box)
        elif kind == 'case':
            cases.append((v, []))
        else:
            cases[-1][1].append((int(v[0]), int(v[1]), *map(int, v[2:5])))
    centre, _ = pc.make('Pawn')
    controller, _ = pc.make('Controller')
    man, name = pc.make('Pawn')
    lonely, _ = pc.make('Pawn')
    pc.write(man + 0x1CC, '<I', controller)
    node = pc.new('<4I', pc.new('<%dI' % len(boxes), *boxes), len(boxes), len(boxes), 0)
    table = pc.alloc(0x200)
    pc.write(table, '<IIII', HASH, node, 0, 0)
    pc.write(pc.world + 0x11C, '<I', table)
    for name in ('SeqAct_CauseDamageRadial', 'SeqVar_Object'):
        pc.make(name)
    link_type, what = pc.type('USeqVar_Object'), pc.string('Target')
    pc.mark()
    bad, values, first = 0, 0, None
    for n, (v, ours) in enumerate(cases):
        pc.reset()
        pc.hits = []
        who = int(v[0])
        self_ = centre if who < 0 else actors[who]
        pc.write(self_ + 0xE8, '<3I', *map(int, v[1:4]))
        op, kind = pc.make('SeqAct_CauseDamageRadial')
        variable, vkind = pc.make('SeqVar_Object')
        pc.put(variable, vkind, 'ObjValue', '<I', self_)
        link = pc.alloc(graphs.VAR)
        pc.write(link, '<4I', link_type, pc.new('<I', variable), 1, 1)
        pc.write(link + 16, '<III', *what)
        pc.put(op, kind, 'VariableLinks', '<III', link, 1, 1)
        for field, value in zip(('DamageRadius', 'DamageAmount', 'Momentum'), v[4:7]):
            pc.put(op, kind, field, '<I', int(value))
        pc.set(op, kind, 'bDamageFalloff', v[7])
        by, expected = ((0, 0), (controller, controller), (man, controller), (lonely, 0))[n % 4]
        pc.put(op, kind, 'Instigator', '<I', by)
        pc.put(op, kind, 'DamageType', '<I', 0x1234)
        pc.call(ACTION, op)
        theirs = []
        for at, (damage, whose, x, y, z, a, b, c, type_) in pc.hits:
            if (whose, x, y, z, type_) != (expected, *map(int, v[1:4]), 0x1234):
                raise SystemExit(f'case {n}: the other arguments of TakeDamage are not what ours sends')
            theirs.append((number[at], damage, a, b, c))
        quiet = lambda rows: sorted((i, d, *(0x7FC00000 if x & 0x7FFFFFFF > 0x7F800000 else x for x in push)) for i, d, *push in rows)
        ours, theirs = quiet(ours), quiet(theirs)
        values += 5 * len(theirs) + 1
        if ours != theirs:
            bad += 1
            first = first or f'  case {n} {v}\n    ours {[x for x in ours if x not in theirs][:3]}\n    PC   {[x for x in theirs if x not in ours][:3]}'
    print(f'{pathlib.Path(path).name}: {len(actors)} actors, {len(cases)} cases, {values} values, {bad} cases differ')
    if first:
        print(first)
    print('  the PC ran: ' + ', '.join(f'{at:#x} {ran[at]}' for at in (ACTION, SEARCH, NODE)))
    return bool(bad) or not all(ran[at] for at in (ACTION, SEARCH, NODE))


if __name__ == '__main__':
    sys.exit(main(sys.argv[1]))
