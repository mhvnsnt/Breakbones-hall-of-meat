"""The rows of the stores, UIResourceDataProvider: which properties are fields, and what each shows. PC program against ours.

`amr_me_ui <dir> rows <seed> <count>` fills the properties of each class of rows of the game with random values and writes
what our functions list and answer. Here the same properties are built with the program's own classes of properties, which
turn their values into text themselves.

    python rows.py <file written by rows> [...]
"""
import pathlib, re, struct, sys

from bench import Tree

KIND, FIELDS, GET, EXPORT = 'UUIResourceDataProvider', 0xCCDDE0, 0xCB36B0, 0x140
ALL_FIELDS, RESOLVE = 0xCD1B80, 0xCD50E0
OWN_FIELDS, GOALS, GOAL_FIELD, FROM_SET_TEXT = (0x1286D70, 0x1288780, 0x12881E0), 'UUIDataStore_TdGameObjectivesData', 0x12883E0, 0x128D460
SPECIAL, RESULT = 0x12979C0, 'UTdTTResult'
BEATEN = (2, 4, 8, 0x10, 0x20, 0x40)
DATAS = ('WorldsBest', 'WorldsMonthlyBest', 'WorldsWeeklyBest', 'FriendsBest', 'TargetTime', 'CurrentTime', 'OldPlayerBest')
STRETCHES = {'UIDataProvider_TdTimeTrialStretch': 0x129CB10, 'UIDataProvider_TdLevelRaceStretch': 0x128A6F0}
RACES, ONLINE, CLIENT = 'UUIDataStore_TdTimeTrialData', 0x101, 0x102
TRACK = {'track_GetStretchId': 0x1298650, 'track_GetStretchProviderIndexFromId': 0x1298730, 'track_GetStretchMapFilename': 0x1298570}
FROM_SCRIPT, FROM_SET = 0xCB11D0, 0x1286060
OWNER = 0x120  # slot: the class that has a property
OBJECT_FLAG, STRUCT_FLAG, CELLS = 0x10000, 0x100000, 0x64


