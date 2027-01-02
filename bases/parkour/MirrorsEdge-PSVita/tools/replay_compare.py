#!/usr/bin/env python3
"""Check that two builds play the same replay in the same way, from their frame records.

    python tools/replay_compare.py REFERENCE.bin RUN.bin [RUN.bin ...]

A replay gives the same input and the same time step to each frame. The player must then be at the same
place on every frame, and the renderer must submit the same draws and triangles. A change that only makes
the game faster keeps all of them. Exit code 1 names the first frame that differs.
"""
import math
import sys

from frame_probe import read


def frames(path):
    return {(c["scene"], c["checkpoint"], r["frame"]): r for c in read(path) for r in c["rows"]}


def compare(reference, run):
    """Problems, in the order a reader needs them. Empty when both runs are the same."""
    problems = []
    if reference.keys() != run.keys():
        problems.append(f"{len(reference)} frames in the reference, {len(run)} in the run, "
                        f"{len(reference.keys() & run.keys())} in common")
    common = [k for k in reference if k in run]
    if not common:
        return problems or ["no frame"]
    far = [(k, math.dist(*[[r[k][c] for c in "xyz"] for r in (reference, run)])) for k in common]
    moved = [(k, d) for k, d in far if d > .01]
    if moved:
        problems.append(f"the player is elsewhere from frame {moved[0][0][2]} of {moved[0][0][0]}, "
                        f"up to {max(d for _, d in moved):.1f} units")
    for name in ("draws", "triangles"):
        other = [k for k in common if reference[k][name] != run[k][name]]
        if other:
            gap = [run[k][name] - reference[k][name] for k in other]
            problems.append(f"{name} differ on {len(other)} of {len(common)} frames from frame {other[0][2]}, "
                            f"between {min(gap):+d} and {max(gap):+d}")
    return problems


def main(paths):
    if len(paths) < 2:
        print(__doc__)
        return 2
    reference, red = frames(paths[0]), False
    for path in paths[1:]:
        problems = compare(reference, frames(path))
        red |= bool(problems)
        print(f"{path}: " + ("; ".join(problems) or f"same path, draws and triangles on {len(reference)} frames"))
    return int(red)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
