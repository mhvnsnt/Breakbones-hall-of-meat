"""What the interface asks about the game around it: the PC program against ours.

    amr_me_ui <dir> game <seed> <count> > file ; python game.py file [...]

The tick of the load indicator 0x0129f3c0, which gives the player back when no level is on its way (0x011c32e0), the
player's controller for a scene 0x0129ee40 and for a widget 0x0129d590, the level for both, 0x00c55890 and 0x0129d1b0,
the level for an operation and for the engine, 0x00e06650 and 0x00afd290, the services and the files, 0x00ec6650 and
0x01198700, whether the player is signed in, 0x011cdb10, the wish of a widget to have its text laid out again 0x00c55ee0, and what a
scene says of its own places, 0x00c7c250 and 0x00c7c270.

    me_menus_play title <data> <save> <folders> 150 cross 90 events:<seed>:<count> > file

The events of a level that the interface calls, in the running main menu: by a scene 0x0129ed00 and by an action
0x00e6e900. The search for the events in the sequences 0x00e348b0 is the one of the engine: here it gives them all.
The step that all scenes share has a bench of its own (stack.py).
"""
import pathlib, sys

from bench import ENGINE, PROCESS_EVENT, Tree

TICK, STEP = 0x129F3C0, 0x129EAE0
PLAYER_OF_SCENE, PLAYER_OF_WIDGET, LEVEL_OF_SCENE, LEVEL_OF_WIDGET = 0x129EE40, 0x129D590, 0xC55890, 0x129D1B0
WORLD, SIGNED_IN = 0x1FFBCA4, 0x11CDB10
EVENT_OF_SCENE, EVENT_OF_ACTION, OWNER_OF_ACTION = 0x129ED00, 0xE6E900, 0xE6CE00
GAME_SEQUENCE, ROOT, FIND_EVENTS = 0xEEDB40, 0xE331D0, 0xE348B0
CHECK_ACTIVATE, LINK = 0x180, 0x2C  # a slot, and the size of a link
CONTROLLER, SCENE = 'ATdPlayerController', 'UTdUIScene_LoadIndicator'
FORMATTING, FACES_DONE, FACE_DONE = 0x194, 0x1C4, 0x1C8  # slots
TAKE_FOR_WIDGET, TAKE_FOR_SCENE, NAME_TEXT, FIND_NAME = 0x129D680, 0x129F5A0, 0x42E730, 0x1117920
WIDGET_CLASS = 0x1FFC8C8  # where the program keeps UIObject
MAP_NAME, FILE_OF_LEVEL, FIND_TEXT = 0xB8B680, 0xB8B540, 0x1A8B834
EVENT_CLASS, OWN_EVENTS = 0x1FFD7D0, 0xE6A4F0
REFRESH, REFRESH_SCENE, GET_CHILDREN, NO_SCENES = 0x1DC, 0xC64870, 0xC62FB0, 0x11E6700
# Script functions of one line: they take the stack of the script, and leave their answer at the second address.
LEVEL_OF_OPERATION, LEVEL_OF_ENGINE, SERVICE, FILES = 0xE06650, 0xAFD290, 0xEC6650, 0x1198700
FILES_KEPT = 0x20553D0
IS_GAME_ENGINE, GAME_ENGINE = 0x409880, 0x1FF8B20
FLAGS = ('bShouldBeLoaded', 'bHasLoadRequestPending', 'bHasUnloadRequestPending', 'bIsVisible')


