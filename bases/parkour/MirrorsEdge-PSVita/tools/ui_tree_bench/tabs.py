"""The tabs of the pages Bonus and Objectives: the PC program against ours.

    amr_me_ui <dir> tabs <seed> <count> > file ; python tabs.py file [...]

Each round is one control with up to four pages and random sizes, places and owners, and one call: the docking of
the buttons, the order of their sides, the width they share, a new screen, a key, a control or a page that starts, the
names of its keys, and the functions of the scripts. What the super classes and the components are asked must be the same, in the same order,
and so must what is left in the widgets.
"""
import pathlib, struct, sys

from bench import Tree

CONTROL, BUTTON, PAGE = 'UUITabControl', 'UTdUITabButton', 'UUITabPage'
LAYOUT, LINKS, DOCK, SIZING_BASE = 0xE99A60, 0xE987F0, 0xC56070, 0xC5AC40
NODE, NODE_BASE, RESOLVE, RESOLVE_BASE, MOVE = 0xE9BB00, 0xC5FAE0, 0xE99E30, 0xC560D0, 0xC23F80
RESOLUTION, RESOLUTION_BASE, KEY_BASE = 0xE98830, 0xC7D910, 0xC83BE0
PAGE_START, PAGE_BASE, FIND_NAME = 0xE9B000, 0xC83890, 0x1117920
OWNER, MAY, TARGETED, ENABLED = 0xE9DD20, 0xE98990, 0xE99DA0, 0xC5A050
START, NAMES, NAMES_BASE = 0xE99FA0, 0xE9BC50, 0xC6CCB0
ASK = 0xE987B0
NEXT, PREVIOUS = 0x1FFC7C4, 0x1FFC7CC  # filled at 0xc2feb3 and 0xc2fed6 when the program starts
KINDS = (CONTROL, 'UUIPanel', CONTROL)


