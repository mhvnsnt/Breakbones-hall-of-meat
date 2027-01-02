#!/usr/bin/env python3
"""Exercise the streaming collision barrier with the pinned W1 packages and ALC3 caches."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile


sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
from collision_cook_format import cache_hash

LEVEL = 'Chapter1_W1_VoT_06b'


def check(world, pack, caches):
    cache = next(caches.glob(LEVEL + '-*.alc'))
    # Change the stored digest and repair the envelope so only the optional
    # transformed-corner pass can reject this image.
    image = bytearray(cache.read_bytes())
    image[120] ^= 1
    image[128:136] = cache_hash(image[:128] + image[136:]).to_bytes(8, 'little')
    with tempfile.TemporaryDirectory(prefix='alc3-streaming-') as tmp:
        staged = Path(tmp)
        for path in caches.glob('*.alc'):
            if path != cache:
                (staged / path.name).symlink_to(path)
        # Keep the catalog entry for the target to exercise the async read error.
        (staged / 'async.idx').symlink_to(caches / 'async.idx')
        for mode, flags in [('sync', []), ('async', ['--async-load']),
                            ('async2', ['--async-load2'])]:
            cmd = [world, pack / 'packages', '--coalesced', pack / 'Coalesced_INT.bin',
                   '--level', 'Chapter1_W1_P', '--start', 'playerstart', '--ticks', '10',
                   '--release-packages', '--stream-request', f'0:{LEVEL}',
                   '--level-collision', '2', '--level-collision-cache']
            control = subprocess.run(cmd + [caches, *flags], capture_output=True, text=True)
            loaded = f'{LEVEL} loaded 1'
            if control.returncode or loaded not in control.stdout:
                raise RuntimeError(f'{mode} control did not activate {LEVEL}\n'
                                   f'{control.stdout}\n{control.stderr}')
            (staged / cache.name).unlink(missing_ok=True)
            failed = subprocess.run(cmd + [staged, *flags], capture_output=True, text=True)
            if (failed.returncode != 1 or loaded in failed.stdout or
                    f'streaming collision {LEVEL}:' not in failed.stderr):
                raise RuntimeError(f'{mode} did not fail before activating {LEVEL}\n'
                                   f'{failed.stdout}\n{failed.stderr}')
            (staged / cache.name).write_bytes(image)
            verified = subprocess.run(cmd + [staged, *flags, '--collision-cache-verify'],
                                      capture_output=True, text=True)
            if (verified.returncode != 1 or loaded in verified.stdout or
                    f'collision corner hash {LEVEL} stored=' not in verified.stdout or
                    'corner hash mismatch' not in verified.stderr):
                raise RuntimeError(f'{mode} accepted a wrong corner hash for {LEVEL}\n'
                                   f'{verified.stdout}\n{verified.stderr}')
            print(f'{mode}: missing ALC3 image and wrong corner hash blocked {LEVEL}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('world', type=Path)
    parser.add_argument('pack', type=Path)
    parser.add_argument('caches', type=Path)
    args = parser.parse_args()
    check(*(path.resolve() for path in (args.world, args.pack, args.caches)))