def compare(path):
    rows = [line.split('\t') for line in pathlib.Path(path).read_text(encoding='utf-8').splitlines()]
    pc = Tree()
    pc.answer(STEP, 1, lambda a: 0, 4)
    scene, widget, controller, hud = pc.object(SCENE), pc.object('UTdUIObject'), pc.object(CONTROLLER), pc.object('ATdHUD')
    info, level = pc.object('AWorldInfo'), pc.object('ULevelStreamingKismet')
    heard = []

    def notify(a):
        if pc.this() == hud:
            access, kind = pc.read(a[1], '<IB')
            heard.append(['heard', str(access & 1), str(kind)])
        return 0
    table = pc.new('<220I', *pc.read(pc.read(hud, '<I'), '<220I'))
    pc.write(table + PROCESS_EVENT, '<I', pc.thunk(3, notify, 12))
    pc.write(hud, '<I', table)
    pc.put(controller, CONTROLLER, 'myHUD', '<I', hud)
    pc.array(info, 'AWorldInfo', 'StreamingLevels', [level])
    world = pc.alloc(0x100)
    pc.write(world + 0x50, '<I', pc.alloc(0x100))
    pc.write(pc.read(world + 0x50, '<I') + 0x3C, '<I', pc.new('<I', info))
    engine = pc.read(ENGINE, '<I')
    service, files = pc.object('UObject'), pc.object('UObject')
    names = {0: 'none', controller: 'controller', info: 'info', service: 'service', files: 'files'}
    operation = pc.object('USeqAct_Latent')
    pc.write(GAME_ENGINE, '<I', engine)
    pc.answer(IS_GAME_ENGINE, 1, lambda a: a[0], 0)

    def script(address):
        frame, answer = pc.alloc(0x40), pc.new('<I', 0x5A5A5A5A)
        pc.write(frame + 0xC, '<I', pc.new('<8B', *[0x16] * 8))
        pc.call(address, engine, frame, answer)
        return pc.read(answer, '<I')

    def flag(at, kind, field, on):
        for f in kind_fields(pc, kind):
            for part in f[4].split():
                if part.split(':')[0] == field:
                    now, bit = pc.read(at + f[0], '<I'), 1 << int(part.split(':')[1])
                    pc.write(at + f[0], '<I', now | bit if on else now & ~bit)
                    return
        raise KeyError(field)

    asked, checked, wrong, order = {}, 0, 0, None
    for line, row in enumerate(rows):
        if row[0] == 'round':
            order, v = row[1:], [int(x) for x in row[1:]]
            pc.write(WORLD, '<I', world if v[0] else 0)
            for name, on in zip(FLAGS, v[1:5]):
                flag(level, 'ULevelStreamingKismet', name, on)
            flag(scene, SCENE, 'bIsLoadingLevel', v[5])
            pc.put(scene, SCENE, 'PlayerController', '<I', controller if v[6] else 0)
            pc.put(pc.player, 'UPlayer', 'Actor', '<I', controller if v[7] else 0)
            pc.put(scene, 'UUIScene', 'PlayerOwner', '<I', pc.player if v[8] else 0)
            pc.write(engine + 0x2C0, '<I', v[8])
            heard.clear()
            if v[0] or not (v[5] and v[6]):  # no level: a player cannot be there
                pc.call(TICK, scene, 0.03)
            index = v[9]
            asked = {'scene player': (PLAYER_OF_SCENE, scene, index), 'widget player': (PLAYER_OF_WIDGET, widget, min(index, 0)),
                     'scene level': (LEVEL_OF_SCENE, scene), 'widget level': (LEVEL_OF_WIDGET, widget),
                     'operation level': (LEVEL_OF_OPERATION, operation)}
            asked_script = {'engine level': LEVEL_OF_ENGINE, 'service': SERVICE, 'files': FILES}
            ours = []
        elif row[0] == 'heard':
            ours.append(row)
        elif row[0] == 'ticked':
            if v[0] or not (v[5] and v[6]):
                checked += 1
                if ours != heard:
                    wrong += 1
                    if wrong < 9:
                        print('  line', line + 1, order, 'ours', ours, 'PC', heard)
        elif row[0] == 'marks':
            flag(scene, 'UUIScene', 'bUpdateScenePositions', int(row[1]))
            flag(scene, 'UUIScene', 'bRefreshStringFormatting', 0)
            pc.put(widget, 'UUIObject', 'OwnerScene', '<I', scene if int(row[2]) else 0)
            slot = lambda at, n: pc.read(pc.read(at, '<I') + n, '<I')
            pc.call(slot(widget, FORMATTING), widget)
            done, count = pc.call(slot(scene, FACE_DONE), scene, 0), pc.call(slot(scene, FACES_DONE), scene)
            told = pc.read(scene + pc.offset('UUIScene', 'bUpdateDockingStack'), '<I') >> 5 & 1
            checked += 1
            if [str(done), str(told)] != row[3:] or count != 4 * done:
                wrong += 1
                if wrong < 9:
                    print('  line', line + 1, row, 'PC', done, count, told)
        elif row[0] == 'services':
            pc.write(engine + 0x458, '<I', service if int(row[1]) else 0)
            pc.write(FILES_KEPT, '<I', files if int(row[2]) else 0)
        elif row[0] == 'answer':
            if row[1] in ('scene level', 'engine level') and not v[0]:
                continue  # the PC reads through nothing there
            checked += 1
            found = script(asked_script[row[1]]) if row[1] in asked_script else pc.call(*asked[row[1]])
            answer = names.get(found, 'other')
            if answer != row[2]:
                wrong += 1
                if wrong < 9:
                    print('  line', line + 1, order, row[1], 'ours', row[2], 'PC', answer)
    more = events(pc, [row for row in rows if row[0] in ('events', 'raise', 'raised')])
    checked, wrong = checked + more[0], wrong + more[1]
    more = takers(pc, [row for row in rows if row[0] in ('taker', 'holds', 'child', 'before', 'took', 'below')])
    checked, wrong = checked + more[0], wrong + more[1]
    apart = 0
    for row in rows:
        if row[0] == 'kept':  # what a package leaves apart, the start puts below
            checked += 1
            apart += int(row[4])
    if any(row[0] == 'map' for row in rows):
        named = [r[1:] for r in rows if r[0] == 'map']
        pc.answer(FILE_OF_LEVEL, 1, lambda a: pc.write(a[0], '<III', *pc.string(file[1:])) or a[0], 4)

        def dash(a):
            at = pc.text(a[0]).find(pc.text(a[1]))
            return a[0] + 2 * at if at >= 0 else 0
        pc.write(FIND_TEXT, '<I', pc.thunk(2, dash, 0))
        for file, title, prefix, ours in named:
            pc.put(info, 'AWorldInfo', 'Title', '<III', *pc.string(title[1:]))
            answer = pc.alloc(16)
            pc.call(MAP_NAME, info, answer, int(prefix))
            data, count = pc.read(answer, '<II')
            checked += 1
            if "'" + (pc.text(data) if count else '') != ours:
                wrong += 1
                print('  map', file, title, prefix, 'ours', ours, 'PC', pc.text(data) if count else '')
    more = chains(pc)
    checked, wrong = checked + more[0], wrong + more[1]
    signed = [pc.call(SIGNED_IN, 0, pad) for pad in range(4)]
    checked, wrong = checked + 4, wrong + sum(s != 1 for s in signed)
    print(pathlib.Path(path).name, checked, 'values,', wrong, 'different,', sum(r[0] == 'heard' for r in rows), 'told the player')
    return wrong or not checked


