#!/usr/bin/env python3
"""Count compiled GXP instructions and texture reads, without a GPU.
Header layout: Vita3K's gxm/types.h SceGxmProgram; USSE SMP major opcode 11100
from its usse_translator_entry.cpp decoder. Nondependent texture reads live in
GXP varying descriptors, not as SMP instructions in the primary program.
This is a static count, not a cycle estimate or a hardware timing measurement.
"""
import argparse,json,struct
from pathlib import Path

def inspect(path):
    data=Path(path).read_bytes()
    if len(data)<156 or data[:4]!=b'GXP\0':raise ValueError('not a complete GXP')
    phases=[];explicit=0
    for count_at,offset_at in [(60,64),(68,72)]:
        count,relative=struct.unpack_from('<II',data,count_at)
        start=offset_at+relative
        if count and start+count*8>len(data):raise ValueError('instruction range outside GXP')
        instructions=struct.unpack_from('<'+'Q'*count,data,start) if count else ()
        explicit+=sum(x>>59==0b11100 for x in instructions)
        phases.append(count)
    flags=struct.unpack_from('<II',data,28)
    prefetch=sum(((flags[i//8]>>((i%8)*4))&15)==1 for i in range(16))
    return dict(path=str(path),bytes=len(data),primary_instructions=phases[0],
                secondary_instructions=phases[1],explicit_smp_instructions=explicit,
                nondependent_texture_reads=prefetch,total_texture_reads=explicit+prefetch)

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('program',nargs='+');a=p.parse_args()
    print(json.dumps([inspect(x) for x in a.program],indent=2))
