#!/usr/bin/env python3
"""Alternate two Release amr_world binaries; retain clean per-frame timings.

Build/save the instrumented pre-optimization binary before applying the three
algorithm fixes. --tick-csv writes only after the tick loop. No profile, audit,
bit dump, pose logging, renderer, console or original-game process is enabled.
"""
import argparse
import csv
import json
import os
from pathlib import Path
import statistics
import subprocess


def distribution(rows):
    a = sorted(rows)
    return dict(n=len(a), mean=statistics.mean(a), median=statistics.median(a),
                p99=a[max(0, (99 * len(a) + 99)//100 - 1)], max=max(a), min=min(a))


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--before', required=True, type=Path)
    ap.add_argument('--after', required=True, type=Path)
    ap.add_argument('--packages', required=True, type=Path)
    ap.add_argument('--w1-packages', required=True, type=Path)
    ap.add_argument('--coalesced', required=True, type=Path)
    ap.add_argument('--out', required=True, type=Path)
    ap.add_argument('--ticks', type=int, default=900)
    ap.add_argument('--repeats', type=int, default=3)
    a=ap.parse_args(); a.out.mkdir(parents=True,exist_ok=True)
    env=dict(os.environ);env.pop('AMR_BITDUMP',None)
    result={}
    for repeat in range(a.repeats):
        # Reverse both orders on alternate repetitions to expose drift.
        for label in (['l1','w1'] if repeat%2==0 else ['w1','l1']):
            args=([a.packages,'--start','checkpoint','--route','chapter1_progress'] if label=='l1'
                  else [a.w1_packages,'--level','Chapter1_W1_P','--start','playerstart'])
            for phase in (['before','after'] if repeat%2==0 else ['after','before']):
                stem=f'{label}-{phase}-{repeat}'
                csv_file=a.out/(stem+'.csv')
                with (a.out/(stem+'.log')).open('w') as f:
                    subprocess.run([str(getattr(a,phase).resolve()),*map(str,args),
                                    '--coalesced',str(a.coalesced),'--ticks',str(a.ticks),
                                    '--tick-csv',str(csv_file)],env=env,stdout=f,stderr=subprocess.STDOUT,check=True)
                rows=[float(row['tick_ms']) for row in csv.DictReader(csv_file.open())]
                result[stem]=dict(all=distribution(rows),after30=distribution(rows[30:]))
                print(stem,json.dumps(result[stem]),flush=True)
                (a.out/'summary.json').write_text(json.dumps(result,indent=2)+'\n')

if __name__=='__main__':main()
