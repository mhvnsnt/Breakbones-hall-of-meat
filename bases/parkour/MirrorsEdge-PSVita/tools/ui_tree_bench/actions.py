"""The operations of the menus on settings, chapters and option buttons: the PC program against ours.

    amr_me_ui <dir> actions <seed> <count> > file ; python actions.py file [...]

Get, set and publish a value 0x00e6dc00, 0x00e6d9f0, 0x00e6d580 with the choice of the scene 0x00e617a0 and the save of
a whole scene 0x00c63f50, the data of a checkpoint and of a map 0x0127fc60, 0x0127fdd0 with the functions of the store
behind them, and the option button 0x012800b0, 0x01280c80. Then two questions of the scripts: the map of the menus 0x00c31e10 and a level on its
way 0x0129e780, and what three classes of scenes add to their tick 0x0129f0a0, 0x0126b4f0, 0x0129f530, the text
of a time 0x012d9ae0 and the films of a scene 0x0129ef20, 0x0129efe0, 0x0129f200, 0x0129e740. The variables that feed them, 0x00e0e240 and 0x00e0e300. What they write, ask and raise must be the same.
Left out: the markup of a cell, which no package of the game uses.
"""
import pathlib, re, struct, sys

from bench import ENGINE, FIND_FUNCTION, Tree

FORMAT_TIME, SCENE_CLIENT_STORES, FIND_STORE, ROWS_OF, FIND_NAME = 0x12D9E80, 0xC365B0, 0xCB56C0, 0xCCFF40, 0x1117920
FIND_PROPERTY = 0xE0C430
INTERFACE, FIND_FUNCTION_OR_NONE = 0x110E500, 0x1109010
OUT = 0x2C
TO_WHOLE, TO_REAL, PRINT_REAL, PATH_NAME, FIND_OBJECT, DEFAULT_OBJECT = 0x1A8B7CC, 0x1A8B7A0, 0x462400, 0x1107680, 0x5AFF10, 0x10FC960
IS_MENU_LEVEL, MENU_MAP, LAST_MAP, IS_STREAMING, WORLD_INFO = 0xC31E10, 0x1FFB0D0, 0x3CC, 0x129E780, 0xB822C0
GAME_SCENE_TICK, COMMAND_LINE, IN_COMMAND_LINE, SCENE_TICK, CLOSE, PLAY_MOVIE = 0x129EAE0, 0x10DE150, 0x10DF4F0, 0x228, 0x114, 0x270

PRINTF, TIME_TEXT, FILM_PLAYER = 0x45E530, 0x12D9AE0, 0x1F978CC
CREDITS_START, CREDITS_RENDER, SCENE_RENDER, SCENE_PRE_RENDER = 0x1278250, 0x1277A30, 0xC5F770, 0xC5A7D0
PRINTFS, LOCALIZE, TEXT_SIZE, DRAW_TEXT = (0x43FC60, 0x4507F0, 0x45E530), 0x10E41D0, 0xCAC1F0, 0xC3D510
FROM_ANSI, PAD_OF = 0x412520, 0xC30B00
TO_NUMBER, FIND_TEXT, WORLD, GET_POSITION, GET_BOUNDS = 0x1A8B7CC, 0x1A8B834, 0x1FFBCA4, 0xC73DB0, 0xC54F40


