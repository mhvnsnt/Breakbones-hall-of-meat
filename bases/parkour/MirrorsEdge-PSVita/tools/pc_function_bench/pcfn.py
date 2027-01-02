"""Run one function of MirrorsEdge.exe alone, in an x86 emulator, on an object memory that we fill.

The executable is only read. Nothing here holds its code: addresses, field names and constants only.
Silence is a failure. The run stops, with the address, when the function
  - enters code that the case did not allow (`code`) nor answer (`stubs`),
  - reads an object field, an argument or a global variable that the case did not give,
  - writes a field or a global variable that the case does not compare.
"""
import math, bisect, ctypes, json, os, pathlib, re, struct
import capstone, unicorn
import numpy as np
from capstone import x86 as cx
from unicorn import x86_const as ux

EXE = pathlib.Path(os.environ.get('PC_BENCH_EXE', 'E:/PSVita/Mirrors-Edge/MirrorsEdge-Data/game/Binaries/MirrorsEdge.exe'))
CLASSES = pathlib.Path(os.environ.get('PC_BENCH_CLASSES', 'E:/PSVita/UE3-RE/out/mirrorsedge.json'))
# _controlfp gave 0x0009001f on every status line of our recordings: 53 bits, to nearest, everything masked.
X87_CONTROL, MXCSR = 0x027F, 0x1F80
STACK, STACK_SIZE = 0x20000000, 0x100000
HEAP, HEAP_SIZE = 0x30000000, 0x400000
THUNKS, STOP = 0x0E000000, 0x0F000000
CONDITIONAL = {n for n in 'jo jno jb jae je jne jbe ja js jns jp jnp jl jge jle jg jecxz jcxz loop loope loopne'.split()}
X87_LIBRARY = {'fsin', 'fcos', 'fsincos', 'fptan', 'fpatan', 'fyl2x', 'fyl2xp1', 'f2xm1'}


class BenchFailure(Exception):
    pass


class Layout:
    """Field names of the PC classes, recovered by UE3-RE."""
    def __init__(self):
        data = json.loads(CLASSES.read_text(encoding='utf-8'))
        self.classes, self.functions, self.structs = data['classes'], data['functions'], data['structs']
        self.by_name = {k[1:]: k for k in self.classes}
        self.cache = {}

    def of(self, name):
        key = self.by_name.get(name)
        if not key:
            raise BenchFailure(f'no PC class {name}')
        return self.classes[key], key

    def fields(self, name):
        if name not in self.cache:
            out, key = {}, self.of(name)[1]
            while key in self.classes:
                for off, size, dim, kind, field in self.classes[key]['fields']:
                    bits = re.findall(r'(\w+):(\d+)', field)
                    if bits:
                        for f, b in bits:
                            out.setdefault(f, (off, size, 'bool', int(b)))
                    else:
                        out.setdefault(field, (off, size * dim, kind, 0))
                key = self.classes[key]['super']
            self.cache[name] = out
        return self.cache[name]

    def struct_fields(self, name):
        """The fields of a script structure, and its size."""
        name = name.removeprefix('struct ')
        if name not in self.structs:
            raise BenchFailure(f'no PC structure {name}')
        out = {}
        for off, size, dim, kind, field in self.structs[name]['fields']:
            bits = re.findall(r'(\w+):(\d+)', field)
            for f, b in bits or [(field, 0)]:
                out[f] = (off, size, 'bool' if bits else kind, int(b))
        return out, self.structs[name]['size']

    def name_at(self, name, offset):
        for f, (off, size, _, bit) in self.fields(name).items():
            if off <= offset < off + size:
                return f'{f}+{offset - off}' if offset != off else f
        return f'+0x{offset:x}'

    def function(self, address):
        return self.functions.get(f'{address:08x}', {}).get('name', '?')


