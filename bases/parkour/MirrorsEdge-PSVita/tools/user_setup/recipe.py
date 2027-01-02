"""Portable, serial driver for the loose cook.sh and chapter-cook.sh contracts.

Release setup.sh assumes private, expanded inputs. Create those in scratch from
retail instead. Only 'out' is published. No shell, re-link or console build.
"""
import hashlib
from pathlib import Path
import shutil
import sys

import me_languages
import me_unpack
from install import RUNTIME
from release import digest, manifest_text
from . import ROOT

PROGRAMS = """amr_body_cook amr_scene_lod_build me_cook_assets me_cook_scene
me_cook_collision me_sp01_cook me_cook_characters me_cook_menus me_cook_ui
me_cook_particles me_cook_loading_film me_cook_audio me_cook_captions
me_pack_textures me_stream_cook me_stream_pack me_mirror_pack ffmpeg ffprobe""".split()
# docs/ME_BOOT_PERF.md requires binary digests in this order.
SCRIPTS = 'Core Engine GameFramework Ts Tp TdGame'.split()
TUTORIAL = 'Tutorial_p Tutorial_Art Tutorial_LW Tutorial_Spt Tutorial_lgts Tutorial_Bac Tutorial_Aud'.split()
MENU = """EngineFonts DefaultUISkin UI_Fonts_Final UI_Skins TdUIResources TdUI TdUI_FrontEnd
TdUI_InGame TdUI_InGame_Tutorial TdUI_Options UI_Fonts_PS3 UI_Menus TdUI_FrontEnd_TimeTrial
TdUIResources_CheckpointImages TdMenuContent TdMainMenu A_HUD IpDrv Fp""".split()


def windows_text(path):
    """Match the text-mode writers in the Windows release, after the last reader."""
    if path.name in ('scene.meta', 'languages.txt') or path.name.endswith(('.levels', '.vsc.views')):
        data = path.read_bytes()
        path.write_bytes(data.replace(b'\r\n', b'\n').replace(b'\n', b'\r\n'))


def training_stand(out):
    """Training needs the same stand animation as Edge in its own character folder."""
    source = out / 'sp01_z0/scene/characters/celeste-stand.van'
    target = out / 'sp00/characters/celeste-stand.van'
    if not source.is_file():
        raise ValueError(f'Missing animation / Animation absente — {source.relative_to(out).as_posix()}')
    if not target.exists():
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)
    if digest(target) != digest(source):
        raise ValueError(f'SHA-256 — {target.relative_to(out).as_posix()}')


