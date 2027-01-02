"""Runs the text functions of MirrorsEdge.exe in an x86 emulator, with the fonts of the player's files.

The other bench (tools/pc_function_bench) runs one function on named fields. A text needs strings, nodes and memory
that the PC allocates itself, so whole groups of functions run here, with the C library answered by us.
The executable is only read. Nothing here holds its code: addresses, offsets and constants only.
"""
import ctypes, math, pathlib, struct
import unicorn
from unicorn import x86_const as ux

EXE = pathlib.Path('E:/PSVita/Mirrors-Edge/MirrorsEdge-Data/game/Binaries/MirrorsEdge.exe')
STACK, HEAP, HEAP_SIZE, THUNKS, STOP = 0x20000000, 0x30000000, 0x8000000, 0x0E000000, 0x0F000000
MALLOC = 0x2018708       # the pointer to the allocator of the engine
# Vtables, constructors.
FONT, MULTI_FONT, STRING, TEXT_NODE, WRAPPED_NODE = 0x1BB6770, 0x1BBC900, 0x1AA6AE8, 0x1C4E91C, 0x1C4EBDC


def f32(x):
    return struct.unpack('<I', struct.pack('<f', x))[0]


def real(b):
    return struct.unpack('<f', struct.pack('<I', b & 0xFFFFFFFF))[0]


