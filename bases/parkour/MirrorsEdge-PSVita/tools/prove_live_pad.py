#!/usr/bin/env python3
"""Host-only physical-pad replay proof; no device/network operations.

Synthetic byte samples exercise the same apply_pad and variable dt path as the
Vita frontend. This does not reconstruct an unrecorded attended pad session.
"""
import argparse
import os
from pathlib import Path
import re
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, required=True)
    parser.add_argument('--packages', type=Path, required=True)
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    executable = (args.build / 'amr_world').resolve()
    patterns = {
        'corridor': [(128, 0 if 30 <= i < 170 else 128, 128, 128, 0) for i in range(240)],
        'steer': [(255 if 60 <= i < 100 else 128, 0 if 30 <= i < 60 else 128,
                   175 if 100 <= i < 145 else 128, 80 if 145 <= i < 170 else 128, 0)
                  for i in range(210)],
    }
    env = dict(os.environ, AMR_BITDUMP='1')
    for name, samples in patterns.items():
        transcript = args.out / (name + '.pad')
        dt = (.02, .04, .025, .035)
        transcript.write_text('# dt lx ly rx ry context_down; synthetic byte samples\n' + ''.join(
            f'{dt[i % 4]:.9g} ' + ' '.join(map(str, sample)) + '\n'
            for i, sample in enumerate(samples)), encoding='utf-8')
        logs = []
        for suffix in ('first', 'replay'):
            run = subprocess.run([str(executable), str(args.packages.resolve()), '--pad-script',
                                  str(transcript.resolve()), '--pad-trace', '--every', '1'],
                                 env=env, capture_output=True, text=True, check=True, timeout=120)
            (args.out / f'{name}-{suffix}.log').write_text(run.stdout + run.stderr, encoding='utf-8')
            assert 'script error groups 0' in run.stdout
            logs.append(run.stdout)
        def state(log):
            return [line for line in log.splitlines() if line.startswith(('pad ', 'pose ', 'bits '))]
        assert state(logs[0]) == state(logs[1]), f'{name}: nondeterministic physical replay'
        pads = [line for line in logs[0].splitlines() if line.startswith('pad ')]
        assert len(pads) == len(samples)
        if name == 'corridor':
            xs = [float(v) for v in re.findall(r'^pose frame \d+ .*?loc \(([-\d.]+),', logs[0], re.M)]
            assert all(b <= a + .01 for a, b in zip(xs, xs[1:])), 'pawn rolled backwards'
            assert xs[0] - xs[-1] > 1000
            print(f'{name}: {len(samples)} variable-dt frames, {xs[0]-xs[-1]:.2f} uu west, no rollback')
        else:
            rotations = [tuple(map(int, re.search(r'rot \(([-\d]+) ([-\d]+) ([-\d]+)\)', row).groups()))
                         for row in pads]
            assert len({r[1] for r in rotations}) > 30 and max(r[0] for r in rotations) > 1000
            print(f'{name}: {len(samples)} frames, strafe + yaw + pitch, zero script errors')
        print(f'{name}: replay identical for every raw/processed pad, camera, pose and pawn/controller bit row')


if __name__ == '__main__':
    main()
