"""Assemble the arm64 player ZIP from an isolated PyInstaller and Ninja build."""
import argparse
import hashlib
from importlib.metadata import distribution
import os
import re
from pathlib import Path
import shutil
import subprocess
import sys
import zipfile

from tools.user_setup.recipe import PROGRAMS

HERE = Path(__file__).resolve().parent
REVISION = 'b6ccb7521dc31c44a1e5b564dfb0df7f024695b9fc10913ebd7d51d679c15f71'
RETENTION = '941b705571a75cf6ea18c42f2874db3deea586756d9347717f14280ab6e74fe0'
SYSTEM = ('/usr/lib/', '/System/Library/')
NOTICES = ('FFmpeg-GPLv2', 'x264', 'lzo', 'lz4', 'zstd', 'tcl', 'tk', 'Sources')


def output(*args):
    return subprocess.check_output(args, text=True).strip()


def links(path):
    for line in output('otool', '-L', path).splitlines()[1:]:
        yield line.strip().split(' (compatibility version')[0]


def relocate(binary, folder):
    """Relocate only libraries already in the distribution, then sign."""
    # Standalone Tcl/Tk records its build host's temporary directories in
    # diagnostics and install metadata. Keep Mach-O string offsets intact.
    if binary.name.startswith('libtcl') and binary.suffix == '.dylib':
        data = binary.read_bytes()
        data = re.sub(rb'/private/var/folders/[^/\0]+/[^/\0]+/T/tmp[^/\0]+/',
                      lambda m: b'/build/'.ljust(len(m[0]), b'/'), data)
        binary.write_bytes(data)
    if binary.name.startswith('libpython') and binary.suffix == '.dylib':
        # Only the site module's Python 2.5 documentation examples. Leave
        # executable paths untouched and preserve string and section offsets.
        data = re.sub(rb'/usr/local(?= and there is a directory |/lib/python2\.5/site-packages)',
                      b'/usr/share', binary.read_bytes())
        binary.write_bytes(data)
    changes = []
    if binary.suffix == '.dylib':
        changes.extend(['-id', '@loader_path/' + binary.name])
    deps = list(links(binary))
    if binary.suffix == '.dylib':
        deps = deps[1:]  # LC_ID_DYLIB is not a dependency.
    for name in deps:
        if name.startswith('@rpath/'):
            target = folder / name.removeprefix('@rpath/')
            if not target.is_file():
                raise FileNotFoundError(target)
            changes.extend(['-change', name, '@loader_path/' + os.path.relpath(target, binary.parent)])
            continue
        if name.startswith(SYSTEM) or name.startswith('@loader_path/'):
            continue
        raise ValueError(f'Unexpected external dependency of {binary}: {name}')
    if changes:
        subprocess.run(['install_name_tool', *changes, binary], check=True)
    subprocess.run(['codesign', '-s', '-', '--force', binary], check=True)


def check_header(header):
    lines = header.read_text(encoding='utf-8').splitlines()
    for key, value in [('AMR_COLLISION_REVISION', REVISION), ('AMR_NATIVE_RETENTION_REVISION', RETENTION)]:
        if [s for s in lines if s.startswith('#define ' + key + ' ')] != [f'#define {key} "{value}"']:
            raise ValueError(f'{header}: wrong {key}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build', type=Path)
    parser.add_argument('out', type=Path)
    parser.add_argument('--deps', type=Path, required=True, help='Private prefix from build_macos_deps.sh')
    args = parser.parse_args()
    header = args.build / 'generated/collision_revision.h'
    check_header(header)
    for name in PROGRAMS:
        if name not in ('ffmpeg', 'ffprobe') and not (args.build / name).is_file():
            raise FileNotFoundError(args.build / name)
    args.out = args.out.resolve()
    root = args.out / 'ME-Setup'
    if root.exists():
        raise FileExistsError(root)
    subprocess.run([sys.executable, '-m', 'PyInstaller', '--onedir', '--name', 'ME-Setup',
                    '--paths', '.', '--paths', 'tools', '--paths', 'tools/deploy',
                    '--additional-hooks-dir', HERE, '--distpath', args.out, '--specpath', args.out,
                    '--workpath', args.out / 'work', HERE / '__main__.py'], check=True)
    folder = root / 'cook-tools'
    (folder / 'generated').mkdir(parents=True)
    shutil.copyfile(header, folder / 'generated' / header.name)
    internal = root / '_internal'
    # macOS provides /usr/share/zoneinfo. Drop Tcl's local Unix fallback.
    clock = internal / '_tcl_data/clock.tcl'
    clock.write_bytes(clock.read_bytes().replace(b'\t/usr/local/etc/zoneinfo\n', b''))
    for binary in [*internal.rglob('*.dylib'), *internal.rglob('*.so')]:
        relocate(binary, internal)
    for name in ['liblzo2.dylib', *PROGRAMS]:
        src = args.build / name
        if name in ('ffmpeg', 'ffprobe'):
            src = args.deps / 'bin' / name
        elif name == 'liblzo2.dylib':
            src = args.deps / 'lib' / name
        binary = folder / name
        shutil.copyfile(src, binary)
        binary.chmod(0o755)
        if name in PROGRAMS:
            subprocess.run(['strip', '-S', '-x', binary], check=True)
        relocate(binary, folder)
    notices = root / 'Licenses'
    notices.mkdir()
    shutil.copyfile('LICENSE', notices / 'ME-Setup.txt')
    for name in NOTICES:
        shutil.copyfile(args.deps / 'notices' / (name + '.txt'), notices / (name + '.txt'))
    shutil.copyfile(Path(os.__file__).with_name('LICENSE.txt'), notices / 'Python.txt')
    installer = distribution('pyinstaller')
    license_file, = (f for f in installer.files if f.name == 'COPYING.txt' and '.dist-info' in str(f))
    shutil.copyfile(license_file.locate(), notices / 'PyInstaller.txt')
    shutil.copy2(HERE / 'ME-Setup.command', root)
    shutil.copyfile(HERE / 'README-macos.txt', root / 'README.txt')
    # Fail before creating a distributable archive, even for an implicit dependency.
    from tools.user_setup.audit_macos import audit
    audit(root)
    archive = args.out / 'ME-Setup-v0.0.5-macos-arm64.zip'
    with zipfile.ZipFile(archive, 'w', compression=zipfile.ZIP_DEFLATED) as z:
        for path in sorted(root.rglob('*')):
            if path.is_file():
                if path.is_symlink() or os.fsencode(Path.home()) in path.read_bytes():
                    raise ValueError(path)
                z.write(path, path.relative_to(args.out))
    sha = hashlib.sha256(archive.read_bytes()).hexdigest()
    archive.with_suffix('.zip.sha256').write_bytes(f'{sha}  {archive.name}\n'.encode())


if __name__ == '__main__':
    main()
