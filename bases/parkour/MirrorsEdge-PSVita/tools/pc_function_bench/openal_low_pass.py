"""The low-pass filter of the sound library of the PC game against ours.

    python openal_low_pass.py PATH/wrap_oal.dll

The game gives the library one number, what is left of a tone of 5 kHz (0x010d71b0). The library makes a filter of it. This
runs two pieces of the library in the emulator, the function that makes the coefficient (0x10037780) and the loop over the
samples of a wave with one channel (0x10039028), and compares them with low_pass_step of src/core/audio_runtime.cpp, taken
from the source and compiled here. Addresses are those of the library, version of the game (sha256 27d1cba5...).
"""
import ctypes, hashlib, math, pathlib, random, re, struct, subprocess, sys, tempfile
from unicorn import Uc, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE
from unicorn.x86_const import *

ROOT = pathlib.Path(__file__).resolve().parents[2]
BASE, SOURCE, CONTEXT, OUT, WAVE, STACK, RET = 0x10000000, 0x20000000, 0x20010000, 0x20100000, 0x20120000, 0x201F0000, 0x30000000
DIRECT, ROOM = 0x10090798, 0x10207798  # where the loop adds up the sound itself and its echo, 8 floats for a sample


def ours():
    text = (ROOT / 'src/core/audio_runtime.cpp').read_text(encoding='utf-8')
    body = re.search(r'static float low_pass_step\(.*?\n}\n', text, re.S).group(0)
    assert 'v.low[0] += pass * (l - v.low[0])' in text, 'the filter of the mixer has another form'
    folder = pathlib.Path(tempfile.mkdtemp())
    (folder / 'f.cpp').write_text(
        '#include <algorithm>\n#include <cmath>\nconstexpr double kPi = 3.14159265358979323846;\n' + body +
        'extern "C" float step(float h, float r) { return low_pass_step(h, r); }\n'
        'extern "C" void run(float s, const short* x, float* y, int n) {\n'
        '    float low = 0; for (int i = 0; i < n; ++i) y[i] = low += s * (float(x[i]) - low); }\n', encoding='utf-8')
    subprocess.run(['c++', '-std=c++17', '-O2', '-ffp-contract=off', '-shared', '-fPIC', str(folder / 'f.cpp'), '-o', str(folder / 'f.so')], check=True)
    lib = ctypes.CDLL(str(folder / 'f.so'))
    lib.step.restype = ctypes.c_float
    lib.step.argtypes = [ctypes.c_float, ctypes.c_float]
    lib.run.argtypes = [ctypes.c_float, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_int]
    return lib


