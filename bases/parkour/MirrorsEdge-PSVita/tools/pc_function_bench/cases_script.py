"""Words of the scripts: what a list does when the element that is asked for does not exist. The words of the PC are
written by its own handlers, on a script of a few bytes that the case makes."""
import struct
from bench import Case, F
from pcfn import Stub
from unicorn.x86_const import UC_X86_REG_ESP as ESP

LET, LIST_ELEMENT, NUMBER, MEMBER, FIELD_OF_SELF = 0x0F, 0x10, 0x1D, 0x35, 0x01
HANDLERS = {LET: 0x11494F0, LIST_ELEMENT: 0x114B250, NUMBER: 0x1140470, MEMBER: 0x113FC00, FIELD_OF_SELF: 0x113F930}
BODIES = {LET: (0x11494F0, 0x11496DA), LIST_ELEMENT: (0x114B250, 0x114B526), NUMBER: (0x1140470, 0x1140488), MEMBER: (0x113FC00, 0x113FDA0), FIELD_OF_SELF: (0x113F930, 0x113F976)}
PROPERTY, ADDRESS, OWNER, MARKS, NOWHERE = 0x201871C, 0x2018724, 0x2018728, 0x201872C, 0x2054668
STRIDE, AT, LIST, MOST = 16, 8, 16, 4  # an element, its number, the list in the object, how many elements a row gives
COPY = 0x113F980  # a word of the scripts that no case uses: its place stands for the copy of a value


def script(m, words):
    """The bytes of a script. A text is the block of a property."""
    out = b''
    for w in words:
        out += struct.pack('<I', m.spans_by_label[w]) if isinstance(w, str) else struct.pack('<I', w[0] & 0xFFFFFFFF) if isinstance(w, tuple) else bytes([w])
    m.uc.mem_write(m.spans_by_label['script'], out)


def element(m):
    v = m.log['values']
    return [LIST_ELEMENT, NUMBER, (v['index'],), FIELD_OF_SELF, 'list']


def member(m):
    return [MEMBER, 'field', 'type', 0, m.log['values']['written'], *element(m)]


def place(words, inside):
    def setup(m):
        block, write = m.spans_by_label, lambda at, *v: m.uc.mem_write(at, struct.pack(f'<{len(v)}I', *v))
        write(block['copies'] + 0x150, COPY, COPY)
        for name, field in (('field', AT), ('list', LIST), ('inner', 0)):
            write(block[name], block['copies'])
            write(block[name] + 0x48, STRIDE if name == 'inner' else 4)
            write(block[name] + 0x4C, 0)
            write(block[name] + 0x64, field)
        write(block['list'] + 0x28, block['class'])
        write(block['list'] + 0x84, block['inner'])
        write(block['inner'] + 0x34, block['class'])
        write(block['class'] + 0x34, 0x7770)
        write(block['class'] + 0xE4, 0x100000)  # the elements are structs
        write(block['inner'] + 0x84, block['type'])
        write(block['type'] + 0xA4, STRIDE)  # and the struct has defaults
        write(block['holder'] + LIST, block['room'], m.log['values']['count'], MOST)
        m.uc.mem_write(block['room'], b''.join(struct.pack('<4I', 0, 0, 100 + n if n < m.log['values']['count'] else 0, 0) for n in range(8)))
        m.uc.mem_write(block['result'], (b'\0' if inside else b'\x5A') * STRIDE)  # a member that is not there writes nothing, see member_read
        write(block['frame'] + 8, block['holder'], block['script'] + 1)  # the word itself has been read
        script(m, words(m))
    return setup


def copy(m, this, args):
    size = struct.unpack('<I', m.uc.mem_read(this + 0x48, 4))[0]
    m.uc.mem_write(args[0], bytes(m.uc.mem_read(args[1], size)))


def clear(m, this, args):  # memset, the caller removes the arguments
    at, value, count = struct.unpack('<3I', m.uc.mem_read(m.uc.reg_read(ESP) + 4, 12))
    m.uc.mem_write(at, bytes([value & 0xFF]) * count)
    return at


