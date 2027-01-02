#!/usr/bin/env python3
"""Inspect firmware GXP allocation headers and exact instruction schedules.
No game data, shader compiler, emulator or console is needed.
Header layout: Vita3K vita3k/gxm/include/gxm/types.h, SceGxmProgram.
Instruction words are dumped without assuming a hardware cycle cost.
"""
import argparse
import hashlib
import json
import struct
from pathlib import Path


def inspect(path):
    data = Path(path).read_bytes()
    if data[:4] != b'GXP\0':
        raise ValueError(f'{path}: not GXP')
    pa, sa, temp, temp2, phases = struct.unpack_from('<HHIHH', data, 48)
    schedules = {}
    for name, count_at, code_at in [('primary', 60, 64), ('secondary', 68, 72)]:
        count = struct.unpack_from('<I', data, count_at)[0]
        offset = code_at + struct.unpack_from('<I', data, code_at)[0]
        schedules[name] = [f'{struct.unpack_from("<Q", data, offset+i*8)[0]:016x}'
                           for i in range(count)]
    return dict(file=str(path), bytes=len(data), sha256=hashlib.sha256(data).hexdigest(),
                primary_attributes=pa, secondary_attributes=sa, temporaries=temp,
                selective_rate_temporaries=temp2, phases=phases,
                scratch_words=struct.unpack_from('<I', data, 80)[0],
                thread_words=struct.unpack_from('<I', data, 84)[0],
                literal_buffer_words=struct.unpack_from('<I', data, 88)[0],
                literal_count=struct.unpack_from('<I', data, 112)[0],
                texture_flags=struct.unpack_from('<II', data, 28),
                dependent_sampler_count=struct.unpack_from('<I', data, 128)[0],
                schedules=schedules)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('gxps', nargs='+', type=Path)
    args = parser.parse_args()
    print(json.dumps([inspect(p) for p in args.gxps], indent=2))