class Library:
    # The getters of the source and of the listener. The source stands beside a listener who does not move.
    FLOATS = {0x1003: 1., 0x100A: 1., 0x1020: 1., 0x1023: 1e9, 0x1022: 1., 0x1001: 360., 0x1002: 360., 0x100E: 1.}
    CALLS = {0x1001A2E0, 0x1001FDA0, 0x1001FE70, 0x10019EF0, 0x1001D3E0, 0x1001D860, 0x1001D6E0, 0x10019500, 0x10019620,
             0x10030800, 0x1000A000, 0x10019480}

    def __init__(self, path):
        raw = pathlib.Path(path).read_bytes()
        print('library', hashlib.sha256(raw).hexdigest()[:16])
        self.u = u = Uc(UC_ARCH_X86, UC_MODE_32)
        u.mem_map(BASE, 0x460000)
        u.mem_map(SOURCE, 0x200000)
        u.mem_map(RET, 0x1000)
        pe = struct.unpack_from('<I', raw, 60)[0]
        table = pe + 24 + struct.unpack_from('<H', raw, pe + 20)[0]
        for k in range(struct.unpack_from('<H', raw, pe + 6)[0]):
            size, at, length, start = struct.unpack_from('<4I', raw, table + 40 * k + 8)
            u.mem_write(BASE + at, raw[start:start + min(size, length)])
        u.hook_add(UC_HOOK_CODE, self.call, begin=BASE, end=BASE + 0x50000)

    def put(self, at, *values):
        self.u.mem_write(at, b''.join(struct.pack('<f', v) if isinstance(v, float) else struct.pack('<I', v & 0xFFFFFFFF) for v in values))

    def word(self, at, kind='<I'):
        return struct.unpack(kind, self.u.mem_read(at, 4))[0]

    def call(self, u, at, size, _):
        if at not in self.CALLS:
            return
        sp = u.reg_read(UC_X86_REG_ESP)
        a, b, c = (self.word(sp + 4 + 4 * k) for k in range(3))
        answer = CONTEXT if at == 0x10030800 else RET + 16 if at == 0x10019620 else 1
        if at == 0x1001D3E0: self.put(c, self.FLOATS.get(b, 0.))
        elif at == 0x1001D860: self.put(c, int(b == 0x202))
        elif at == 0x1001D6E0: self.put(c, 0., 0., -1. if b == 0x1004 else 0.)
        elif at == 0x1001FDA0: self.put(b, 1.)
        elif at == 0x1001FE70: self.put(b, 0xD002)
        elif at == 0x10019EF0: self.put(b, 0., 0., 0.)
        elif at == 0x1000A000: self.put(c, 1)
        u.reg_write(UC_X86_REG_EAX, answer)
        u.reg_write(UC_X86_REG_EIP, self.word(sp))
        u.reg_write(UC_X86_REG_ESP, sp + 4)

    def go(self, start, end, **registers):
        for name, value in dict(registers, FPCW=0x27F, FPTAG=0xFFFF, FPSW=0).items():
            self.u.reg_write(globals()['UC_X86_REG_' + name], value)
        self.u.emu_start(start, end)

    def keep(self, level, rate):
        """What stays of the last sample. 0x1001ef27: the level becomes hundredths of a decibel, cut to a whole number."""
        self.u.mem_write(SOURCE, bytes(0x800))
        self.u.mem_write(CONTEXT, bytes(0x800))
        self.put(SOURCE + 0x14C, int(868.589 * math.log(level)))
        self.put(OUT + 0xC0, -1.)
        self.put(STACK, RET, SOURCE, rate, 2, OUT, OUT + 0x40, OUT + 0x80, OUT + 0xC0, OUT + 0xC4)
        self.go(0x10037780, RET, ESP=STACK)
        return self.word(OUT + 0xC0, '<f')

    def wave(self, keep, samples):
        n, sp = len(samples), STACK - 0x4000
        self.u.mem_write(WAVE, struct.pack('<%dh' % (n + 1), *samples, 0))
        for total in (DIRECT, ROOM): self.u.mem_write(total, bytes(32 * n))
        self.u.mem_write(sp, bytes(0x200))
        self.put(sp + 0x2C, keep)
        self.put(sp + 0x54, 1., 1.)
        self.put(sp + 0x78, 1 << 24)  # past the first 512 samples, where the volume slides
        self.put(sp + 0x88, 0x4000)   # one sample for one sample
        self.go(0x10039028, 0x1003A473, ESP=sp, EDI=1, EBX=n, ESI=0, EDX=WAVE, EBP=SOURCE)
        return [self.word(DIRECT + 32 * k, '<f') for k in range(n)]


def main():
    lib, pc, draw = ours(), Library(sys.argv[1]), random.Random(1)
    bad = 0
    for rate in (44100, 48000):
        worst = 0.
        for level in [.01, .02, .05, .1, .3, .5, .7, .9, .99, 1.] + [draw.uniform(.01, 1.) for _ in range(500)]:
            worst = max(worst, abs(20 * math.log10((1 - pc.keep(level, rate)) / lib.step(level, rate))))
        print(f'{rate} Hz: the step of the filter, worst difference {worst:.3f} dB on 510 levels')
        bad += worst > .06  # the whole number of the library is up to 0.01 dB of the level, more in the step near level 1
    samples = [draw.randint(-20000, 20000) for _ in range(20000)]
    x, y = (ctypes.c_short * len(samples))(*samples), (ctypes.c_float * len(samples))()
    for level in (.01, .1, .5, .9):
        lib.run(lib.step(level, 48000.), x, y, len(samples))
        theirs = pc.wave(pc.keep(level, 48000), samples)
        off, top = max(abs(a - b) for a, b in zip(theirs, y)), max(map(abs, theirs))
        print(f'level {level}: noise of {len(samples)} samples, largest difference {off:.2f} of {top:.0f}')
        bad += off > top * .002 or top < 100
    print('DIFFERS' if bad else 'SAME')
    return bool(bad)


if __name__ == '__main__':
    sys.exit(main())