class Pc:
    def __init__(self):
        d = EXE.read_bytes()
        pe = struct.unpack_from('<I', d, 0x3C)[0]
        count, optional = struct.unpack_from('<H', d, pe + 6)[0], struct.unpack_from('<H', d, pe + 20)[0]
        base, size = struct.unpack_from('<I', d, pe + 52)[0], struct.unpack_from('<I', d, pe + 80)[0]
        uc = self.uc = unicorn.Uc(unicorn.UC_ARCH_X86, unicorn.UC_MODE_32)
        uc.mem_map(base, (size + 0xFFF) & ~0xFFF)
        for i in range(count):
            _, vs, va, rs, ro = struct.unpack_from('<8sIIII', d, pe + 24 + optional + 40 * i)
            uc.mem_write(base + va, d[ro:ro + min(max(vs, rs), rs)])
        for at, n in ((0, 0x1000), (STACK, 0x100000), (HEAP, HEAP_SIZE), (THUNKS, 0x10000), (STOP, 0x1000)):
            uc.mem_map(at, n)
        self.base, self.top, self.floor, self.thunks, self.fail = base, HEAP + 0x1000, HEAP + 0x1000, {}, None
        self.sizes = {}
        uc.hook_add(unicorn.UC_HOOK_CODE, self.on_thunk, begin=THUNKS, end=THUNKS + 0xFFFF)
        uc.hook_add(unicorn.UC_HOOK_MEM_INVALID, self.on_invalid)
        imports = struct.unpack_from('<I', d, pe + 24 + 104)[0]
        self.imports = {}
        while True:
            names, _, _, dll, slots = struct.unpack('<5I', uc.mem_read(base + imports, 20))
            if not slots:
                break
            for i in range(10000):
                r = struct.unpack('<I', uc.mem_read(base + (names or slots) + 4 * i, 4))[0]
                if not r:
                    break
                name = '#%d' % (r & 0xFFFF) if r >> 31 else self.ascii(base + r + 2)
                self.imports[name] = base + slots + 4 * i
            imports += 20
        # The C library: (words of arguments that we read, answer). All of them leave the stack to the caller.
        for name, n, answer in (('iswpunct', 1, lambda a: self.punctuation(a[0] & 0xFFFF)),
                                ('_wcsicmp', 2, lambda a: (lambda x, y: (x > y) - (x < y))(self.text(a[0]).lower(), self.text(a[1]).lower())),
                                ('wcsstr', 2, self.wcsstr), ('wcsncpy_s', 4, self.copy),
                                ('memcpy', 3, self.memcpy), ('memmove', 3, self.memcpy), ('memset', 3, self.memset),
                                ('floor', 2, self.floor_of), ('ceil', 2, self.ceil_of)):
            if name in self.imports:
                self.write(self.imports[name], '<I', self.thunk(n, answer, 0))
        table = self.alloc(64)
        for slot, n, answer in ((4, 2, lambda a: self.alloc(a[0])), (8, 3, self.realloc), (12, 1, lambda a: 0)):
            self.write(table + slot, '<I', self.thunk(n, answer, 4 * n))
        self.write(MALLOC, '<I', self.new('<I', table))
        self.mark()

    # What the C library of the game takes for punctuation, read in its own table.
    @staticmethod
    def punctuation(c):
        if c > 0xFF:  # above its own table, msvcr80 asks Windows
            kind = ctypes.c_uint16()
            ctypes.windll.kernel32.GetStringTypeW(1, ctypes.byref(ctypes.c_uint16(c)), 1, ctypes.byref(kind))
            return kind.value & 0x10
        return int(0x20 < c < 0x7F and not chr(c).isalnum() or 0xA0 < c < 0xC0 or c in (0xD7, 0xF7))

    def ascii(self, at):
        out = b''
        while (b := bytes(self.uc.mem_read(at, 1))) != b'\0':
            out += b
            at += 1
        return out.decode('latin1')

    def read(self, at, kind):
        v = struct.unpack(kind, self.uc.mem_read(at, struct.calcsize(kind)))
        return v[0] if len(v) == 1 else v

    def write(self, at, kind, *v):
        self.uc.mem_write(at, struct.pack(kind, *v))

    def text(self, at):
        out = []
        while c := self.read(at, '<H'):
            out.append(chr(c))
            at += 2
        return ''.join(out)

    def alloc(self, n):
        at = self.top
        self.top += (n + 31) & ~15
        if self.top > HEAP + HEAP_SIZE:
            raise MemoryError('the memory of the bench is full')
        self.uc.mem_write(at, bytes(n))
        self.sizes[at] = n
        return at

    def new(self, kind, *v):
        at = self.alloc(struct.calcsize(kind))
        self.write(at, kind, *v)
        return at

    def wide(self, s):
        return self.new('<%dH' % (len(s) + 1), *map(ord, s), 0)

    def string(self, s):
        """The three words of a string of the engine."""
        return (self.wide(s), len(s) + 1, len(s) + 1) if s else (0, 0, 0)

    def mark(self):
        self.floor = self.top

    def reset(self):
        self.top = self.floor

    def realloc(self, a):
        at = self.alloc(a[1])
        if a[0]:
            self.uc.mem_write(at, bytes(self.uc.mem_read(a[0], min(a[1], self.sizes.get(a[0], 0)))))
        return at if a[1] else 0

    def wcsstr(self, a):
        n = self.text(a[0]).find(self.text(a[1]))
        return a[0] + 2 * n if n >= 0 else 0

    def copy(self, a):
        s = [ord(c) for c in self.text(a[2])[:a[3]]] + [0]
        if not a[0] or len(s) > a[1]:  # msvcr80 ends the program on both
            raise ValueError('the text does not fit')
        self.write(a[0], '<%dH' % len(s), *s)
        return 0

    def memcpy(self, a):
        if a[2]:
            self.uc.mem_write(a[0], bytes(self.uc.mem_read(a[1], a[2])))
        return a[0]

    def memset(self, a):
        if a[2]:
            self.uc.mem_write(a[0], bytes([a[1] & 0xFF]) * a[2])
        return a[0]

    def floor_of(self, a):
        self.write(THUNKS + 0xF000, '<d', math.floor(struct.unpack('<d', struct.pack('<II', *a))[0]))
        return None

    def ceil_of(self, a):
        self.write(THUNKS + 0xF000, '<d', math.ceil(struct.unpack('<d', struct.pack('<II', *a))[0]))
        return None

    # A call that we answer. `clean` is what the callee removes from the stack.
    def thunk(self, words, answer, clean):
        at = THUNKS + 32 * len(self.thunks)
        # An answer of None is a double on the x87 stack.
        code = b'\xa1' + struct.pack('<I', at + 28) + b'\xc2' + struct.pack('<H', clean)
        if answer in (self.floor_of, self.ceil_of):
            code = b'\xdd\x05' + struct.pack('<I', THUNKS + 0xF000) + b'\xc3'
        self.uc.mem_write(at, code)
        self.thunks[at] = words, answer
        return at

    def answer(self, address, words, answer, clean):
        """Replaces a function of the game."""
        self.uc.mem_write(address, b'\xe9' + struct.pack('<i', self.thunk(words, answer, clean) - address - 5))

    def on_thunk(self, uc, at, size, _):
        if at not in self.thunks:
            return
        words, answer = self.thunks[at]
        esp = uc.reg_read(ux.UC_X86_REG_ESP)
        try:
            v = answer(struct.unpack('<%dI' % words, uc.mem_read(esp + 4, 4 * words)))
        except Exception as e:
            self.fail = f'{type(e).__name__}: {e}'
            return uc.emu_stop()
        if v is not None:
            self.write(at + 28, '<I', v & 0xFFFFFFFF)

    def on_invalid(self, uc, access, at, size, value, user):
        self.fail = f'touches {at:08x} (at {uc.reg_read(ux.UC_X86_REG_EIP):08x})'
        return False

    def call(self, address, this, *args):
        uc = self.uc
        esp = STACK + 0xF0000
        words = [f32(a) if isinstance(a, float) else a & 0xFFFFFFFF for a in args]
        self.write(esp, '<%dI' % (1 + len(words)), STOP, *words)
        for r, v in (('ESP', esp), ('ECX', this), ('EAX', 0), ('EDX', 0), ('EBX', 0), ('ESI', 0), ('EDI', 0), ('EBP', 0), ('EFLAGS', 0x202)):
            uc.reg_write(getattr(ux, 'UC_X86_REG_' + r), v)
        # 53 bits, to nearest: what the game runs with.
        uc.reg_write(ux.UC_X86_REG_FPSW, 0)
        uc.reg_write(ux.UC_X86_REG_FPTAG, 0xFFFF)
        uc.reg_write(ux.UC_X86_REG_FPCW, 0x027F)
        uc.reg_write(ux.UC_X86_REG_MXCSR, 0x1F80)
        self.fail = None
        try:
            uc.emu_start(address, STOP, count=20000000)
        except unicorn.UcError as e:
            self.fail = self.fail or f'{e} (at {uc.reg_read(ux.UC_X86_REG_EIP):08x})'
        if not self.fail and uc.reg_read(ux.UC_X86_REG_EIP) != STOP:
            self.fail = 'did not come back'
        if self.fail:
            raise RuntimeError(self.fail)
        return uc.reg_read(ux.UC_X86_REG_EAX)

    # A Font or a MultiFont, from the values of its package.
    def font(self, v):
        at = self.alloc(0x15C)
        table = v.get('ResolutionTestTable')
        self.write(at, '<I', MULTI_FONT if table else FONT)
        c = v['Characters']
        data = b''.join(struct.pack('<4iB3xi', x['StartU'], x['StartV'], x['USize'], x['VSize'], x['TextureIndex'], x['VerticalOffset']) for x in c)
        chars = self.alloc(len(data))
        self.uc.mem_write(chars, data)
        self.write(at + 0x3C, '<3I', chars, len(c), len(c))
        textures = [1 if x else 0 for x in v['Textures']]
        self.write(at + 0x48, '<3I', self.new('<%dI' % len(textures), *textures), len(textures), len(textures))
        self.write(at + 0x90, '<Ii', int(v.get('IsRemapped', 0)), v.get('Kerning', 0))
        remap = v.get('CharRemap', {})
        pairs = v['KerningPairs']
        if pairs:
            rows = self.alloc(8 * len(pairs))
            self.uc.mem_write(rows, b''.join(struct.pack('<if', *x) for x in pairs))
            self.write(at + 0x134, '<3I', rows, len(pairs), len(pairs))
        starts = v['KerningPairPageStarts']
        if starts:
            self.write(at + 0x140, '<3I', self.new('<%di' % len(starts), *starts), len(starts), len(starts))
        # TMap: rows of key, value and next, and the first row of each bucket.
        if remap:
            rows = list(remap.items())
            pairs = self.alloc(12 * len(rows))
            buckets = [-1] * 1024
            for i, (a, b) in enumerate(rows):
                self.write(pairs + 12 * i, '<HHii', a, b, buckets[a & 1023], 0)
                buckets[a & 1023] = i
            self.write(at + 0x54, '<3I', pairs, len(rows), len(rows))
            self.write(at + 0x88, '<Ii', self.new('<1024i', *buckets), 1024)
        if table:
            self.write(at + 0x150, '<3I', self.new('<%df' % len(table), *table), len(table), len(table))
        self.call(0xE75F90 if table else 0xE75E40, at)
        self.call(0xE759A0, at)  # sets bHasKerningPairs, as after a load
        return at
