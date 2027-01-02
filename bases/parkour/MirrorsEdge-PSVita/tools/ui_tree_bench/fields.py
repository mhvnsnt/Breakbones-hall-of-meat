"""A provider whose fields and lists of texts the scripts make (UIDynamicFieldProvider): the PC program against ours.

    amr_me_ui <dir> providers <seed> <count> > file ; python fields.py file [...]

Fifty random calls on one provider: the fields, their values, the lists of texts with their cells, for a while and for
good. What each call answers and leaves must be the same.
"""
import pathlib, struct, sys

from bench import Tree

KIND, FIELDS = 'UUIDynamicFieldProvider', 0xCB5E70
# The function, and what it is given: n a name, s a text, a texts, o an empty array of names, i a number, b yes or no, p where a number goes.
CALLS = {'InitializeRuntimeFields': (0xCC1B20, ''), 'AddField': (0xCBB9E0, 'nibp'), 'RemoveField': (0xCC6C60, 'n'), 'FindFieldIndex': (0xCB3750, 'nb'),
         'ClearFields': (0xCC6CC0, 'b'), 'GetCollectionValueSchema': (0xCD42A0, 'nob'), 'GetCollectionValueArray': (0xCCB000, 'nabn'),
         'SetCollectionValueArray': (0xCD6A50, 'nabibn'), 'InsertCollectionValue': (0xCD6C70, 'nsibbn'),
         'RemoveCollectionValue': (0xCC6DB0, 'nsbn'), 'RemoveCollectionValueByIndex': (0xCC1B90, 'nibn'),
         'ReplaceCollectionValue': (0xCC1C40, 'nssbn'), 'ReplaceCollectionValueByIndex': (0xCC1D00, 'nisbn'),
         'ClearCollectionValueArray': (0xCD6BD0, 'nbn'), 'GetCollectionValue': (0xCC1DC0, 'nisbn'), 'FindCollectionValueIndex': (0xCC1E80, 'nsbn')}


