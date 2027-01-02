"""The small functions that the other benches leave out: the PC program against ours.

    amr_me_ui <dir> rest <seed> <count> > file ; python rest.py file [...]

A scroll bar that starts, gives its styles to its three parts and docks them; a tab control that gives its two styles to
its buttons; a face of a list on the stack of docks, with and without the component of its cells; a widget that gets a
child; a store that gets and loses its player; the list that a store has not; the name of the store of the pictures.
"""
import pathlib, struct, sys

from bench import Tree

BAR, LIST, CONTROL, BUTTON, PAGE = 'UUIScrollbar', 'UUIList', 'UUITabControl', 'UTdUITabButton', 'UUITabPage'
START, START_BASE, DRAW, DRAW_BASE = 0xC846D0, 0xC83890, 0xC789A0, 0xC59470
BAR_STYLE, TAB_STYLE, GIVE_STYLE, STYLE_NAME = 0xC82330, 0xE9AEC0, 0xC81370, 0xC45710
NODE, COMPLAIN, ADDED, REGISTERED, UNREGISTERED, NO_LIST, PICTURES = 0xC867E0, 0xC53800, 0xC55E50, 0xCB11F0, 0xCB1230, 0xC46BE0, 0xCB93C0
MARKER = 0xC24090  # the scale of the marker, which the packages already hold
# Names that the program fills when it starts, at 0xaf5d61, 0xaf6d51 and 0xaf7153.
EVENTS = {0x1FF9798: 'AddedChild', 0x1FF9AF8: 'Registered', 0x1FF9BD0: 'Unregistered'}
FIXED_NAME = 0x1116538  # push of a number, then of its text
DOCK = 0x1C8  # the docks of a widget
INSERT, STYLES, NODE_SLOT = 0x124, 0x26C, 0x28C


