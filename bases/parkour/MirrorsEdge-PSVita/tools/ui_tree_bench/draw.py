"""The order in which the open scenes and their widgets are drawn, and how much of each is seen: the PC program against ours.

    amr_me_ui <dir> draw <seed> <count> > file ; python draw.py file [...]

The scenes of the client 0x011e6eb0 with the choice of the ones that are seen, one scene 0x00c5f770, its children with the
focused one over the others 0x00c79a70, and one widget 0x00c77ed0. What a widget draws is only heard here: its number, and
the opacity of the canvas at that moment, bit for bit.
"""
import pathlib, sys

from bench import Tree

ALL, RENDER, TRANSFORM = 0x11E6EB0, 0x260, 0xC745D0
FLUSH, PUSH, POP, SECTION, TILE, AFTER = 0xC38F80, 0xC39220, 0xC3A080, 0xC37CE0, 0xC3D0F0, 0xC3CC70
TRANSIENT, FIND_OBJECT, CANVAS_READY, FIND_NAME, FIND_CHILD = 0x1101A90, 0x1105510, 0x11029D0, 0x1117920, 0xC59160
KINDS = ('UUIButton', 'UUILabel', 'UUIImage', 'UUIPanel', 'UTdUIScene')


def compare(path):
    rows = [line.split('\t') for line in pathlib.Path(path).read_text(encoding='utf-8').splitlines()]
    pc = Tree()
    canvas, plain, heard = pc.alloc(0x100), pc.alloc(0x100), []
    viewport = pc.new('<I', pc.new('<100I', *[pc.thunk(1, lambda a: 0, 0)] * 100))
    for function, words, answer, popped in (
            (TRANSFORM, 2, lambda a: a[0], 8), (PUSH, 1, lambda a: 0, 4), (POP, 1, lambda a: 0, 0), (SECTION, 1, lambda a: 0, 4),
            (FLUSH, 1, lambda a: 0, 4), (TILE, 1, lambda a: 0, 0), (AFTER, 1, lambda a: 0, 4), (TRANSIENT, 1, lambda a: 0, 0),
            (FIND_OBJECT, 1, lambda a: plain, 0), (CANVAS_READY, 1, lambda a: 0, 0),
            (FIND_NAME, 3, lambda a: pc.write(pc.this(), '<II', 0, 0) or pc.this(), 12), (FIND_CHILD, 3, lambda a: 0, 12)):
        pc.answer(function, words, answer, popped)

    def draw(a):
        heard.append((str(parts.index(pc.this())), str(pc.read(a[0], '<I'))))
        return 0

    told, tables = pc.thunk(1, draw, 4), {}
    for kind in KINDS[:4]:
        tables[kind] = pc.new('<220I', *pc.read(pc.native[kind]['vtable'], '<220I'))
        pc.write(tables[kind] + RENDER, '<I', told)
    parts, client, checked, wrong, rounds = [], 0, 0, 0, 0
    for row in rows:
        kind, v = row[0], row[1:]
        if kind == 'round':
            parts, owners, rounds = [], [], rounds + 1
            client = pc.object('UTdGameUISceneClient')
            pc.write(client + 0x28, '<I', viewport)
            pc.write(client + 0x44, '<I', viewport)
            pc.put(client, 'UGameUISceneClient', 'OverlaySceneAlphaModulation', '<f', float(v[0]))
        elif kind == 'part':
            made = KINDS[int(v[0])]
            at = pc.object(made)
            if made in tables:
                pc.write(at, '<I', tables[made])
                scene = next(p for p in reversed(parts) if pc.kinds[pc.read(p + 0x34, '<I')] == KINDS[4])
                pc.put(at, made, 'Owner', '<II', parts[int(v[1])], scene)
            else:
                pc.write(at + 0x1E4, '<I', int(v[4]) << 11 | int(v[5]) << 10)
                pc.put(at, made, 'SceneClient', '<I', client)
            pc.put(at, made, 'bHidden', '<I', int(v[2]) | 2)
            pc.put(at, made, 'Opacity', '<f', float(v[3]))
            parts.append(at)
            owners.append(int(v[1]))
        elif kind == 'focus':
            i = int(v[0])
            pc.array(parts[i], 'UUIScreenObject', 'Children', [p for p, owner in zip(parts, owners) if owner == i])
            pc.array(parts[i], 'UUIScreenObject', 'FocusControls',
                     [w for one in v[1:] for w in (parts[int(one)] if int(one) >= 0 else 0, 0)], 8)
        elif kind == 'open':
            scenes = [p for p, owner in zip(parts, owners) if owner < 0]
            pc.put(client, 'UTdGameUISceneClient', 'DiskAccessScene', '<I', scenes.pop() if int(v[1]) else 0)
            pc.array(client, 'UTdGameUISceneClient', 'ActiveScenes', scenes)
            pc.write(canvas, '<f', 1.0)
            heard.clear()
            pc.call(ALL, client, canvas)
        else:
            checked += 1
            mine = (heard.pop(0) if heard else ('-', 'nothing')) if kind == 'draw' else tuple(heard)
            if mine != tuple(v):
                wrong += 1
                if wrong < 7:
                    print('  round', rounds, kind, 'ours', v, 'PC', mine)
                if wrong > 40:
                    break
    print(pathlib.Path(path).name, rounds, 'rounds,', checked, 'values,', wrong, 'different')
    return wrong or not checked


if __name__ == '__main__':
    sys.exit(1 if sum(compare(p) for p in sys.argv[1:]) else 0)
