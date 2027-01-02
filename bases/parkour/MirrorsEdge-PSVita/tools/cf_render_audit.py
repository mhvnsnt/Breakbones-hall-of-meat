#!/usr/bin/env python3
"""Reproduce CF cameras and report winding-sensitive lit pixels. Host only.
Requires Pillow. All generated assets must stay in a private amr-data folder.
"""
import argparse
import csv
import json
import math
from pathlib import Path
import re
import subprocess


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--data', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--build', type=Path, required=True)
    args = p.parse_args()
    data, out, build = (x.resolve() for x in (args.data, args.output, args.build))
    if data not in out.parents or any((x.startswith('vita-') or x == 'packages') for x in out.relative_to(data).parts):
        p.error('output must be a private folder under amr-data, outside shared vita-*')
    out.mkdir(parents=True, exist_ok=True)
    views = {'hall': [36075.65,1687.99,116849,-180,0,70],
             'bedroom': [35230.01,1976.98,116849,-175.2,0,70],
             'wardrobe': [34769.84,2126.45,116841.45,28.480,0,70],
             'window': [35002.02,2269.90,116849,-82.885,0,70],
             'f799': [35163.69,1433.46,116849,189.55,0,70],
             'att14-s3': [35163.69,1433.46,116849,189.5471362,0,70]}
    log = data/'console-att12-bc00ca6/post_100.log'
    for line in log.read_text().splitlines():
        m = re.search(r'render pose f(\d+).* camera \(([^)]+)\) yaw/pitch \(([^)]+)\)', line)
        # Logs number frames from zero: f149 is the 150th rendered frame.
        if m and (int(m[1])+1) % 150 == 0:
            views['f'+m[1]] = [*map(float,m[2].split()),
                               *[float(x)*180/math.pi for x in m[3].split()],70]
    (out/'cameras.json').write_text(json.dumps(views,indent=2)+'\n')
    for name, camera in views.items():
        for mode in ['none', 'positive', 'negative']:
            command = [str(build/'amr_meshes'), '--packages',str(data/'packages'),
                       '--textures',str(data/'vita-textures'), '--scene',str(out/'scene'),
                       '--preview',str(out/mode), '--no-obj','--views','0','--width','960',
                       '--height','544','--camera',*map(str,camera),'--camera-name',name,
                       '--bake-irradiance','--render-owners','--render-cull',mode,'--census',str(out/'census.csv')]
            with (out/f'{name}-{mode}.log').open('w') as f:
                subprocess.run(command,stdout=f,stderr=subprocess.STDOUT,check=True)
    with (out/'draws.csv').open('w') as f:
        subprocess.run([str(build/'amr_scene_draw_audit'),str(out/'scene/Chapter1_L1.vsc'),
                        str(out/'scene/textures')],stdout=f,check=True)
    from collections import Counter
    from PIL import Image
    draws = list(csv.DictReader((out/'draws.csv').open()))
    source_by_index = {}
    for d in draws:
        start = int(d['batch_first_index'])
        for index in range(start, start+int(d['index_count']), 3):
            source_by_index[index] = int(d['source'])
    results = []
    for name in views:
        reference = list(Image.open(out/'none'/f'{name}.png').convert('RGB').getdata())
        ids = [r*65536+g*256+b-1 for r,g,b in
               Image.open(out/'none'/f'{name}.png.owners.ppm').getdata()]
        source_ids = [source_by_index.get(r*65536+g*256+b-1,-1) for r,g,b in
                      Image.open(out/'none'/f'{name}.png.indices.ppm').getdata()]
        for mode in ['positive','negative']:
            candidate = Image.open(out/mode/f'{name}.png').convert('RGB')
            # Explicit diagnostic threshold, not proof that GXM produces these pixels.
            counts = Counter(owner for a,b,owner in zip(reference,candidate.getdata(),ids)
                             if max(a)>=32 and max(b)<16 and owner>=0)
            rows = [{'batch':batch, 'pixels':counts[batch],
                     'source_candidates':[int(d['source']) for d in draws if int(d['batch'])==batch]}
                    for batch in sorted(counts)]
            source_counts = Counter(owner for a,b,owner in zip(reference,candidate.getdata(),source_ids)
                                    if max(a)>=32 and max(b)<16 and owner>=0)
            results.append({'source_draw_pixels':dict(sorted(source_counts.items())), 'view':name,'culled_screen_area':mode,'lit_to_dark':rows})
    (out/'winding-sensitive.json').write_text(json.dumps(results,indent=2)+'\n')


if __name__ == '__main__':
    main()
