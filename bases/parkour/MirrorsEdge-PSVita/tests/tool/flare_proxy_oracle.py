"""Run the retail PE32 proxy entry and a freshly compiled copy of the portable code."""
import argparse
import hashlib
import itertools
from pathlib import Path
import random
import struct
import subprocess
import tempfile

import pefile
from unicorn import Uc, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE
from unicorn.x86_const import (UC_X86_REG_EIP, UC_X86_REG_EAX, UC_X86_REG_ECX,
                               UC_X86_REG_ESP, UC_X86_REG_ESI)

ROOT = Path(__file__).resolve().parents[2]
HEADER = ROOT / 'src/core/me_flare_proxy.h'
DRIVER = r"""
#include "proxy.h"
#include <iostream>
#include <cstdlib>
#include <cstring>
using namespace amr::flare;
struct Heap {
    bool initialized;
    uint32_t memory, result, trace = 0;
    bool ready() const { return initialized; }
    void init() { trace = trace * 10 + 1; initialized = true; }
    uint32_t allocate(int size, int align) {
        if (!initialized || size != 368 || align != 8) std::abort();
        trace = trace * 10 + 2;
        return memory;
    }
    uint32_t construct(uint32_t address, Component&) {
        if (!address || address != memory) std::abort();
        trace = trace * 10 + 3;
        return result;
    }
};
int main() {
    uint32_t in[18];
    while (std::cin >> in[0]) {
        for (int i=1;i<18;i++) if (!(std::cin >> in[i])) return 2;
        Component c{uint8_t(in[0]), uint8_t(in[1]), in[2], {}};
        Template t{uint8_t(in[3]), {}};
        Heap heap{bool(in[7]), in[8], in[9]};
        std::memcpy(c.cone.data(), in+10, 16);
        std::memcpy(t.cone.data(), in+14, 16);
        auto ret = create(c, in[4] ? &t : nullptr, int(in[5]), int(in[6]), heap);
        std::memcpy(in+10, c.cone.data(), 16);
        std::cout << unsigned(c.depth_group) << ' ' << c.flags << ' ' << ret << ' ' << heap.trace;
        for (int i=10;i<14;i++) std::cout << ' ' << in[i];
        std::cout << '\n';
    }
}
"""

ENTRY, STOP = 0xda1690, 0x300000
OBJ, MODEL, HEAP, STACK = 0x100000, 0x101000, 0x102000, 0x110000
ALLOC = 0x302000


def word(value):
    return struct.pack('<I', value)


class Retail:
    def __init__(self, path):
        pe = pefile.PE(str(path), fast_load=True)
        assert pe.OPTIONAL_HEADER.ImageBase == 0x400000
        raw = pe.get_data(0x9a1690, 244)
        if hashlib.sha256(raw).hexdigest() != '05c4b10ec466930a91969a5586d5e52feae4ae9e077a5f8332f57e9e225dc49c':
            raise ValueError('unexpected proxy code')
        u = self.u = Uc(UC_ARCH_X86, UC_MODE_32)
        for address, size in [(0, 4096), (0x100000, 0x12000), (0xda1000, 4096),
                              (0x1f78000, 4096), (0x1ffa000, 4096), (0x2018000, 4096)]:
            u.mem_map(address, size)
        u.mem_write(ENTRY, raw)
        u.mem_write(0x1f78aa0, pe.get_data(0x1b78aa0, 4))
        u.mem_write(HEAP, word(HEAP + 64))
        u.mem_write(HEAP + 68, word(ALLOC))
        for site in [0xda172f, 0xda1746, 0xda175b]:
            u.hook_add(UC_HOOK_CODE, self.call, begin=site, end=site)

    def call(self, u, address, size, _):
        # Only the three outgoing CALLs. Model the thiscall argument cleanup.
        sp = u.reg_read(UC_X86_REG_ESP)
        this = u.reg_read(UC_X86_REG_ECX)
        if address == 0xda172f:
            self.trace = self.trace * 10 + 1
            u.mem_write(0x2018708, word(HEAP))
        elif address == 0xda1746:
            assert this == HEAP and u.mem_read(sp, 8) == struct.pack('<II', 368, 8)
            self.trace = self.trace * 10 + 2
            u.reg_write(UC_X86_REG_EAX, self.memory)
            u.reg_write(UC_X86_REG_ESP, sp + 8)
        else:
            assert this == self.memory and u.mem_read(sp, 4) == word(OBJ)
            self.trace = self.trace * 10 + 3
            u.reg_write(UC_X86_REG_EAX, self.result)
            u.reg_write(UC_X86_REG_ESP, sp + 4)
        u.reg_write(UC_X86_REG_EIP, address + size)

    def run(self, row):
        u = self.u
        group, detail, flags, source, present, show, limit, ready, self.memory, self.result = row[:10]
        self.trace = 0
        data = bytearray(b'\xcd' * 0x200)
        data[0xf4], data[0xf6] = group, detail
        struct.pack_into('<I', data, 0x1bc, MODEL if present else 0)
        struct.pack_into('<5I', data, 0x1cc, flags, *row[10:14])
        u.mem_write(OBJ, bytes(data))
        u.mem_write(MODEL + 0x181, bytes([source]))
        u.mem_write(MODEL + 0x190, struct.pack('<4I', *row[14:]))
        u.mem_write(0x1ffa76c, word(show))
        u.mem_write(0x1ffa71c, word(limit))
        u.mem_write(0x2018708, word(HEAP if ready else 0))
        u.mem_write(STACK, word(STOP))
        u.mem_write(0, word(0x12345678))
        u.reg_write(UC_X86_REG_ESP, STACK)
        u.reg_write(UC_X86_REG_ESI, 0xabcdef)
        u.reg_write(UC_X86_REG_ECX, OBJ)
        u.emu_start(ENTRY, STOP, count=120)
        assert u.reg_read(UC_X86_REG_EIP) == STOP and u.reg_read(UC_X86_REG_ESP) == STACK + 4
        assert u.reg_read(UC_X86_REG_ESI) == 0xabcdef and u.mem_read(0, 4) == word(0x12345678)
        out = u.mem_read(OBJ, len(data))
        data[0xf4] = out[0xf4]
        data[0x1cc:0x1e0] = out[0x1cc:0x1e0]
        assert out == data
        flags, *cone = struct.unpack_from('<5I', out, 0x1cc)
        return (out[0xf4], flags, u.reg_read(UC_X86_REG_EAX), self.trace, *cone)


