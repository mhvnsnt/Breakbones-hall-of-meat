#!/usr/bin/env python3
"""Cook content-keyed activation bundles offline; inputs are read-only."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import time


def cook(tool, packages, levels, collision, out, pack_id):
    out = Path(out); out.mkdir(parents=True, exist_ok=True)
    rows, info = [], []
    inputs = [('p', name, Path(packages)/(name+'.upk')) for name in sorted(set(levels))]
    if collision:
        inputs += [('c', p.name.split('-')[0], p) for p in sorted(Path(collision).glob('*.alc'))]
    for kind, name, source in inputs:
        start = time.perf_counter()
        result = subprocess.run([str(tool), kind, str(source), name, str(out)], check=True, capture_output=True, text=True)
        row = result.stdout.strip()
        k, n, file, size, sha = row.split()
        if (k, n) != (kind, name) or int(size) != source.stat().st_size or sha != hashlib.sha256(source.read_bytes()).hexdigest():
            raise ValueError('cook source identity changed: '+str(source))
        raw = (out/file).read_bytes()
        rows.append(row+'\n')
        info.append(dict(kind=kind,level=name,source_bytes=int(size),raw_bytes=int.from_bytes(raw[12:16],'little'),
                         compressed_bytes=len(raw),cook_ms=(time.perf_counter()-start)*1000,file=file))
    if not rows or len(rows)>256 or len(rows)!=len(set(r.split()[0]+' '+r.split()[1] for r in rows)):
        raise ValueError('empty/ambiguous catalog')
    payload=''.join(rows)
    if len(pack_id)!=64 or any(c not in '0123456789abcdef' for c in pack_id): raise ValueError('pack id')
    (out/'bundles.idx').write_text('AMR-ACTIVATION-1\n'+pack_id+'\n'+hashlib.sha256(payload.encode()).hexdigest()+'\n'+payload,encoding='utf-8')
    (out/'sizes.json').write_text(json.dumps(info,indent=2)+'\n',encoding='utf-8')
    return info

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for name in ('tool','packages','out','pack-id'):p.add_argument('--'+name,required=True)
    p.add_argument('--levels',nargs='+',required=True);p.add_argument('--collision')
    a=p.parse_args();cook(a.tool,a.packages,a.levels,a.collision,a.out,a.pack_id)
