"""Audit an extracted ME-Setup directory. Run from a macOS build host."""
import argparse
from collections import Counter
from pathlib import Path
import re
import subprocess

from tools.user_setup.package_macos import NOTICES, PROGRAMS, REVISION, SYSTEM, check_header, output


MAX_MINOS = (13, 0, 0)


def deployment_target(loads, path):
    """Require one unambiguous macOS build command on this arm64 slice."""
    blocks = [b for b in re.split(r'(?m)^Load command \d+\s*$', loads)
              if re.search(r'(?m)^\s*cmd LC_BUILD_VERSION\s*$', b)]
    if len(blocks) != 1 or not re.search(r'(?im)^\s*platform (1|macos)\s*$', blocks[0]):
        raise ValueError(f'{path}: expected one macOS LC_BUILD_VERSION')
    values = re.findall(r'(?m)^\s*minos\s+(\S+)\s*$', blocks[0])
    if len(values) != 1 or not re.fullmatch(r'\d+\.\d+(?:\.\d+)?', values[0]):
        raise ValueError(f'{path}: missing or invalid minos {values}')
    version = tuple(map(int, values[0].split('.')))
    if version + (0,) * (3 - len(version)) > MAX_MINOS:
        raise ValueError(f'{path}: minos {values[0]} exceeds macOS 13.0')
    return values[0]


def instruction_counts(disassembly):
    # Include vector suffixes (.2s/.4s/.2d) and ignore labels and operands.
    if not re.search(r'(?m)^[0-9a-fA-F]{16}\s+\w+', disassembly):
        raise ValueError('Empty or unrecognized otool -tv output')
    return {op: len(re.findall(r'\t' + op + r'(?=[.\s])', disassembly))
            for op in ('fmadd', 'fmaxnm', 'fminnm')}


def audit(root):
    count = 0
    versions = Counter()
    required = {root / 'ME-Setup', *(root / 'cook-tools' / name for name in PROGRAMS),
                root / 'cook-tools/liblzo2.dylib'}
    header = root / 'cook-tools/generated/collision_revision.h'
    check_header(header)
    for path in sorted(root.rglob('*')):
        if path.is_symlink() or path.suffix.lower() in {'.vpk', '.me1', '.upk', '.u', '.bik', '.van', '.amb', '.alc'}:
            raise ValueError(path)
        if not path.is_file():
            continue
        data = path.read_bytes()
        # Exclude Windows drive paths in Python's pathlib documentation.
        if bytes(Path.home()) in data or re.search(rb'(?<!:)/Users/|/var/folders|/private/tmp/|/opt/homebrew|/usr/local', data):
            raise ValueError(path)
        if data[:4] not in {bytes.fromhex(m) for m in ('cffaedfe', 'feedfacf', 'cafebabe', 'cafebabf',
                                                      'cefaedfe', 'feedface', 'bebafeca', 'bfbafeca')}:
            if path.suffix in ('.so', '.dylib'):
                raise ValueError(path)
            continue
        required.discard(path)
        count += 1
        relative = path.relative_to(root)
        arch = output('lipo', '-archs', path)
        if arch != 'arm64':
            raise ValueError((relative, arch))
        loads = output('otool', '-l', path)
        if re.search(r'\b(?:path|name) /(?:opt/|usr/local/|Users/)', loads):
            raise ValueError(relative)
        minimum = deployment_target(loads, relative)
        versions[minimum] += 1
        if path.parent == root / 'cook-tools' and path.name in PROGRAMS and path.name not in ('ffmpeg', 'ffprobe'):
            if REVISION.encode() not in data:
                raise ValueError(f'{relative}: wrong or missing collision revision')
            print(relative, 'AMR_COLLISION_REVISION', REVISION)
            counts = instruction_counts(output('otool', '-tv', path))
            print(relative, counts)
            if any(counts.values()):
                raise ValueError(f'{relative}: unexpected instructions {counts}')
        if path.name in ('me_cook_scene', 'me_sp01_cook'):
            symbols = dict((name, address) for address, name in re.findall(
                r'(?m)^([a-fA-F0-9]+) T (_(?:me_setup_)?powf)$', output('nm', '-g', path)))
            if '_powf' not in symbols or symbols['_powf'] != symbols.get('_me_setup_powf'):
                raise ValueError(f'{relative}: missing Windows scene rounding (ME_SETUP_MACOS)')
            print(relative, 'scene rounding OK')
        listing = output('otool', '-L', path).splitlines()[1:]
        print(relative, arch, 'minos', minimum)
        for line in listing:
            print(line)
            name = line.strip().split(' (compatibility version')[0]
            if name.startswith(SYSTEM):
                continue
            if not name.startswith('@loader_path/'):
                raise ValueError(name)
            target = (path.parent / name.removeprefix('@loader_path/')).resolve(strict=True)
            if not target.is_relative_to(root):
                raise ValueError(target)
        subprocess.run(['codesign', '--verify', '--strict', path], check=True)
        print('  codesign --verify --strict OK')
    for name in (*NOTICES, 'Python', 'PyInstaller', 'ME-Setup'):
        notice = root / 'Licenses' / (name + '.txt')
        if not notice.is_file() or not notice.read_bytes().strip():
            raise ValueError(notice)
    if required:
        raise ValueError(required)
    print(f'{count} Mach-O arm64, all links and signatures verified. minos {dict(sorted(versions.items()))}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder', type=Path)
    audit(parser.parse_args().folder.resolve())
