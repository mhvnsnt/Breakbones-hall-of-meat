"""States, focus and navigation of the widgets: the PC program against ours, on the scenes of the player.

`amr_me_ui <dir> drive <scene> <seed> <orders>` writes a tree of widgets, random orders to them, and what our
functions did. Here the same tree is built in the memory of the emulated PC program, with the vtables of its own
classes, and its own functions get the same orders. Every state stack, priority, player mask, focus entry, tab index
and neighbour must be the same after each order, and so must the order of the calls to script.

Scripts do not run on either side: both get the same answers, one in eleven of them a no.

    python bench.py <file written by drive> [...]
"""
import json, math, pathlib, struct, sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / 'ui_text_bench'))
from pc import Pc, f32  # noqa: E402
from unicorn import x86_const as ux  # noqa: E402

TABLE = 'E:/PSVita/UE3-RE/out/mirrorsedge.json'
FIND_FUNCTION, ACTIVATE_EVENT, RESTYLE = 0x11090D0, 0xC634B0, 0xC81910
PROCESS_EVENT, PROCESS_DELEGATE = 0xF4, 0xF8  # slots
ACTIVATE, DEACTIVATE, FIRST_STATE = 0xC59A40, 0xC59D10, 0xC5EDA0
CLASS_DEFAULT, CONSTRUCT, HELP_BINDINGS = 0x10FC960, 0x1110DD0, 0xC74950
MAKE, REBUILD, ENABLE, SET_FOCUS, FOCUS_CHILD, KILL_FOCUS = 0x1B4, 0x128, 0x12C, 0x160, 0x164, 0x168
ACTIVATED = 0x15C  # a slot of an operation
IS_GAME, ENGINE, IDENTITY = 0x2027FD8, 0x1FF8B20, 0x1F734E0
ONES = [float(i % 5 == 0) for i in range(16)]  # the matrix that turns nothing
ANSWER_AT = {'IsStateAllowed': 12, 'ActivateState': 8, 'DeactivateState': 8}
DELEGATE_ANSWER_AT = {'OnRawInputKey': 32, 'OnProcessInputKey': 40, 'OnClicked': 8, 'IsActivationAllowed': 8}
SCENE_KEY, HANDLE_KEY, HANDLE_AXIS = 0x23C, 0x200, 0x204  # slots
RESIZED = 0x1E0  # a slot
RESOLVE = 0x290  # a slot
OWNER = 0x28  # where a component keeps its widget
EXTENT, ALIGN = 0xC54F40, (0xC95D10, 0xC95F30)
INITIALIZE, STYLES, EVENT_INITIALIZED = 0x120, 0x26C, 0x1FFC978  # two slots, and where the program keeps the class
# Script variables for widgets, twice; the store and the menu of a scene; the turn of a widget; its events; its tool tip.
PARTS = ((0x129D680, 1, 0), (0x129F5A0, 1, 0), (0xC5A580, 1, 0), (0xC82950, 1, 0), (0xC5ABC0, 1, 0), (0xC9F3F0, 1, 4), (0xC54E10, 1, 4))
ENABLE_BELOW, PADDING, TIE, CLOSE = 0x138, 0x220, 0xC74CA0, 0x114  # slots, but for the third; the last one is of the client
PRESS, AXIS, UPDATE_INPUT = 0x11C, 0x120, 0xC2DDC0  # two slots of the interaction, and a function of the client
KEY_DOWN, BUILD_AXES, SECONDS_PER_TICK = (0xB71E40, 0xB71DF0, 0xB71E90), 0xC368E0, 0x2020738
OPERATIONS, EX_NOTHING, QUESTIONS = 0x20504E0, 0x0B, {'IsEnabled': 0xC63650, 'IsFocused': 0xC63770}
MODIFIERS, SOUND, BUILD_ALIASES = (0xC55770, 0xC557B0, 0xC557F0), 0xC553D0, 0xC369F0
# Their own key functions belong to another part of the port: here they get the one of UIObject.
OTHERS = ('UUISlider', 'UUITdOptionButton', 'UUIList', 'UUIEditBox', 'UUICheckbox', 'UUIScrollbar', 'UUIScrollFrame',
          'UUIOptionListBase', 'UUIComboBox')
TAB = {'first': 0x148, 'last': 0x14C, 'next': 0x150, 'previous': 0x154, 'way': 0x158, 'from': 0x160}  # slots
# What scripts ask of tabs. IsTargeted is only there as the program's own entry for scripts.
ASK = {'GetPageCount': 0xE987D0, 'GetPageAtIndex': 0xE99D80, 'FindTargetedTab': 0xE99DA0, 'GetOwnerTabControl': 0xE9DD20,
       'CanActivateButton': 0xE98990, 'IsTargeted': 0xE98A40}
