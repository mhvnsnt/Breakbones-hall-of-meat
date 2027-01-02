"""Where the PC puts the feet of Faith while TdSkelControlFootPlacement is on, against the rule of src/core/foot_placement.cpp.

    python feet_on_ground.py DIR        DIR holds slope and slidedip, .csv and .pose.tsv (record_pose.py)

On a level floor the control computes its goal and leaves the leg alone, so the record has both the foot of the clip and the
goal. The place of the component is not in the record: the foot that stretches as far as it may gives it, and the other foot
is predicted from it. `floor` is the height of the floor under the place of the pawn, 2.15 under his cylinder when he stands.
"""
import csv
import math
import pathlib
import struct
import sys

import numpy as np

from pose_table import Table

FLOOR = -92.15
FEET = {0: ((3, 4), 11, 4), 2: ((38, 39), 6, 5)}  # mesh: (controls of the left and the right foot, FootOffset, MaxDownAdjustment)
TICKS = {'slidedip': range(56, 67), 'slope': range(345, 350)}


def number(word):
    return struct.unpack('<f', struct.pack('<I', word))[0]


def unit(v):
    return v / np.linalg.norm(v)


def predicted(hip, foot, toe, offset, down):
    way = unit(foot - hip)
    end = foot + 10 * np.array([toe[0], toe[1], 0]) + way * (offset + down + 10)
    share = (FLOOR - hip[2]) / (end[2] - hip[2])
    if not 0 < share < 1:
        return down
    return min(max((hip + (end - hip) * share - foot) @ way - offset, -50), down)


def main():
    root = pathlib.Path(sys.argv[1])
    for name, ticks in TICKS.items():
        with open(root / f'{name}.pose.tsv', encoding='utf8') as f:
            table = Table(f)
        with open(root / f'{name}.csv', encoding='utf8') as f:
            rows = {int(r['frame']): r for r in csv.DictReader(f)}
        frames = {t[0]: t[1] for t in table.ticks}
        for mesh, (controls, offset, down) in FEET.items():
            for tick in ticks:
                row = rows[frames[tick]]
                at = np.array([float(row[f'loc_{c}']) for c in 'xyz'])
                yaw = int(row['rot_yaw']) * math.pi / 32768
                turn = np.array([[math.cos(yaw), math.sin(yaw), 0], [-math.sin(yaw), math.cos(yaw), 0], [0, 0, 1]])
                feet = []
                for control, side in zip(controls, ('Left', 'Right')):
                    words = table.words(control, tick)
                    goal = turn @ (np.array([number(words[0x94 + 4 * k]) for k in range(3)]) - at)
                    bone = lambda what: table.bones[tick, mesh][table.names[mesh][side + what]]
                    way = lambda v: np.array([v[2], -v[0], -v[1]])  # the axes of the component in the frame of the pawn
                    toe = way(bone('Foot')[3:6]) * (-1 if words[0xC0] & 1 else 1)
                    feet.append((goal, way(bone('UpLeg')[9:12]), way(bone('Foot')[9:12]), toe))
                full = [goal - foot - unit(foot - hip) * down for goal, hip, foot, _ in feet]
                k = min((0, 1), key=lambda n: abs(full[n][1]))
                goal, hip, foot, toe = feet[1 - k]
                hip, foot = hip + full[k], foot + full[k]
                along = (goal - foot) @ unit(foot - hip)
                aside = np.linalg.norm(goal - foot - unit(foot - hip) * along)
                want = predicted(hip, foot, toe, offset, down)
                print(f'{name} mesh {mesh} tick {tick}: the foot goes {along:8.3f} along the leg, the rule says {want:8.3f}, {aside:.3f} beside it')


if __name__ == '__main__':
    main()
