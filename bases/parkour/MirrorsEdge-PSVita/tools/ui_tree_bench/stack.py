"""The stack of the open scenes: random openings and closings by the PC program and by ours.

    amr_me_ui <dir> stack <seed> <count> > file ; python stack.py file [...]

Open 0x011e66c0, close 0x011e6d70, what a step of time says about the pause 0x011e74f0, and the functions behind them.
The order of the calls to script with their values, the sounds, the scenes that stay and the keys that are wanted must be
the same, and so must the start of a game 0x0127f020, 0x0127f220, which closes them all. Also the close of all of them 0x011e6da0, and the actions that open and close one,
0x00e6d290 and 0x00e6d390, and a provider that takes one object and lets it go, 0x00cb13e0 and 0x00cb1470, and
where the cursor is, 0x00c54330. The scenes have no widget, and are not copied.
"""
import pathlib, sys

from bench import ENGINE, Tree, PROCESS_EVENT, PROCESS_DELEGATE
from pc import f32

OPEN, CLOSE, PAUSE, IS_ACTIVE = 0x154, 0x114, 0x1A0, 0xC237A0
OUTER_MOST, TRANSIENT, CURSOR = 0x11020D0, 0x1101A90, 0x11E6870
OPEN_DISK, CLOSE_DISK, DISK = 0x1B8, 0x11E6810, 0x1C4  # a slot, a function, and where the client keeps the scene
STEP, CLOSE_ALL = 0x18C, 0x1B0  # slots of the client
CAN_UNPAUSE = 0xC1EDB0
BIND, UNBIND = 0xCB13E0, 0xCB1470
CURSOR_AT = 0xC54330
FLAGS = (1, 2, 4, 0x10, 0x20, 0x40)  # of a scene: ties, positions, navigation, styles, texts, told before the first drawing
SOUND, FIND_NAME = 0xC30BD0, 0x1117920
VALUES = {'SceneActivated': 'f', 'OnSceneActivated': 'of', 'OnSceneDeactivated': 'o', 'OnTopSceneChanged': 'o',
          'OnPreTick': 'rf', 'OnPostTick': 'rf', 'ActivateBGSaturation': 'ff', 'ConditionalPause': 'f'}


