from collections import Counter
from pathlib import Path
import struct
import sys
import random

from elftools.elf.elffile import ELFFile
import unicorn as uc
from unicorn.arm_const import *

assert uc.__version__ == "2.1.4"
if not __debug__:
    raise RuntimeError("Assertions required")
STOP, DATA, OUTPUT = 0x30000, 0x40000, 0x60000


class Kernel:
    def __init__(self, path, symbol, memory):
        self.path = Path(path)
        u = self.u = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_THUMB)
        u.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_A9)
        u.mem_map(0x10000, 0x70000)
        with open(path, "rb") as f:
            elf = ELFFile(f)
            for s in elf.iter_sections():
                if s["sh_flags"] & 2:
                    u.mem_write(s["sh_addr"], s.data())
            self.start = (
                elf.get_section_by_name(".symtab").get_symbol_by_name(symbol)[0]["st_value"] | 1
            )
        u.reg_write(UC_ARM_REG_C1_C0_2, 0xF00000)
        u.reg_write(UC_ARM_REG_FPEXC, 1 << 30)
        self.count = [0, 0, 0]
        u.hook_add(uc.UC_HOOK_CODE, self.instruction)
        if memory:
            u.hook_add(uc.UC_HOOK_MEM_READ | uc.UC_HOOK_MEM_WRITE, self.access)

    def instruction(self, u, address, size, data):
        self.count[0] += 1

    def access(self, u, event, address, size, value, data):
        self.count[1 if event == uc.UC_MEM_READ else 2] += 1

    def run(self, kind, buf):
        u = self.u
        u.reg_write(UC_ARM_REG_SP, 0x7F000)
        u.reg_write(UC_ARM_REG_LR, STOP | 1)
        u.reg_write(UC_ARM_REG_FPSCR, 0)
        if kind == "awake":
            slot, length, words = struct.unpack_from("<III", buf)
            # GCC Vita ABI, vector begin/end/capacity in World. Offsets from
            # the unmodified next_awake object, checked against every return.
            bits = DATA + 0x1000
            actors = DATA + 0x2000
            u.mem_write(
                DATA + 1160,
                struct.pack(
                    "<6I",
                    actors,
                    actors + 4 * length,
                    actors + 4 * length,
                    bits,
                    bits + 8 * words,
                    bits + 8 * words,
                ),
            )
            u.mem_write(bits, buf[12:])
            u.reg_write(UC_ARM_REG_R0, DATA)
            u.reg_write(UC_ARM_REG_R1, slot)
        elif kind in ("matrix", "xform"):
            u.mem_write(DATA, buf)
            u.mem_write(OUTPUT, b"\x5a" * 64)
            u.reg_write(UC_ARM_REG_R0, OUTPUT)
            u.reg_write(UC_ARM_REG_R1, DATA)
            u.reg_write(UC_ARM_REG_R2, DATA + 64)
        else:
            u.mem_write(DATA, buf)
            u.reg_write(UC_ARM_REG_R0, DATA)
        self.count[:] = [0] * 3
        u.emu_start(self.start, STOP, count=20000)
        assert u.reg_read(UC_ARM_REG_PC) == STOP, (hex(u.reg_read(UC_ARM_REG_PC)), kind, buf.hex())
        if kind == "awake":
            value = u.reg_read(UC_ARM_REG_R0)
            tail = int.from_bytes(buf[12:], "little") >> slot
            assert value == (slot + (tail & -tail).bit_length() - 1 if tail else length)
        elif kind in ("matrix", "xform"):
            value = bytes(u.mem_read(OUTPUT, 64))
        else:
            value = struct.pack("<4I", *(u.reg_read(UC_ARM_REG_S0 + i) for i in range(4)))
        return value, tuple(self.count)


def capture(scene, kind):
    buf = (Path(scene) / (kind + ".bin")).read_bytes()
    i = 0
    while i < len(buf):
        if kind == "awake":
            n = 12 + 8 * struct.unpack_from("<I", buf, i + 8)[0]
        else:
            n = {"matrix": 128, "xform": 28, "quat": 16}[kind]
        assert i + n <= len(buf)
        yield buf[i : i + n]
        i += n


def hostile(kind):
    if kind == "awake":
        for length in (0, 1, 31, 32, 33, 63, 64, 65, 129, 257):
            words = (length + 63) // 64
            for slot in range(length + 1):
                for i in (-1, 0, 31, 32, 63, 64, length - 1, slot, slot + 1):
                    bits = (1 << i) if 0 <= i < length else 0
                    yield struct.pack("<III", slot, length, words) + bits.to_bytes(8 * words, "little")
        return
    special = [
        0,
        0x80000000,
        1,
        0x80000001,
        0x7FFFFF,
        0x800000,
        0x7F800000,
        0xFF800000,
        0x7FC12345,
        0x7FA76543,
        0xFFC00001,
        0x3F800000,
        0xBF800000,
    ]
    for x in (2**-50, 1e-20):
        (word,) = struct.unpack("<I", struct.pack("<f", x))
        special += [word - 1, word, word + 1]
    n = {"matrix": 32, "xform": 7, "quat": 4}[kind]
    for v in special:
        for i in range(n):
            values = [0] * n
            values[i] = v
            yield struct.pack("<%dI" % n, *values)
    for seed in (73281, 99822, 43103):
        rand = random.Random(seed)
        for i in range(300):
            yield struct.pack(
                "<%dI" % n, *(rand.choice(special) if i % 2 else rand.getrandbits(32) for _ in range(n))
            )


def main():
    cc, level, before, after = sys.argv[1:5]
    for kind, mod, sym in [
        ("quat", "skelmesh", "_ZN3amr14quat_normalizeERKNS_4QuatE"),
        ("xform", "skelmesh", "_ZN3amr15mat4_from_xformERKNS_9BoneXformE"),
        ("matrix", "skelmesh", "_ZN3amr8mat4_mulERKNS_4Mat4ES2_"),
        ("awake", "world", "_ZNK3amr5World10next_awakeEj"),
    ]:
        if len(sys.argv) > 5 and kind not in sys.argv[5:]:
            continue
        # Unicorn 2.1.4 loses the decrement after Clang's conditional LDRD
        # with a memory hook. Count code only for that identical pair.
        memory = not (cc == "clang" and kind == "awake")
        a, b = [Kernel(f"{d}/{mod}-{cc}-{level}.elf", sym, memory) for d in (before, after)]
        if not memory:
            assert a.path.read_bytes() == b.path.read_bytes(), "Clang awake ELF changed"
        for scene in ("hostile", "SP01a", "Heat", "Mall"):
            rows = Counter(hostile(kind) if scene == "hostile" else capture(scene, kind))
            assert rows
            total = [0] * 6
            worse = [0] * 3
            for buf, n in rows.items():
                aa, ca = a.run(kind, buf)
                bb, cb = b.run(kind, buf)
                assert aa == bb, (scene, kind, buf.hex(), aa, bb)
                for j, v in enumerate(ca + cb):
                    total[j] += v * n
                for j in range(3):
                    worse[j] += n * (ca[j] < cb[j])
            if not memory:
                total[1:3] = total[4:6] = ["-", "-"]
            print(cc, level, kind, scene, sum(rows.values()), *total, "worse", *worse, flush=True)
            assert not any(worse), (kind, scene, worse)


if __name__ == "__main__":
    main()