def compare(path):
    rows = [line.split('\t') for line in pathlib.Path(path).read_text(encoding='utf-8').splitlines()]
    pc = Tree()
    pc.write(pc.imports['_wcsicmp'], '<I', pc.thunk(2, lambda a: int(pc.text(a[0]).lower() != pc.text(a[1]).lower()), 0))

    def find_name(a):
        text = pc.text(a[0])
        pc.write(pc.this(), '<II', 0 if text in ('', 'None') else pc.name(text), 0)
        return pc.this()
    pc.answer(0x1117920, 3, find_name, 12)
    pc.type(KIND), pc.table(KIND)
    pc.name('Alpha'), pc.name('Beta'), pc.name('Gamma'), pc.name('Delta')
    made, ran = [], []

    def make(a):  # the class, the store that owns it...
        made[:] = [pc.kinds[a[0]][1:]]
        return o
    pc.answer(0x1110DD0, 10, make, 0)
    pc.uc.hook_add(4, lambda uc, address, size, data: ran.append(address), None, 0xCC1B20, 0xCC1B20)
    pc.mark()

    def cut(at):
        data, count = pc.read(at, '<II')
        return pc.text(data) if count else ''

    def numbers(at, form, size):
        data, count = pc.read(at, '<II')
        return [struct.unpack('<' + form, pc.uc.mem_read(data + size * i, struct.calcsize('<' + form))) for i in range(count)]

    def give(kind, text):
        if kind == 'n':
            return [0 if text == 'None' else pc.name(text), 0], None
        if kind in 'ib':
            return [int(text)], None
        if kind == 'p':
            at = pc.new('<i', int(text))
            return [at], lambda: str(pc.read(at, '<i'))
        if kind == 's':
            at = pc.new('<III', *pc.string(text[1:]))
            return [at], lambda: cut(at)
        words, count = text.rsplit('/', 1)
        words = words.split('|') if int(count) else []
        data = b''.join(struct.pack('<III', *pc.string(w)) if kind == 'a' else struct.pack('<II', pc.name(w), 0) for w in words)
        at = pc.new('<III', pc.new('%ds' % len(data), data) if data else 0, len(words), len(words))
        if kind == 'a':
            return [at], lambda: '|'.join(cut(pc.read(at, '<I') + 12 * i) for i in range(pc.read(at + 4, '<I')))
        return [at], lambda: '|'.join(pc.names[n] for n, in numbers(at, 'I', 8))

    def fill(at, v):
        pc.write(at + 8, '<B', int(v[0]))
        pc.write(at + 0xC, '<III', *pc.string(v[1][1:]))
        held = list(map(int, v[2].split()))
        pc.write(at + 0x1C, '<III', pc.new('<%di' % len(held), *held) if held else 0, len(held), len(held))
        pc.write(at + 0x28, '<5I', *map(int, v[3:8]))

    def value(at):
        *parts, whole = pc.read(at + 0x28, '<5I')
        return [pc.read(at + 8, '<B'), "'" + cut(at + 0xC), ''.join(' %d' % n for n, in numbers(at + 0x1C, 'i', 4)), *parts, whole & 1]

    checked, wrong, done, outs, o, order = 0, 0, {}, [], 0, None
    for line, row in enumerate(rows):
        what, v = row[0], row[1:]
        if what == 'round':
            pc.reset()
            pc.models.clear()
            o = pc.object(KIND)
            store, scene = pc.object('UUIDataStore_Registry'), pc.object('USceneDataStore')
            starts = []  # 0xCD75D0 and 0xCD7550: a store without its provider makes one, and has its fields copied
            for address, at, place in ((0xCD75D0, store, pc.offset('UUIDataStore_Registry', 'RegistryDataProvider')),
                                       (0xCD7550, scene, pc.offset('USceneDataStore', 'SceneDataProvider'))):
                ran.clear()
                pc.call(address, at)
                starts.append(made[0] if pc.read(at + place, '<I') == o and ran else 'None')
            doors = {'get': (0xCC2350, o), 'set': (0xCBBB80, o), 'get registry': (0xCB1340, store), 'set registry': (0xCB34F0, store),
                     'get scene': (0xCB1280, scene), 'set scene': (0xCB12A0, scene)}
            assert pc.call(0xCB12C0, scene) == o  # the provider that answers for a scene
            continue
        if what == 'run':
            order, name = (line + 1, *v), v[0]
            done[name] = done.get(name, 0) + 1
            if name in doors:
                held = pc.alloc(0x40)
                if name.startswith('set'):
                    fill(held, v[2:])
                answer = pc.call(*doors[name], pc.new('<III', *pc.string(v[1])), held, -1)
                continue
            address, kinds = CALLS[name]
            given = [give(k, text) for k, text in zip(kinds, v[1:], strict=True)]
            answer = pc.call(address, o, *sum((words for words, _ in given), []))
            outs = [out for _, out in given if out]
            continue
        if what == 'start':
            mine = starts
        elif what == 'answer':
            mine = [answer - (answer >> 31 << 32) if 'Index' in order[1] and order[1].startswith('Find') else int(answer != 0)]
        elif what == 'out':
            mine = ["'" + outs.pop(0)()]
        elif what == 'value':
            mine = value(held)
        elif what == 'fields':
            at = pc.new('<III', 0, 0, 0)
            pc.call(FIELDS, o, at)
            mine = ['%s:%d' % (pc.names[n], t) for n, _, t in numbers(at, 'IIB', 24)]
        checked += 1
        if [str(m).lower() for m in mine] != [m.lower() for m in v]:
            wrong += 1
            if wrong < 9:
                print('  line', line + 1, 'after', order, what, '\n    ours', v, '\n    PC  ', mine)
            if wrong > 40:
                break
    print(pathlib.Path(path).name, checked, 'values,', len(done), 'functions,', sum(done.values()), 'calls,', wrong, 'different')
    return wrong or not checked


if __name__ == '__main__':
    sys.exit(1 if sum(compare(p) for p in sys.argv[1:]) else 0)
