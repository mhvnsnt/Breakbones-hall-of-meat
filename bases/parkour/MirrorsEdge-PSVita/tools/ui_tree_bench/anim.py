"""The animations of the widgets: 0x00c5afe0, 0x00c5b090 and 0x00fcab60 of the PC program against ours.

    amr_me_ui <dir> anim <seed> <count> > file ; python anim.py file [...]

Opacities, colours, times and counts of turns must have the same bits after each step.
"""
import pathlib, sys

from bench import Tree

TICK, SHOW_IMAGE, SHOW_TEXT = 0x230, 0xC8F770, 0xC8D960  # a slot, and what draws a component again
FMOD = 0x1311738  # of the C library: an exact remainder, with the numbers on the x87 stack
REMAINDER = bytes.fromhex('d9c9 d9f8 dfe0 9e 7af9 ddd9 c3')


def compare(path):
    rows = [line.split('\t') for line in pathlib.Path(path).read_text(encoding='utf-8').splitlines()]
    pc = Tree()
    for function in (SHOW_IMAGE, SHOW_TEXT):
        pc.answer(function, 1, lambda a: 0, 0)
    pc.uc.mem_write(FMOD, REMAINDER)
    checked, wrong, entries, turn = 0, 0, [], 0
    parts = {'image': ('UUIImage', 'ImageComponent', 'UUIComp_DrawImage', 0x80),
             'label': ('UUILabel', 'StringRenderComponent', 'UUIComp_DrawString', 0xF4)}

    def tell(event):
        pc.calls.append(event)
        return 1

    for number, row in enumerate(rows):
        kind, v = row[0], row[1:]
        if kind == 'widget':
            name, field, inner, style = parts[v[0]]
            widget, component = pc.object(name), pc.object(inner)
            pc.put(widget, name, field, '<I', component)
            entries, look = [], component + style
        elif kind == 'entry':
            entries.append((list(map(int, v)), []))
        elif kind == 'track':
            entries[-1][1].append((int(v[0]), []))
        elif kind == 'key':
            entries[-1][1][-1][1].append(list(map(int, v)))
        elif kind == 'before':
            pc.put(widget, name, 'Opacity', '<I', int(v[0]))
            pc.write(look, '<4I', *map(int, v[1:5]))
            pc.write(look + 28, '<I', int(v[5]))
            stack = pc.alloc(0x2C * len(entries))
            for i, ((length, rate, at, playing, loops), tracks) in enumerate(entries):
                sequence, list_at = pc.object('UUIAnimationSeq'), pc.alloc(0x1C * len(tracks))
                for k, (type_, keys) in enumerate(tracks):
                    data = pc.alloc(0x3C * len(keys))
                    for j, key in enumerate(keys):
                        pc.write(data + 0x3C * j, '<6I', *key)
                    pc.write(list_at + 0x1C * k, '<IIIIIII', type_, 0, 0, data, len(keys), len(keys), 0)
                pc.write(sequence + 0x44, '<IIII', length, list_at, len(tracks), len(tracks))
                pc.write(stack + 0x2C * i, '<IIIII', sequence, rate, at, playing | loops << 1, 0)
            pc.put(widget, name, 'AnimStack', '<III', stack, len(entries), len(entries))
        elif kind == 'step':
            pc.calls, turn = [], 0
            pc.call(pc.read(pc.read(widget, '<I') + TICK, '<I'), widget, int(v[0]))
        elif kind in ('call', 'after', 'at'):
            if kind == 'call':
                mine = [pc.calls.pop(0)[1] if pc.calls else 'nothing']
            elif kind == 'after':
                mine = [pc.read(widget + pc.offset(name, 'Opacity'), '<I'), *pc.read(look, '<4I'), pc.read(look + 28, '<I') & 1]
                if pc.calls:
                    mine.append(pc.calls)
            else:
                mine, turn = [pc.read(stack + 0x2C * turn + 8, '<I'), pc.read(stack + 0x2C * turn + 16, '<i')], turn + 1
            checked += 1
            if [str(m).lower() for m in mine] != [m.lower() for m in v]:
                wrong += 1
                if wrong < 6:
                    print('  line', number + 1, kind, '\n    ours', v, '\n    PC  ', mine)
    print(pathlib.Path(path).name, checked, 'values,', wrong, 'different')
    return wrong or not checked


if __name__ == '__main__':
    sys.exit(1 if sum(compare(p) for p in sys.argv[1:]) else 0)
