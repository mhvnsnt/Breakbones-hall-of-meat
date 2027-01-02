#!/usr/bin/env python3
"""Offline SHA verification and deployment catalog for the opt-in loader.
Never writes source packages or caches; only OUT/async.idx. No device imports.
"""
import argparse
import hashlib
from pathlib import Path
from level_collision_format import parse_level_caches


def write_catalog(caches, packages, config, pack_id, output):
    if len(pack_id) != 64 or any(c not in '0123456789abcdef' for c in pack_id):
        raise ValueError('pack-id must be 64 lowercase hexadecimal digits')
    rows, seen = [], set()
    for path, info in parse_level_caches(caches, packages, config):  # Full SHA offline.
        if info['level'] in seen:
            raise ValueError('ambiguous level cache: '+info['level'])
        seen.add(info['level'])
        # Reader also reserves native groups and key scratch under this cap.
        if info['bytes'] > 32*1024*1024:
            raise ValueError('cache exceeds loader budget: '+str(path))
        rows.append(f"{info['level']} {path.name} {info['bytes']}\n")
    if not rows or len(rows) > 128:
        raise ValueError('catalog must contain 1..128 levels')
    payload = ''.join(rows)
    checksum = hashlib.sha256(payload.encode('utf-8')).hexdigest()
    Path(output).write_text('AMR-ASYNC-COLLISION-1\n'+pack_id+'\n'+checksum+'\n'+payload, encoding='utf-8')
    return len(rows)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--caches', required=True)
    p.add_argument('--packages', required=True)
    p.add_argument('--coalesced', required=True)
    p.add_argument('--pack-id', required=True)
    p.add_argument('--out', required=True)
    a = p.parse_args()
    print(write_catalog(a.caches, a.packages, a.coalesced, a.pack_id, a.out), 'verified caches')
