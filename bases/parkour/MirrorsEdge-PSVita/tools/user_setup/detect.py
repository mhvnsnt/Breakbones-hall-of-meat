"""Find retail copies without executing anything from a game library."""
import os
from pathlib import Path
import re
import shutil
import struct

import me_languages as languages
import me_unpack
from . import tr

CODES = (*languages.ALL, 'JPN')
KEYS = ('Core.u', 'Engine.u', 'TdGame.u', 'Maps/SP00/Tutorial_p.me1')


def libraries(path):
    """Read both generations of libraryfolders.vdf, ignoring nested app records."""
    try:
        data = path.read_text(encoding='utf-8-sig')
    except (OSError, UnicodeError):
        return []
    tokens = iter(re.findall(r'//[^\n]*|"(?:\\.|[^"\\])*"|[{}]|[^\s{}"]+', data))

    def item():
        token = next(tokens)
        while token.startswith('//'):
            token = next(tokens)
        if token.startswith('"'):
            return re.sub(r'\\(["\\])', r'\1', token[1:-1])
        return token

    def group():
        fields = {}
        while (key := item()) != '}':
            value = item()
            fields[key.lower()] = group() if value == '{' else value
        return fields

    try:
        if item().lower() != 'libraryfolders' or item() != '{':
            return []
        rows = group()
    except (StopIteration, RecursionError):
        return []
    paths = (row.get('path') if isinstance(row, dict) else row
             for key, row in rows.items() if key.isdigit())
    return [Path(p) for p in paths if isinstance(p, str) and p]


def matches(folder):
    try:
        for path in folder.iterdir():
            if re.sub("[ '’_-]", '', path.name.lower()) == 'mirrorsedge' and path.is_dir():
                yield path
    except OSError:
        return


def steam_games(root):
    for base in dict.fromkeys([root, *libraries(root / 'steamapps/libraryfolders.vdf')]):
        yield from matches(base / 'steamapps/common')


def find():
    home = Path.home()
    bases = [home, home / 'Games', Path('/Applications'), home / 'Applications']
    if os.name == 'nt':
        bases.extend(Path(os.environ[k]) for k in ('ProgramFiles', 'ProgramFiles(x86)', 'LOCALAPPDATA') if k in os.environ)
        bases.append(Path(os.environ.get('SystemDrive', 'C:') + '/'))
    steam = [home / '.local/share/Steam', home / '.steam/steam', home / 'Library/Application Support/Steam',
             home / '.var/app/com.valvesoftware.Steam/data/Steam', *(p / 'Steam' for p in bases)]
    found = {game: 'Steam' for root in steam for game in steam_games(root)}
    for base in bases:
        for folder, store in [('GOG Galaxy/Games', 'GOG'), ('GOG Games', 'GOG'),
                              ('EA Games', 'EA App'), ('Origin Games', 'Origin')]:
            found.update((game, store) for game in matches(base / folder))
    return found


def free_space(path):
    path = path.resolve()
    return shutil.disk_usage(next(p for p in (path, *path.parents) if p.exists())).free


def space_estimate(chapters):
    # Decimal GB. The loose stage alone is about 5.52 GB for base and 40.33 GB
    # for all nine packs. Allow another 4 GB for expanded inputs and converters.
    requested = set(re.split(r'[,\s]+', chapters.lower()))
    extra = 8 if 'all' in requested else len(requested & {f'sp0{i}' for i in range(2, 10)})
    return 10_000_000_000 + extra * 4_400_000_000, 4_000_000_000 + extra * 1_950_000_000


def validate(game, output, lang='en', required=None, chapters='all'):
    game = Path(game).expanduser().resolve()
    td = game / 'TdGame'
    cooked = td / 'CookedPC'
    errors = []
    missing = tr(lang, 'Missing or empty', 'Absent ou vide')
    for folder in (cooked, td / 'Localization', td / 'Movies', td / 'Config', game / 'Engine/Config'):
        if not folder.is_dir() or not any(folder.iterdir()):
            errors.append(f'{missing} — {folder}')
    for folder, name in ((td / 'Config', 'DefaultEngine.ini'), (game / 'Engine/Config', 'BaseEngine.ini')):
        settings = languages.folder(folder, name)
        if not settings or not settings.is_file() or not settings.stat().st_size:
            errors.append(f'{missing} — {folder / name}')
    if not any(p.suffix.lower() == '.bik' and p.is_file() and p.stat().st_size for p in (td / 'Movies').glob('*')):
        errors.append(f'{missing} — TdGame/Movies/*.bik')
    for name in KEYS:
        path = cooked / name
        if not path.is_file():
            errors.append(f'{missing} — {path}')
            continue
        try:
            with path.open('rb') as f:
                summary = me_unpack.Summary(f)
                if summary.chunks:
                    _, _, offset, size = summary.chunks[-1]
                    if offset + size != path.stat().st_size:
                        raise ValueError('UE3 / EOF')
        except (ValueError, struct.error, OSError) as exc:
            title = tr(lang, 'Invalid UE3 package', 'Paquet UE3 invalide')
            errors.append(f'{title} — {path} (536, 43) — {exc}')
    texts = []
    for code in CODES:
        folder = languages.folder(td / 'Localization', code)
        if folder and folder.is_dir() and any(p.is_file() and p.stat().st_size for p in folder.iterdir()):
            texts.append(code)
    overlays = set()
    size = 0
    for p in cooked.rglob('*'):
        if not p.is_file():
            continue
        n = p.stat().st_size
        size += n
        if p.parent == cooked / 'Maps/SP00' and n:
            overlays.add(p.name.upper())
    # me_cook_audio needs both packages even for the first playable map.
    voices = [c for c in CODES if all(f'TUTORIAL_{part}_LOC_{c}.UPK' in overlays for part in ('P', 'AUD'))]
    if not texts:
        errors.append(f'{missing} — TdGame/Localization/*')
    if not voices:
        errors.append(f'{missing} — Maps/SP00/Tutorial_{{p,Aud}}_LOC_???.upk')
    free = free_space(Path(output).expanduser())
    peak, vita = space_estimate(chapters)
    needed = required if required is not None else peak
    if free < needed:
        errors.append(tr(lang, 'Insufficient PC space', 'Espace PC insuffisant')
                      + f" ({free / 1e9:.1f} < {needed / 1e9:.1f} {tr(lang, 'GB', 'Go')})")
    return dict(ok=not errors, game=str(game), text_langs=texts, voice_langs=voices,
                free_bytes=free, required_bytes=needed, vita_bytes=vita, mirror_bytes=size, errors=errors)
