"""Inputs and reader checks for the tutorial-only conversion."""
import re
import shutil
import stat
import struct

from collision_cook_format import cache_hash
import me_unpack
from release import digest
from . import tr
from .manifest import checked, safe
from .recipe import SCRIPTS, TUTORIAL

PROGRAMS = ['me_cook_assets', 'me_cook_scene', 'amr_scene_lod_build', 'me_pack_textures']
SCENE, LOD, PACK = 'SP00.vsc', 'SP00.vsc.vsl', 'textures.vtp'
VIEWS = SCENE + '.views'
TEMP_BYTES = 2_000_000_000
CARD_BYTES = 220_000_000


def room(path, needed, lang):
    free = shutil.disk_usage(path).free
    if free < needed:
        raise ValueError(tr(lang, f'{path} — need {needed / 1e6:.0f} MB, {free / 1e6:.0f} MB available',
                            f'{path} — {needed / 1e6:.0f} Mo requis, {free / 1e6:.0f} Mo disponibles'))


def inputs(game, lang):
    cooked = game / 'TdGame/CookedPC'
    packages = [n + '.u' for n in SCRIPTS + ['TdSharedContent', 'TdSpContent']]
    packages += ['Maps/SP00/' + n + '.me1' for n in TUTORIAL]
    for name in packages:
        try:
            with (cooked / name).open('rb') as stream:
                me_unpack.Summary(stream)
        except (OSError, ValueError, struct.error) as exc:
            raise ValueError(tr(lang, 'Missing or invalid PC files. Repair the PC game.',
                                'Fichiers PC absents ou invalides. Réparez le jeu PC.') + f' — {game}') from exc


def prepare(recipe):
    """The PC texture cache resolves external mip owners by package stem."""
    recipe.expand_tutorial()
    owners = set()
    for path in recipe.plain.glob('Tutorial_*.upk'):
        with path.open('rb') as stream:
            summary = me_unpack.Summary(stream)
            if summary.names:
                if not summary.name_at <= summary.import_at <= path.stat().st_size:
                    raise ValueError(path.name)
                stream.seek(summary.name_at)
                table = stream.read(summary.import_at - summary.name_at)
                owners.update(re.findall(rb'[\w-]+\x00', table.lower()))
    files = [p for p in recipe.cooked.rglob('*.upk')
             if 'maps' not in (part.lower() for part in p.relative_to(recipe.cooked).parts)
             and p.stem.lower().encode() + b'\0' in owners]
    for name in ('Engine/Config', 'Engine/Localization/INT', 'TdGame/Config', 'TdGame/Localization/INT'):
        files.extend(p for p in (recipe.game / name).rglob('*') if p.is_file())
    cooked = recipe.data / 'game/TdGame/CookedPC'
    cooked.mkdir(parents=True)
    for source in files:
        recipe.run.check()
        target = recipe.data / 'game' / source.relative_to(recipe.game)
        target.parent.mkdir(parents=True, exist_ok=True)
        # Never clear a read-only attribute on a linked original during cleanup.
        if source.stat().st_mode & stat.S_IWRITE:
            try:
                target.hardlink_to(source)
                continue
            except OSError:
                pass
        shutil.copyfile(source, target)


def texture_names(data):
    header = struct.unpack_from('<24I', data)
    version, size = struct.unpack_from('<HH', data, 4)
    table, strings, length = header[18:21]
    if (data[:4] != b'VSC1' or version not in (1, 2, 3) or not 96 <= size <= table
            or table + header[7] * 4 > strings or strings + length > len(data)):
        raise ValueError(SCENE)
    names = {}
    for i in range(header[7]):
        start = strings + struct.unpack_from('<I', data, table + i * 4)[0]
        name = data[start:data.index(b'\0', start, strings + length)].decode('utf-8')
        safe(name)
        if '/' in name or not name.endswith('.vtex'):
            raise ValueError(SCENE)
        names[name] = None  # Renderer::build_textures keeps first occurrence order.
    return list(names)


def verify_pack(stage, names):
    """Bind the VTP1 index to ordered VSC names and every loose file size."""
    pack = checked(stage, PACK)
    with pack.open('rb') as stream:
        header = stream.read(72)
        magic, count, key = struct.unpack_from('<4sIQ', header)
        if (magic != b'VTP1' or not 0 < count <= 4096 or count != len(names)
                or key != cache_hash(b''.join(n.encode() + b'\0' for n in names))):
            raise ValueError(PACK)
        spans = [struct.unpack_from('<4I', header, i) for i in (24, 48)]
        blocks = sum(span[3] for span in spans)
        if not 0 < blocks <= 513 or sum(span[2] for span in spans) > 128 << 20:
            raise ValueError(PACK)
        index = stream.read(24 * count + 16 * blocks)
        cursor = stream.tell()
        for offset, stored, size, number in spans:
            if offset != cursor or number != (size + 262143) // 262144:
                raise ValueError(PACK)
            cursor += stored
        if (cursor != pack.stat().st_size or len(index) != 24 * count + 16 * blocks
                or cache_hash(header[:64] + index) != int.from_bytes(header[64:], 'little')):
            raise ValueError(PACK)
    for i, name in enumerate(names):
        size, = struct.unpack_from('<I', index, 24 * i + 12)
        texture = checked(stage, name)
        if not size or not texture.is_file() or texture.stat().st_size != size:
            raise ValueError(name)


def verify_scene(stage, lang):
    """A fresh conversion must actually reference the graph material output."""
    names = texture_names(checked(stage, SCENE).read_bytes())
    report = checked(stage, 'materials.tsv')
    rows = report.read_text(encoding='utf-8').splitlines() if report.is_file() else []
    baked = {row[2] for line in rows[1:] if len(row := line.split('\t')) == 4
             and row[3].startswith('graph ') and re.fullmatch(r'Graph-[0-9a-f]{64}\.vtex', row[2])}
    if not rows or rows[0] != 'material\tflags\ttexture\trule' or not baked or not baked <= set(names):
        raise ValueError(tr(lang, 'Use the conversion tools included with ME-Setup v0.0.5.',
                            'Utilisez les outils de conversion fournis avec ME-Setup v0.0.5.'))
    verify_pack(stage, names)
    files = [SCENE, LOD, *sorted(p.name for p in stage.glob('*.vtex'))]
    if checked(stage, VIEWS).is_file():
        files.append(VIEWS)
    files.append(PACK)
    hashes = {}
    for name in files:
        safe(name)
        hashes[name] = digest(checked(stage, name))
    with (stage / LOD).open('rb') as stream:
        sidecar = stream.read(56)
    if (len(sidecar) != 56 or sidecar[:8] not in (b'VSL1\1\0\0\0', b'VSL2\2\0\0\0')
            or sidecar[8:40].hex() != hashes[SCENE]):
        raise ValueError(LOD)
    return hashes