def compare(path):
    rows = [line.split('\t') for line in pathlib.Path(path).read_text(encoding='utf-8').splitlines()]
    pc = Tree()
    maps, checked, wrong, order, done, store = [], 0, 0, None, set(), 0
    now = {}

    heard, client, films, roll = [], 0, 0, 0

    def field_of(kind, name):
        """Where a field is, and its bit when it is a flag."""
        while kind:
            for f in pc.native[kind]['fields']:
                for part in f[4].split():
                    if part.split(':')[0] == name:
                        return f[0], int(part.split(':')[1]) if ':' in part else None
            kind = pc.native[kind]['super']

    def cut(at):
        data, count = pc.read(at, '<II')
        return pc.text(data) if count else ''

    def value(at):
        """UIProviderFieldValue from its text on."""
        data, count = pc.read(at + 0x10, '<II')
        listed = ''.join('%d ' % pc.read(data + 4 * i, '<i') for i in range(count))
        *parts, whole = pc.read(at + 0x1C, '<5I')
        return ["'" + cut(at), who(pc.read(at + 0xC, '<I')), listed, *parts, whole & 1]

    def fill(at, v):
        text, image, listed, *parts, whole = v
        listed = [int(x) for x in listed.split()]
        pc.write(at, '<IIII', *pc.string(text[1:]), things.get(int(image), 0))
        pc.write(at + 0x10, '<III', pc.new('<%di' % len(listed), *listed) if listed else 0, len(listed), len(listed))
        pc.write(at + 0x1C, '<5I', *map(int, parts), int(whole))

    def who(at):
        return next((k for k, v in things.items() if v == at), -1)

    def call(*what):
        pc.calls.append([str(x) for x in what])
        return 1

    # The data provider: a table of ours behind the three calls that the operations make.
    def get(a):
        if now['known']:
            fill(a[1] + 0xC, now['held'])
        return now['known']

    def put(a):
        call('write', pc.read(a[1] + 8, '<B'), *value(a[1] + 0xC))
        return now['known']

    table = pc.alloc(0x200)
    for slot, words, answer in ((0x128, 2, get), (0x12C, 2, put), (0x140, 0, lambda a: 0)):
        pc.write(table + slot, '<I', pc.thunk(words, answer, 4 * words))
    provider = pc.new('<I', table)

    # The store of the markup finds the provider by itself; the scene, the pieces 0x00caaf90 and the store 0x00c5ab50 are
    # the ones of the program.
    def field(a):
        pc.write(a[1], '<I', provider)
        pc.write(a[2], '<III', *pc.string(pc.text(pc.read(a[0], '<I')) if pc.read(a[0] + 4, '<I') else ''))
        return provider
    pc.write(table + 0x13C, '<I', pc.thunk(4, field, 16))

    cells = pc.alloc(0x40)
    lists = pc.alloc(0x40)
    cell_at, list_at = pc.new('<I', cells), pc.new('<I', lists)
    thing = pc.object('UUIObject')  # not a data provider: its cells have no markup

    def cell_provider(a):
        pc.write(a[0], '<II', thing, cell_at)
        return a[0]

    def cell(a):
        call('cell', pc.names[a[0]], a[3] if a[3] < 1 << 31 else a[3] - (1 << 32), pc.names.get(pc.read(a[2], '<I'), 'None'))
        if now['known']:
            fill(a[4] + 0xC, now['held'])
        return now['known']
    pc.write(lists + 0x20, '<I', pc.thunk(4, cell_provider, 16))
    pc.write(cells + 0x10, '<I', pc.thunk(6, cell, 24))

    # The stores.
    pc.answer(SCENE_CLIENT_STORES, 0, lambda a: 1, 0)
    pc.answer(FIND_STORE, 3, lambda a: provider if pc.names.get(a[0], '').lower() == now['tag'] else now['store'], 12)
    pc.answer(FIND_NAME, 3, lambda a: pc.write(pc.this(), '<II', pc.name(pc.text(a[0])) if pc.read(a[0], '<H') else 0, 0) or pc.this(), 12)

    def providers(a):  # the resources behind the name TdMaps
        pc.write(a[1], '<III', pc.new('<%dI' % len(maps), *[m[0] for m in maps]), len(maps), len(maps))
        return 1
    pc.answer(ROWS_OF, 4, providers, 12)

    # Sliders and option buttons can save, labels and panels cannot.
    saver = pc.alloc(0x40)
    savers = {}

    def save(a):
        return call('save', who(savers[pc.this()]), a[1] if a[1] < 1 << 31 else a[1] - (1 << 32))
    pc.write(saver + 0x20, '<I', pc.thunk(2, save, 8))

    def interface(a):
        at = pc.this()
        if pc.kinds[pc.read(at + 0x34, '<I')] not in ('UUISlider', 'UUITdOptionButton'):
            return 0
        if at not in savers.values():
            savers[pc.new('<I', saver)] = at
        return next(k for k, v in savers.items() if v == at)
    pc.answer(INTERFACE, 1, interface, 4)

    # Every handler exists, and takes one operation.
    handler, given = pc.alloc(0x100), pc.alloc(0x100)
    pc.write(handler + 0xA1, '<B', 1)
    pc.write(handler + 0x70, '<I', given)
    pc.write(given + 0x34, '<I', pc.alloc(0x100))
    pc.write(pc.read(given + 0x34, '<I') + 0xE4, '<I', 0x10000)
    pc.write(given + 0x84, '<I', pc.type('USequenceOp'))
    pc.answer(FIND_FUNCTION_OR_NONE, 3, lambda a: now.update(name=pc.names[a[0]]) or handler, 12)
    slots = pc.native['UUIScreenObject']['vtable']
    pc.answer(pc.read(slots + 0xF4, '<I'), 3, lambda a: call('script', who(pc.this()), now['name']) and 0, 12)
    def at_of(field):
        return op + pc.offset(kind, field)

    def bit_of(field):
        name = kind
        while True:
            for f in pc.native[name]['fields']:
                for part in f[4].split():
                    if part.startswith(field + ':'):
                        return op + f[0], 1 << int(part.split(':')[1])
            name = pc.native[name]['super']

    def write(field, form, v):
        if form == 'text':
            pc.write(at_of(field), '<III', *pc.string(v[0][1:]))
        elif form == 'int':
            pc.write(at_of(field), '<i', int(v[0]))
        elif form == 'name':
            pc.write(at_of(field), '<II', 0 if v[0] == 'None' else pc.name(v[0]), 0)
        elif form == 'object':
            pc.write(at_of(field), '<I', things.get(int(v[0]), 0))
        elif form == 'range':
            pc.write(at_of(field), '<5I', *map(int, v))
        elif form == 'objects':
            pc.array(op, kind, field, [things.get(int(x), 0) for x in v])
        elif form == 'rows':
            pc.write(at_of(field), '<III', pc.new('<%di' % len(v), *map(int, v)) if v else 0, len(v), len(v))
        else:
            at, bit = bit_of(field)
            pc.write(at, '<I', pc.read(at, '<I') & ~bit | bit * int(v[0]))

    def read(field, form):
        if form == 'text':
            return ["'" + cut(at_of(field))]
        if form == 'int':
            return [pc.read(at_of(field), '<i')]
        if form == 'object':
            return [who(pc.read(at_of(field), '<I'))]
        if form == 'range':
            *parts, whole = pc.read(at_of(field), '<5I')
            return [*parts, whole & 1]
        if form == 'name':
            return [pc.names.get(pc.read(at_of(field), '<I'), 'None')]
        data, count = pc.read(at_of(field), '<II')
        out = [pc.read(data + 4 * i, '<i') for i in range(count)]
        return [who(x & 0xFFFFFFFF) for x in out] if form == 'objects' else out

    for slot, at in ((0x2D0, 0), (0x2DC, 1)):
        pc.answer(pc.read(pc.native['UUITdOptionButton']['vtable'] + slot, '<I'), 0, lambda a, at=at: now['choice'][at], 0)
    # The property that a link names: the program looks at its kind, its place and, for objects, their class.
    def described(a):
        name, made = pc.names.get(a[1]), {}
        form, of = {'CheckpointIndex': ('Int', 0), 'CheckpointName': ('Str', 0), 'EventName': ('Name', 0),
                    'TargetState': ('Object', 'UUIState'), 'Targets': ('Array', 'UObject')}[name]

        def one(form, of):
            at = pc.alloc(0x100)
            pc.write(at + 0x34, '<I', pc.type('U%sProperty' % form))
            pc.write(at + 0x48, '<I', 4)
            pc.write(at + 0x64, '<I', pc.offset(kind, name))
            pc.write(at + 0x84, '<I', one('Object', of) if form == 'Array' else pc.type(of) if of else 0)
            return at
        return one(form, of)
    pc.answer(FIND_PROPERTY, 3, described, 0)
    # SeqVar_Union 0x00e1c950 turns texts and numbers into one another; the object a text names is left out.
    def digits(a):
        held = pc.text(a[0])
        return re.match(r'[-+]?\d*\.?\d*(?:e[-+]?\d+)?', held).group() if held else ''

    def real(a):
        try:
            pc.write(number_at, '<d', float(digits(a)))
        except ValueError:
            pc.write(number_at, '<d', 0.0)
        return 0
    number_at = pc.alloc(16)
    pc.write(TO_WHOLE, '<I', pc.thunk(1, lambda a: int(re.match(r'[-+]?\d+', pc.text(a[0]) or '0').group() if re.match(
        r'[-+]?\d+', pc.text(a[0]) or '0') else 0), 0))
    code = pc.alloc(32)  # push [esp+4]; mov eax, thunk; call eax; add esp, 4; fld qword [number]; ret
    pc.uc.mem_write(code, b'\xff\x74\x24\x04\xb8' + struct.pack('<I', pc.thunk(1, real, 0)) + b'\xff\xd0\x83\xc4\x04\xdd\x05' +
                    struct.pack('<I', number_at) + b'\xc3')
    pc.write(TO_REAL, '<I', code)
    pc.answer(PRINT_REAL, 4, lambda a: pc.write(a[0], '<III', *pc.string('%f' % struct.unpack('<d', struct.pack('<2I', *a[2:4])))) or a[0], 0)
    pc.answer(PATH_NAME, 2, lambda a: pc.write(a[0], '<III', *pc.string('path')) or a[0], 8)
    pc.answer(FIND_OBJECT, 0, lambda a: 0, 0)
    models, KINDS = {}, ('Bool', 'Int', 'Object', 'String', 'Float')

    def model(a):  # the default object of a class of variables
        of = pc.kinds[pc.this()]
        if of not in models:
            models[of] = pc.object(of)
            if of == 'USeqVar_Union':
                pc.array(models[of], of, 'SupportedVariableClasses', [pc.type('USeqVar_' + t) for t in KINDS])
        return models[of]
    pc.answer(DEFAULT_OBJECT, 1, model, 4)
    UNION = ('IntValue', '<i'), ('BoolValue', '<i'), ('FloatValue', '<I')

    def put_variable(x, text):
        if x == 'Union':
            *numbers, held, words = text.split('|')
            for (field, form), v in zip(UNION, numbers):
                pc.write(at_of(field), form, int(v))
            write('ObjectValue', 'object', [held])
            write('StringValue', 'text', ["'" + words])
        elif x == 'ObjectList':
            write('ObjList', 'objects', text.split())
        else:
            write(*VALUE[x], [text])

    def get_variable(x):
        if x == 'Union':
            return ['|'.join([str(pc.read(at_of(f), form)) for f, form in UNION] + [str(read('ObjectValue', 'object')[0]), cut(at_of('StringValue'))])]
        if x == 'ObjectList':
            return [''.join('%d ' % i for i in read('ObjList', 'objects'))]
        return read(*VALUE[x])
    VALUE = {'Int': ('IntValue', 'int'), 'String': ('StrValue', 'text'), 'Name': ('NameValue', 'name'), 'Object': ('ObjValue', 'object')}

    things, op, kind = {}, 0, ''
    for number, row in enumerate(rows):
        what, v = row[0], row[1:]
        if what == 'tag':
            tag = v[0].lower()
        elif what == 'map':
            at = pc.object('UUIDataProvider_TdMaps')
            maps.append((at, []))
            pc.put(at, 'UUIDataProvider_TdMaps', 'Filename', '<III', *pc.string(v[0][1:]))
            pc.put(at, 'UUIDataProvider_TdMaps', 'MapName', '<III', *pc.string(v[1][1:]))
        elif what == 'checkpoint':
            at, points = maps[-1]
            points.append(sum((pc.string(t[1:]) for t in v), ()))
            flat = sum(points, ())
            pc.put(at, 'UUIDataProvider_TdMaps', 'Checkpoints', '<III', pc.new('<%dI' % len(flat), *flat), len(points), len(points))
        elif what == 'tied':
            kind = 'U' + v[0]
            op, things, wires, variables = pc.object(kind), {}, [], []
            for i, name in enumerate(('UUIState_Focused', 'UUIState_Enabled', 'UUILabel')):
                things[i + 1] = pc.object(name)
        elif what == 'link':
            mine = []
            for x in v[3:]:
                mine.append(pc.object('USeqVar_' + x) if x != '-' else 0)
                if mine[-1]:
                    variables.append((mine[-1], x))
            wires.append((v[0], v[1], v[2], mine))
        elif what == 'variables':
            data = pc.alloc(0x40 * len(wires))
            for i, (text, name, expected, mine) in enumerate(wires):
                at = data + 0x40 * i
                pc.write(at, '<I', pc.type('USeqVar_' + expected))
                pc.write(at + 4, '<III', pc.new('<%dI' % len(mine), *mine) if mine else 0, len(mine), len(mine))
                pc.write(at + 0x10, '<III', *pc.string(text))
                pc.write(at + 0x24, '<II', 0 if name == 'None' else pc.name(name), 0)
            pc.put(op, 'USequenceOp', 'VariableLinks', '<III', data, len(wires), len(wires))
            whole = op, kind
            for (at, x), text in zip(variables, v):
                op, kind = at, 'USeqVar_' + x
                put_variable(x, text)
                if x == 'Union':
                    pc.array(at, 'USeqVar_Union', 'SupportedVariableClasses',
                             [pc.type('USeqVar_' + t) for t in KINDS])
            op, kind = whole
        elif what in ('read', 'write'):
            order, pc.calls = (number + 1, what, kind), []
            pc.call(pc.read(pc.read(op, '<I') + (0x154 if what == 'read' else 0x150), '<I'), op)
            done.add('variables')
        elif what == 'round':
            if not store:
                store, other = pc.object('UUIDataStore_TdGameData'), pc.object('UUIDataStore_OnlineStats')
            things, kids = {100: 0}, {}
            savers.clear()
            things[100] = pc.object('USurface')
        elif what == 'node':
            i, above = len(things) - 1, int(v[1])
            things[i] = at = pc.object('U' + v[0])
            if i:
                kids.setdefault(above, []).append(at)
                pc.put(at, 'UUIObject', 'Owner', '<II', things[above] if above else 0, things[0])
                pc.array(things[above], 'UUIScreenObject', 'Children', kids[above])
        elif what == 'op':
            kind, owner, sequence = 'U' + v[0], things[int(v[1])], pc.object('UUISequence')
            op = pc.object(kind)
            pc.write(sequence + 0x28, '<I', owner)
            pc.write(op + 0x28, '<I', sequence)
            pc.write(op + 0x44, '<I', sequence)
            done.add(kind)
        elif what == 'outputs':
            links = pc.alloc(OUT * 5)
            for i, off in enumerate(v):
                pc.write(links + OUT * i + 0x18, '<I', int(off) << 1)
            pc.put(op, 'USequenceOp', 'OutputLinks', '<III', links, 5, 5)
        elif what == 'targets':
            pc.array(op, 'USequenceAction', 'Targets', [things.get(int(x), 0) for x in v])
        elif what == 'held':
            now['known'], now['held'], now['store'] = int(v[0]), v[1:], 0
        elif what == 'choice':
            now['choice'] = [int(x) for x in v]
        elif what == 'set':
            write(v[0], v[1], v[2:])
        elif what == 'store':
            now['store'] = {1: store, 0: other, -1: 0}[int(v[0])]
        elif what == 'current':
            pc.put(store, 'UUIDataStore_TdGameData', 'CurrentMapForCheckpoints', '<i', int(v[0]))
        elif what == 'sources':
            for i in range(0, len(v), 2):
                button = things[int(v[i])]
                pc.put(button, 'UUITdOptionButton', 'DataProvider', '<II', *((thing, list_at) if int(v[i + 1]) else (0, 0)))
                pc.write(button + 0x494, '<II', pc.name('TdMaps'), 0)
        elif what == 'run':
            order, pc.calls = (number + 1, kind), []
            now['tag'] = tag if kind in ('UUIAction_GetDatafieldValue', 'UUIAction_SetDatafieldValue') else None
            pc.call(pc.read(pc.read(op, '<I') + 0x15C, '<I'), op)
        elif what == 'opened':  # an empty one is the map of the last start
            map_, menu = v[0][1:], v[1][1:]
            engine = pc.read(ENGINE, '<I')
            pc.write(engine + 0x34, '<I', pc.type('UGameEngine'))
            pc.write(MENU_MAP, '<III', *pc.string(menu))
            pc.write(engine + LAST_MAP, '<III', *pc.string(map_))
            asked = pc.string(map_ if number // 4 % 4 else '')
            answer = int(pc.call(IS_MENU_LEVEL, pc.interaction, *asked) != 0)
        elif what == 'level':
            level, info = pc.object('ULevelStreaming'), pc.object('AWorldInfo')
            bits = [int(x) for x in v]
            pc.write(level + 0x60, '<I', bits[0] | bits[1] << 1 | bits[2] << 2 | bits[3] << 7 | bits[4] << 8)
            pc.array(info, 'AWorldInfo', 'StreamingLevels', [level])
            pc.answer(WORLD_INFO, 0, lambda a: info, 0)
            pc.uc.ctl_remove_cache(WORLD_INFO, WORLD_INFO + 16)
            answer = pc.call(IS_STREAMING, 0)
        elif what == 'time':
            spare, printed = pc.alloc(16), []
            pc.answer(PRINTF, 5, lambda a: printed.append(
                pc.text(a[1]) % tuple(struct.unpack('<3i', struct.pack('<3I', *a[2:5])))) or a[0], 0)
            pc.uc.ctl_remove_cache(PRINTF, PRINTF + 16)
            pc.call(TIME_TEXT, 0, spare, struct.unpack('<f', struct.pack('<I', int(v[0])))[0])
            checked += 1
            done.add(what)
            if printed != [v[1]]:
                wrong += 1
                print('  line', number + 1, v, 'PC', printed)
        elif what == 'written time':
            text = pc.alloc(16)
            printed.clear()
            pc.write(text, '<III', *pc.string(v[0]))
            pc.call(FORMAT_TIME, 0, spare, text)
            checked += 1
            done.add(what)
            if printed != [v[1]]:
                wrong += 1
                print('  line', number + 1, v, 'PC', printed)
        elif what == 'owner':
            event_owner = pc.object('UUILabel') if int(v[0]) else 0
        elif what == 'event':
            whole = op, kind
            event = pc.object('U' + v[0])
            activator = pc.object('U' + v[1]) if v[1] != '-' else 0
            pc.put(event, 'UUIEvent', 'EventActivator', '<I', activator)
            pc.put(event, 'UUIEvent', 'EventOwner', '<I', event_owner)
            pc.put(event, 'UUIEvent', 'PlayerIndex', '<i', int(v[2]))
            if v[0].endswith('TdOptionChanged'):
                pc.put(event, 'U' + v[0], 'CurrentIndex', '<ii', int(v[3]), int(v[4]))
            held = [(pc.object('U' + x), x) for x in v[6::2]]
            data = pc.alloc(0x40 * len(held))
            for i, ((variable, x), text) in enumerate(zip(held, v[5::2])):
                pc.write(data + 0x40 * i, '<I', pc.type('U' + x))
                pc.write(data + 0x40 * i + 4, '<III', pc.new('<I', variable), 1, 1)
                pc.write(data + 0x40 * i + 0x10, '<III', *pc.string(text))
            pc.put(event, 'USequenceOp', 'VariableLinks', '<III', data, len(held), len(held))
            pc.answer(PAD_OF, 1, lambda a: a[0], 0)
            pc.uc.ctl_remove_cache(PAD_OF, PAD_OF + 16)
            pc.call(pc.read(pc.read(event, '<I') + 0x16C, '<I'), event)
        elif what == 'held by':
            mine = []
            for variable, x in held:
                op, kind = variable, 'U' + x
                value = read(*VALUE[x[7:]])[0] if x.endswith('Int') else pc.read(at_of('ObjValue'), '<I')
                mine.append(str(value if x.endswith('Int') else 1 if value and value == activator else -1))
            op, kind = whole
            checked += 1
            done.add(what)
            if mine != v:
                wrong += 1
                if wrong < 7:
                    print('  line', number + 1, rows[number - 1], '\n    ours', v, '\n    PC  ', mine)
        elif what == 'credits':
            kind = 'UTdUIScene_TdCredits'
            table = dict(cell.split('=', 1) for cell in v[9:])
            if not roll:
                roll = pc.object(kind)
                panel = pc.object('UUIPanel')
                info, places = pc.alloc(0x1000), pc.alloc(32)
                pc.write(WORLD, '<I', pc.new('<21I', *[0] * 20, pc.new('<16I', *[0] * 15, pc.new('<I', info))))

                def printed(a):
                    text = pc.text(a[1])
                    pc.write(a[0], '<III', *pc.string(text % tuple(a[2:2 + text.count('%d')])))
                    return a[0]

                def looked(a):
                    pc.write(a[0], '<III', *pc.string(table[pc.text(a[2])]))
                    return a[0]

                def sized(a):
                    text, font = pc.text(a[1]), pc.read(a[0] + 0x18, '<I')
                    pc.write(a[0] + 8, '<2f', len(text) * 6.5 + fonts.index(font), 10 + 3 * fonts.index(font) if text else 0)
                    return 0

                def written(a):
                    if pc.text(a[3]):
                        heard.append('%d:%d:%d:%s' % (fonts.index(a[4]), a[1], a[2], pc.text(a[3])))
                    return 0

                def found(a):
                    at = pc.text(a[0]).find(pc.text(a[1]))
                    return a[0] + 2 * at if at >= 0 else 0

                def widened(a):
                    text = bytes(pc.read(a[0], '<32B')).split(b'\0')[0].decode('latin-1')
                    pc.write(pc.this(), '<III', *pc.string(text))
                    return pc.this()

                for at in PRINTFS:
                    pc.answer(at, 5, printed, 0)
                pc.answer(FROM_ANSI, 1, widened, 4)
                pc.answer(LOCALIZE, 6, looked, 0)
                pc.answer(TEXT_SIZE, 4, sized, 0)
                pc.answer(DRAW_TEXT, 5, written, 0)
                pc.answer(SCENE_RENDER, 1, lambda a: 0, 4)
                pc.answer(SCENE_PRE_RENDER, 0, lambda a: 0, 0)
                pc.write(TO_NUMBER, '<I', pc.thunk(1, lambda a: int(pc.text(a[0]) or 0), 0))
                pc.write(FIND_TEXT, '<I', pc.thunk(2, found, 0))
                # The two numbers of the panel come back on the x87 stack: fld [4 * first word + places]; ret
                for at, words, base in ((GET_POSITION, 16, places), (GET_BOUNDS, 12, places + 16)):
                    pc.uc.mem_write(at, b'\x8b\x44\x24\x04\xd9\x04\x85' + struct.pack('<I', base) + b'\xc2' + struct.pack('<H', words))
                for at in (*PRINTFS, FROM_ANSI, LOCALIZE, TEXT_SIZE, DRAW_TEXT, SCENE_RENDER, SCENE_PRE_RENDER, GET_POSITION, GET_BOUNDS):
                    pc.uc.ctl_remove_cache(at, at + 16)
                fonts = [pc.alloc(16) for _ in range(3)]
                calls = pc.new('<220I', *pc.read(pc.read(roll, '<I'), '<220I'))
                pc.write(calls + 0xF8, '<I', pc.thunk(5, lambda a: heard.append('over') or 0, 20))
                pc.write(roll, '<I', calls)
                pc.put(roll, kind, 'CreditsPanel', '<I', panel)
                pc.put(roll, kind, 'Fonts', '<3I', *fonts)
            pc.put(roll, kind, 'NumBlocks', '<i', int(v[0]))
            pc.put(roll, kind, 'MaxBlocksToRead', '<i', int(v[1]))
            pc.put(roll, kind, 'ScrollSpeed', '<I', int(v[2]))
            pc.put(roll, kind, 'bIsFinalCredits', '<I', int(v[3]))
            pc.put(roll, kind, 'CreditBlocks', '<III', 0, 0, 0)
            pc.put(roll, kind, 'BlockWindowOffset', '<i', 0)
            pc.put(roll, kind, 'BlockYOffset', '<f', 0.0)
            pc.write(places, '<6I', int(v[4]), 0, 0, int(v[5]), int(v[6]), int(v[7]))
            pc.write(info + 0xC38, '<I', int(v[8]))
            heard.clear()
            pc.call(CREDITS_START, roll)
        elif what == 'roll':
            heard.clear()
            pc.write(info + 0xC38, '<I', int(v[0]))
            pc.call(CREDITS_RENDER, roll, 0)
        elif what == 'credited':
            field = lambda name, form='<I': pc.read(roll + field_of('UTdUIScene_TdCredits', name)[0], form)
            mine = [str(int('over' in heard)), str(field('BlockWindowOffset', '<i')), str(field('StartTime')),
                    str(field('BlockYOffset')), str(pc.read(roll + field_of('UTdUIScene_TdCredits', 'CreditBlocks')[0], '<II')[1]),
                    "'" + ''.join(' ' + h for h in heard if h != 'over')]
            checked += 1
            done.add(what)
            if mine != v:
                wrong += 1
                if wrong < 7:
                    print('  line', number + 1, rows[number - 1][:9], '\n    ours', v, '\n    PC  ', mine)
        elif what == 'attract':
            attract = v[0]
        elif what == 'films':
            film_kind = 'UTdUIScene_Start' if int(v[0]) else 'UTdUIScene'
            film_scene = pc.object(film_kind)
            if int(v[0]):
                pc.put(film_scene, film_kind, 'TimeElapsed', '<f', 3.0)
            if not films:
                table = pc.new('<20I', *[0] * 20)
                pc.write(table + 0x18, '<I', pc.thunk(4, lambda a: heard.append('start:' + pc.text(a[1])) or 0, 16))
                pc.write(table + 0x1C, '<I', pc.thunk(3, lambda a: heard.append('stop') or 0, 12))
                pc.write(table + 0x2C, '<I', pc.thunk(1, lambda a: now['ended'], 4))
                films = pc.new('<I', table)
                table = pc.new('<220I', *pc.read(pc.read(pc.interaction, '<I'), '<220I'))
                pc.write(table + 0xF4, '<I', pc.thunk(3, lambda a: heard.append(
                    '%s:%d' % (pc.names[a[0]], pc.read(a[1], '<I'))) or 0, 12))
                pc.write(pc.interaction, '<I', table)
            pc.write(FILM_PLAYER, '<I', films if int(v[1]) else 0)
        elif what == 'film':
            heard.clear()
            now['ended'] = 1 - int(v[3])
            flag, bit = field_of('UTdUIScene', 'bCurrentlyPlayingMovie')
            table = pc.read(film_scene, '<I')
            if v[0] == '0':
                pc.call(pc.read(table + PLAY_MOVIE, '<I'), film_scene, pc.new('<III', *pc.string(v[1][1:])), 1, int(v[2]))
            elif v[0] == '1':
                pc.call(pc.read(table + 0x274, '<I'), film_scene)
            elif pc.read(film_scene + flag, '<I') >> bit & 1:
                pc.call(pc.read(table + 0x278, '<I'), film_scene)
        elif what == 'filmed':
            mine = ["'" + ''.join(' ' + h for h in heard)]
            for name in ('bCurrentlyPlayingMovie', 'bIsBlockingInputDuringMovie'):
                place, bit = field_of('UTdUIScene', name)
                mine.append(str(pc.read(film_scene + place, '<I') >> bit & 1))
            mine.append(str(pc.read(film_scene + field_of(film_kind, 'TimeElapsed')[0], '<I')) if film_kind.endswith('Start') else '0')
            mine.append(cut(film_scene + field_of('UTdUIScene', 'CurrentPlayingMovieName')[0]))
            checked += 1
            done.add(what)
            if mine != v:
                wrong += 1
                if wrong < 7:
                    print('  line', number + 1, rows[number - 1], '\n    ours', v, '\n    PC  ', mine)
        elif what == 'scene':
            kind, top, paused, others, dt = 'U' + v[0], int(v[1]), int(v[2]), int(v[3]), int(v[4])
            fields = list(zip(v[5::2], v[6::2]))
            scene, other = pc.object(kind), pc.object('UTdUIScene')
            if not client:
                client = pc.object('UTdGameUISceneClient')
                pc.put(pc.interaction, 'UUIInteraction', 'SceneClient', '<I', client)
                pc.answer(GAME_SCENE_TICK, 1, lambda a: 0, 4)
                pc.answer(COMMAND_LINE, 0, lambda a: 0, 0)
                pc.answer(IN_COMMAND_LINE, 2, lambda a: 0, 0)
                table = pc.new('<220I', *pc.read(pc.read(client, '<I'), '<220I'))
                pc.write(table + CLOSE, '<I', pc.thunk(1, lambda a: heard.append('close') or 1, 4))
                pc.write(client, '<I', table)
                # A script that the program calls: the look-up of the bench gives back the name itself.
                pc.answer(FIND_FUNCTION, 3, lambda a: heard.append(pc.names[a[0]]) or a[0], 12)
                pc.uc.ctl_remove_cache(FIND_FUNCTION, FIND_FUNCTION + 16)
                pc.write(FILM_PLAYER, '<I', films)
                label = pc.object('UUILabel')
            pc.array(client, 'UTdGameUISceneClient', 'ActiveScenes', [other, scene] if top else [scene, other])
            for at, on in ((scene, paused), (other, others)):
                place, bit = field_of('UUIScene', 'bPauseGameWhileActive')
                pc.write(at + place, '<I', on << bit)
            pc.put(scene, kind, 'SceneClient', '<I', client)
            for name, x in fields:
                place, bit = field_of(kind, name)
                pc.write(scene + place, '<I', int(x) if bit is None else pc.read(scene + place, '<I') & ~(1 << bit) | int(x) << bit)
            if kind.endswith('Start'):
                pc.put(scene, kind, 'PressStartLabel', '<I', label)
                pc.put(scene, kind, 'MovieName', '<III', *pc.string(attract))
            heard.clear()
            pc.call(pc.read(pc.read(scene, '<I') + SCENE_TICK, '<I'), scene, dt)
        elif what == 'after':
            mine = [' '.join([str(int('close' not in heard)), *(h for h in heard if h != 'close')])]
            for name, _ in fields:
                place, bit = field_of(kind, name)
                x = pc.read(scene + place, '<I')
                mine += [name, str(x if bit is None else x >> bit & 1)]
            checked += 1
            if mine != v:
                wrong += 1
                if wrong < 7:
                    print('  line', number + 1, rows[number - 1], '\n    ours', v, '\n    PC  ', mine)
        elif what in ('same', 'coming'):
            done.add(what)
            checked += 1
            if int(v[0]) != answer:
                wrong += 1
                print('  line', number + 1, rows[number - 1], 'ours', v, 'PC', answer)
        else:
            if what == 'call':
                mine = pc.calls.pop(0) if pc.calls else ['nothing']
            elif what == 'done':
                mine = sum(pc.calls, [])
            elif what == 'now':
                mine, whole = [], (op, kind)
                for at, x in variables:
                    op, kind = at, 'USeqVar_' + x
                    mine += get_variable(x)
                op, kind = whole
            elif what == 'impulses':
                mine = [pc.read(links + OUT * i + 0x18, '<I') & 1 for i in range(5)]
            else:
                mine = [v[0], v[1], *read(v[0], v[1])]
            checked += 1
            if [str(m).lower() for m in mine] != [m.lower() for m in v]:
                wrong += 1
                if wrong < 7:
                    print('  line', number + 1, 'after', order, what, '\n    ours', v, '\n    PC  ', mine)
                if wrong > 40:
                    break
    print(pathlib.Path(path).name, checked, 'values,', len(done), 'operations,', wrong, 'different')
    return wrong or not checked


if __name__ == '__main__':
    sys.exit(1 if sum(compare(p) for p in sys.argv[1:]) else 0)