class Image:
    def __init__(self):
        self.data = d = EXE.read_bytes()
        pe = struct.unpack_from('<I', d, 0x3C)[0]
        count, optional = struct.unpack_from('<H', d, pe + 6)[0], struct.unpack_from('<H', d, pe + 20)[0]
        self.base = struct.unpack_from('<I', d, pe + 24 + 28)[0]
        self.size = struct.unpack_from('<I', d, pe + 24 + 56)[0]
        self.sections = []
        for i in range(count):
            name, vs, va, rs, ro = struct.unpack_from('<8sIIII', d, pe + 24 + optional + 40 * i)
            flags = struct.unpack_from('<I', d, pe + 24 + optional + 40 * i + 36)[0]
            self.sections.append((name.rstrip(b'\0').decode('latin1'), self.base + va, max(vs, rs), ro, rs, flags))
        # Memory that the game can write: its value in the file says nothing about the value in play.
        self.variable = [(a, a + n) for _, a, n, _, _, f in self.sections if f & 0x80000000]

    def read(self, va, n):
        for _, a, size, ro, rs, _ in self.sections:
            if a <= va < a + size:
                at = va - a
                return self.data[ro + at:ro + min(at + n, rs)].ljust(n, b'\0')
        raise BenchFailure(f'address {va:08x} is outside the executable')

    def is_variable(self, va):
        return any(a <= va < b for a, b in self.variable)


class Code:
    """The branches of a function, found by following the code from its first instruction."""
    def __init__(self, image, start, end):
        self.start, self.end = start, end
        self.edges, self.constants, self.calls = set(), set(), set()
        self.estimates, self.library, self.instructions = {}, set(), {}
        self.handler = False  # it sets an exception handler, the first word of the thread
        md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
        md.detail = True
        raw = image.read(start, end - start)
        todo, seen = [start], self.instructions
        while todo:
            at = todo.pop()
            while start <= at < end and at not in seen:
                i = next(md.disasm(raw[at - start:at - start + 16], at), None)
                if not i:
                    raise BenchFailure(f'cannot read the instruction at {at:08x}')
                seen[at] = (i.mnemonic, i.size)
                name = i.mnemonic
                self.handler |= any(op.type == cx.X86_OP_MEM and op.mem.segment == cx.X86_REG_FS for op in i.operands)
                for op in i.operands:
                    if op.type == cx.X86_OP_MEM and not op.mem.base and not op.mem.index:
                        va = op.mem.disp & 0xFFFFFFFF
                        if image.base <= va < image.base + image.size and not image.is_variable(va):
                            if op.size == 4 and 'cvtsi' not in name and name not in ('mov', 'call', 'jmp'):
                                self.constants.add(struct.unpack('<f', image.read(va, 4))[0])
                            elif op.size == 8 and name in ('fld', 'fcomp', 'fcom', 'fmul', 'fadd', 'fsub', 'fdiv', 'comisd', 'ucomisd', 'movsd', 'mulsd'):
                                self.constants.add(struct.unpack('<d', image.read(va, 8))[0])
                if name in ('rsqrtss', 'rcpss', 'rsqrtps', 'rcpps'):
                    self.estimates[at] = i
                if name in X87_LIBRARY:
                    self.library.add((at, name))
                nxt = at + i.size
                if name in CONDITIONAL:
                    target = i.operands[0].imm & 0xFFFFFFFF
                    self.edges |= {(at, target), (at, nxt)}
                    todo.append(target)
                elif name == 'jmp':
                    op = i.operands[0]
                    if op.type == cx.X86_OP_IMM:
                        target = op.imm & 0xFFFFFFFF
                        if start <= target < end:
                            todo.append(target)
                        else:
                            self.calls.add((at, target))
                    elif op.type == cx.X86_OP_MEM and op.mem.index and op.mem.scale == 4:
                        table = op.mem.disp & 0xFFFFFFFF
                        while start <= (t := struct.unpack('<I', image.read(table, 4))[0]) < end:
                            self.edges.add((at, t))
                            todo.append(t)
                            table += 4
                    break
                elif name == 'call':
                    op = i.operands[0]
                    self.calls.add((at, op.imm & 0xFFFFFFFF if op.type == cx.X86_OP_IMM else i.op_str))
                elif name in ('ret', 'int3'):
                    break
                at = nxt


