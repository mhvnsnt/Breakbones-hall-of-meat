#!/usr/bin/env python3
"""Cook per-level caches through the authoritative scenario, in a private output root.

Run once per startup set and scripted request schedule. Unrelated runtime
revisions reuse identical files. Never pass a shared converted-data destination.
"""
import argparse
import json
from pathlib import Path
import subprocess
from level_collision_format import parse_level_caches


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--world', required=True, type=Path)
    p.add_argument('--packages', required=True, type=Path)
    p.add_argument('--coalesced', required=True, type=Path)
    p.add_argument('--out', required=True, type=Path)
    p.add_argument('--level', action='append', default=[])
    p.add_argument('--start', choices=['checkpoint', 'playerstart', 'w1_combat_checkpoint'], default='playerstart')
    p.add_argument('--ticks', type=int, default=240)
    p.add_argument('--stream-request')
    p.add_argument('--collision-source', choices=['legacy', 'cooked_flags'], default='legacy')
    p.add_argument('--collision-format', choices=('1', '3'), default='1')
    a = p.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    cmd = [str(a.world.resolve()), str(a.packages.resolve()), '--coalesced', str(a.coalesced.resolve()),
           '--start', a.start, '--ticks', str(a.ticks), '--cook-level-collision', str(a.out.resolve()),
           '--no-collision-cache']
    if a.collision_format == '3':
        cmd += ['--level-collision', '2']
    if a.collision_source != 'legacy':
        cmd += ['--collision-source', a.collision_source]
    for name in a.level:
        cmd += ['--level', name]
    if a.stream_request:
        cmd += ['--stream-request', a.stream_request]
    subprocess.run(cmd, check=True)
    expected_format = 'ALC' + a.collision_format
    rows = [info for _, info in parse_level_caches(a.out, a.packages, a.coalesced, expected_format)]
    (a.out/'manifest.json').write_text(json.dumps(dict(files=rows), indent=2)+'\n', encoding='utf-8')
    print('ALC' + a.collision_format + ' verified', len(rows), 'files', sum(r['bytes'] for r in rows), 'bytes')


if __name__ == '__main__':
    main()