def takers(pc, rows):
    """Script variables that take the widgets of their names, 0x0129d680 for a widget and 0x0129f5a0 for a scene."""
    checked = wrong = moved = 0
    if not rows:
        return 0, 0
    kind_of_property = pc.alloc(0x200)
    pc.write(kind_of_property + 0xE4, '<I', 0x10000)

    def copy(a):
        pc.write(a[0], '<I', pc.read(a[1], '<I'))
        return 0
    table = pc.alloc(0x200)
    pc.write(table + 0x154, '<I', pc.thunk(5, copy, 20))
    pc.answer(NAME_TEXT, 1, lambda a: pc.write(a[0], '<III', *pc.string(pc.names[pc.read(pc.this() + 0x2C, '<I')])) or a[0], 4)
    pc.answer(FIND_NAME, 3, lambda a: pc.write(pc.this(), '<II', pc.name(pc.text(a[0])), 0) or pc.this(), 12)
    classes = {}

    def type_of(chain):
        first, _, rest = chain.partition(',')
        if first not in classes:
            classes[first] = pc.alloc(0x200)
            pc.write(classes[first] + 0x3C, '<I', type_of(rest) if rest else 0)
        return classes[first]
    static = pc.read(WIDGET_CLASS, '<I') or pc.type('UUIObject')
    pc.write(WIDGET_CLASS, '<I', static)
    classes['UIObject'] = static
    for row in rows:
        v = row[1:]
        if row[0] == 'taker':
            kind, deep, name = v
            holds, things, kids = [], {}, {}
            at = things[1] = pc.object(kind)
            slots = pc.alloc(4 * 256)
        elif row[0] == 'holds':
            holds.append(v)
        elif row[0] == 'child':
            # A real widget with its real table; only its class is ours.
            things[int(v[0])] = child = pc.object('UUIObject')
            pc.write(child + 0x34, '<I', type_of(v[3]))
            pc.put(child, 'UUIObject', 'WidgetTag', '<II', pc.name(v[2]), 0)
            pc.write(child + 0x28, '<I', at)
            kids.setdefault(int(v[1]), []).append(child)
        elif row[0] == 'before':
            for above, mine in kids.items():
                pc.array(things[above], 'UUIScreenObject', 'Children', mine)
            real, above, place = pc.alloc(0x200), 0, slots
            pc.write(real, '<I', pc.new('<100I', *[pc.thunk(0, lambda a: 0, 0)] * 100))
            count = 0
            for prop, flags, dim, chain in reversed(holds):
                p = pc.alloc(0x100)
                count += int(dim)
                pc.write(p, '<I', table)
                pc.write(p + 0x2C, '<II', pc.name(prop), 0)
                pc.write(p + 0x34, '<I', kind_of_property)
                pc.write(p + 0x40, '<III', above, int(dim), 4)
                pc.write(p + 0x4C, '<Q', int(flags))
                pc.write(p + 0x64, '<I', slots - at + 4 * (len(v) - count))
                pc.write(p + 0x84, '<I', type_of(chain))
                above = p
            pc.write(real + 0x4C, '<I', above)
            pc.write(at + 0x34, '<I', real)
            for i, x in enumerate(v):
                pc.write(slots + 4 * i, '<I', things.get(int(x), 0))
        elif row[0] == 'below':
            if kind == 'UTdUIObject':
                mine = [str(next((k for k, t in things.items() if t == x), 0)) for x in pc.items(at, 'Children')]
                checked += 1
                moved += mine != [str(next(k for k, t in things.items() if t == x)) for x in kids.get(1, [])]
                if mine != v:
                    wrong += 1
                    print('  below', name, 'ours', v, 'PC', mine)
        else:
            if kind == 'UTdUIScene' and int(deep):
                pc.call(TAKE_FOR_SCENE, at)
            elif kind == 'UTdUIObject':
                pc.call(TAKE_FOR_WIDGET, 0, at)
            else:
                continue
            mine = [str(next((k for k, t in things.items() if t == x), 0)) for x in pc.read(slots, '<%dI' % len(v))] if v else []
            checked += 1
            if mine != v:
                wrong += 1
                if wrong < 9:
                    print('  taker', name, 'ours', v, 'PC', mine)
    print('  widgets put below another by its fields:', moved)
    return checked, wrong