def compare(path):
    rows = [line.split('\t') for line in pathlib.Path(path).read_text(encoding='utf-8').splitlines()]
    pc = Tree()
    at = {}  # the widgets of the round by their names
    named = lambda a: next((n for n, v in at.items() if v == a), 'None')
    say = lambda who, what: pc.calls.append(named(who) + ' ' + what) or 1
    this = lambda what: say(pc.this(), what)

    def add(name, kind, owner=0):
        at[name] = o = pc.object(kind)
        pc.put(o, 'UUIObject', 'Owner', '<I', owner)
        pc.put(o, 'UUIObject', 'OwnerScene', '<I', at.get('Scene', 0))
        pc.write(o + 0x1C8, '<I', o)
        pc.write(o + 0x1F4, '<4B', 4, 4, 4, 4)
        return o

    pc.answer(DOCK, 6, lambda a: say(pc.this(), 'dock %d %s %d %d' % (a[0] & 0xFF, named(a[1]), a[2] & 0xFF, a[3])), 24)
    pc.answer(SIZING_BASE, 1, lambda a: 1, 4)
    pc.answer(NODE_BASE, 2, lambda a: this('node %d' % (a[1] & 0xFF)), 8)
    pc.answer(RESOLVE_BASE, 1, lambda a: this('above resolve %d' % (a[0] & 0xFF)), 4)
    pc.answer(RESOLUTION_BASE, 2, lambda a: this('above resolution'), 8)
    pc.answer(KEY_BASE, 1, lambda a: this('above key'), 4)
    pc.answer(PAGE_BASE, 2, lambda a: this('above initialize'), 8)

    def names_above(a):
        this('above names')
        add_name(a[0], 'FromAbove')
        return 0
    pc.answer(NAMES_BASE, 1, names_above, 4)
    pc.answer(MOVE, 5, lambda a: say(a[0], 'move %d %d %d' % (a[2], a[1], a[3])), 20)

    def find_name(a):
        pc.write(pc.this(), '<II', pc.name(pc.text(a[0])), 0)
        return pc.this()
    pc.answer(FIND_NAME, 3, find_name, 12)

    def add_name(array, text):
        data, count, room = pc.read(array, '<III')
        assert count < room
        pc.write(data + 8 * count, '<II', pc.name(text), 0)
        pc.write(array + 4, '<I', count + 1)

    def script(a):
        name = pc.names.get(a[0], '?')
        what = ' %d %d' % (pc.read(a[1], '<B'), pc.read(a[1] + 4, '<I') & 1) if name == 'EnableAutoSizing' else ''
        return this(name + what)
    pc.answer(pc.read(pc.native['UUIScreenObject']['vtable'] + 0xF4, '<I'), 3, script, 12)
    pc.answer(pc.read(pc.native['UUIComp_DrawString']['vtable'] + 0xF4, '<I'), 3, script, 12)
    for kind in (CONTROL, BUTTON, PAGE, 'UUIPanel', 'UUIScene', 'UUIComp_DrawString', 'UUIState_TargetedTab', 'UUIState_Enabled', 'UUIState_Disabled'):
        pc.type(kind)
    # A button with a text asks its text: the bench of the widgets has that one.
    pc.write(pc.table(BUTTON) + 0x28C, '<I', pc.thunk(2, lambda a: this('node %d' % (a[1] & 0xFF)), 8))
    pc.mark()

    checked, wrong, order, done, answer = 0, 0, None, {}, 0
    pages = []

    def run(what, a, b, text):
        control = at['Control']
        if what == 'links':
            return pc.call(LINKS, control, 0)
        if what == 'resolution':
            return pc.call(RESOLUTION, control, pc.alloc(8), pc.alloc(8))
        if what == 'ask':
            pc.put(at['Scene'], 'UUIScene', 'bUpdateDockingStack', '<I', 0)
            return pc.call(ASK, control)
        if what == 'node':
            words = text.split()
            data = b''.join(struct.pack('<IBxxx', at[words[i]], int(words[i + 1])) for i in range(0, len(words), 2))
            n = len(words) // 2
            return pc.call(NODE, control, pc.new('<III', pc.new('%ds' % len(data), data) if n else 0, n, n), a)
        if what == 'resolve':
            return pc.call(RESOLVE, control, a)
        if what == 'start':  # the lists of parts to restyle that the buttons make here have no counterpart in ours
            return pc.call(START, control, at['Scene'], 0)
        if what == 'names':
            pc.write(NEXT, '<II', pc.name('NextPage'), 0)
            pc.write(PREVIOUS, '<II', pc.name('PreviousPage'), 0)
            array = pc.new('<III', pc.alloc(8 * 16), 0, 16)
            for one in text.split():
                add_name(array, one)
            pc.call(NAMES, control, array)
            return array
        if what == 'key':
            one = add('One', BUTTON if b else 'UUITabButton', control if a else add('Panel', 'UUIPanel'))
            event = pc.alloc(0x40)
            pc.write(event + 0x20, '<II', pc.name(text), 0)
            return pc.call(pc.read(pc.read(one, '<I') + 0x200, '<I'), one, event)
        if what == 'page':
            one = add('One', PAGE)
            pc.put(one, PAGE, 'TabButton', '<I', add('Before', BUTTON))
            words, held = text.split(), {0: []}
            for i in range(b):
                kid = add('Kid%d' % i, 'UUIPanel', one)
                deep, target, function = int(words[3 * i]), int(words[3 * i + 1]), words[3 * i + 2]
                held.setdefault(deep, []).append(kid)
                pc.write(kid + 0x124, '<III', (0, one, control)[target], 0 if function == 'None' else pc.name(function), 0)
            for deep, kids in held.items():
                pc.array(at['Kid%d' % (deep - 1)] if deep else one, 'UUIPanel', 'Children', kids)
            owner = (0, add('Owner', BUTTON), 0)[a] if a < 2 else (add('Owner', BUTTON), add('Panel', 'UUIPanel'))[1]
            return pc.call(PAGE_START, one, at['Scene'], owner)
        if what == 'holder':
            one, button, last = add('One', PAGE), add('OneButton', BUTTON), {}
            words, count = text.split(), [0, 0]
            for i in range(0, len(words), 2):
                c, kind = int(words[i]), KINDS[int(words[i + 1])]
                o = add('AB'[c] + str(count[c]), kind)
                count[c] += 1
                pc.put(last.get(c, (one, button)[c]), 'UUIObject', 'Owner', '<I', o)
                last[c] = o
            pc.put(one, PAGE, 'TabButton', '<I', button if a else 0)
            if a == 2:
                pc.put(one, 'UUIObject', 'Owner', '<I', button)
            return pc.call(OWNER, one)
        if what == 'may':
            button = at['OneButton']

            def state(o, kind):
                s = pc.object(kind)
                pc.write(s + pc.offset('UUIState', 'PlayerIndexMask'), '<B', 1)
                return s
            on = lambda bit: 'UUIState_Enabled' if a & bit else 'UUIState_Disabled'
            pc.put(button, 'UUIObject', 'Owner', '<I', control)
            pc.array(button, BUTTON, 'StateStack', [state(button, on(1))] + ([state(button, 'UUIState_TargetedTab')] if a & 8 else []))
            pc.array(control, CONTROL, 'StateStack', [state(control, on(2))])
            pc.array(at['Scene'], 'UUIScene', 'StateStack', [state(at['Scene'], 'UUIState_Enabled')])
            pc.put(button, 'UUITabButton', 'TabPage', '<I', at['One'] if a & 4 else 0)
            return pc.call(MAY, button, 0)
        if what == 'targeted':
            pc.put(at['One'], PAGE, 'TabButton', '<I', at['OneButton'])
            pc.array(control, CONTROL, 'Pages', pages + [at['One']])
            return pc.call(TARGETED, control, 0)
        raise KeyError(what)

    for line, row in enumerate(rows):
        what, v = row[0], row[1:]
        if what == 'round':
            pc.reset()
            at.clear(), pages.clear(), pc.models.clear()
            pc.calls = []
            add('Scene', 'UUIScene')
            add('Control', CONTROL)
        elif what == 'control':
            side, update, *edges, resolved, size, scale, down, padding, scale2, down2 = map(int, v)
            c = at['Control']
            pc.put(c, CONTROL, 'TabDockFace', '<BB', side, 1)
            pc.put(c, CONTROL, 'bAllowPagePreviews', '<I', 2 * update)
            pc.write(c + 0x3C, '<4I4B', *edges, 1, 1, 1, 1)
            pc.write(c + 0x200, '<4I', *edges)
            pc.write(c + 0x1F8, '<4B', *[resolved >> i & 1 for i in range(4)])
            pc.put(c, CONTROL, 'TabButtonSize', '<IBB', size, scale, down)
            pc.write(c + pc.offset(CONTROL, 'TabButtonPadding') + 8, '<IBB', padding, scale2, down2)
        elif what == 'pages':
            for i, kind in enumerate(v):
                page = add('Page%d' % i, PAGE)
                pages.append(page)
                if int(kind):
                    button = add('Button%d' % i, BUTTON, at['Control'])
                    pc.put(page, PAGE, 'TabButton', '<I', button)
                    pc.put(page, 'UUIObject', 'Owner', '<I', button)
                    if int(kind) == 2:
                        text = at['Text%d' % i] = pc.object('UUIComp_DrawString')
                        pc.write(text + 0x28, '<I', button)
                        pc.put(button, 'UUILabelButton', 'StringRenderComponent', '<I', text)
            pc.array(at['Control'], CONTROL, 'Pages', pages)
        elif what == 'run':
            pc.calls, order = [], (line + 1, *v)
            done[v[0]] = done.get(v[0], 0) + 1
            answer = run(v[0], int(v[1]), int(v[2]), v[3] if len(v) > 3 else '')
            pc.calls = [c if isinstance(c, str) else ' '.join(c) for c in pc.calls]
        else:
            if what == 'call':
                mine, v = [pc.calls.pop(0)] if pc.calls else ['nothing'], ['\t'.join(v)]
            elif what == 'done':
                mine = pc.calls
            elif what == 'flag':
                mine = [pc.read(at['Control'] + pc.offset(CONTROL, 'bAllowPagePreviews'), '<I') >> 1 & 1]
            elif what == 'scene':  # docking, positions, navigation, styles, texts
                held = pc.read(at['Scene'] + pc.offset('UUIScene', 'bUpdateDockingStack'), '<I')
                mine = [held >> i & 1 for i in (0, 1, 2, 4, 5)]
            elif what == 'bounds':
                mine = [v[0], *pc.read(at[v[0]] + 0x200, '<4I')]
            elif what == 'from':
                mine = [named(answer) if answer else 'None']
            elif what == 'answer':
                mine = [int(answer != 0)]
            elif what == 'names':
                data, count = pc.read(answer, '<II')
                mine = [pc.names[pc.read(data + 8 * i, '<I')] for i in range(count)]
            elif what == 'button':
                mine = [named(pc.read(at['One'] + pc.offset(PAGE, 'TabButton'), '<I'))]
            elif what == 'bound':
                mine = []
                for i in range(len(v) // 2):
                    to, function = pc.read(at['Kid%d' % i] + 0x124, '<II')
                    mine += [named(to) if to else 'None', pc.names.get(function, 'None') if function else 'None']
            else:
                raise KeyError(what)
            checked += 1
            if [str(m).lower() for m in mine] != [m.lower() for m in v]:
                wrong += 1
                if wrong < 9:
                    print('  line', line + 1, 'after', order, what, '\n    ours', v, '\n    PC  ', mine)
                if wrong > 40:
                    break
    print(pathlib.Path(path).name, checked, 'values,', done, 'calls,', wrong, 'different')
    return wrong or not checked


if __name__ == '__main__':
    sys.exit(1 if sum(compare(p) for p in sys.argv[1:]) else 0)
