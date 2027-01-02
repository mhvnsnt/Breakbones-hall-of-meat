"""The sequences of the interface: random operations run by the PC program and by ours.

    amr_me_ui <dir> sequences <seed> <count> > file ; python sequences.py file [...]

Events 0x00e61070 and 0x00e6ca60, the update 0x00e12300 of a sequence that may be off or have one off above it, the
run 0x00e11ae0 with its delays, the queue 0x00e0e530, the one of a state 0x00e5e560, and the operations of
the classes that the file names. The order of the calls to script, every flag, count and player, and what still waits
must be the same. Links to variables are left out.
"""
import pathlib, sys

from bench import Tree

ASK, BOTH, FIRE, UPDATE = 0x190, 0x194, 0x198, 0x158  # two slots of an event, and one of the sequence
FIND_FUNCTION_OR_NONE = 0x1109010
IN, OUT = 0x20, 0x2C  # sizes of a link


def compare(path):
    rows = [line.split('\t') for line in pathlib.Path(path).read_text(encoding='utf-8').splitlines()]
    pc = Tree()
    pc.answer(FIND_FUNCTION_OR_NONE, 3, lambda a: 0, 12)
    handler = pc.name('OnSomething')
    checked, wrong, ops, links, order, seen = 0, 0, [], {}, None, set()

    def join():
        for op, kinds in enumerate(ops):
            for field, size in (('InputLinks', IN), ('OutputLinks', OUT)):
                mine = links.get((op, field), [])
                data = pc.alloc(size * len(mine))
                for i, (off, late, to) in enumerate(mine):
                    at = data + size * i
                    if field == 'InputLinks':
                        pc.write(at + 0xC, '<I', off << 1)
                        pc.write(at + 0x1C, '<I', late)
                    else:
                        list_at = pc.alloc(4 * len(to) + 4)
                        for k in range(0, len(to), 2):
                            pc.write(list_at + 4 * k, '<II', ops[to[k]][0], to[k + 1])
                        pc.write(at, '<III', list_at, len(to) // 2, len(to) // 2)
                        pc.write(at + 0x18, '<I', off << 1)
                        pc.write(at + 0x20, '<I', late)
                pc.put(kinds[0], 'USequenceOp', field, '<III', data, len(mine), len(mine))

    def state(op):
        at, kind = ops[op]
        pad = pc.read(at + 0xDC, '<i') if kind.startswith('UUIAction') else 0
        flags = ''
        for field, size, where in (('InputLinks', IN, 0xC), ('OutputLinks', OUT, 0x18)):
            data, count = pc.read(at + pc.offset('USequenceOp', field), '<II')
            flags += ''.join(str(pc.read(data + size * i + where, '<I') & 1) for i in range(count))
        return [op, pc.read(at + 0x84, '<I') & 1, pc.read(at + 0xBC, '<i'), pc.read(at + 0xB8, '<i'), pad, flags]

    def who(at):
        return pc.ids.get(at, -1)

    for number, row in enumerate(rows):
        kind, v = row[0], row[1:]
        if kind == 'sequence':
            ops, links, owner, sequence = [], {}, pc.object('UUIObject'), pc.object('UUISequence')
            pc.ids = {}
            above, inside = pc.object('UUISequence'), pc.object('UUIStateSequence')
            for at, parent in ((above, 0), (sequence, above), (inside, sequence)):
                pc.write(at + 0x28, '<I', owner)
                pc.write(at + 0x44, '<I', parent)
            pc.array(sequence, 'UUISequence', 'NestedSequences', [0, inside])
        elif kind == 'op':
            name = next(p + v[0] for p in ('U', 'A') if p + v[0] in pc.native)
            at = pc.object(name)
            pc.ids[at] = len(ops)
            ops.append((at, name))
            latent, auto, call, target, done, most, a, b, player, pad, inner = map(int, v[1:])
            pc.write(at + 0x28, '<I', inside if inner else sequence)
            pc.write(at + 0x44, '<I', inside if inner else sequence)
            pc.write(at + 0x84, '<I', latent << 1 | auto << 2)
            pc.write(at + 0xB8, '<i', player)
            if name == 'UUIEvent':
                pc.write(at + 0xD4, '<i', most)
            elif name == 'USeqCond_CompareInt':
                pc.write(at + 0xC4, '<ii', a, b)
            else:
                pc.write(at + 0xC4, '<IIII', handler, 0, call, 0)
                pc.write(at + 0xDC, '<iI', pad, target)
                if name.endswith('CaptionAnimation'):
                    pc.write(at + 0xE8, '<I', done)
        elif kind == 'link':
            links.setdefault((int(v[0]), v[1]), []).append((int(v[2]), int(v[3]), list(map(int, v[4:]))))
        elif kind == 'done':
            pc.write(ops[int(v[0])][0] + 0xE8, '<I', int(v[1]))
        elif kind == 'enabled':
            for at, on in zip((above, sequence, inside), v):
                pc.write(at + 0x104, '<I', int(on))
        elif kind in ('fire', 'tick'):
            if links:
                join()
                links = {}
            order, pc.calls, ran = (number + 1, kind), [], 0
            if kind == 'fire':
                event = ops[int(v[0])][0]
                table = pc.read(event, '<I')
                if number % 2:  # asked and fired in one call, 0x00e5e5d0
                    ran = int(pc.call(pc.read(table + BOTH, '<I'), event, 0, owner, owner, int(v[1]), 0) != 0)
                elif pc.call(pc.read(table + ASK, '<I'), event, 0, owner, owner, int(v[1]), 0):
                    ran = int(pc.call(pc.read(table + FIRE, '<I'), event, 0, owner, owner, int(v[1]), 0) != 0)
            else:
                pc.call(pc.read(pc.read(sequence, '<I') + UPDATE, '<I'), sequence, int(v[0]))
        else:
            if kind == 'call':
                mine = [str(x) for x in (pc.calls.pop(0) if pc.calls else ('-', 'nothing'))]
            elif kind == 'ran':
                mine = [ran]
            elif kind == 'is':
                mine = state(int(v[0]))
                if pc.calls:
                    mine, pc.calls = mine + pc.calls[:3], []
            elif kind == 'waits':
                data, count = pc.read(sequence + 0xD4, '<II')
                mine = [who(pc.read(data + 4 * i, '<I')) for i in range(count)]
            else:
                data, count = pc.read(sequence + 0xF8, '<II')
                mine = []
                for i in range(count):
                    a, b, c, d = pc.read(data + 16 * i, '<IIII')
                    mine.append(f'{who(a)} {who(b)} {c} {d}')
            checked += 1
            if [str(m).lower() for m in mine] != [m.lower() for m in v]:
                wrong += 1
                if wrong < 7:
                    print('  line', number + 1, 'after', order, kind, '\n    ours', v, '\n    PC  ', mine)
                if wrong > 40:
                    break
    print(pathlib.Path(path).name, checked, 'values,', wrong, 'different')
    return wrong or not checked


if __name__ == '__main__':
    sys.exit(1 if sum(compare(p) for p in sys.argv[1:]) else 0)