def chains(pc):
    """Functions that only hand on to others: the text of every widget below a scene 0x00c64870, in the order in which the
    program lists them, whether the list of scenes is empty 0x011e6700, and the events of a sequence 0x00e6a4f0."""
    scene, told = pc.object('UUIScene'), []
    table = pc.new('<220I', *pc.read(pc.read(pc.object('UUIObject'), '<I'), '<220I'))
    pc.write(table + REFRESH, '<I', pc.thunk(0, lambda a: told.append(pc.this()) or 0, 0))
    widgets = [pc.object('UUIObject') for _ in range(9)]
    for at in widgets:
        pc.write(at, '<I', table)
    # 0 (1 (4 5) 2 3 (6 (7 8)))
    for above, mine in ((scene, [0, 1, 2, 3]), (widgets[1], [4, 5]), (widgets[3], [6]), (widgets[6], [7, 8])):
        pc.array(above, 'UUIScreenObject', 'Children', [widgets[i] for i in mine])
    pc.call(REFRESH_SCENE, scene)
    listed = pc.alloc(16)
    pc.call(GET_CHILDREN, scene, listed, 1, 0)
    data, count = pc.read(listed, '<II')
    wrong = int(told != list(pc.read(data, '<%dI' % count)) or count != 9)
    client = pc.object('UTdGameUISceneClient')
    for scenes in ([], [scene], [scene, scene]):
        pc.array(client, 'UTdGameUISceneClient', 'ActiveScenes', scenes)
        wrong += int(pc.call(NO_SCENES, client) != (not scenes))
    # The events of a sequence: its own, in their order, none of a sequence inside.
    sequence, inside = pc.object('UUISequence'), pc.object('UUISequence')
    ops = [pc.object(k) for k in ('UUIEvent', 'UUIAction_ActivateLevelEvent', 'UUIEvent_ProcessInput', 'USeqVar_Int', 'UUIEvent')]
    pc.array(sequence, 'USequence', 'SequenceObjects', [*ops[:4], inside, ops[4]])
    pc.array(inside, 'USequence', 'SequenceObjects', [pc.object('UUIEvent')])
    pc.write(EVENT_CLASS, '<I', pc.type('UUIEvent'))
    pc.call(OWN_EVENTS, sequence)
    data, count = pc.read(sequence + pc.offset('UUISequence', 'UIEvents'), '<II')
    wrong += int(list(pc.read(data, '<%dI' % count)) != [ops[0], ops[2], ops[4]] if count else 1)
    if wrong:
        print('  chains', wrong, 'different', len(told), count)
    return 5, wrong