class Recipe:
    def __init__(self, run, game, texts, voices, packs):
        self.run, self.work, self.game = run, run.work, game
        self.texts, self.voices, self.packs = texts, voices, packs
        self.data = self.work / 'data'
        self.cooked = game / 'TdGame/CookedPC'
        self.out = self.work / 'out'
        self.plain = self.data / 'plain'
        self.loc = self.work / 'audio-plain'
        self.banks = []
        self.surveys = {}
        self.copy_required = 0

    def expand_tutorial(self):
        for name in SCRIPTS + ['TdSharedContent', 'TdSpContent']:
            self.run.check()
            me_unpack.unpack(self.cooked / (name + '.u'), self.plain)
        for name in TUTORIAL:
            self.run.check()
            me_unpack.unpack(self.cooked / 'Maps/SP00' / (name + '.me1'), self.plain)

    def prepare(self):
        (self.work / 'started').touch()
        self.out.mkdir()
        # A separate read-only view for tools that require DATA/game. On Windows
        # directory links need privileges, so fall back to a private copy.
        self.data.mkdir()
        try:
            (self.data / 'game').symlink_to(self.game, target_is_directory=True)
        except OSError:
            # Only charge the additional PC copy if directory links are unavailable.
            if shutil.disk_usage(self.work).free < self.copy_required:
                raise ValueError(f'Insufficient PC space / espace PC insuffisant — {self.copy_required / 1e9:.1f} GB')
            for name in ('Engine/Config', 'Engine/Localization', 'TdGame/Config',
                         'TdGame/Localization', 'TdGame/CookedPC'):
                if (self.game / name).is_dir():
                    shutil.copytree(self.game / name, self.data / 'game' / name)
        self.expand_tutorial()
        me_unpack.unpack(self.cooked / 'Audio/int/A_VO_SP_Static.upk', self.loc)
        self.overlays('SP00')
        self.overlays('SP01')

    def overlays(self, folder):
        for p in (self.cooked / 'Maps' / folder).glob('*.upk'):
            if p.stem.upper().endswith(tuple('_LOC_' + code for code in self.voices)):
                self.run.check()
                me_unpack.unpack(p, self.loc)

    def bodies(self, folder, key):
        (folder / 'me-boot.id').write_bytes((key + '\n').encode())
        self.run('amr_body_cook', '--packages', folder, '--out', folder, '--pack-id', key)
        for p in folder.glob('*.upk'):
            if not p.with_suffix('.amb').is_file():
                raise ValueError(f'AMB1 — {p}')

    def bank(self, target, *options):
        target.mkdir(parents=True, exist_ok=True)
        self.banks.append(target)
        for code in self.voices:
            temp = self.work / f'bank-{len(self.banks)}-{code}'
            self.run('me_cook_audio', self.data, temp, '--loc', self.loc, '--format', 'vap',
                     '--lang', code, *options)
            (temp / code).rename(target / code)

    def cast(self, folder, zone, tag, bots=False):
        folder.mkdir(parents=True, exist_ok=True)
        if bots:
            self.run('me_cook_characters', '--bots', self.data, zone, folder)
        self.run('me_cook_characters', '--cast', self.data, zone, folder)
        (folder / 'cast.tsv').rename(folder / f'cast-{tag}.tsv')

    def people(self, folder, zones, prefix=''):
        folder.mkdir(parents=True, exist_ok=True)
        self.run('me_cook_characters', '--sp01', self.data, self.out / 'sp01_z0', folder)
        for i, zone in enumerate(zones):
            self.cast(folder, zone, f'{prefix}{i}', prefix != 'z')
        self.run('me_cook_characters', '--cast-list', folder)
        if prefix != 'z':
            for zone in zones:
                self.run('me_cook_characters', '--check-weapons', self.data, zone, folder)
        for action in ('--marks', '--crowd'):
            self.run('me_cook_characters', action, self.data, folder, *zones)

    def tutorial_scene(self, stage):
        textures = self.work / 'sp00-vtex'
        self.run('me_cook_assets', self.data, textures)
        self.run('me_cook_scene', self.data, textures, stage)
        # Both the full and incremental recipes are done with source textures.
        if sys.platform == 'darwin' and textures.is_dir():
            shutil.rmtree(textures)
        self.run('amr_scene_lod_build', stage / 'SP00.vsc', stage / 'source-map.csv', stage / 'SP00.vsc.vsl')
        self.run('me_pack_textures', stage / 'SP00.vsc')
        # Incremental updates hash the scene immediately after this step.
        views = stage / 'SP00.vsc.views'
        if sys.platform == 'darwin' and views.is_file():
            windows_text(views)

    def tutorial(self):
        stage = self.out / 'sp00'
        dest = self.out / 'plain'
        dest.mkdir()
        key = hashlib.sha256()
        for name in SCRIPTS + TUTORIAL:
            p = self.plain / (name + '.upk')
            shutil.copyfile(p, dest / p.name)
            key.update(bytes.fromhex(digest(p)))
        self.bodies(dest, key.hexdigest())
        self.tutorial_scene(stage)
        self.run('me_cook_collision', self.data, stage / 'collision', seed=stage / 'collision/alc3.sources')
        self.bank(self.out / 'audio')
        people = stage / 'characters'
        self.cast(people, self.out, 'sp00')
        self.run('me_cook_characters', self.data, people)
        self.run('me_cook_characters', '--marks', self.data, people, self.out)

    def edge(self):
        graph = self.work / 'edge'
        self.run('me_sp01_graph', self.data, graph, '--edge-only')
        self.run('me_sp01_cook', self.data, graph, '--zone', 'all', '--max-diffuse', '128',
                 '--only', 'boot,collision,scene', seed=graph / 'sp01_z0/alc3.sources')
        first, last = self.out / 'sp01_z0', self.out / 'sp01_z2'
        for stage, number in ((first, 0), (last, 2)):
            (graph / stage.name).rename(stage)
            self.bank(stage / 'audio', '--plain', graph / 'plain', '--levels', first / f'zone{number}.levels')
        # The native boot pack covers zone 0. Arriving packages use the same stamp.
        self.bodies(first / 'plain', (first / 'plain/me-boot.id').read_text(encoding='ascii').strip())
        self.run('me_pack_textures', first / 'scene/Edge_p.vsc', last / 'scene/Edge_Pt2.vsc')
        self.people(first / 'scene/characters', [first], 'z')
        for action in ('--shared-animations', '--edge-animations'):
            self.run('me_stream_pack', action, self.out)
        training_stand(self.out)
        if sys.platform == 'darwin':
            shutil.rmtree(graph)

    def menus(self):
        fonts = self.work / 'menus'
        target = self.out / 'menus'
        target.mkdir()
        letters = [c for c in self.texts if c in me_languages.LETTERS]
        for path in (self.cooked / 'UI').glob('*.upk'):
            code = path.stem.split('_')[-1].upper()
            if code not in ('CHS', 'CHT', 'JPN', 'KOR', *me_languages.LETTERS) or code in letters:
                me_unpack.unpack(path, fonts)
        for name in ('EngineFonts.upk', 'EngineResources.upk', 'IpDrv.u', 'Fp.u', 'TdMenuContent.u', 'Audio/A_HUD.upk'):
            me_unpack.unpack(self.cooked / name, fonts)
        for p in self.plain.glob('*.upk'):
            shutil.copyfile(p, fonts / p.name)
        self.run('me_cook_menus', fonts, self.game, self.out / 'menus.meup', *letters)
        for p in (self.cooked / 'Maps/Menu').glob('TdMainMenu*.me1'):
            me_unpack.unpack(p, fonts)
        for name in [*MENU, *(f'TdMainMenu_Audio{i}' for i in range(21))]:
            shutil.copyfile(fonts / (name + '.upk'), target / (name + '.upk'))
        self.run('me_cook_audio', self.data, self.work / 'menu-audio', '--menus', '--plain', fonts)
        (self.work / 'menu-audio/INT').rename(target / 'audio')
        # Relative paths avoid drive-letter colons in the native search list.
        self.run('me_cook_collision', 'title', self.data, 'out/menus:data/plain', target, seed=target / 'alc3.sources')
        city = self.work / 'city'
        (city / 'plain').mkdir(parents=True)
        (city / 'light-planes').mkdir()
        for name in SCRIPTS + ['TdSharedContent', 'TdSpContent', 'TdMainMenu']:
            shutil.copyfile(fonts / (name + '.upk'), city / 'plain' / (name + '.upk'))
        self.run('me_sp01_cook', self.data, city, '--backdrop', 'TdMainMenu', '--light', '512',
                 '--max-diffuse', '256', '--only', 'scene')
        (target / 'city').mkdir()
        for path in (city / 'tdmainmenu/E0/scene').iterdir():
            if path.suffix in ('.vsc', '.vsl', '.vtex') and path.is_file():
                path.rename(target / 'city' / path.name)
        self.run('me_pack_textures', target / 'city/TdMainMenu.vsc')
        if sys.platform == 'darwin':
            shutil.rmtree(city)
        self.run('me_cook_particles', self.plain, self.game, self.out / 'particles')
        (self.out / 'particles/left.tsv').unlink(missing_ok=True)
        self.run('me_cook_ui', self.data, self.out / 'ui')

    def films(self):
        films = self.out / 'films'
        self.run('me_cook_films', self.game / 'TdGame/Movies', films, *self.voices,
                 '--ffmpeg', self.run.binary('ffmpeg'), '--ffprobe', self.run.binary('ffprobe'))
        for p in films.glob('loading*.mp4'):
            raw = self.work / 'loading.rgb'
            with raw.open('w+b') as stream:
                self.run('ffmpeg', '-v', 'error', '-threads', '1', '-i', p, '-f', 'rawvideo', '-pix_fmt', 'rgb24',
                         '-', stdout=stream)
                stream.seek(0)
                self.run('me_cook_loading_film', '960', '544', '30', p.stem, p.with_suffix('.film'), stdin=stream)
            raw.unlink()

    def survey(self, chapter, graph):
        table = self.work / 'table.tsv'
        if not table.exists():
            self.run('me_chapter_table', self.cooked / 'Maps', '--table', table)
        rows = (s.split('\t') for s in table.read_text(encoding='utf-8').splitlines())
        name = next((r[3] for r in rows if r[:2] == ['chapter', chapter.upper()]), None)
        if not name or Path(name).name != name or name in ('.', '..'):
            raise ValueError(chapter)
        survey = self.work / ('survey-' + chapter)
        self.run('me_campaign_survey', self.data, survey, self.run.binary('me_sp01_cook'), name,
                 '--tasks', 'collision', '--jobs', '1')
        (survey / name / 'plain').rename(graph / 'plain')
        views = survey / name / 'texture-views'
        if views.exists():
            views.rename(graph / 'texture-views')
        else:
            shutil.copytree(self.work / 'graph-sp01b/texture-views', graph / 'texture-views')
        table = survey / 'chapters.tsv'
        self.surveys[chapter] = table
        rows = [s.split('\t') for s in table.read_text(encoding='utf-8').splitlines()]
        count, = [int(r[4]) for r in rows if r[:2] == ['chapter', chapter.upper()]]
        return table, count, sum(r[0] == 'live' for r in rows)

    def stream(self, chapter):
        graph = self.work / ('graph-' + chapter)
        graph.mkdir()
        table, count, live = None, 9, 0
        if chapter == 'sp01b':
            self.run('me_sp01_graph', self.data, graph, '--chapter', chapter)
        else:
            self.overlays(chapter.upper())
            table, count, live = self.survey(chapter, graph)
        options = ['--chapters', table] if table else []
        zones = [f'E{i}' for i in range(count)] + [f'L{i}' for i in range(live)]
        screens = graph / 'screens'
        self.run('me_screen_frames', screens, *sorted((graph / 'plain').glob('*.upk')),
                 '--ffmpeg', self.run.binary('ffmpeg'))
        # One process can visit the whole list serially and share its texture tree.
        self.run('me_sp01_cook', self.data, graph, '--chapter', chapter, *options, '--mirrors',
                 *(['--water-layers'] if table else []), '--set', ','.join(zones), '--shared-textures',
                 '--streamed', '--only', 'boot,collision,scene', '--screens', screens)
        stage = self.out / chapter
        (graph / chapter).rename(stage)
        if table:
            shutil.copyfile(table, stage / 'chapter.tsv')
        audio = graph / 'plain'
        for path in self.loc.glob('*.upk'):
            if not (audio / path.name).exists():
                shutil.copyfile(path, audio / path.name)
        self.bank(stage / 'audio', '--plain', audio, '--chapter', chapter, *options, '--sets', 'all')
        self.people(stage / 'characters', [stage / z for z in zones], 'Z' if table else 'F')
        if not table:
            for pair in ((0, 2), (3, 4), (5, 6), (7, 8), (1,)):
                self.run('me_pack_textures', '--shared', stage / 'textures',
                         *(stage / f'E{i}/scene/Escape_p.vsc' for i in pair))
        self.run('deploy/level_pack', self.packs[chapter], chapter, self.run.tools, stage, self.work / 'chunks')
        shutil.rmtree(audio)

    def languages(self):
        self.run('me_languages', 'card', self.game, self.out, '--languages', ','.join(self.texts),
                 '--fonts', self.work / 'menus', '--captions', self.run.binary('me_cook_captions'),
                 *(arg for bank in self.banks for arg in ('--voices', bank)))
        for folder in (self.out / 'menus', *(self.out / 'menus').glob('*/')):
            files = {p.name: digest(p) for p in folder.glob('*.upk')}
            if files:
                self.bodies(folder, hashlib.sha256(manifest_text(files).encode()).hexdigest())

    def check(self):
        self.run('deploy/recipes/signed', 'note', self.run.tools, self.work, self.work / 'started')
        self.run('deploy/recipes/signed', 'check', self.run.tools, self.work, self.out)
        self.run('deploy/recipes/complete', ROOT, self.out, self.game, *self.voices)
        for chapter, table in self.surveys.items():
            self.run('deploy/recipes/complete', '--chapter', chapter, self.out, *self.voices, '--survey', table)

    def remove_reports(self):
        """Run after completeness checks, preserving the deployer's runtime tables."""
        reports = ('.csv', '.tsv', '.sha256', 'report.txt', 'sp01-characters.txt')
        for path in self.out.rglob('*'):
            if (path.name.endswith(reports) and path.is_file()
                    and not RUNTIME.fullmatch(path.relative_to(self.out).as_posix())):
                path.unlink()
            elif sys.platform == 'darwin' and path.is_file():
                windows_text(path)