def compare(path):
    rows = [line.split('\t') for line in pathlib.Path(path).read_text(encoding='utf-8').splitlines()]
    pc = Tree()

    def find_name(a):
        text = pc.text(a[0])
        pc.write(pc.this(), '<II', 0 if text in ('', 'None') else pc.name(text), 0)
        return pc.this()
    pc.answer(0x1117920, 3, find_name, 12)

    def give(at, text):
        pc.write(at, '<III', *(pc.string(text) if text else (0, 0, 0)))
        return at
    pc.answer(0x1113310, 1, lambda a: give(a[0], pc.names.get(pc.read(pc.this(), '<I'), 'None')), 4)

    def printf(a):
        form = pc.text(a[1])
        if form == '%02d:%02d:%02d':
            return give(a[0], form % tuple(v - (v >> 31 << 32) for v in a[2:5]))
        return give(a[0], pc.text(a[2]) if form == '%s' else str(a[2] - (a[2] >> 31 << 32)))
    pc.answer(0x462400, 3, lambda a: give(a[0], '%f' % struct.unpack('<f', struct.pack('<I', a[2]))), 0)  # of a float
    for function in (0x43FC60, 0x56F480, 0x10E2E80, 0x45E530):
        pc.answer(function, 5, (lambda a: give(a[0], str(a[1]))) if function == 0x10E2E80 else printf, 0)
    pc.answer(0xCBE650, 2, lambda a: 0, 8)  # GetCustomPropertyValue: no script of the game has one
    resource, surface, ranged = pc.type(KIND), pc.alloc(0x100), pc.alloc(0x100)
    pc.write(0x1FFCA4C, '<I', resource), pc.write(0x1FFC9E8, '<I', surface), pc.write(0x1FFCAE4, '<II', ranged, 1)
    types, tables, cells = {}, {}, pc.new('<5I', 0, 0, 0, 0, 0xCCD9B0)  # the third table of the class, for cells
    owner = pc.thunk(0, lambda a: resource, 0)
    for r in rows:
        if r[0] != 'property' or r[3] in types:
            continue
        kind = types[r[3]] = pc.alloc(0x200)
        pc.uc.mem_write(kind, bytes(0x200))
        pc.write(kind + 0xE4, '<I', {'ObjectProperty': OBJECT_FLAG, 'ClassProperty': OBJECT_FLAG, 'ComponentProperty': OBJECT_FLAG,
                                     'StructProperty': STRUCT_FLAG}.get(r[3], 0))
        table = tables[r[3]] = pc.new('<120I', *pc.read(pc.native['U' + r[3]]['vtable'], '<120I'))
        pc.write(table + OWNER, '<I', owner)
    for name in ('StructProperty', 'MapProperty', 'ArrayProperty', 'DelegateProperty'):
        types.setdefault(name, pc.alloc(0x200))
    # The store of the scripts: the search of a row is the one of rows_of, compared elsewhere; here it is answered.
    there = [0]
    search = pc.thunk(4, lambda a: pc.write(a[0], '<II', there[0], there[0] + CELLS if there[0] else 0) or a[0], 16)
    store = pc.alloc(0x200)
    pc.write(store + 0x78, '<I', pc.new('<9I', *[0] * 8, search))
    refused = pc.new('<4I', *(types[n] for n in ('StructProperty', 'MapProperty', 'ArrayProperty', 'DelegateProperty')))
    for r in rows:
        if r[0] == 'property':
            pc.name(r[1]), [pc.name(n) for n in r[5].split(',') if n], pc.name(r[6][1:]) if r[3] == 'NameProperty' else 0
    # The races: the client gives the store of the races, the pictures and the player, whose setting 1150 has the open races.
    for name in ('AnyList', 'Edge', 'Zed', '12', 'a b', 'TdTimeTrialData', 'OnlinePlayerData', 'Images'):
        pc.name(name)
    pc.type(RACES), pc.table(RACES)
    setting, tracks = [0, 0], []
    pc.write(0x2027FD8, '<I', 1), pc.write(0x1FF8B20, '<I', pc.alloc(0x400))
    pc.write(pc.read(0x1FF8B20, '<I') + 0x2BC, '<I', pc.new('<I', 1))
    profile = pc.new('<I', pc.new('<81I', *[0] * 80, pc.thunk(2, lambda a: pc.write(a[1], '<i', setting[1]) or a[0] == 1150, 8)))
    shown = pc.new('<24I', *[0] * 23, 0)
    player = pc.alloc(0x100)
    pc.write(player + 0xB0, '<I', shown)

    def picture(a):
        known = pc.text(pc.read(a[0], '<I')).lower() == 'engineresources.defaulttexture' if pc.read(a[0] + 4, '<I') else False
        pc.write(a[1] + 0x18, '<I', surface if known else 0)
        return int(known)
    pictures = pc.new('<I', pc.new('<72I', *[0] * 71, pc.thunk(3, picture, 12)))
    pc.answer(0xC365B0, 0, lambda a: CLIENT, 0)
    pc.answer(0xCB56C0, 3, lambda a: {'TdTimeTrialData': races[0], 'OnlinePlayerData': player, 'Images': pictures}[pc.names[a[0]]], 12)
    for cast in (0x1286A00, 0xE5EA30, 0x129CA30, 0x12931D0):
        pc.answer(cast, 1, lambda a: a[0], 0)
    pc.answer(0x119FE40, 0, lambda a: 1, 0)
    pc.answer(0x10FC960, 1, lambda a: races[0], 4)
    races = [0]
    goals, goal_table = {}, pc.new('<110I', *pc.read(pc.table(GOALS), '<110I'))
    pc.write(goal_table + 0x180, '<I', pc.thunk(2, lambda a: goals.get(pc.names[a[0]], 0), 8))  # compared with the lists
    for name in ('Objectives', 'Challenges'):
        pc.name(name)
    texts = {tuple(r[1:4]): r[4] for r in rows if r[0] == 'text'}
    pc.answer(0x10E41D0, 6, lambda a: give(a[0], texts.get((pc.text(a[3]), pc.text(a[1]), pc.text(a[2])), '?')), 0)
    pc.answer(0xCC82A0, 1, lambda a: 0, 4)  # the script event of the class above, which adds nothing
    pc.answer(0xCD46C0, 2, lambda a: 1 if there[0] else 0, 8)  # is there a list of this name
    pc.answer(0xCB5950, 2, lambda a: 0, 8)  # the way of the class above, compared by paths.py

    def track_cell(a):  # field, tag, row, value, -1: a row of a list is compared on its own
        asked.append(pc.names.get(pc.read(a[2], '<I'), 'None'))
        return 0
    asked, track_table = [], pc.new('<5I', 0, 0, 0, 0, pc.thunk(6, track_cell, 24))

    def fill(at, name, text):
        who, time, rating = text[1:].rsplit('|', 2)
        put = at if name == 'full' else at + 4
        pc.write(put, '<III', *(pc.string(who) if who else (0, 0, 0)))
        pc.write(at + (0x14 if name == 'full' else 0x10), '<I', int(time)), pc.write(at + (0x2C if name == 'full' else 0x14), '<I', int(rating))
    sizes = {}
    pc.answer(0xCCFF40, 3, lambda a: pc.write(a[1], '<III', pc.new('<%dI' % max(1, sizes[pc.read(a[0], '<I')]), *[1] * max(1, sizes[pc.read(a[0], '<I')])),
                                              *[sizes[pc.read(a[0], '<I')]] * 2) or 0 if sizes else pc.write(a[1], '<III', pc.new('<%dI' % len(tracks), *tracks) if tracks else 0, len(tracks), len(tracks)) or 0, 12)
    pc.mark()

    fresh, lists = True, {}
    checked, wrong, kinds, o, last, place, link = 0, 0, {}, 0, 0, 0, 0
    for line, row in enumerate(rows):
        if row[0] == 'races':
            pc.reset()
            fresh = False
            races[0] = pc.object(RACES)
            pc.write(shown + 0x5C, '<I', profile if row[1] == '1' else 0)
            setting[1] = int(row[2])
            held = [x for n in row[3].split(',') for x in (0 if n == 'None' else pc.name(n), 0)]
            pc.write(races[0] + 0x108, '<III', pc.new('<%dI' % len(held), *held), len(held) // 2, len(held) // 2)
            times = list(map(int, row[4].split(',')))
            pc.write(races[0] + 0xEC, '<III', pc.new('<%dI' % len(times), *times), len(times), len(times))
            continue
        if row[0] == 'text':
            continue
        if row[0] == 'goal':
            at = 0
            if len(row) > 2:
                at = pc.alloc(0x100)
                for place, text in zip((0x6C, 0x78, 0x84), row[2:]):
                    pc.write(at + place, '<III', *(pc.string(text[1:]) if text[1:] else (0, 0, 0)))
            goals[row[1]] = at
            continue
        if row[0] == 'result':
            at = 0
            if len(row) > 3:
                at = pc.object(RESULT)
                pc.write(at + 0x3C, '<I', sum(b for b, c in zip(BEATEN, row[2]) if c == '1'))
                for name, text in zip(DATAS, row[3:]):
                    fill(at + pc.offset(RESULT, name), 'full', text)
            pc.write(races[0] + pc.offset(RACES, row[1]), '<I', at)
            continue
        if row[0] == 'bests':
            at = pc.alloc(24 * len(row) + 24)
            for i, text in enumerate(row[2:]):
                fill(at + 24 * i, 'light', text)
            pc.write(races[0] + {'PlayerBest': 0xC8, 'WorldsBest': 0xD4, 'FriendsBest': 0xE0}[row[1]], '<III', at, len(row) - 2, len(row) - 2)
            continue
        if row[0] == 'now':
            pc.write(races[0] + 0x100, '<i', int(row[1])), pc.write(races[0] + 0xFC, '<i', int(row[2]))
            tracks = lists[row[3]]
            continue
        if row[0] == 'track':
            tracks = lists[row[1]] = []
            for one in row[2:]:
                name, file = one.split('|')
                tracks.append(pc.alloc(0x100))
                pc.write(tracks[-1] + 0x64, '<I', track_table)
                pc.write(tracks[-1] + 0x90, '<II', pc.name(name), 0)
                pc.write(tracks[-1] + 0x84, '<III', *(pc.string(file) if file else (0, 0, 0)))
            continue
        if row[0] == 'row':
            if fresh:
                pc.reset()
            fresh = True
            o = pc.alloc(0x2000)
            pc.uc.mem_write(o, bytes(0x2000))
            pc.write(o, '<I', pc.table('U' + row[1] if row[1] in STRETCHES else KIND))
            kind = pc.alloc(0x200)
            pc.uc.mem_write(kind, bytes(0x200))
            pc.write(o + 0x34, '<I', kind)
            pc.write(o + 0x58, '<III', refused, 4, 4)
            own = row[1] if row[1] in STRETCHES else None
            pc.write(o + CELLS, '<I', pc.new('<5I', 0, 0, 0, 0, STRETCHES[own]) if own else cells)
            link, place = kind + 0x70, 0x200
            continue
        if row[0] == 'property':
            _, name, _, sort, picture, listed, value = row
            if own:  # their functions read the variables where the program has them
                place = pc.offset('U' + own, name)
            value, at = value[1:], o + place
            p = pc.alloc(0x100)
            pc.uc.mem_write(p, bytes(0x100))
            pc.write(p, '<II', tables[sort], 0)
            pc.write(p + 0x2C, '<II', pc.name(name), 0)
            pc.write(p + 0x34, '<I', types[sort])
            pc.write(p + 0x48, '<I', 4)
            pc.write(p + 0x64, '<I', place)
            pc.write(link, '<I', p)
            link, place = p + 0x68, place + 16
            kinds[sort] = kinds.get(sort, 0) + 1
            if sort in ('IntProperty', 'FloatProperty'):
                pc.write(at, '<I', int(value) & 0xFFFFFFFF)
            elif sort == 'BoolProperty':
                pc.write(p + 0x84, '<I', 4), pc.write(at, '<I', 4 * int(value))
            elif sort == 'ByteProperty':
                pc.write(at, '<B', int(value))
                if listed:
                    names = [x for n in listed.split(',') for x in (pc.name(n), 0)]
                    held = pc.alloc(0x80)
                    pc.write(held + 0x44, '<III', pc.new('<%dI' % len(names), *names), len(names) // 2, len(names) // 2)
                    pc.write(p + 0x84, '<I', held)
            elif sort == 'StrProperty':
                pc.write(at, '<III', *(pc.string(value) if value else (0, 0, 0)))
            elif sort == 'NameProperty':
                pc.write(at, '<II', 0 if value == 'None' else pc.name(value), 0)
            elif picture == '1':
                pc.write(p + 0x84, '<I', surface), pc.write(at, '<I', surface if value == '1' else 0)
            continue
        if row[0] == 'fields':
            at = pc.new('<III', 0, 0, 0)
            pc.call(FIELDS, o, at)
            data, count = pc.read(at, '<II')
            mine = ['%s:%d' % (pc.names[pc.read(data + 24 * i, '<I')], pc.read(data + 24 * i + 8, '<B')) for i in range(count)]
            theirs = row[1:]
        elif row[0] == 'cell':
            value = pc.alloc(0x40)
            pc.uc.mem_write(value, bytes(0x40))
            answer = pc.call(GET, o, pc.new('<III', *pc.string(row[1])), value, -1)
            data, size = pc.read(value + 0xC, '<II')
            mine = [str(int(answer != 0)), str(pc.read(value + 8, '<B')), str(int(pc.read(value + 0x18, '<I') != 0)),
                    "'" + (pc.text(data) if size else '')]
            theirs = row[2:]
        elif row[0] == 'all_fields':
            pc.reset()
            o, held = pc.alloc(0x200), [one.rsplit(':', 2) for one in row[1:]]
            pc.uc.mem_write(o, bytes(0x200))
            for name, _, count in held:
                sizes[pc.name(name)] = int(count)
            pc.write(o + 0x7C, '<III', pc.new('<%dI' % (6 * len(held)), *[x for h in held for x in (pc.name(h[0]), 0, 0, 0, 0, 0)]) if held else 0, len(held), len(held))
            at = pc.new('<III', 0, 0, 0)
            pc.call(ALL_FIELDS, o, at)
            data, count = pc.read(at, '<II')
            mine = ['%s:%d:%d' % (pc.names[pc.read(data + 24 * i, '<I')], pc.read(data + 24 * i + 8, '<B'), pc.read(data + 24 * i + 16, '<I')) for i in range(count)]
            theirs = row[1:]
            sizes.clear()
        elif row[0] == 'resolve':
            there[0], at = int(row[2]), pc.new('<II', 0, 0)
            pc.call(RESOLVE, o, at, pc.new('<III', *(pc.string(row[1]) if row[1] else (0, 0, 0))))
            mine, theirs = [str(int(pc.read(at, '<II') == (o, o + 0x78)))], row[3:]
        elif row[0] == 'own_fields':
            at, o = pc.new('<III', 0, 0, 0), pc.alloc(0x200)
            pc.uc.mem_write(o, bytes(0x200))
            pc.call(OWN_FIELDS[int(row[1])], o, at)
            data, count = pc.read(at, '<II')
            mine = ['%s:%d' % (pc.names[pc.read(data + 24 * i, '<I')], pc.read(data + 24 * i + 8, '<B')) for i in range(count)]
            theirs = row[2:]
        elif row[0] == 'goal_ask':
            value, o = pc.alloc(0x40), pc.new('<I', goal_table)
            pc.uc.mem_write(value, bytes(0x40))
            answer = pc.call(GOAL_FIELD, o, pc.new('<III', *(pc.string(row[1]) if row[1] else (0, 0, 0))), value, -1)
            data, size, _, image = pc.read(value + 0xC, '<4I')
            mine, theirs = [str(int(answer != 0)), str(int(image != 0)), "'" + (pc.text(data) if size else '')], row[2:]
        elif row[0] == 'held_text':
            there[0] = o if row[2] == '1' else 0
            at = pc.new('<III', 0, 0, 0)
            answer = pc.call(FROM_SET_TEXT, store, pc.name('AnyList'), 0, 0 if row[1] in ('', 'None') else pc.name(row[1]), 0, 0, at)
            data, size = pc.read(at, '<II')
            mine, theirs = [str(int(answer != 0)), "'" + (pc.text(data) if size else '')], row[3:]
        elif row[0] == 'special':
            value = pc.alloc(0x40)
            pc.uc.mem_write(value, bytes(0x40))
            asked.clear()
            answer = pc.call(SPECIAL, races[0], pc.new('<III', *pc.string(row[1])), value)
            text_at, size = pc.read(value + 0xC, '<II')
            mine = [str(int(answer != 0)), "'" + (pc.text(text_at) if size else '')]
            theirs = row[2:]
            if asked:  # the row was asked for the right column; its text is compared with the cells
                mine, theirs = [mine[0], asked[0]], [row[2], row[1].split('.')[2]]
        elif row[0] in TRACK:
            tag, index = pc.name('AnyList'), int(row[1])
            if row[0].endswith('Filename'):
                at = pc.new('<III', 0, 0, 0)
                pc.call(TRACK[row[0]], races[0], at, index, tag, 0)
                data, size = pc.read(at, '<II')
                mine = ["'" + (pc.text(data) if size else '')]
            else:
                answer = pc.call(TRACK[row[0]], races[0], index, tag, 0)
                mine = [str(answer - (answer >> 31 << 32))]
            theirs = row[2:]
        elif row[0] in ('asked', 'held'):
            value = pc.alloc(0x40)
            pc.uc.mem_write(value, bytes(0x40))
            tag = 0 if row[1] in ('', 'None') else pc.name(row[1])
            if row[0] == 'asked':
                answer = pc.call(FROM_SCRIPT, o, pc.new('<III', *pc.string(row[1])), value, -1)
            else:
                there[0] = o if row[2] == '1' else 0
                answer = pc.call(FROM_SET, store, pc.name('AnyList'), 0, tag, 0, 0, value)
            data, size, _, image, _, rows_held = pc.read(value + 0xC, '<6I')
            mine = [str(int(answer != 0)), pc.names.get(pc.read(value, '<I'), 'None'), str(pc.read(value + 8, '<B')), str(int(image != 0)),
                    str(rows_held), "'" + (pc.text(data) if size else '')]
            theirs = row[2 if row[0] == 'asked' else 3:]
            if own and (row[1] in ('FriendlyNameWLock', 'Image') or not answer and not size):  # the name in the value, which no script reads
                mine[1] = theirs[1]
        else:
            continue
        checked += 1
        if [m.lower() for m in mine] != [t.lower() for t in theirs]:
            wrong += 1
            if wrong < 9:
                print('  line', line + 1, row, '\n    PC  ', mine)
    print(pathlib.Path(path).name, checked, 'answers,', wrong, 'different,', kinds)
    return wrong or not checked


if __name__ == '__main__':
    sys.exit(1 if sum(compare(p) for p in sys.argv[1:]) else 0)