def compare(path):
    rows = [line.split('\t') for line in pathlib.Path(path).read_text(encoding='utf-8').splitlines()]
    pc = Tree()
    at = {}
    named = lambda a: 'None' if not a else next((n for n, v in at.items() if v == a), '?')
    say = lambda what: pc.calls.append(what) or 1
    for address, name in EVENTS.items():
        pc.write(address, '<II', pc.name(name), 0)

    def add(name, kind, owner=0):
        at[name] = o = pc.object(kind)
        if 'Data' not in kind and kind != 'ULocalPlayer' and name != 'Scene':
            pc.put(o, 'UUIObject', 'Owner', '<I', owner)
            pc.put(o, 'UUIObject', 'OwnerScene', '<I', at['Scene'])
            pc.write(o + DOCK, '<I', o)
            pc.write(o + DOCK + 0x2C, '<4B', 4, 4, 4, 4)
        return o

    def script(a):
        name = pc.names.get(a[0], '?%x' % a[0])
        given = pc.read(a[1], '<II')
        what = ' '.join([named(pc.this()), name, named(given[0])] + ([named(given[1])] if name == 'AddedChild' else []))
        return say(what) and 0

    def style_name(a):
        text = pc.names[pc.read(pc.this(), '<I')]
        pc.write(a[0], '<III', *pc.string(text))
        return a[0]

    pc.answer(START_BASE, 2, lambda a: say('%s above initialize %s %s' % (named(pc.this()), named(a[0]), named(a[1]))), 8)
    pc.answer(DRAW_BASE, 0, lambda a: say(named(pc.this()) + ' above pre render'), 0)
    pc.answer(GIVE_STYLE, 5, lambda a: say('%s takes %s' % (named(pc.this()), pc.names[a[1]])), 20)
    pc.answer(STYLE_NAME, 2, style_name, 8)
    pc.answer(COMPLAIN, 0, lambda a: 0, 0)
    pc.answer(MARKER, 4, lambda a: 1, 16)
    pc.answer(pc.read(pc.native['UUIScreenObject']['vtable'] + 0xF4, '<I'), 3, script, 12)
    pc.answer(pc.read(pc.native['UUIDataStore']['vtable'] + 0xF4, '<I'), 3, script, 12)
    for kind in (BAR, LIST, CONTROL, BUTTON, PAGE, 'UUIPanel', 'UUIScene', 'UUIScrollbarButton', 'UUIScrollbarMarkerButton'):
        pc.type(kind), pc.table(kind)
    # Every part is in the packages: put in again, it stays where it is. The list of its styles has no counterpart in ours.
    pc.write(pc.table(BAR) + INSERT, '<I', pc.thunk(3, lambda a: 0, 12))
    for kind in ('UUIScrollbarButton', 'UUIScrollbarMarkerButton'):
        pc.write(pc.table(kind) + STYLES, '<I', pc.thunk(0, lambda a: 0, 0))
    answers = {}

    def node(a):
        say('%s node %d %d' % (named(pc.this()), a[1] & 0xFF, pc.read(a[0] + 4, '<I')))
        return answers[named(pc.this())]
    pc.write(pc.table('UUIPanel') + NODE_SLOT, '<I', pc.thunk(2, node, 8))
    pc.mark()

    checked, wrong, order, done, bad, answer, stack = 0, 0, None, {}, {}, 0, 0
    zero = lambda word: 0 if word == 0x80000000 else word

    def run(what, v):
        nonlocal stack
        if what == 'start':
            return pc.call(START, at['Bar'], at['Scene'], at.get(v[0], 0))
        if what == 'before':
            return pc.call(DRAW, at['Bar'])
        if what == 'style':
            reference = pc.new('<III', pc.name(v[1]), 0, 0)
            return pc.call(BAR_STYLE if v[0] == 'Bar' else TAB_STYLE, at[v[0]], 0, reference, 0, 0)
        if what == 'node':
            held = b''.join(struct.pack('<IBxxx', at[v[i]], int(v[i + 1])) for i in range(1, len(v), 2))
            n = len(v) // 2
            stack = pc.new('<III', pc.new('%ds' % len(held), held) if n else 0, n, n)
            return pc.call(NODE, at['List'], stack, int(v[0]))
        if what == 'added':
            deep, owner = int(v[0]), 0
            for i in range(deep):
                owner = add('Owner%d' % i, 'UUIPanel', owner)
            return pc.call(ADDED, owner, owner, add('Child', 'UUIPanel'))
        if what in ('registered', 'unregistered'):
            if 'Store' not in at:
                add('Store', 'UUIDataStore')
                if v[0] != 'None':
                    add('Player', 'ULocalPlayer')
            return pc.call(REGISTERED if what == 'registered' else UNREGISTERED, at['Store'], at.get('Player', 0))
        if what == 'no list':
            out = pc.new('<II', 0x1234, 0x5678)
            pc.call(NO_LIST, at['Store'], out, 0)
            return pc.read(out, '<I') | pc.read(out + 4, '<I')
        if what == 'pictures':
            out = pc.new('<II', 0x1234, 0x5678)
            pc.call(PICTURES, add('Pictures', 'UUIDataStore_Images'), out)
            return out
        raise KeyError(what)

    for line, row in enumerate(rows):
        what, v = row[0], row[1:]
        if what == 'round':
            pc.reset()
            at.clear(), pc.models.clear()
            pc.calls = []
            add('Scene', 'UUIScene')
        elif what == 'bar':
            bar = add('Bar', BAR, add('List', LIST))
            for i, name in enumerate(('IncrementButton', 'DecrementButton', 'MarkerButton')):
                pc.put(bar, BAR, name, '<I', add(name, 'UUIScrollbarMarkerButton' if i == 2 else 'UUIScrollbarButton', bar))
            pc.write(bar + 0x28, '<I', at['List'])  # what holds it in the package, the same object as its owner
            pc.write(at['MarkerButton'] + 0x4C, '<4B', 5, 3, 5, 3)  # as in the packages
            pc.put(bar, BAR, 'BarWidth', '<IBB', int(v[0]), 0, 0)
            pc.put(bar, BAR, 'ButtonsExtent', '<IBB', int(v[1]), 0, 1)
            pc.put(bar, BAR, 'ScrollbarOrientation', '<B', 1)
            pc.put(bar, BAR, 'bAddCornerPadding', '<I', int(v[2]))
        elif what == 'pages':
            control, pages = add('Control', CONTROL), []
            for i, there in enumerate(v):
                pages.append(add('Page%d' % i, PAGE, control))
                pc.put(pages[i], PAGE, 'TabButton', '<I', add('Button%d' % i, BUTTON, control) if int(there) else 0)
            pc.array(control, CONTROL, 'Pages', pages)
        elif what == 'list':
            add('List', LIST), add('Panel', 'UUIPanel'), add('Other', 'UUIPanel')
            if int(v[0]):
                cells = pc.object('UUIComp_ListPresenter')
                pc.write(cells + 0x28, '<I', at['List'])
                pc.put(at['List'], LIST, 'CellDataComponent', '<I', cells)
            answers.update(Panel=int(v[1]), Other=int(v[2]))
        elif what == 'dock':
            o = at[v[0]] + DOCK
            for face in range(4):
                to, on, padding = v[1 + 3 * face:4 + 3 * face]
                pc.write(o + 4 + 4 * face, '<I', at.get(to, 0))
                pc.write(o + 0x14 + 4 * face, '<I', int(padding))
                pc.write(o + 0x2C + face, '<B', int(on))
        elif what == 'self':
            o = at['List'] + DOCK
            for face in range(4):
                scene_target, on, linking = map(int, v[3 * face:3 * face + 3])
                if scene_target:
                    pc.write(o + 4 + 4 * face, '<I', at['List'])
                pc.write(o + 0x2C + face, '<B', on)
                pc.write(o + 0x34 + face, '<B', linking)
        elif what == 'run':
            if pc.calls:
                wrong += 1
                bad[order[1]] = bad.get(order[1], 0) + 1
                print('  line', line + 1, 'after', order, 'only the PC:', pc.calls)
            pc.calls, order = [], (line + 1, *v)
            done[v[0]] = done.get(v[0], 0) + 1
            answer = run(v[0], v[1:])
        else:
            if what == 'call':
                mine = [pc.calls.pop(0)] if pc.calls else ['nothing']
            elif what == 'done':
                mine = pc.calls
                pc.calls = []
            elif what == 'answer':
                mine = [int(answer != 0)]
            elif what == 'docked':
                o, mine = at[v[0]] + DOCK, [v[0]]
                for face in range(4):
                    mine += [named(pc.read(o + 4 + 4 * face, '<I')), pc.read(o + 0x2C + face, '<B'), zero(pc.read(o + 0x14 + 4 * face, '<I'))]
            elif what == 'stack':
                data, count = pc.read(stack, '<II')
                mine = []
                for i in range(count):
                    mine += [named(pc.read(data + 8 * i, '<I')), pc.read(data + 8 * i + 4, '<B')]
            elif what == 'linking':
                mine = pc.read(at['List'] + DOCK + 0x34, '<4B')
            elif what == 'tag':
                number, more = pc.read(answer, '<II')
                push, fixed, push_text, text = pc.read(FIXED_NAME, '<BIBI')
                assert (push, push_text) == (0x68, 0x68)
                mine = [pc.text(text) if (number, more) == (fixed, 0) else number]
            else:
                raise KeyError(what)
            checked += 1
            if [str(m) for m in mine] != v:
                wrong += 1
                bad[order[1]] = bad.get(order[1], 0) + 1
                if wrong < 9:
                    print('  line', line + 1, 'after', order, what, '\n    ours', v, '\n    PC  ', mine)
    print(pathlib.Path(path).name, checked, 'values,', done, 'calls,', wrong, 'different', bad or '')
    return wrong or not checked


if __name__ == '__main__':
    sys.exit(1 if sum(compare(p) for p in sys.argv[1:]) else 0)
