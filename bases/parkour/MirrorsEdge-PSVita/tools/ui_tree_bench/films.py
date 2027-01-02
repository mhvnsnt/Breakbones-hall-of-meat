"""The lines under a film: how the PC program reads them, and which one it shows at a moment, against ours.

    amr_me_ui <dir> films <seed> <count> > file ; python films.py file [...]

The PC functions 0x00f92910 (reads the text), 0x00f91f70 (takes the text of a film) and 0x00f920d0 (the line of a
moment) run in the emulator. We answer the file, the wide text and swscanf_s.
"""
import pathlib, re, sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / 'ui_text_bench'))
from pc import Pc  # noqa: E402

READ, TAKE, LINE = 0xF92910, 0xF91F70, 0xF920D0
LANGUAGE, BASE_NAME, FILE, WIDE, FILES = 0x10EEC40, 0x10E6E60, 0x10E3250, 0x40DAE0, 0x201870C
MOST = 1 << 32


def compare(path):
    pc, held = Pc(), {'text': b'', 'rand': 0}

    def put_text(at, text):
        pc.write(at, '<III', *pc.string(text))
        return at

    def read_file(a):
        data = held['text']
        room = pc.alloc(len(data) + 16)
        pc.uc.mem_write(room, data)
        pc.write(a[0], '<III', room, len(data), len(data))
        return 1

    def widen(a):
        pc.write(pc.this() + 0x100, '<I', pc.wide(pc.ascii(a[0])))
        return pc.this()

    def scan(a):
        text, count = pc.text(a[0]), 0
        for part, to in zip(pc.text(a[1]).split(','), a[2:]):
            if count and not text.startswith(','):
                break
            found = re.match(r'\s*(\S+)' if part == '%s' else r'\s*([+-]?\d+)', text[1 if count else 0:])
            if not found:
                break
            text = text[(1 if count else 0) + found.end():]
            if part == '%s':
                pc.uc.mem_write(to, (found[1] + '\0').encode('utf-16-le'))
            else:
                pc.write(to, '<I', int(found[1]) % MOST)
            count += 1
        return count

    from unicorn import x86_const as ux
    pc.this = lambda: pc.uc.reg_read(ux.UC_X86_REG_ECX)
    pc.answer(LANGUAGE, 1, lambda a: put_text(a[0], 'INT'), 0)
    pc.answer(BASE_NAME, 2, lambda a: put_text(a[0], 'film'), 8)
    pc.answer(FILE, 4, read_file, 0)
    pc.answer(WIDE, 1, widen, 4)
    pc.write(pc.imports['swscanf_s'], '<I', pc.thunk(5, scan, 0))
    pc.write(pc.imports['rand'], '<I', pc.thunk(1, lambda a: held['rand'], 0))
    files = pc.alloc(64)
    pc.write(files + 12, '<I', pc.thunk(1, lambda a: len(held['text']), 4))  # the size of a file
    pc.write(FILES, '<I', pc.new('<I', files))
    pc.mark()

    checked = wrong = texts = 0
    one = rows = 0
    for number, row in enumerate(pathlib.Path(path).read_text(encoding='utf-8').splitlines()):
        what, *v = row.split('\t')
        if what == 'text':
            pc.reset()
            held['text'], texts, rows = bytes.fromhex(v[0]), texts + 1, 0
            one = pc.alloc(32)
            pc.call(READ, one, pc.new('<III', *pc.string('film.txt')))
            film = pc.read(one, '<I')
            continue
        if what == 'taken':
            pc.call(TAKE, one, pc.new('<III', *pc.string('film')))
            index, chance = pc.read(one + 12, '<ii')
            mine, v = [index, chance], [0, 0]  # rand answers 0: the first line
            pc.write(one + 16, '<i', int(row.split('\t')[1]))
        elif what == 'lines':
            mine = [pc.read(film + 0x14, '<i'), pc.read(film + 0xC, '<i')]
        elif what == 'line':
            at = pc.read(film + 0x10, '<I') + 0x14 * rows
            rows += 1
            text, start, end = pc.read(at, '<I'), *pc.read(at + 12, '<II')
            mine = [start, end, pc.text(text)]
        elif what == 'at':
            to = pc.alloc(12)
            pc.call(LINE, one, to, int(v[0]))
            text = pc.read(to, '<I')
            mine = [v[0], pc.text(text) if text else '']
        else:
            raise KeyError(what)
        checked += 1
        if [str(m) for m in mine] != [str(m) for m in v]:
            wrong += 1
            if wrong < 9:
                print('  line', number + 1, what, held['text'], '\n    ours', v, '\n    PC  ', mine)
    print(pathlib.Path(path).name, texts, 'texts,', checked, 'values,', wrong, 'different')
    return wrong or not checked


if __name__ == '__main__':
    sys.exit(1 if sum(compare(p) for p in sys.argv[1:]) else 0)
