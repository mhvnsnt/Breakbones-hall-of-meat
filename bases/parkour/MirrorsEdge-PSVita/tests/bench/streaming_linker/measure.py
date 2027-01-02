"""Measure ARM replay ELF(s) against a load.cpp snapshot. Python 3, Unicorn 2.1.4."""
import ctypes as c
from pathlib import Path
import struct
import sys

from elftools.elf.elffile import ELFFile
import unicorn as uc
from unicorn import arm_const as arm
from unicorn.unicorn_py3.unicorn import uclib


def word(buf, off):
    return struct.unpack_from('<I', buf, off)[0]


def expected(buf):
    pos = 4
    for _ in range(word(buf, 0)):
        pos += 4 + word(buf, pos)
    imports, exports = struct.unpack_from('<II', buf, pos)
    pos += 8 + 12 * (imports + exports)
    pos += 4 + 12 * word(buf, pos) + 4 * exports
    start = pos
    for _ in range(imports + exports):
        pos += 4 + word(buf, pos)
    return buf[start:pos]


def measure(elf, trace):
    cpu = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_ARM)
    cpu.ctl_set_cpu_model(arm.UC_CPU_ARM_CORTEX_A9)
    cpu.mem_map(0x10000, 0x7000000)
    with open(elf, 'rb') as stream:
        image = ELFFile(stream)
        for seg in image.iter_segments():
            if seg['p_type'] == 'PT_LOAD':
                cpu.mem_write(seg['p_vaddr'], seg.data())
        symbols = {s.name: s['st_value'] for s in image.get_section_by_name('.symtab').iter_symbols()}
    cpu.reg_write(arm.UC_ARM_REG_C1_C0_2, 0xf00000)
    cpu.reg_write(arm.UC_ARM_REG_FPEXC, 0x40000000)

    def call(name, arg):
        cpu.reg_write(arm.UC_ARM_REG_R0, arg)
        cpu.reg_write(arm.UC_ARM_REG_SP, 0x7000000)
        cpu.reg_write(arm.UC_ARM_REG_LR, 0x6f00000)
        try:
            cpu.emu_start(symbols[name], 0x6f00000, timeout=60000000)
        except uc.UcError:
            print(name, hex(cpu.reg_read(arm.UC_ARM_REG_PC)), hex(cpu.reg_read(arm.UC_ARM_REG_LR)))
            raise
        assert cpu.reg_read(arm.UC_ARM_REG_PC) == 0x6f00000
        return cpu.reg_read(arm.UC_ARM_REG_R0)

    assert len(trace) < 0x1e00000
    cpu.mem_write(0x100000, trace)
    call('setup', 0x100000)
    counts = (c.c_uint64 * 3)()
    hooks = c.CDLL('./count.so')
    for mask, fn in [(uc.UC_HOOK_CODE, hooks.step),
                     (uc.UC_HOOK_MEM_READ | uc.UC_HOOK_MEM_WRITE, hooks.access_mem)]:
        handle = c.c_size_t()
        assert uclib.uc_hook_add(cpu._uch, c.byref(handle), mask, fn, counts, 1, 0) == 0
    cpu.ctl_flush_tb()
    size = call('replay', 0x2000000)
    assert cpu.mem_read(0x2000000, size) == expected(trace)
    return [*counts, word(cpu.mem_read(symbols['allocations'], 4), 0)]


if __name__ == '__main__':
    assert uc.__version__ == '2.1.4'
    data = Path(sys.argv[1]).read_bytes()
    baseline = None
    for filename in sys.argv[2:]:
        result = measure(filename, data)
        print(sys.argv[1], filename, *result, flush=True)
        if baseline is None:
            baseline = result
        else:
            assert all(b <= a for a, b in zip(baseline, result))