class Stub:
    """An answer to a call: `args` is the number of stack words that the callee removes. `kind`: 'i' in EAX, 'f' or 'd' (64
    bits) in ST0, 'x87' a function of the two numbers on the x87 stack, the last one on top."""
    def __init__(self, name, args, answer, kind='i', takes=0):
        """`takes`: the numbers that it removes from the x87 stack."""
        self.name, self.args, self.answer, self.kind, self.takes = name, args, answer, kind, takes


reference_estimate = None  # the instruction of the reference processor, where bench.py finds its library


def _measured_roots():
    """The answers of rsqrtss on the reference processor, as the game takes them (src/core/inverse_sqrt_table.h)."""
    text = (pathlib.Path(__file__).resolve().parents[2] / 'src/core/inverse_sqrt_table.h').read_text(encoding='utf-8')
    return [int(v) for v in text[text.index('] = {') + 5:text.index('};')].replace('\n', '').split(',') if v]


ROOTS = _measured_roots()


def measured_root(value):
    """rsqrtss of the reference processor. Our code gives the same on each machine (detmath::inverse_sqrt_estimate)."""
    size = value & 0x7FFFFFFF
    if size > 0x7F800000:
        return value | 0x00400000
    if size < 0x00800000:
        return value ^ size | 0x7F800000
    if value >> 31:
        return 0xFFC00000
    if size == 0x7F800000:
        return 0
    moved = value + 0x00800000
    return 0x3F000000 + (ROOTS[moved >> 11 & 8191] << 11) + (64 - (moved >> 24) << 23)


def exact_estimate(value, root):
    """Without the reference processor: rsqrtss from the measured table, rcpss as the exact number cut to its 12 bits."""
    if root:
        return measured_root(value)
    x = struct.unpack('<f', struct.pack('<I', value))[0]
    if not 0 < x < math.inf:
        raise BenchFailure('a reciprocal of a number that is not positive needs the reference processor')
    return struct.unpack('<I', struct.pack('<f', 1 / x))[0] & 0xFFFFF800


def our_estimate(value, root):
    """The number that our own code puts in the place of the estimate."""
    if root:
        return measured_root(value)
    if reference_estimate:
        return reference_estimate(value, root)
    with np.errstate(all='ignore'):
        return int((np.float32(1) / np.uint32(value).view(np.float32)).view(np.uint32))