def cases(seed, count):
    rng = random.Random(seed)
    for flags, present, show, ready, alloc, (detail, limit) in itertools.product(
            range(4), range(2), range(2), range(2), range(2),
            [(0, 0), (1, 0), (2, 2), (0, 0xffffffff), (255, 254), (255, 255)]):
        yield [3, detail, 0xf0 | flags, 1, present, show, limit, ready, alloc * 0x304000, 0x304080,
               0, 0x80000000, 1, 0x7f7fffff, 0x80000000, 0x3f800000, 0x800000, 0xbf800000]
    for _ in range(count):
        def finite():
            return rng.randrange(0x7f800000) | (rng.getrandbits(1) << 31)
        yield [rng.randrange(256), rng.randrange(256), rng.getrandbits(32), rng.randrange(256),
               rng.randrange(2), rng.choice([0, rng.getrandbits(32)]), rng.randrange(-8, 320) & 0xffffffff,
               rng.randrange(2), rng.choice([0, 0x304000]), rng.getrandbits(32), *(finite() for _ in range(8))]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('exe', type=Path)
    parser.add_argument('--snapshots', type=Path, help='component and template fields dumped from the linked levels')
    parser.add_argument('--seed', type=int, default=10360464)
    parser.add_argument('--count', type=int, default=4096)
    parser.add_argument('--cxx', default='g++')
    args = parser.parse_args()
    if not __debug__ or args.count < 1:
        raise ValueError('need assertions and randomized cases')
    retail = Retail(args.exe)
    rows = list(cases(args.seed, args.count))
    grid = len(rows)-args.count
    if args.snapshots:
        for line in args.snapshots.read_text(encoding='utf8').splitlines():
            group, detail, flags, source, *cones = map(int, line.split())
            if len(cones) != 8:
                raise ValueError('bad snapshot')
            rows.append([group, detail, flags, source, 1, 1, 3, 1, 0x304000, 0x304000, *cones])
        if len(rows) == grid + args.count:
            raise ValueError('no snapshots')
    inputs = ''.join(' '.join(map(str, row)) + '\n' for row in rows)
    expected = [retail.run(row) for row in rows]
    print('RVA 0x9a1690 grid', grid, 'snapshots', len(rows)-args.count-grid, 'random', args.count, 'seed', args.seed)
    source = HEADER.read_text(encoding='utf8')
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp)
        (path/'runner.cpp').write_text(DRIVER, encoding='utf8')
        for old, new in [('', ''), ('!t) return', '!t || c.detail) return'),
                         ('t->reflections_dpg', 'c.detail'), ('c.cone = t->cone;', 'c.cone[0] = t->cone[0];'),
                         ('c.flags & 1u', 'true'), ('c.flags |= 2u', 'c.flags ^= 2u'),
                         ('enabled &&', 'true &&'), ('<= limit', '< limit'), ('!heap.ready()', 'true'),
                         ('heap.construct(address, c)', 'address'), (': 0;', ': 1;')]:
            if old and source.count(old) != 1:
                raise ValueError(old)
            (path/'proxy.h').write_text(source.replace(old, new), encoding='utf8')
            exe = path/'proxy.exe'
            subprocess.run([args.cxx, '-std=c++17', '-O2', '-ffp-contract=off', str(path/'runner.cpp'),
                            '-o', str(exe)], check=True)
            out = subprocess.run([str(exe)], text=True, input=inputs, capture_output=True, check=True)
            actual = [tuple(map(int, line.split())) for line in out.stdout.splitlines()]
            assert len(actual) == len(rows) and all(len(row) == 8 for row in actual)
            diffs = [i for i, pair in enumerate(zip(expected, actual)) if pair[0] != pair[1]]
            print(old or 'original', 'differences', len(diffs), flush=True)
            if bool(diffs) != bool(old):
                raise AssertionError((old, rows[diffs[0]], expected[diffs[0]], actual[diffs[0]]) if diffs else old)


if __name__ == '__main__':
    main()
