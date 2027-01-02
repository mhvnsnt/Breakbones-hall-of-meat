"""Player manifests describe data only. They are never release credentials."""
import json
import re
import stat

from release import Refused, digest
from install import shipped, PLAYER_FILES

MANIFEST = 'setup.manifest.json'
RECEIPT = 'setup.receipt'
PROTECTED = {'savedata', 'save', 'trial-save', 'route-save', 'test-save', 'profile.sav', 'settings.sav'}
RESERVED = {MANIFEST, RECEIPT, 'build.manifest', 'build.receipt', 'eboot.bin', *PLAYER_FILES}
# Same chapter boundaries and glob semantics as the loose g32 deployment.
ONCE = ('sp01b/E*.upk', *(f'sp0{i}/[EL]*.upk' for i in range(2, 10)))


def apple_double(path):
    # A name alone is not proof of ownership. Never follow a link or
    # treat an ordinary file named ._something as disposable metadata.
    if not path.name.startswith('._'):
        return False
    try:
        info = path.lstat()
        if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1:
            return False
        with path.open('rb') as stream:
            return stream.read(8) == b'\x00\x05\x16\x07\x00\x02\x00\x00'  # AppleDouble v2
    except FileNotFoundError:
        return False


def desktop_file(path):
    return path.name.casefold() in ('.ds_store', 'thumbs.db') or apple_double(path)


def protected(part):
    return part.casefold() in PROTECTED or part.casefold().endswith('.sav')


def safe(name):
    for part in name.split('/'):
        if (not part or part.endswith((' ', '.')) or protected(part) or part.casefold() in RESERVED
                or part.casefold().endswith(('.part', '.vpk', '.receipt', '.flag'))
                or re.search(r'[\\:*?"<>|\x00-\x1f]', part)
                or re.fullmatch(r'(?i)(con|prn|aux|nul|com\d|lpt\d|.{1,6}~\d+)(\..*)?', part)):
            raise ValueError(f'Unsafe / interdit — {name}')


def plain(path):
    if path.is_symlink() or path.is_junction():
        raise ValueError(f'Link / lien — {path}')
    if path.exists() and not (path.is_dir() or path.is_file()):
        raise ValueError(str(path))
    return path


def checked(root, name):
    path = plain(root)
    for part in name.split('/'):
        path = plain(path / part)
    return path


def inventory(root):
    files = {}
    seen = set()
    for path in plain(root).rglob('*'):
        name = path.relative_to(root).as_posix()
        plain(path)
        if name in (MANIFEST, RECEIPT) or desktop_file(path):
            continue
        safe(name)
        if name.casefold() in seen:
            raise ValueError(f'Duplicate / doublon — {name}')
        seen.add(name.casefold())
        if path.is_file():
            files[name] = digest(path)
    if not files:
        raise ValueError('Invalid data / données invalides')
    return files


def hash_mismatch(name):
    return ValueError(f'SHA-256 mismatch / divergence — {name}. '
                      'Run verify --output <root> and cook into a new folder if needed. '
                      'Lancez verify --output <racine> et refaites la cuisson dans un nouveau dossier si nécessaire.')


def retained(files):
    """Pass actual SHA-256 values to the deployer's loader-order and equality checks."""
    try:
        names = shipped(files, {'once': ONCE})
    except Refused as exc:
        raise hash_mismatch(exc) from exc
    return {name: files[name] for name in names}


def manifest_text(files, sizes=None):
    data = {'files': files}
    if sizes:
        data['sizes'] = {name: size for name, size in sizes.items() if name in files}
    return json.dumps(data, sort_keys=True, indent=2) + '\n'


def write_manifest(root, files, sizes=None):
    path = plain(root / MANIFEST)
    if path.exists() and path.stat().st_nlink != 1:
        raise ValueError(str(path))
    path.write_text(manifest_text(files, sizes), encoding='utf-8')


def publish(root):
    # Private cook scratch, after the completeness checks have seen every zone.
    files = inventory(root)
    kept = retained(files)
    for name in files.keys() - kept.keys():
        checked(root, name).unlink()
    write_manifest(root, kept)
    return verify(root)


def manifest_path(root):
    path = checked(root, MANIFEST)
    if not path.is_file():
        raise ValueError(f'{MANIFEST} missing. Select the USB drive root or output folder containing '
                         'data/MirrorsEdge/, not data/MirrorsEdge itself. '
                         'Choisissez la racine du lecteur USB ou du dossier de sortie contenant '
                         'data/MirrorsEdge/, pas le sous-dossier lui-même.')
    return path


class InvalidManifest(ValueError):
    """Malformed player data, distinct from a missing file or a disk error."""


def parse_manifest(raw):
    try:
        return manifest_files(json.loads(raw))
    except (ValueError, RecursionError) as exc:
        raise InvalidManifest(MANIFEST) from exc


def manifest_files(data):
    files = data.get('files') if isinstance(data, dict) else None
    if not isinstance(files, dict) or not files:
        raise ValueError(MANIFEST)
    if len({n.casefold() for n in files}) != len(files):
        raise ValueError(f'Duplicate / doublon — {MANIFEST}')
    sizes = data.get('sizes', {})
    if (not isinstance(sizes, dict) or not sizes.keys() <= files.keys()
            or any(type(size) is not int or size < 0 for size in sizes.values())):
        raise ValueError(MANIFEST)
    for name, sha in files.items():
        safe(name)
        if not isinstance(sha, str) or not re.fullmatch('[a-f0-9]{64}', sha):
            raise ValueError(name)
    return files


def verify(root, exact=True, cancel_event=None, callback=None, snapshots=None, allow_saves=False):
    path = manifest_path(root)
    raw = path.read_bytes()
    files = parse_manifest(raw)
    sizes = json.loads(raw).get('sizes', {})
    for i, (name, sha) in enumerate(files.items()):
        if callback and (not i or 100 * i // len(files) != 100 * (i - 1) // len(files)):
            callback(i, len(files), f'SHA-256 — {name}', 100 * i // len(files))
        if cancel_event and cancel_event.is_set():
            raise InterruptedError('Cancelled / annulé')
        source = checked(root, name)
        if snapshots is not None and name.lower().endswith('.upk'):
            snapshots[name] = signature(source)
        if (name in sizes and source.stat().st_size != sizes[name]) or digest(source) != sha:
            raise hash_mismatch(name)
    if exact:
        actual = {p.relative_to(root).as_posix() for p in root.rglob('*')
                  if plain(p).is_file() and not desktop_file(p)
                  and not (allow_saves and (any(map(protected, p.relative_to(root).parts))
                                            or p.name == 'cooked.rev' or p.suffix == '.flag'))}
        if actual != {*files, MANIFEST}:
            raise ValueError(f'SHA-256 — {path}')
    return files


def signature(path):
    stat = path.stat()
    return stat.st_dev, stat.st_ino, stat.st_size, stat.st_mtime_ns, stat.st_ctime_ns
