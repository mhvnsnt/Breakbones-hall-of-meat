"""The way of a field through nested providers: the PC program against ours.

`amr_me_ui <dir> paths <seed> <count>` writes random trees of providers, random paths such as Alpha;2.Beta:Gamma;1, and
which provider our functions asked, with which field and number. Here the program's own GetDataStoreValue and
SetDataStoreValue walk the same trees.

    python paths.py <file written by paths> [...]
"""
import pathlib, sys

from bench import Tree

KIND = 'UUIDataProvider'
GET, SET = 0xCB5950, 0xCB5A30
GET_FIELD, SET_FIELD, FIELDS = 0x11C, 0x120, 0x124  # slots


def compare(path):
    rows = [line.split('\t') for line in pathlib.Path(path).read_text(encoding='utf-8').splitlines()]
    pc = Tree()
    pc.write(pc.imports['_wcsicmp'], '<I', pc.thunk(2, lambda a: int(pc.text(a[0]).lower() != pc.text(a[1]).lower()), 0))

    def find_name(a):  # the number behind the last _ is cut off, unless it starts with a 0
        text, number = pc.text(a[0]), 0
        head, _, tail = text.rpartition('_')
        if head and tail.isdigit() and tail.isascii() and (tail == '0' or tail[0] != '0') and a[2]:
            text, number = head, int(tail) + 1
        pc.write(pc.this(), '<II', 0 if text in ('', 'None') else pc.name(text.capitalize()), number)
        return pc.this()
    pc.answer(0x1117920, 3, find_name, 12)

    def number(a):
        text, sign = pc.text(a[0]).lstrip(' '), 1
        if text[:1] in ('-', '+'):
            sign, text = -1 if text[0] == '-' else 1, text[1:]
        digits = ''
        while text[len(digits):len(digits) + 1].isdigit():
            digits += text[len(digits)]
        return sign * int(digits or 0) & 0xFFFFFFFF
    pc.write(0x1A8B7CC, '<I', pc.thunk(1, number, 0))
    asked, providers, tree = [], {}, {}

    def tell(what):
        def heard(a):
            data, count = pc.read(a[0], '<II')
            field = pc.text(data) if count else ''
            asked.append(['asked', what, str(providers[pc.this()]), "'" + field, str(a[2] - (a[2] >> 31 << 32))])
            return int(len(field) % 3 != 0)
        return heard

    def fields(a):
        listed = tree[providers[pc.this()]]
        at = pc.alloc(0x18 * len(listed) + 8)
        for i, (name, kind, others) in enumerate(listed):
            pc.write(at + 0x18 * i, '<III', *name, kind)
            if others:
                pc.write(at + 0x18 * i + 0xC, '<III', pc.new('<%dI' % len(others), *others), len(others), len(others))
        pc.write(a[0], '<III', at, len(listed), len(listed))
        return 0
    table = pc.new('<220I', *pc.read(pc.table(KIND), '<220I'))
    for slot, words, answer in ((GET_FIELD, 3, tell('get')), (SET_FIELD, 3, tell('set')), (FIELDS, 1, fields)):
        pc.write(table + slot, '<I', pc.thunk(words, answer, 4 * words))
    pc.type(KIND)
    pc.name('Alpha'), pc.name('Beta'), pc.name('Gamma'), pc.name('Other'), pc.name('Alpha_02')
    pc.mark()

    checked, wrong, calls, objects, order, heard = 0, 0, 0, [], None, []
    for line, row in enumerate(rows):
        if row[0] == 'round':
            pc.reset()
            objects = [pc.object(KIND) for _ in range(7)]
            for o in objects:
                pc.write(o, '<I', table)
            providers.clear(), tree.clear()
            providers.update({o: i for i, o in enumerate(objects)})
        elif row[0] == 'provider':
            i, access = int(row[1]), int(row[2])
            pc.write(objects[i] + pc.offset(KIND, 'WriteAccessType'), '<B', access)
            tree[i] = []
            for one in row[3:]:
                name, kind, others = one.split(',')
                head, _, tail = name.partition('_')
                key = (pc.name(head.capitalize()), int(tail) + 1) if tail and tail[0] != '0' else (pc.name(name.capitalize()), 0)
                tree[i].append((key, int(kind), [objects[int(o)] for o in others.split()]))
        elif row[0] == 'run':
            order, heard = row, []
            calls += 1
        elif row[0] == 'asked':
            heard.append(row)
        elif row[0] == 'answer':
            asked.clear()
            answer = pc.call(GET if order[1] == 'get' else SET, objects[0], pc.new('<III', *pc.string(order[2][1:])), pc.alloc(0x40))
            checked += 1
            if asked != heard or int(answer != 0) != int(row[1]):
                wrong += 1
                if wrong < 9:
                    print('  line', line + 1, order[1:], '\n    ours', heard, row[1], '\n    PC  ', asked, answer)
    print(pathlib.Path(path).name, checked, 'paths,', wrong, 'different,', sum(r[0] == 'asked' for r in rows), 'reached a provider')
    return wrong or not checked


if __name__ == '__main__':
    sys.exit(1 if sum(compare(p) for p in sys.argv[1:]) else 0)
