"""Check ME LOI tick and material writes against compiled MeLoiLevel.

Usage: python tools/pc_oracle/loi_tick.py MirrorsEdge.exe [seed]
Requires pefile, unicorn and a C++17 compiler (CXX). Runs no game or audio.
"""
import hashlib
import os
from pathlib import Path
import random
import struct
import subprocess
import sys
import tempfile

import pefile
from unicorn import Uc, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE
from unicorn.x86_const import UC_X86_REG_ECX, UC_X86_REG_ESP, UC_X86_REG_EIP


def compare(exe, seed):
    if not __debug__:
        raise RuntimeError("Run with assertions enabled")
    assert hashlib.sha256(exe.read_bytes()).hexdigest() == "58de3df21f40e9953e00be92f7749097832bad02e5b657d8485cdb61f360a3dd"
    pe = pefile.PE(str(exe), fast_load=True)
    u = Uc(UC_ARCH_X86, UC_MODE_32)
    base = pe.OPTIONAL_HEADER.ImageBase
    assert base == 0x400000
    u.mem_map(base, (pe.OPTIONAL_HEADER.SizeOfImage + 4095) & ~4095)
    for section in pe.sections:
        u.mem_write(base + section.VirtualAddress, section.get_data())

    addon, controller, materials, vt = 0x4000000, 0x4001000, 0x4002000, 0x4003000
    array, end, stack = 0x4004300, 0x4008000, 0x401F000
    u.mem_map(addon, 0x20000)

    def put(addr, fmt, *values):
        u.mem_write(addr, struct.pack("<" + fmt, *values))

    def read(addr, fmt):
        return struct.unpack("<" + fmt, u.mem_read(addr, struct.calcsize("<" + fmt)))

    rng = random.Random(seed)
    cases = [(flags, dt, 1, 1, target, value, timer, 0, 0, 1, 1)
             for flags in (0, 2, 4, 6) for dt in (0, .5, 1) for target in (0, 1)
             for value in (0, .5, 1) for timer in (-1, 0, 1)]
    f = rng.uniform
    for _ in range(4096):
        cases.append((rng.choice([0, 2, 4, 6]), f(0, .3), f(-1, 4), f(-1, 4), f(0, 1),
                      f(0, 1), f(-3, 4), f(-2, 3), f(-2, 3), f(0, 12), f(0, 12)))

    with tempfile.TemporaryDirectory() as temp:
        driver = Path(temp) / "tick.cpp"
        driver.write_text(r"""#include "core/me_loi_level.h"
#include <cstdio>
int main() {
    int bits;
    float dt, a, b, rise, fall;
    amr::MeLoiLevel s;
    while (std::scanf("%d%f%f%f%f%f%f%f%f%f%f",&bits,&dt,&a,&b,&s.target,&s.actual,&s.timer,&s.look,&s.proximity,&rise,&fall)==11) {
        s.active = bits & 4;
        bool sent=s.step(bits & 2,dt,a,b,rise,fall);
        std::printf("%d %d %.9g %.9g %.9g %.9g %.9g\n",sent,s.active,s.target,s.actual,s.timer,s.look,s.proximity);
    }
}
""", encoding="utf-8")
        binary = Path(temp) / ("tick.exe" if os.name == "nt" else "tick")
        src = Path(__file__).resolve().parents[2] / "src"
        subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-O2", "-ffp-contract=off",
                        "-I", str(src), str(driver), "-o", str(binary)], check=True)
        print("Compiled driver SHA256", hashlib.sha256(binary.read_bytes()).hexdigest())
        data = "".join(" ".join(map(str, row)) + "\n" for row in cases)
        lines = subprocess.check_output([str(binary)], input=data, text=True).splitlines()
    assert len(cases) == len(lines)

    # Real tick and proximity entry, controller with no pawn. The only
    # stand-in is the external MIC virtual setter, which records its arguments.
    put(addon + 0x40, "I", controller)
    put(controller + 0x2ec, "I", 0x2000000)
    put(controller + 0x1c0, "I", 0)
    put(addon + 0x70, "I", array)
    put(0x2003270, "II", 13579, 0)  # unique FName sentinel for the setter
    put(vt + 0x16c, "I", vt + 0x600)
    u.mem_write(vt + 0x600, b"\xc2\x0c\x00")
    for j in range(4):
        put(array + 4*j, "I", materials + 0x100*j)
        put(materials + 0x100*j, "I", vt)
    sent = []

    def setter(uc, addr, size, ctx):
        name, number, value = read(uc.reg_read(UC_X86_REG_ESP) + 4, "IIf")
        assert (name, number) == (13579, 0)
        sent.append((uc.reg_read(UC_X86_REG_ECX), value))

    u.hook_add(UC_HOOK_CODE, setter, begin=vt + 0x600, end=vt + 0x600)
    writes = 0
    for n, (row, line) in enumerate(zip(cases, lines)):
        flags, dt, a, b, *floats = row
        count = rng.randrange(5)
        put(addon + 0x44, "ff", a, b)
        put(addon + 0x50, "I", flags)
        put(addon + 0x74, "I", count)
        put(addon + 0x7c, "7f", *floats)
        sent.clear()
        put(stack, "If", end, dt)
        u.reg_write(UC_X86_REG_ESP, stack)
        u.reg_write(UC_X86_REG_ECX, addon + 0x3c)
        u.emu_start(base + 0x00BFADE0, end, count=500000)
        assert u.reg_read(UC_X86_REG_EIP) == end
        publish, active, *values = map(float, line.split())
        assert bool(read(addon + 0x50, "I")[0] & 4) == bool(active), (n, row)
        assert u.mem_read(addon + 0x7c, 20) == struct.pack("<5f", *values), (n, row, values)
        assert len(sent) == count * publish, (n, row)
        for j, (obj, value) in enumerate(sent):
            assert obj == materials + 0x100*j
            assert struct.pack("<f", value) == struct.pack("<f", values[1]), (n, row)
        writes += len(sent)
    print("0xffade0 -> 0xffa6b0", len(lines), "cases,", writes, "MIC writes, 0 bit differences, seed", seed)


if __name__ == "__main__":
    compare(Path(sys.argv[1]), int(sys.argv[2]) if len(sys.argv) > 2 else 3107)