def grow(m, this, args):
    count = struct.unpack('<I', m.uc.mem_read(this + 4, 4))[0]
    m.uc.mem_write(this + 4, struct.pack('<I', count + args[0]))


def defaults(m, this, args):
    m.uc.mem_write(args[0] + AT, struct.pack('<f', 1))  # the Chance of a new RandomInfo


def told(m, this, args):
    m.log['told'] = m.log.get('told', 0) + 1


def left(inside):
    """`inside`: where the number is in what the word gives, and where the number is in the result."""
    def after(m):
        word = lambda at: struct.unpack('<I', m.uc.mem_read(at, 4))[0]
        block, found = m.spans_by_label, word(ADDRESS)
        m.log['after'] = word(block['holder'] + LIST + 4)
        m.log['found'] = (found - block['room'] - inside) // STRIDE + 1 if found not in (0, NOWHERE) else 0
        m.log['numbers'] = 0
        m.log.setdefault('told', 0)
        for n in range(m.log['after']):
            m.log['numbers'] = (m.log['numbers'] * 31 + word(block['room'] + STRIDE * n + AT)) & 0xFFFFFFFF
        m.log['value'] = word(block['result'] + (0 if inside else AT))
    return after


BLOCKS = {'frame': 32, 'script': 64, 'holder': 64, 'room': 8 * STRIDE, 'result': STRIDE, 'copies': 0x160, 'field': 0x90, 'type': 0xB0, 'list': 0x90, 'inner': 0x90, 'class': 0xF0}
ROWS = [F('index', 'i', -2, MOST + 2, far=False), F('count', 'i', 0, MOST, far=False), F('written', 'i', choices=[0, 1])]


def word(name, first, words, inside, title, outputs, args, inputs=(), shape=None):
    return Case(name, *BODIES[first], 'src/core/vm.cpp:array_element', {'self': 'TdAnimNodeRandom'}, [*ROWS, *inputs], [(k, 'i') for k in outputs], this='holder', args=['&frame', args], host_args=[],
                blocks=BLOCKS, readable=list(BLOCKS), setup=place(words, inside), after=left(inside), shape=shape, title=title, code=[b for k, b in BODIES.items() if k != first] + [(0x1310FF3, 0x1310FFD)],
                tables={0x20504E0 + 4 * k: struct.pack('<I', at) for k, at in HANDLERS.items()}, globals={PROPERTY: 0, ADDRESS: 0, OWNER: 0, MARKS: 0, 0x1F78AA0: 0, 0x203A298: 0x7770, 0: 0, NOWHERE: 0},
                scratch={PROPERTY: 4, ADDRESS: 4, OWNER: 4, MARKS: 4, NOWHERE: 12, 0: 4, 'frame': 32, 'holder': 64, 'room': 8 * STRIDE, 'result': STRIDE},
                stubs={COPY: Stub('copy a value', 5, copy), 0x1311002: Stub('memset', 0, clear), 0x411F50: Stub('grow a list', 3, grow), 0x1155BD0: Stub('the defaults of a struct', 1, defaults), 0x10E1750: Stub('write a line in the log', 0, told),
                       0x42E730: Stub('the name of a property', 1, lambda m, this, a: m.uc.mem_write(a[0], bytes(12)) or a[0]), 0x4036D0: Stub('give a text back', 0, lambda *a: 0)})


AFTER = ['after', 'found', 'numbers', 'told']
CASES = [
    word('list_element', LIST_ELEMENT, element, 0, 'list[i], read or as the place of something', [*AFTER, 'value'], lambda m: m.spans_by_label['result'] if m.log['values']['read'] else 0, [F('read', 'i', choices=[0, 1])]),
    word('member_place', MEMBER, member, AT, 'list[i].x as the place of something', AFTER, 0),
    word('member_read', MEMBER, member, AT, 'list[i].x read, into a place that holds zero: the PC writes nothing there when there is no such element, ours writes zero', [*AFTER, 'value'], '&result'),
    word('member_written', LET, lambda m: [LET, *member(m), NUMBER, (77,)], AT, 'list[i].x = 77', ['after', 'numbers', 'told'], 0),
]