def compare(path):
    rows = [line.split('\t') for line in pathlib.Path(path).read_text(encoding='utf-8').splitlines()]
    pc = Tree()
    client = pc.object('UTdGameUISceneClient')
    pc.put(pc.interaction, 'UUIInteraction', 'SceneClient', '<I', client)
    pc.write(client + 0x28, '<I', pc.interaction)
    pc.answer(OUTER_MOST, 1, lambda a: 0, 0)
    pc.answer(TRANSIENT, 1, lambda a: 0, 0)
    pc.answer(CURSOR, 1, lambda a: 0, 0)
    scenes, checked, wrong, order = [], 0, 0, None

    def who(at):
        return scenes.index(at) if at in scenes else -1

    later = []

    def change(place, extra):
        """What a script may do to the list of the scenes while the program reads it."""
        data, count = pc.read(client + 0xF8, '<II')
        now = list(pc.read(data, '<%dI' % count)) if count > 1 else [pc.read(data, '<I')] if count else []
        if place < count:
            del now[place]
        elif scenes[extra] not in now:
            now.append(scenes[extra])
        pc.array(client, 'UTdGameUISceneClient', 'ActiveScenes', now)

    def heard(name, at):
        if name.startswith('Provider'):
            pc.calls.append((-1, '%s %d' % (name, who(pc.read(at, '<I')))))
            return 0
        if name in VALUES or name.startswith('Scene') or name == 'PreventClose':
            given = [pc.read(at + 4 * i, '<I') for i in range(len(VALUES.get(name, '')))]
            text = ''.join(' %d' % (who(v) if k == 'o' else v if k == 'r' else v & 1) for k, v in zip(VALUES.get(name, ''), given))
            pc.calls.append((who(pc.this()), name + text))
        if name in ('OnPreTick', 'OnPostTick') and later:
            later[0] -= 1
            if later[0] == 0:
                change(*later[1:])
        return 0

    table = pc.native['UUIScreenObject']['vtable']
    pc.answer(pc.read(table + PROCESS_EVENT, '<I'), 3, lambda a: heard(pc.names.get(a[0], '?'), a[1]), 12)

    def delegate(a):
        if pc.names.get(a[0]) == 'GetSceneInputMode':
            pc.write(a[3], '<B', pc.read(pc.this() + 0x1EC, '<B'))
            return 0
        return heard(pc.names.get(a[0], '?'), a[3]) if pc.read(a[2] + 4, '<I') else 0

    pc.answer(pc.read(table + PROCESS_DELEGATE, '<I'), 5, delegate, 20)
    pc.answer(SOUND, 3, lambda a: pc.calls.append((-1, 'sound ' + pc.names.get(a[0], 'None'))) or 1, 12)
    # The console of the engine, and the store that the start of a game asks for and never uses.
    engine = pc.read(ENGINE, '<I')
    pc.write(engine + 0x3C, '<I', pc.new('<I', pc.thunk(2, lambda a: pc.calls.append((-2, pc.text(a[0]))) or 1, 8)))
    pc.answer(FIND_NAME, 3, lambda a: pc.write(pc.this(), '<II', 0, 0) or pc.this(), 12)
    for number, row in enumerate(rows):
        kind, v = row[0], row[1:]
        if kind == 'round':
            scenes = []
            pc.put(client, 'UGameUISceneClient', 'ActiveScenes', '<III', 0, 0, 0)
            pc.write(client + 0x108, '<I', pc.read(client + 0x108, '<I') & ~0x10)
            pc.write(client + DISK, '<I', 0)
        elif kind == 'cursor':
            order, places = (number + 1, *row), pc.new('<II', 0, 0)
            pc.put(client, 'UUISceneClient', 'MousePosition', '<ii', *map(int, v))
            done = pc.call(CURSOR_AT, 0, places, places + 4, 0)
        elif kind == 'scene':
            at = pc.object('UTdUIScene' if v[11] == '-1' else 'UTdUIScene_LoadIndicator')
            if v[11] != '-1':
                pc.put(at, 'UTdUIScene_LoadIndicator', 'bIsLoadingLevel', '<I', int(v[11]))
            scenes.append(at)
            pc.write(at + 0x5C, '<I', 2)  # made already
            pc.write(at + 0x168, '<I', client)
            pc.write(at + 0x160, '<II', pc.name(v[0]), 0)
            pc.write(at + 0x1E4, '<I', int(v[1]) << 12 | int(v[2]) << 13 | int(v[3]) << 15)
            pc.write(at + 0x24C, '<B', int(v[4]))
            pc.write(at + 0x1EC, '<B', int(v[5]))
            pc.write(at + 0x1F8, '<IIII', pc.name(v[6]), 0, pc.name(v[7]), 0)
            for name, bound in zip(('OnSceneActivated', 'OnSceneDeactivated', 'OnTopSceneChanged'), v[8:11]):
                if int(bound):
                    pc.put(at, 'UUIScene', '__%s__Delegate' % name, '<III', at, pc.name(name), 0)
        elif kind in ('open', 'close', 'tick', 'disk', 'undisk'):
            order, pc.calls = (number + 1, *row), []
            at, slots = scenes[int(v[0])], pc.read(client, '<I')
            if kind == 'disk':
                made = pc.new('<I', 0)
                done = pc.call(pc.read(slots + OPEN_DISK, '<I'), client, at, made) != 0 and pc.read(made, '<I') != 0
            elif kind == 'undisk':
                done = pc.call(CLOSE_DISK, client) != 0
            elif kind == 'open':
                made = pc.new('<I', 0)
                pc.call(pc.read(slots + OPEN, '<I'), client, at, pc.player, made)
                done = pc.read(made, '<I') != 0
            elif kind == 'close':
                done = pc.call(pc.read(slots + CLOSE, '<I'), client, at) != 0
            else:
                done, flags = True, pc.read(client + 0x108, '<I')
                if flags & 0x10:
                    pc.write(client + 0x108, '<I', flags & ~0x10)
                    pc.call(pc.read(slots + PAUSE, '<I'), client)
        elif kind == 'provider':
            # The class of an object is at 34, the class above it at 3C. The last one is above none of the scenes.
            provider = pc.object('UUIDynamicDataProvider')
            types = [0, *(pc.read(scenes[i] + 0x34, '<I') for i in (0, 6)), pc.alloc(0x100)]
            above = [pc.read(types[2] + 0x3C, '<I')]
            while above[-1]:
                above.append(pc.read(above[-1] + 0x3C, '<I'))
            assert types[1] in above and types[1] != types[2]
            pc.write(provider + 0x64, '<I', types[int(v[0])])
        elif kind == 'bind':
            order, pc.calls, i = (number + 1, *row), [], int(v[0])
            done = pc.call(UNBIND, provider) if i < -1 else pc.call(BIND, provider, scenes[i] if i >= 0 else 0)
        elif kind == 'all':
            order, pc.calls, done = (number + 1, *row), [], True
            pc.call(pc.read(pc.read(client, '<I') + CLOSE_ALL, '<I'), client)
        elif kind in ('open_by', 'close_by'):
            order, pc.calls, done = (number + 1, *row), [], True
            by = pc.object('UUIAction_OpenScene' if kind == 'open_by' else 'UUIAction_CloseScene')
            holder, links = pc.object('UUISequence'), pc.alloc(0x58)
            pc.write(holder + 0x28, '<I', scenes[int(v[0])])
            pc.write(by + 0x44, '<I', holder)
            pc.put(by, 'USequenceOp', 'OutputLinks', '<III', links, 2, 2)
            pc.write(by + 0xE0, '<I', int(v[2]))
            pc.write(by + 0xE4, '<I', scenes[int(v[0])] if int(v[1]) else 0)
            pc.call(pc.read(pc.read(by, '<I') + 0x15C, '<I'), by)
        elif kind == 'flags':
            for at, bits in zip(scenes, v):
                other = pc.read(at + 0x1E4, '<I') & ~sum(FLAGS)
                pc.write(at + 0x1E4, '<I', other | sum(flag for k, flag in enumerate(FLAGS) if int(bits) >> k & 1))
        elif kind == 'step':
            order, pc.calls, done = (number + 1, *row), [], True
            later[:] = [int(n) for n in v[1:]]
            pc.call(pc.read(pc.read(client, '<I') + STEP, '<I'), client, f32(float(v[0])))
            later.clear()
        elif kind == 'start':
            order, pc.calls, op = (number + 1, *row), [], pc.object('UUIAction_TdCreateGame')
            links = pc.alloc(0x58)
            pc.put(op, 'USequenceOp', 'OutputLinks', '<III', links, 2, 2)
            pc.write(op + 0x104, '<I', int(v[0]))
            pc.write(op + 0xEC, '<III', *pc.string(v[1][1:]))
            pc.write(op + 0xF8, '<III', *pc.string(v[2][1:]))
            pc.call(pc.read(pc.read(op, '<I') + 0x15C, '<I'), op)
        elif kind == 'before':
            pc.call(pc.read(pc.read(client, '<I') + OPEN, '<I'), client, scenes[int(v[0])], pc.player, pc.new('<I', 0))
        elif kind == 'update':
            over = pc.call(pc.read(pc.read(op, '<I') + 0x158, '<I'), op, 0) != 0
        else:
            if kind == 'text':
                data, count = pc.read(op + 0x108, '<II')
                mine = ["'" + (pc.text(data) if count else ''), *pc.calls]
            elif kind == 'over':
                flags = pc.read(op + 0x104, '<I')
                mine = [int(over), flags >> 1 & 1, flags >> 2 & 1, *(pc.read(links + 0x2C * i + 0x18, '<I') & 1 for i in (0, 1)), *pc.calls]
            elif kind == 'call':
                mine = pc.calls.pop(0) if pc.calls else ('-', 'nothing')
            elif kind == 'done':
                mine = (int(done), *pc.calls)
            elif kind == 'bound':
                mine = [int(done != 0), who(pc.read(provider + 0x68, '<I')), *pc.calls]
            elif kind == 'cursor_is':
                mine = [done, *pc.read(places, '<ii')]
            elif kind == 'by':
                opened = pc.read(by + 0xE8, '<I') if order[1] == 'open_by' else 0
                mine = [who(opened), *(pc.read(links + 0x2C * i + 0x18, '<I') & 1 for i in (0, 1)), pc.read(by + 0xD4, '<I'), *pc.calls]
            elif kind == 'disk_is':
                mine = [who(pc.read(client + DISK, '<I'))]
            elif kind == 'flagged':
                mine = [sum((pc.read(at + 0x1E4, '<I') & flag != 0) << k for k, flag in enumerate(FLAGS)) for at in scenes]
            elif kind == 'stack':
                data, count = pc.read(client + 0xF8, '<II')
                mine = [who(pc.read(data + 4 * i, '<I')) for i in range(count)]
            else:
                keys = pc.read(pc.interaction + pc.offset('UUIInteraction', 'bProcessInput'), '<I') & 1
                mine = [keys, *(int(pc.call(IS_ACTIVE, client, f) != 0) for f in (1, 2, 4, 0x20)), pc.call(CAN_UNPAUSE, client)]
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