class Machine:
    guessed = False
    thread = False
    same_estimate = False  # both sides get the same root: the rest of the arithmetic is compared bit for bit

    def __init__(self, layout, image, estimate_dll):
        self.layout, self.image = layout, image
        self.estimate_dll = estimate_dll
        self.md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)

    def has_reciprocal(self):
        return any(i.mnemonic.startswith('rcp') for c in self.codes for i in c.estimates.values())

    def load(self, start, end, code=(), stubs=None):
        """`code` are the other functions that run for real, `stubs` the calls that we answer."""
        uc = self.uc = unicorn.Uc(unicorn.UC_ARCH_X86, unicorn.UC_MODE_32)
        im = self.image
        uc.mem_map(im.base, (im.size + 0xFFF) & ~0xFFF)
        for _, va, size, ro, rs, _ in im.sections:
            uc.mem_write(va, im.data[ro:ro + min(size, rs)])
        for at, size in ((STACK, STACK_SIZE), (HEAP, HEAP_SIZE), (THUNKS, 0x10000), (STOP, 0x1000)):
            uc.mem_map(at, size)
        self.main = Code(im, start, end)
        self.codes = [self.main] + [Code(im, a, b) for a, b in code]
        self.ranges = sorted((c.start, c.end) for c in self.codes)
        self.edges = set().union(*(c.edges for c in self.codes))
        self.jumps = {a for a, _ in self.edges}
        self.reached, self.last = set(), None
        self.fail, self.objects, self.heap = None, {}, HEAP
        self.spans, self.starts, self.spans_by_label = [], [], {}
        self.readable, self.writable, self.written = set(), set(), {}
        self.globals, self.outputs = {}, set()
        self.stubs = {}
        for n, (address, stub) in enumerate((stubs or {}).items()):
            thunk, answer = THUNKS + n * 32, THUNKS + 0x8000 + n * 8
            if stub.kind == 'x87':  # two doubles from the x87 stack, one back
                x, y = THUNKS + 0xC000 + n * 24, THUNKS + 0xC008 + n * 24
                code = b'\xdd\x1d' + struct.pack('<I', y) + b'\xdd\x1d' + struct.pack('<I', x)
                uc.mem_write(thunk, code + b'\xdd\x05' + struct.pack('<I', x) + b'\xc3')
                uc.mem_write(address, b'\xe9' + struct.pack('<i', thunk - address - 5))
                self.ranges.append((address, address + 5))
                uc.hook_add(unicorn.UC_HOOK_CODE, lambda uc, at, size, _, f=stub.answer, x=x: uc.mem_write(
                    x, struct.pack('<d', f(*struct.unpack('<2d', uc.mem_read(x, 16))))), begin=thunk + 12, end=thunk + 12)
                continue
            # 'f' returns a float, 'd' a double. '1' and '2' take one or both numbers of the x87 stack and return a double.
            load = b'\xdd\xd8' * stub.takes + {'f': b'\xd9\x05', 'd': b'\xdd\x05', '1': b'\xdd\xd8\xdd\x05', '2': b'\xdd\xd8\xdd\xd8\xdd\x05'}.get(stub.kind, b'\xa1')
            uc.mem_write(thunk, load + struct.pack('<I', answer) + b'\xc2' + struct.pack('<H', stub.args * 4))
            uc.mem_write(address, b'\xe9' + struct.pack('<i', thunk - address - 5))
            self.stubs[thunk] = (stub, answer)
            self.ranges.append((address, address + 5))
            uc.hook_add(unicorn.UC_HOOK_CODE, self.on_stub, begin=thunk, end=thunk)
        self.ranges.sort()
        self.range_starts = [a for a, _ in self.ranges]
        if any(c.estimates for c in self.codes):  # only then the reference processor is needed
            library = self.estimate_dll.exists()
            self.guessed = not library and self.has_reciprocal()
            if self.same_estimate:
                self.guessed, self.estimate = False, our_estimate
            elif not library:  # a reciprocal is good enough where a rounded angle follows, and the table says it
                self.estimate = lambda v, root: exact_estimate(v, root)
            else:
                self.estimate = ctypes.CDLL(str(self.estimate_dll)).estimate
                self.estimate.restype = ctypes.c_uint
        for c in self.codes:
            for at in c.estimates:
                uc.hook_add(unicorn.UC_HOOK_CODE, self.on_estimate, begin=at, end=at)
        if any(c.handler for c in self.codes):  # the segment of the thread starts at 0 here
            self.map_thread()
        uc.hook_add(unicorn.UC_HOOK_BLOCK, self.on_block)
        uc.hook_add(unicorn.UC_HOOK_MEM_READ, self.on_read, begin=HEAP, end=HEAP + HEAP_SIZE - 1)
        uc.hook_add(unicorn.UC_HOOK_MEM_WRITE, self.on_write, begin=HEAP, end=HEAP + HEAP_SIZE - 1)
        for a, b in im.variable:
            uc.hook_add(unicorn.UC_HOOK_MEM_READ, self.on_read, begin=a, end=b - 1)
        uc.hook_add(unicorn.UC_HOOK_MEM_WRITE, self.on_write, begin=im.base, end=im.base + im.size - 1)
        uc.hook_add(unicorn.UC_HOOK_MEM_INVALID, self.on_invalid)

    # Memory of the case.
    def block(self, size, label, cls=None):
        at = self.heap
        self.heap += (size + 0x4F) & ~0xF
        self.spans.append((at, at + size, label, cls))
        self.starts.append(at)
        return at

    def map_thread(self):
        """The first word of the thread is its list of exception handlers. Any other address near 0 is still an error."""
        if not self.thread:
            self.thread = True
            self.uc.mem_map(0, 0x1000)
            self.uc.hook_add(unicorn.UC_HOOK_MEM_READ | unicorn.UC_HOOK_MEM_WRITE, self.on_thread, begin=4, end=0xFFF)

    def object(self, label, cls):
        info, _ = self.layout.of(cls)
        at = self.objects[label] = self.block(info['size'], label, cls)
        self.uc.mem_write(at, struct.pack('<I', info['vtable'] or 0))
        self.allow(at, 4)
        return at

    def allow(self, at, n):
        self.readable.update(range(at, at + n))

    def compare(self, at, n):
        self.writable.update(range(at, at + n))

    def place(self, at):
        n = bisect.bisect_right(self.starts, at) - 1
        if n >= 0:
            a, b, label, cls = self.spans[n]
            if at < b:
                return f'{label}.{self.layout.name_at(cls, at - a)}' if cls else f'{label}+0x{at - a:x}'
        return f'global {at:08x}'

    def x87(self, n):
        """The number n of the x87 stack, for a library call that takes its arguments there."""
        top = self.uc.reg_read(ux.UC_X86_REG_FPSW) >> 11
        mantissa, exponent = self.uc.reg_read(ux.UC_X86_REG_FP0 + (top + n & 7))
        value = math.ldexp(mantissa, (exponent & 0x7FFF) - 16383 - 63) if exponent & 0x7FFF != 0x7FFF else math.inf if mantissa == 1 << 63 else math.nan
        return -value if exponent & 0x8000 else value

    def set_global(self, va, value):
        """For a stub that stands for a function that changes a global variable of the case."""
        self.uc.mem_write(va, struct.pack('<I', value))

    # Hooks.
    def stop(self, why):
        if not self.fail:
            self.fail = f'{why} (at {self.uc.reg_read(ux.UC_X86_REG_EIP):08x})'
        self.uc.emu_stop()

    def on_block(self, uc, at, size, _):
        if self.last is not None:
            edge = (self.last, at)
            if edge in self.edges:
                self.reached.add(edge)
        n = bisect.bisect_right(self.range_starts, at) - 1
        if not (n >= 0 and at < self.ranges[n][1]) and not THUNKS <= at < THUNKS + 0x8000 and not STOP <= at < STOP + 0x1000:
            return self.stop(f'enters {at:08x} {self.layout.function(at)}, which the case neither allows nor answers')
        self.last = self.block_jump(at, size)

    def block_jump(self, at, size, cache={}):
        if (at, size) not in cache:
            last = None
            for i in self.md.disasm(bytes(self.uc.mem_read(at, size)), at):
                last = i.address
            cache[at, size] = last if last in self.jumps else None
        return cache[at, size]

    def on_read(self, uc, _, at, size, value, user):
        for b in range(at, at + size):
            if b not in self.readable and b not in self.written:
                return self.stop(f'reads {self.place(at)}, {size} bytes, which the case does not give')

    def on_write(self, uc, _, at, size, value, user):
        old = uc.mem_read(at, size)
        for k in range(size):
            if at + k not in self.writable:
                return self.stop(f'writes {self.place(at)}, {size} bytes, which the case does not compare')
            self.written.setdefault(at + k, old[k])

    def on_thread(self, uc, access, at, size, value, user):
        if at not in self.readable:  # a case can give one word there, for a pointer that stays None and is only handed on
            self.stop(f'touches {at:08x}, a field of no object')

    def on_invalid(self, uc, access, at, size, value, user):
        self.stop(f'touches {at:08x}, an address that does not exist')
        return False

    def on_stub(self, uc, at, size, _):
        stub, answer = self.stubs[at]
        esp = uc.reg_read(ux.UC_X86_REG_ESP)
        args = struct.unpack(f'<{stub.args}I', uc.mem_read(esp + 4, 4 * stub.args)) if stub.args else ()
        try:
            value = stub.answer(self, uc.reg_read(ux.UC_X86_REG_ECX), args)
        except BenchFailure as e:
            return self.stop(str(e))
        uc.mem_write(answer, struct.pack({'f': '<f', 'd': '<d', '1': '<d', '2': '<d'}.get(stub.kind, '<I'), value or 0))

    def on_estimate(self, uc, at, size, _):
        i = next(c.estimates[at] for c in self.codes if at in c.estimates)
        lanes, root = 4 if i.mnemonic.endswith('ps') else 1, i.mnemonic.startswith('rsqrt')
        dst, src = i.operands
        reg = lambda r: ux.UC_X86_REG_XMM0 + int(i.reg_name(r)[3:])
        if src.type == cx.X86_OP_REG:
            value = uc.reg_read(reg(src.reg))
        else:
            m, base = src.mem, 0
            for r, k in ((m.base, 1), (m.index, m.scale)):
                if r:
                    base += k * uc.reg_read(getattr(ux, 'UC_X86_REG_' + i.reg_name(r).upper()))
            value = int.from_bytes(uc.mem_read((base + m.disp) & 0xFFFFFFFF, 4 * lanes), 'little')
        old = uc.reg_read(reg(dst.reg))
        for k in range(lanes):
            got = self.estimate(value >> 32 * k & 0xFFFFFFFF, int(root))
            old = old & ~(0xFFFFFFFF << 32 * k) | got << 32 * k
        uc.reg_write(reg(dst.reg), old)
        uc.reg_write(ux.UC_X86_REG_EIP, at + size)

    def restore(self):
        """Undo the writes of the last run. To call before the inputs of the next one are placed."""
        for at, b in self.written.items():
            self.uc.mem_write(at, bytes((b,)))
        self.written.clear()

    def run(self, this, args, kind, start=None, eax=0xDEAD0001):
        """One call. `args` are 32-bit words, `kind` the return: 'f' (ST0), 'xmm0', 'i' (EAX) or None. `start` is another
        function, of `code`, that runs on what the first one left. `eax`: a function of the compiler can take an argument there."""
        uc = self.uc
        if self.written and not start:
            raise BenchFailure('restore() was not called after the last run')
        self.fail = self.last = None
        esp = STACK + STACK_SIZE - 0x1000
        uc.mem_write(esp, struct.pack(f'<{1 + len(args)}I', STOP, *args))
        for r, v in (('ESP', esp), ('ECX', this), ('EAX', eax), ('EDX', 0xDEAD0002), ('EBX', 0xDEAD0003),
                     ('ESI', 0xDEAD0004), ('EDI', 0xDEAD0005), ('EBP', 0xDEAD0006), ('EFLAGS', 0x202)):
            uc.reg_write(getattr(ux, 'UC_X86_REG_' + r), v)
        uc.reg_write(ux.UC_X86_REG_FPSW, 0)
        uc.reg_write(ux.UC_X86_REG_FPTAG, 0xFFFF)
        uc.reg_write(ux.UC_X86_REG_FPCW, X87_CONTROL)
        uc.reg_write(ux.UC_X86_REG_MXCSR, MXCSR)
        try:
            uc.emu_start(start or self.main.start, STOP, count=200000)
        except unicorn.UcError as e:
            self.fail = self.fail or f'{e} (at {uc.reg_read(ux.UC_X86_REG_EIP):08x})'
        if self.fail:
            raise BenchFailure(self.fail)
        if uc.reg_read(ux.UC_X86_REG_EIP) != STOP:
            raise BenchFailure('did not come back within 200000 instructions')
        left = uc.reg_read(ux.UC_X86_REG_ESP) - esp - 4 - 4 * len(args)
        if left and left != -4 * len(args):  # a C function leaves its arguments
            raise BenchFailure(f'the case gives {len(args)} stack words, the function removes {len(args) + left // 4}')
        if kind == 'xmm0':
            return uc.reg_read(ux.UC_X86_REG_XMM0) & 0xFFFFFFFF
        if kind == 'f':
            # Read it the way the callers do, through a store of 32 bits.
            uc.mem_write(STOP + 0x100, b'\xd9\x1d' + struct.pack('<I', STOP + 0x200))
            uc.emu_start(STOP + 0x100, STOP + 0x106)
            return struct.unpack('<I', uc.mem_read(STOP + 0x200, 4))[0]
        return uc.reg_read(ux.UC_X86_REG_EAX) if kind else None