def events(pc, rows):
    if not rows:
        return 0, 0
    scene, action, info, player = pc.object('UTdUIScene'), pc.object('UUIAction_ActivateLevelEvent'), pc.object('AWorldInfo'), pc.object(CONTROLLER)
    world = pc.alloc(0x100)
    pc.write(world + 0x50, '<I', pc.alloc(0x100))
    pc.write(pc.read(world + 0x50, '<I') + 0x3C, '<I', pc.new('<I', info))
    pc.write(WORLD, '<I', world)
    pc.put(scene, 'UUIScene', 'PlayerOwner', '<I', pc.player)
    pc.put(pc.player, 'UPlayer', 'Actor', '<I', player)
    pc.answer(OWNER_OF_ACTION, 1, lambda a: scene, 0)
    pc.answer(GAME_SEQUENCE, 1, lambda a: 1, 0)
    pc.answer(ROOT, 1, lambda a: 1, 0)
    links = pc.alloc(2 * LINK)
    pc.write(action + pc.offset('USequenceOp', 'OutputLinks'), '<III', links, 2, 2)
    told, listed = [], []

    def find(a):
        pc.write(a[1], '<III', pc.new('<%dI' % len(listed), *listed), len(listed), len(listed))
        return 0
    pc.answer(FIND_EVENTS, 3, find, 12)

    def tell(a):
        told.append('%d %s' % (listed.index(pc.this()), 'player' if a[0] == info and a[1] == player else 'nobody'))
        return 1
    table = pc.new('<220I', *pc.read(pc.table('USeqEvent_RemoteEvent'), '<220I'))
    pc.write(table + CHECK_ACTIVATE, '<I', pc.thunk(5, tell, 20))
    pc.mark()
    checked = wrong = 0
    for row in rows:
        if row[0] == 'events':
            pc.reset()
            listed.clear()
            for one in row[1:]:
                name, on = one.rsplit(' ', 1)
                at = pc.object('USeqEvent_RemoteEvent')
                pc.write(at, '<I', table)
                pc.put(at, 'USeqEvent_RemoteEvent', 'EventName', '<II', pc.name(name.lower()), 0)
                pc.write(at + 0xDC, '<I', int(on))
                listed.append(at)
        elif row[0] == 'raise':
            told.clear()
            name = pc.name(row[2].lower())
            if row[1] == 'scene':
                answer = pc.call(EVENT_OF_SCENE, scene, name, 0)
            else:
                pc.put(action, 'UUIAction_ActivateLevelEvent', 'EventName', '<II', name, 0)
                for i in range(2):
                    pc.write(links + i * LINK + 0x18, '<I', 0)
                pc.call(EVENT_OF_ACTION, action)
                answer = sum((pc.read(links + i * LINK + 0x18, '<I') & 1) << i for i in range(2))
        else:
            checked += 1
            if [str(answer), *told] != row[1:]:
                wrong += 1
                if wrong < 9:
                    print('  events ours', row[1:], 'PC', answer, told)
    return checked, wrong


def kind_fields(pc, kind):
    while kind in pc.native:
        yield from pc.native[kind]['fields']
        kind = pc.native[kind].get('super')


if __name__ == '__main__':
    sys.exit(1 if sum(compare(p) for p in sys.argv[1:]) else 0)
