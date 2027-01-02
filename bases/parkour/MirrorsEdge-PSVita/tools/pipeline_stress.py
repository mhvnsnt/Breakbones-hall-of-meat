#!/usr/bin/env python3
"""Repeat the actual host game loop; compare gameplay and render geometry bits.
Writes only in --output. Baseline is a captured current-main amr_world log.
"""
import argparse
import json
import os
from pathlib import Path
import subprocess

p = argparse.ArgumentParser()
p.add_argument('--exe', type=Path, required=True)
p.add_argument('--data', type=Path, required=True)
p.add_argument('--output', type=Path, required=True)
p.add_argument('--baseline', type=Path, required=True)
p.add_argument('--runs', type=int, default=12)
a = p.parse_args()
a.output.mkdir(parents=True, exist_ok=True)
def bits(path):
    return [s for s in path.read_text().splitlines() if s.startswith('bits f')]
def render(path, complete=False):
    return [s if complete else s.split(' complete ')[0] for s in path.read_text().splitlines() if s.startswith('renderbits f')]
want = bits(a.baseline)
assert len(want) == 900, len(want)
results = []
reference = None
for i in range(a.runs + 1):
    seed = 1009 + i * 7919
    pipeline = int(i > 0)
    dest = a.output / f'stress-{i:02d}.log'
    env = dict(os.environ, AMR_PIPELINE_STRESS_SEED=str(seed))
    if pipeline:
        env['AMR_PIPELINE_ENFORCE'] = '1'
    with dest.open('w') as out:
        subprocess.run([str(a.exe.resolve()), str(a.data.resolve()), str(pipeline), '900', 'fast'],
                       stdout=out, stderr=subprocess.STDOUT, env=env, check=True, timeout=180)
    assert bits(dest) == want, f'gameplay changed: {dest}'
    geometry = render(dest)
    assert len(geometry) == 900
    if reference is None:
        reference = geometry
    assert geometry == reference, f'geometry changed: {dest}'
    if i == 1:
        full_reference = render(dest, True)
    if i > 1:
        assert render(dest, True) == full_reference, f'normal/UV bytes changed: {dest}'
    results.append(dict(run=i, pipeline=pipeline, seed=seed, gameplay_rows=900, geometry_rows=900))
    print(f'PASS pipeline {pipeline} seed {seed}: 900 gameplay and geometry rows', flush=True)
(a.output / 'stress-summary.json').write_text(json.dumps(results, indent=2)+'\n')