OPCODES, REFERENCE, SCRIPT_ARGUMENTS = 0x20504E0, 0x2018724, {'ActivatePage': '<IiI', 'ActivateNextPage': '<iII', 'ActivatePreviousPage': '<iII'}


class Tree(Pc):
    def __init__(self):
        super().__init__()
        data = json.loads(pathlib.Path(TABLE).read_text(encoding='utf-8'))
        self.native, self.types, self.kinds, self.at, self.models = data['classes'], {}, {}, {}, {}
        self.nothing = 0
        self.names, self.calls, self.answers, self.ids, self.numbers = {}, [], 0, {}, {}
        for address, name in data['globals'].items():
            if name.startswith('FName_'):
                self.names[len(self.names) + 1000] = name[6:]
                self.write(int(address, 16), '<II', len(self.names) + 999, 0)
            elif name.endswith('::PrivateStaticClass') and name[:-20] in self.native:
                self.write(int(address, 16), '<I', self.type(name[:-20]))
        self.write(IS_GAME, '<I', 1)
        self.write(IDENTITY, '<16f', *ONES)
        engine, self.player = self.alloc(0x400), self.alloc(0x100)
        self.write(engine + 0x2BC, '<III', self.new('<I', self.player), 1, 1)
        self.interaction, view = self.object('UTdUIInteraction'), self.alloc(0x100)
        self.write(engine + 0x2C8, '<I', view)
        self.write(view + 0x5C, '<I', self.interaction)
        self.write(ENGINE, '<I', engine)
        self.answer(CLASS_DEFAULT, 1, self.default, 4)
        self.answer(CONSTRUCT, 10, lambda a: self.state(a[1], self.kinds[a[0]]), 0)
        self.answer(HELP_BINDINGS, 1, lambda a: 0, 4)  # the keys of tool tips and context menus are left out of ours
        table = self.native['UUIScreenObject']['vtable']
        self.answer(FIND_FUNCTION, 3, lambda a: a[0], 12)
        self.answer(ACTIVATE_EVENT, 6, self.event, 24)
        self.answer(RESTYLE, 4, lambda a: self.tell('restyle'), 16)
        self.modifiers, self.now, self.config = 0, 0.0, self.object('UUIInputConfiguration')
        for bit, function in enumerate(MODIFIERS):  # Ctrl, Alt, Shift
            self.answer(function, 1, lambda a, bit=(2, 1, 4)[bit]: int(self.modifiers & bit != 0), 4)
        for function in KEY_DOWN:
            self.answer(function, 1, lambda a: 0, 0)
        self.write(SECONDS_PER_TICK, '<d', 1e-6)
        self.write(self.imports['QueryPerformanceCounter'], '<I', self.thunk(1, self.clock, 4))
        self.answer(SOUND, 3, lambda a: self.calls.append(('?', 'sound ' + self.names.get(a[0], 'None'))) or 1, 0)
        self.mode, self.tables = 4, {}
        self.answer(self.read(table + PROCESS_EVENT, '<I'), 3, self.script, 12)
        self.answer(self.read(table + PROCESS_DELEGATE, '<I'), 5, self.delegate, 20)

    def type(self, name):
        """A class as the program sees it: the link to its super class."""
        if name not in self.types:
            self.types[name] = at = self.alloc(0x200)
            self.kinds[at] = name
            above = self.native[name].get('super')
            if above in self.native:
                self.write(at + 0x3C, '<I', self.type(above))
        return self.types[name]

    def offset(self, kind, field):
        if (kind, field) not in self.at:
            name = kind
            while not (hit := [f[0] for f in self.native[name]['fields'] if f[4].split(':')[0] == field]):
                name = self.native[name]['super']
            self.at[kind, field] = hit[0]
        return self.at[kind, field]

    def object(self, kind):
        at = self.alloc(self.native[kind]['size'] + 16)
        self.write(at, '<I', self.table(kind))
        self.write(at + 0x34, '<I', self.type(kind))
        return at

    def table(self, kind):
        real, above = self.native[kind]['vtable'], kind
        while above and above not in OTHERS:
            above = self.native.get(above, {}).get('super')
        if not above:
            return real
        if kind not in self.tables:
            self.tables[kind] = self.new('<220I', *self.read(real, '<220I'))
            for slot in (HANDLE_KEY, HANDLE_AXIS):
                self.write(self.tables[kind] + slot, '<I', self.read(self.native['UUIObject']['vtable'] + slot, '<I'))
        return self.tables[kind]

    def put(self, at, kind, field, form, *v):
        self.write(at + self.offset(kind, field), form, *v)

    def array(self, at, kind, field, values, stride=4):
        data = self.new('<%dI' % len(values), *values) if values else 0
        self.put(at, kind, field, '<III', data, len(values) * 4 // stride, len(values) * 4 // stride)

    def items(self, at, field):
        data, count = self.read(at + self.offset('UUIScreenObject', field), '<II')
        return [self.read(data + 4 * i, '<I') for i in range(count)]

    # ---- what the program calls ----
    def this(self):
        return self.uc.reg_read(ux.UC_X86_REG_ECX)

    def tell(self, what):
        self.calls.append((self.ids.get(self.this(), '?'), what))
        return 1

    def event(self, a):
        return self.tell(self.kinds[a[1]][1:])

    def clock(self, a):
        self.write(a[0], '<q', round(self.now * 1e6))
        return 1

    def default(self, a):
        kind = self.kinds[self.this()]
        return self.config if kind == 'UUIInputConfiguration' else self.model(kind)

    def event_text(self, at, alias):
        _, _, key, _, event, delta, passed, flags = self.read(at, '<iiIIBxxxffI')
        named = self.names[self.read(at + 32, '<I')] if alias and self.read(at + 32, '<I') else 'None'
        return ' %s %d %.9g %.9g %d %s' % (self.names[key], event, delta, passed, flags & 7, named)

    def yes(self):
        self.answers += 1
        return int((self.answers * 2654435761 & 0xFFFFFFFF) % 11 != 0)

    def script(self, a):
        name = self.names.get(a[0], '?%x' % a[0])
        if name in ANSWER_AT:
            self.write(a[1] + ANSWER_AT[name], '<I', self.yes())
        if name == 'PlayInputKeyNotification':
            name += self.event_text(a[1], 0)
        if name in SCRIPT_ARGUMENTS:
            given = list(self.read(a[1], SCRIPT_ARGUMENTS[name]))
            if name == 'ActivatePage':
                given[0] = self.id(given[0])
            name += ''.join(' %d' % v for v in given)
        if name != 'CanShowToolTips':  # tool tips are left out of ours: the question changes nothing
            self.tell(name)
        return 0

    def delegate(self, a):
        target, function = self.read(a[2], '<II')
        name = self.names.get(a[0])
        if name == 'GetSceneInputMode':
            self.write(a[3], '<B', self.mode)
        elif function:
            if name in DELEGATE_ANSWER_AT:
                self.write(a[3] + DELEGATE_ANSWER_AT[name], '<I', self.yes())
            more = {'OnRawInputKey': 0, 'OnRawInputAxis': 0, 'OnProcessInputKey': 1, 'OnProcessInputAxis': 1}
            text = self.event_text(a[3], more[name]) if name in more else ''
            if name == 'OnClickNotification':
                text = self.event_text(a[3] + 4, 0)
            self.calls.append((self.ids.get(target or self.this(), '?'), self.names[function] + text))
        return 0

    def learn(self, chain):
        """Classes of script alone run the functions of the one above them."""
        for name, above in reversed(list(zip(chain, chain[1:]))):
            if 'U' + name not in self.native:
                self.native['U' + name] = {**self.native['U' + above], 'fields': [], 'super': 'U' + above}

    def name(self, text):
        """A name as the program holds it: an index, and no number behind it."""
        if not self.numbers:
            self.numbers = {v.lower(): k for k, v in self.names.items()}
        if text.lower() not in self.numbers:
            number = self.numbers[text.lower()] = max(self.names) + 1
            self.names[number] = text
        return self.numbers[text.lower()]

    def aliases(self, rows):
        """The player's table of keys, given to the program's own functions."""
        rows = [r for r in rows if 'U' + r[1].split('.')[1] in self.native]
        widgets = {}
        for index, widget, _, state, alias, *keys in rows:
            named = b''.join(struct.pack('<IIBxxx', self.name(k.rsplit(':', 1)[0]), 0, int(k.rsplit(':', 1)[1])) for k in keys)
            entry = struct.pack('<IIIII', self.name(alias), 0, self.new('%ds' % len(named), named) if named else 0, len(keys), len(keys))
            widgets.setdefault('U' + widget.split('.')[1], {}).setdefault('U' + state.split('.')[1], []).append(entry)
        table = b''
        for widget, states in widgets.items():
            maps = b''
            for state, entries in states.items():
                maps += struct.pack('<IIIIIII', 0, 0, 0, self.type(state), self.new('%ds' % (20 * len(entries)), b''.join(entries)), len(entries), len(entries))
            row = struct.pack('<IIIIIII', 0, 0, 0, self.type(widget), self.new('%ds' % len(maps), maps), len(states), len(states))
            table += row + bytes(0x94 - len(row))
        self.write(self.config + 0x3C, '<III', self.new('%ds' % len(table), table), len(widgets), len(widgets))
        self.put(self.interaction, 'UUIInteraction', 'UIInputConfig', '<I', self.config)
        self.call(BUILD_ALIASES, self.interaction)

    def axes(self, rows, dead_zone, delay, capture):
        table = b''.join(struct.pack('<9I', self.name(axis), 0, self.name(beside), 0, int(on), self.name(plus), 0, self.name(minus), 0)
                         for axis, beside, on, plus, minus in rows)
        self.write(self.config + 0x48, '<III', self.new('%ds' % len(table), table), len(rows), len(rows))
        self.call(BUILD_AXES, self.interaction)
        self.put(self.interaction, 'UUIInteraction', 'UIJoystickDeadZone', '<f', float(dead_zone))
        self.put(self.interaction, 'UUIInteraction', 'AxisRepeatDelay', '<f', float(delay))
        self.put(self.interaction, 'UUIInteraction', 'bProcessInput', '<I', 8 * int(capture))
        client = self.read(self.interaction + self.offset('UUIInteraction', 'SceneClient'), '<I')
        self.write(client + 0x28, '<I', self.interaction)
        self.array(client, 'UTdGameUISceneClient', 'ActiveScenes', [self.nodes[0]])

    def heard(self):
        """UIScene.InputSubscriptions: the widgets behind each key, for the first player."""
        data, count = self.read(self.nodes[0] + self.offset('UUIScene', 'InputSubscriptions'), '<II')
        out = {}
        for i in range(count):
            key, _, lists = self.read(data + 0x1C * i, '<III')
            _, _, widgets, n = self.read(lists, '<IIII')
            if n:
                out[self.names[key].lower()] = [self.ids[v] for v in struct.unpack('<%dI' % n, self.uc.mem_read(widgets, 4 * n))]
        return out

    # ---- the tree ----
    def build(self, rows):
        self.nodes = []
        client = self.object('UTdGameUISceneClient')
        self.put(self.interaction, 'UUIInteraction', 'SceneClient', '<I', client)
        for row in rows:
            number, chain, parent = int(row[0]), row[1].split('<'), int(row[2])
            self.learn(chain)
            kind = 'U' + chain[0]
            at = self.object(kind)
            self.nodes.append(at)
            self.ids[at] = str(number)
            hidden, never, mask, private, tab = (int(v) for v in row[3:8])
            self.put(at, kind, 'bHidden', '<I', hidden | 2 | never << 2)
            self.put(at, kind, 'PlayerInputMask', '<B', mask)
            self.put(at, kind, 'ZDepth', '<f', float(row[8]))
            self.array(at, kind, 'FocusControls', [0, 0], 8)
            self.array(at, kind, 'FocusPropagation', [0] * 5, 20)
            provider = self.object('UUIComp_Event')
            self.write(provider + 0x28, '<I', at)
            self.put(at, kind, 'EventProvider', '<I', provider)
            if number:
                scene, owner = self.nodes[0], self.nodes[parent] if parent else 0
                self.put(at, kind, 'Owner', '<II', owner, scene)
                self.put(at, kind, 'PrivateFlags', '<I', private)
                self.put(at, kind, 'TabIndex', '<i', tab)
                self.put(at, kind, 'DockTargets', '<I', at)
                self.write(at + self.offset(kind, 'DockTargets') + 0x2C, '<4B', 4, 4, 4, 4)  # tied to nothing
                self.put(at, kind, 'RenderBounds', '<4f', *map(float, row[9:13]))
                self.write(at + self.offset(kind, 'Rotation') + 16, '<16f', *ONES)
                self.put(at, kind, 'Position', '<4f4B4B', *map(float, row[9:13]), 1, 1, 1, 1, 0, 0, 0, 0)
            else:
                self.put(at, kind, 'SceneClient', '<I', client)
                self.put(at, kind, 'PlayerOwner', '<I', self.player)
            states = [self.state(at, 'U' + name) for name in row[13:]]
            self.array(at, kind, 'InactiveStates', states)
        for i, at in enumerate(self.nodes):
            kids = [self.nodes[int(r[0])] for r in rows if int(r[2]) == i]
            self.array(at, 'UUIScreenObject', 'Children', kids)

    def model(self, kind):
        """The default object of a class of states."""
        if kind not in self.models:
            self.models[kind] = at = self.object(kind)
            self.put(at, 'UUIState', 'StackPriority', '<B', self.priority[kind[1:]])
        return self.models[kind]

    def state(self, widget, kind):
        at = self.object(kind)
        self.write(at + 0x28, '<I', widget)
        self.write(at + 0x38, '<I', self.model(kind))  # the archetype
        self.put(at, 'UUIState', 'StackPriority', '<B', self.priority[kind[1:]])
        self.ids[at] = '%s.%s' % (self.ids[widget], kind[1:])
        return at

    def defaults(self, widget, first, *states):
        at = self.nodes[widget]
        self.put(at, 'UUIScreenObject', 'InitialState', '<I', 0 if first == '-' else self.type('U' + first))
        self.array(at, 'UUIScreenObject', 'DefaultStates', [0 if s == '-' else self.type('U' + s) for s in states])

    def bind(self, widget, field, target, function):
        at = self.nodes[widget]
        self.put(at, self.kinds[self.read(at + 0x34, '<I')], field, '<III', self.nodes[target], self.name(function), 0)

    def id(self, at):
        return int(self.ids[at]) if at else -1

    def state_line(self, i):
        at, out = self.nodes[i], ['is', str(i)]
        for state in self.items(at, 'StateStack'):
            mask, priority = self.read(state + self.offset('UUIState', 'PlayerIndexMask'), '<BB')
            out.append('%s:%d:%d' % (self.ids[state].split('.')[1], priority, mask))
        data = self.read(at + self.offset('UUIScreenObject', 'FocusControls'), '<I')
        return out + ['focus:%d:%d' % tuple(map(self.id, self.read(data, '<II')))]

    def link_line(self, i):
        at = self.nodes[i]
        data = self.read(at + self.offset('UUIScreenObject', 'FocusPropagation'), '<I')
        near, tab = (0, 0, 0, 0), 0
        if i:
            near = self.read(at + self.offset('UUIObject', 'NavigationTargets'), '<4I')
            tab = self.read(at + self.offset('UUIObject', 'TabIndex'), '<i')
        return ['links', str(i), str(tab), ' '.join(str(self.id(v)) for v in self.read(data, '<4I')),
                ' '.join(str(self.id(v)) for v in near)]

    def act(self, kind, type, state, *targets):
        """An operation of a sequence on widgets: did it raise its second output?"""
        kind = 'U' + kind
        op, links = self.object(kind), self.alloc(2 * 0x2C)
        self.put(op, 'USequenceOp', 'OutputLinks', '<III', links, 2, 2)
        self.array(op, 'USequenceAction', 'Targets', [self.nodes[int(t)] if int(t) >= 0 else 0 for t in targets])
        if kind == 'UUIAction_ActivateState':
            self.put(op, kind, 'StateType', '<I', self.type('U' + type))
            if state != '-':
                at = self.nodes[int(state.split('.')[0])]
                self.put(op, kind, 'TargetState', '<I', next(
                    s for s in self.items(at, 'StateStack') + self.items(at, 'InactiveStates') if self.ids[s] == state))
        self.call(self.read(self.read(op, '<I') + ACTIVATED, '<I'), op)
        return self.read(links + 0x2C + 0x18, '<I') & 1

    def tabs(self, control, previews, shown, *pairs):
        node = lambda i: self.nodes[int(i)] if int(i) >= 0 else 0
        at = node(control)
        self.put(at, 'UUITabControl', 'bAllowPagePreviews', '<I', int(previews))
        self.put(at, 'UUITabControl', 'ActivePage', '<I', node(shown))
        self.array(at, 'UUITabControl', 'Pages', [node(p) for p in pairs[::2]])
        for page, button in zip(pairs[::2], pairs[1::2]):
            self.put(node(page), 'UUITabPage', 'TabButton', '<I', node(button))
            self.put(node(button), 'UUITabButton', 'TabPage', '<I', node(page))

    def ask(self, at, name, given):
        """The answer to a script, or the number of the widget that is the answer."""
        if name == 'IsTargeted':  # a script of two arguments, a number and a place for a state, and its end
            spare, out, code = self.new('<I', 0), self.new('<I', 0), self.new('<4B', 1, 2, 0x16, 0x16)
            if not hasattr(self, 'opcodes'):
                self.opcodes = True
                self.write(OPCODES + 4, '<2I', self.thunk(2, lambda a: self.write(a[1], '<i', 0) or 0, 8),
                           self.thunk(2, lambda a: self.write(REFERENCE, '<I', self.spare) or 0, 8))
            self.spare = spare
            frame = self.new('<8I', 0, 0, at, code, 0, 0, 0, 0)
            self.call(ASK[name], at, frame, out)
            self.found = self.read(spare, '<I')
            return self.read(out, '<I')
        answer = self.call(ASK[name], at, *([] if name in ('GetPageCount', 'GetOwnerTabControl') else [given]))
        return int(answer != 0) if name == 'CanActivateButton' else answer if name == 'GetPageCount' else self.id(answer)

    def order(self, row):
        at = self.nodes[int(row[1])]
        slot = lambda n: self.read(self.read(at, '<I') + n, '<I')
        if row[0] in ('activate', 'deactivate'):
            return self.call(ACTIVATE if row[0] == 'activate' else DEACTIVATE, at, self.type('U' + row[2]), 0, 0)
        if row[0] in ('key', 'press', 'stick'):
            self.mode, self.modifiers = int(row[4]), 0
            self.put(at, self.kinds[self.read(at + 0x34, '<I')], 'SceneInputMode', '<B', self.mode)
            self.call(UPDATE_INPUT, self.read(self.interaction + self.offset('UUIInteraction', 'SceneClient'), '<I'))
            mine = lambda n: self.read(self.read(self.interaction, '<I') + n, '<I')
        if row[0] == 'press':
            return self.call(mine(PRESS), self.interaction, 0, self.name(row[2]), 0, int(row[3]), f32(1.0), 1)
        if row[0] == 'stick':
            self.now += float(row[5])
            return self.call(mine(AXIS), self.interaction, 0, self.name(row[2]), 0, f32(float(row[3])), f32(float(row[5])), 1)
        if row[0] == 'key':
            self.modifiers = int(row[5])
            return self.call(slot(SCENE_KEY), at, 0, self.name(row[2]), 0, int(row[3]), 0, 0)
        if row[0] == 'below':
            return self.call(slot(ENABLE_BELOW), at, 0, int(row[2]))
        if row[0] == 'meaning':
            key, meaning = self.name('XboxTypeS_A'), self.name(row[2])
            return self.call(slot(HANDLE_KEY), at, self.new('<IIIIIffIII', 0, 0, key, 0, int(row[3]), 0.0, 0.0, 0, meaning, 0))
        if row[0] == 'tie':
            face, to, target_face, padding, scale, change = int(row[2]), int(row[3]), int(row[4]), float(row[5]), int(row[6]), int(row[7])
            flags = self.nodes[0] + self.offset('UUIScene', 'bUpdateDockingStack')
            self.write(flags, '<I', self.read(flags, '<I') & ~3)
            return self.call(TIE, at, face, self.nodes[to] if to >= 0 else 0, target_face) and \
                self.call(slot(PADDING), at, face, f32(padding), scale, change)
        if row[0] == 'size':
            before, now = self.new('<ff', *map(float, row[2:4])), self.new('<ff', *map(float, row[4:6]))
            self.put(self.nodes[0], 'UUIScene', 'CurrentViewportSize', '<ff', *map(float, row[4:6]))
            return self.call(slot(RESIZED), at, before, now)
        if row[0] == 'extent':
            self.call(EXTENT, at, int(row[2]), int(row[3]), int(row[4]))
            mantissa, exponent = self.uc.reg_read(ux.UC_X86_REG_FP0 + (self.uc.reg_read(ux.UC_X86_REG_FPSW) >> 11 & 7))
            value = math.ldexp(mantissa, (exponent & 0x7FFF) - 16383 - 63) if exponent & 0x7FFF != 0x7FFF else math.inf if mantissa == 1 << 63 else math.nan
            self.found = f32(-value if exponent >> 15 else value)
            return 0
        if row[0] == 'resolve':
            return self.call(slot(RESOLVE), at, int(row[2]))
        if row[0] == 'align':
            return self.call(ALIGN[int(row[2])], 0, at, int(row[3]))
        if row[0] == 'act':
            return self.act(*row[2:])
        if row[0] == 'tab':
            sender = self.nodes[int(row[3])] if int(row[3]) >= 0 else 0
            return self.call(slot(TAB[row[2]]), at, sender, *([int(row[4])] if row[2] == 'way' else []), 0)
        if row[0] == 'ask':
            self.found = 0
            return self.ask(at, row[2], int(row[3]))
        if row[0] == 'whole':
            self.mode = int(row[2])
            return self.whole(at)
        if row[0] == 'first':
            return self.call(FIRST_STATE, at, 0)
        if row[0] == 'make':
            return self.call(slot(MAKE), at)
        if row[0] == 'focus':
            return self.call(slot(SET_FOCUS), at, 0, 0)
        if row[0] == 'focus_child':
            return self.call(slot(FOCUS_CHILD), at, self.nodes[int(row[2])] if int(row[2]) >= 0 else 0, 0)
        if row[0] == 'kill_focus':
            return self.call(slot(KILL_FOCUS), at, 0, 0)
        if row[0] == 'enable':
            return self.call(slot(ENABLE), at, int(row[2]), 0)
        if row[0] == 'ask':  # the functions of the script, with a call that leaves out both arguments
            if not self.nothing:
                self.nothing = self.new('<3B', 0xC2, 8, 0)  # ret 8
                self.write(OPERATIONS + 4 * EX_NOTHING, '<I', self.nothing)
            code = self.new('<3B', EX_NOTHING, EX_NOTHING, 0x16)
            result = self.new('<I', 0)
            self.call(QUESTIONS[row[2]], at, self.new('<4I', 0, 0, at, code), result)
            return self.read(result, '<I')
        return self.call(slot(REBUILD), at)

    def whole(self, scene):
        """The first opening of a scene, but for the variables of the scripts, the styles, the data store and the tool tips."""
        for function, words, cleaned in PARTS:
            self.answer(function, words, lambda a: 1, cleaned)
        nothing = self.thunk(1, lambda a: 0, 0)
        self.learn(['UIEvent_Initialized', 'UIEvent'])
        self.write(EVENT_INITIALIZED, '<II', self.type('UUIEvent_Initialized'), 1)  # found already
        store = self.alloc(0x200)
        self.write(store, '<I', self.new('<100I', *[nothing] * 100))
        self.put(scene, 'UUIScene', 'SceneData', '<I', store)
        for at in self.nodes[1:]:
            table = self.read(at, '<I')
            self.write(table + INITIALIZE, '<I', self.read(self.native['UUIObject']['vtable'] + INITIALIZE, '<I'))
            self.write(table + STYLES, '<I', nothing)
        for at in self.nodes:
            flags = at + self.offset('UUIScreenObject', 'bHidden')
            self.write(flags, '<I', self.read(flags, '<I') & ~2)
        return self.call(self.read(self.read(scene, '<I') + INITIALIZE, '<I'), scene, 0, 0)

    def ready(self, width, height):
        """For the last part: the size of the screen, a closing that is only heard, and widgets that are not made yet."""
        scene, client = self.nodes[0], self.read(self.interaction + self.offset('UUIInteraction', 'SceneClient'), '<I')
        self.put(scene, 'UUIScene', 'CurrentViewportSize', '<ff', width, height)
        self.put(scene, 'UUIScene', 'Position', '<4f4B4B', 0, 0, width, height, 1, 1, 1, 1, 0, 0, 0, 0)
        self.closed = 0
        self.answer(self.read(self.read(client, '<I') + CLOSE, '<I'), 2, self.close, 4)
        for i, at in enumerate(self.nodes):
            flags = at + self.offset('UUIScreenObject', 'bHidden')
            self.write(flags, '<I', self.read(flags, '<I') & ~2 | 2 * (i % 5 != 1))

    def close(self, a):
        self.closed += a[0] == self.nodes[0]
        return 1

    def ties(self, number, *faces):
        """The ties of a widget: written with the ones of ours, or read."""
        own = self.nodes[number]
        at = own + self.offset('UUIObject', 'DockTargets')
        if faces:
            to, face, padding, scale = zip(*(v.split() for v in faces))
            self.write(at + 4, '<4I', *(own if v == '0' else self.nodes[int(v)] if int(v) > 0 else 0 for v in to))
            self.write(at + 0x14, '<4f4B', *map(float, padding), *map(int, scale))
            self.write(at + 0x2C, '<4B', *map(int, face))
        to, padding, scale, face = (self.read(at + n, form) for n, form in ((4, '<4I'), (0x14, '<4f'), (0x24, '<4B'), (0x2C, '<4B')))
        return ['%s %d %.9g %d' % ('0' if t == own else self.id(t), f, p, s) for t, f, p, s in zip(to, face, padding, scale)]

    def place(self, number, *faces):
        """The place of a widget as it was written: written with the one of ours, or read."""
        at = self.nodes[number] + self.offset('UUIScreenObject', 'Position')
        if faces:
            value, scale, invalid = zip(*(map(int, v.split()) for v in faces[:4]))
            self.write(at, '<4I4B4BB', *value, *scale, *invalid, int(faces[4]))
            if number:
                self.write(self.nodes[number] + self.offset('UUIObject', 'DockTargets') + 0x28, '<I', int(faces[5]))
        v = self.read(at, '<4I4B4BB')
        locks = self.read(self.nodes[number] + self.offset('UUIObject', 'DockTargets') + 0x28, '<I') & 3 if number else 0
        return ['%d %d %d' % (v[i], v[4 + i], v[8 + i] != 0) for i in range(4)] + [str(v[12]), str(locks)]

    def solve(self, number, *faces):
        """Which faces of a widget are done, and where they are: written with the ones of ours, or read."""
        at = self.nodes[number]
        done, bounds = at + self.offset('UUIObject', 'DockTargets') + 0x30, at + self.offset('UUIObject', 'RenderBounds')
        if faces:
            self.write(done, '<4B', *(int(v.split()[0]) for v in faces))
            self.write(bounds, '<4I', *(int(v.split()[1]) for v in faces))
        return ['%d %d' % (d != 0, b) for d, b in zip(self.read(done, '<4B'), self.read(bounds, '<4I'))]

    def aligned(self, number, *sides):
        panel, align = self.nodes[number], self.object('UUIComp_AutoAlignment')
        self.put(panel, 'UUIContainer', 'AutoAlignment', '<I', align)
        self.write(align + OWNER, '<I', panel)
        self.put(align, 'UUIComp_AutoAlignment', 'HorzAlignment', '<BB', *map(int, sides))


def compare(path):
    rows = [line.split('\t') for line in pathlib.Path(path).read_text(encoding='utf-8').splitlines()]
    pc = Tree()
    # The class defaults of the player's package, as our side printed them.
    states = [r[1:] for r in rows if r[0] == 'state']
    pc.priority = {name: int(priority) for name, _, priority in states}
    for name, above, _ in states:
        pc.learn([name, above])
    pc.build([r[1:] for r in rows if r[0] == 'node'])
    pc.aliases([r[1:] for r in rows if r[0] == 'alias'])
    pc.axes([r[1:] for r in rows if r[0] == 'axis'], *next(r[1:] for r in rows if r[0] == 'stick'))
    for row in rows:
        if row[0] == 'default':
            pc.defaults(int(row[1]), *row[2:])
        elif row[0] == 'off':
            provider = pc.read(pc.nodes[int(row[1])] + pc.offset('UUIScreenObject', 'EventProvider'), '<I')
            pc.array(provider, 'UUIComp_Event', 'DisabledEventAliases', [v for name in row[2:] for v in (pc.name(name), 0)], 8)
        elif row[0] == 'tabs':
            pc.tabs(*row[1:])
        elif row[0] == 'forced':
            at = pc.nodes[int(row[1])] + pc.offset('UUIObject', 'NavigationTargets')
            pc.write(at + 16, '<4I4B', *(pc.nodes[int(v)] if int(v) >= 0 else 0 for v in row[2::2]), *map(int, row[3::2]))
        elif row[0] == 'cues':
            at = pc.nodes[int(row[1])]
            for field, cue in zip(row[2::2], row[3::2]):
                pc.put(at, pc.kinds[pc.read(at + 0x34, '<I')], field, '<I', pc.name(cue))
        elif row[0] == 'bound':
            pc.bind(int(row[1]), row[2], int(row[3]), row[4])
    checked, wrong, order = {}, 0, None
    for row in rows:
        kind = row[0]
        if kind == 'viewport':
            pc.ready(float(row[1]), float(row[2]))
        elif kind == 'place':
            pc.place(int(row[1]), *row[2:])
        elif kind == 'tied':
            pc.ties(int(row[1]), *row[2:])
        elif kind == 'solve':
            pc.solve(int(row[1]), *row[2:])
        elif kind == 'aligned':
            pc.aligned(int(row[1]), *row[2:])
        if kind == 'do':
            if pc.calls:
                wrong += 1
                print('  the PC calls more:', order, pc.calls[:3])
            order, pc.calls = row[1:], []
            answer = pc.order(order)
            heard = pc.heard()
            continue
        if kind == 'call':
            mine = ['call', *(pc.calls.pop(0) if pc.calls else ('-', 'nothing'))]
        elif kind == 'answer':
            mine = ['answer', str(int(answer != 0))]
        elif kind == 'ties':
            mine = [kind, row[1], *pc.ties(int(row[1]))]
        elif kind == 'placed':
            mine = [kind, row[1], *pc.place(int(row[1]))]
        elif kind == 'solved':
            mine = [kind, row[1], *pc.solve(int(row[1]))]
        elif kind == 'asked':
            flags = pc.read(pc.nodes[0] + pc.offset('UUIScene', 'bUpdateDockingStack'), '<I')
            mine = [kind, str(flags & 1), str(flags >> 1 & 1)]
        elif kind == 'closed':
            mine = [kind, str(pc.closed)]
        elif kind == 'told':
            mine = ['told', str(answer), str(pc.found)]
        elif kind == 'heard':
            mine = [kind, row[1], *heard.pop(row[1].lower(), ['nobody'])]
        elif kind == 'quiet':  # and no other key has a widget behind it
            mine = [kind, *('%s %s' % h for h in heard.items())]
        elif kind == 'made':
            mine = [kind, row[1], *(pc.kinds[pc.read(at + 0x34, '<I')][1:] for at in pc.items(pc.nodes[int(row[1])], 'InactiveStates'))]
        elif kind in ('is', 'links'):
            mine = pc.state_line(int(row[1])) if kind == 'is' else pc.link_line(int(row[1]))
        else:
            continue
        checked[kind] = checked.get(kind, 0) + 1
        if [v.lower() for v in mine] != [v.lower() for v in row]:  # as names are
            wrong += 1
            if wrong < 9:
                print('  after', order, '\n    ours', row[1:], '\n    PC  ', mine[1:])
            if wrong > 40:
                break
    print(pathlib.Path(path).name, checked, '%d different' % wrong)
    return wrong


if __name__ == '__main__':
    sys.exit(1 if sum(compare(p) for p in sys.argv[1:]) else 0)
