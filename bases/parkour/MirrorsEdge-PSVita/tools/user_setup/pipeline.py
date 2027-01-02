"""Plan before writing. Run the existing host converters serially in private scratch."""
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile

import me_languages
from . import APP_DATA, ROOT, TOOLS, tr, tutorial, tutorial_scene
from .detect import validate
from .manifest import checked, protected, publish
from .recipe import Recipe, PROGRAMS

HELPERS = {'me_sp01_graph', 'me_chapter_table', 'me_campaign_survey', 'me_languages',
           'me_cook_films', 'me_screen_frames', 'deploy/recipes/signed', 'deploy/level_pack',
           'deploy/recipes/complete'}


def catalog():
    packs = {}
    for path in sorted((ROOT / 'games').glob('mirrors-edge*.json')):
        game = json.loads(path.read_text(encoding='utf-8'))
        for chapter in game['packs']:
            packs[chapter] = path
    return packs


def codes(value):
    return list(dict.fromkeys(value.upper().replace(',', ' ').split()))


def select(report, text_langs, voice_langs, chapters, lang):
    game = Path(report['game'])
    if 'INT' not in report['text_langs']:
        raise ValueError(tr(lang, 'Missing base texts', 'Textes de base absents') + ' — TdGame/Localization/INT')
    texts = codes(text_langs) if text_langs else [me_languages.of_game(game, None)]
    try:
        texts = me_languages.choose(game, ','.join(texts))
    except SystemExit as exc:
        raise ValueError(tr(lang, 'Unsupported text', 'Texte non pris en charge') + f' — {exc}') from exc
    voices = codes(voice_langs) if voice_langs else me_languages.with_voices(texts)
    extra = set(voices) - set(texts) - {'INT'}
    if extra:
        raise ValueError(tr(lang, 'Select matching text for these voices or use INT',
                            'Sélectionnez les textes de ces voix ou utilisez INT') + ' — ' + ', '.join(sorted(extra)))
    if (not texts or not voices or not set(texts) <= set(report['text_langs'])
            or not set(voices) <= set(report['voice_langs']) & set(me_languages.VOICES)
            or any(t not in voices and 'INT' not in voices for t in texts)):
        raise ValueError(tr(lang, 'Check text and voice selection. Missing dubs require INT.',
                           'Vérifiez les langues. Une voix absente exige INT.'))
    packs = catalog()
    asked = list(packs) if chapters.lower() == 'all' else [n.lower() for n in codes(chapters)]
    unknown = set(asked) - set(packs) - {'sp00', 'sp01', 'sp01a', 'base'}
    if unknown or not asked:
        raise ValueError(tr(lang, 'Unknown chapter', 'Chapitre inconnu') + ' — ' + chapters)
    # The other recipes install on top of the indivisible base release.
    return texts, voices, ['sp01b', *(n for n in asked if n in packs and n != 'sp01b')]


class Runner:
    def __init__(self, work, tools, cancel, lang='en'):
        self.work, self.tools, self.cancel = work, tools, cancel
        self.lang = lang
        self.env = dict(os.environ, JOBS='1', OMP_NUM_THREADS='1', PYTHONUTF8='1',
                        PYTHONDONTWRITEBYTECODE='1', ME_NO_PATTERNS='1',
                        PATH=str(tools) + os.pathsep + os.environ.get('PATH', ''))
        self.env.pop('ME_ALC_SEED_OUT', None)

    def binary(self, name):
        return self.tools / (name + ('.exe' if os.name == 'nt' else ''))

    def check(self):
        if self.cancel and self.cancel.is_set():
            raise InterruptedError('Cancelled / annulé')

    def __call__(self, name, *args, seed=None, stdin=None, stdout=None):
        self.check()
        if name in HELPERS:
            prefix = ([sys.executable, '--helper', name] if getattr(sys, 'frozen', False)
                      else [sys.executable, '-B', TOOLS / (name + '.py')])
        else:
            prefix = [self.binary(name)]
        env = self.env.copy()
        if seed:
            env['ME_ALC_SEED_OUT'] = str(seed)
        with (self.work / 'last.log').open('w+b') as log:
            try:
                proc = subprocess.Popen([*prefix, *args], cwd=self.work, env=env, stdin=stdin or subprocess.DEVNULL,
                                        stdout=stdout or log, stderr=log, start_new_session=os.name != 'nt')
            except OSError as exc:
                raise RuntimeError(tr(self.lang,
                    f'Cannot start {name}. Check the conversion tools and their runtime DLLs.',
                    f'Impossible de démarrer {name}. Vérifiez les outils de conversion et leurs DLL d’exécution.'
                )) from exc
            with proc:
                try:
                    while proc.poll() is None:
                        self.check()
                        try:
                            proc.wait(.15)
                        except subprocess.TimeoutExpired:
                            continue
                except BaseException:
                    if os.name == 'nt':
                        subprocess.run(['taskkill', '/T', '/F', '/PID', str(proc.pid)], capture_output=True)
                    elif proc.poll() is None:
                        os.killpg(proc.pid, signal.SIGKILL)
                    raise
                if proc.returncode:
                    if proc.returncode & 0xFFFFFFFF == 0xC0000135:  # STATUS_DLL_NOT_FOUND
                        raise RuntimeError(tr(self.lang,
                            f'Cannot start {name}. A runtime DLL is missing. Reinstall the conversion tools.',
                            f'Impossible de démarrer {name}. Il manque une DLL. Réinstallez les outils de conversion.'
                        ))
                    log.seek(max(0, log.tell() - 1500))
                    raise RuntimeError(f'{name} ({proc.returncode}) — ' + log.read().decode('utf-8', 'replace'))


def cook(game, output, tools_dir, *, text_langs='', voice_langs='', chapters='all', dry_run=False,
         callback=None, cancel_event=None, lang='en', tutorial_only=False, usb=None, ftp=None):
    if tutorial_only:
        return update_tutorial(game, output, tools_dir, dry_run, callback, cancel_event, lang, usb, ftp)
    output = Path(output).expanduser().resolve()
    tools = Path(tools_dir).expanduser().resolve()
    report = validate(game, output, lang, chapters=chapters)
    if not report['ok']:
        raise ValueError('\n'.join(report['errors']))
    game = Path(report['game'])
    texts, voices, selected = select(report, text_langs, voice_langs, chapters, lang)
    dest = checked(output, APP_DATA)
    if (dest.is_relative_to(ROOT) or dest.is_relative_to(game)
            or any(p == '.git' or protected(p) for p in dest.parts)):
        raise ValueError(tr(lang, 'Choose an external folder', 'Choisissez un dossier externe'))
    stages = [
        ('prepare', tr(lang, 'Expand PC packages and maps', 'Décompresser les paquets et cartes PC')),
        ('tutorial', tr(lang, 'Tutorial, textures and collision', 'Tutoriel, textures et collisions')),
        ('edge', 'SP01a — Edge'),
        ('menus', tr(lang, 'Menus and effects', 'Menus et effets')),
        ('films', tr(lang, 'Movies and loading screens', 'Vidéos et écrans de chargement')),
        *(('stream', chapter.upper()) for chapter in selected),
        ('languages', tr(lang, 'Text, voices and captions', 'Textes, voix et sous-titres')),
        ('check', tr(lang, 'Check cooked files', 'Contrôler la cuisson')),
        ('publish', tr(lang, 'Remove identical packages and verify SHA-256',
                       'Dédupliquer les paquets et vérifier les SHA-256')),
    ]
    plan = dict(ok=True, output=str(dest), text_langs=texts, voice_langs=voices,
                chapters=['sp00', 'sp01a', *selected], steps=[label for _, label in stages],
                tools=list(PROGRAMS), required_bytes=report['required_bytes'], vita_bytes=report['vita_bytes'])
    if dry_run:
        return plan
    if dest.exists():
        raise ValueError(tr(lang, 'Choose a new output folder', 'Choisissez un nouveau dossier de sortie'))
    run = Runner(output, tools, cancel_event, lang)
    run.check()
    check_tools(run, PROGRAMS, lang, collision=True)
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output, prefix='.cook-') as tmp:
        run.work = Path(tmp)
        recipe = Recipe(run, game, texts, voices, catalog())
        recipe.copy_required = report['required_bytes'] + report['mirror_bytes']
        for i, (action, label) in enumerate(stages, 1):
            if callback:
                callback(i, len(stages), label, 100 * (i - 1) // len(stages))
            run.check()
            if action == 'stream':
                recipe.stream(label.lower())
            elif action == 'publish':
                recipe.remove_reports()
                plan['files'] = len(publish(recipe.out))
            else:
                getattr(recipe, action)()
        run.check()
        dest.parent.mkdir(parents=True, exist_ok=True)
        recipe.out.rename(dest)
    if callback:
        callback(len(stages), len(stages), tr(lang, 'Ready', 'Prêt'), 100)
    return plan


def check_tools(run, programs, lang, collision=False):
    tools = run.tools
    missing = [name for name in programs if not run.binary(name).is_file()]
    if collision and not (tools / 'generated/collision_revision.h').is_file():
        missing.append('generated/collision_revision.h')
    if os.name == 'nt':
        if not (tools / 'lzo2.dll').is_file():
            missing.append('lzo2.dll')
        else:
            import me_unpack
            previous = os.environ.get('PATH', '')
            try:
                os.environ['PATH'] = run.env['PATH']
                me_unpack.decoder()
            finally:
                os.environ['PATH'] = previous
    if missing:
        if not collision:
            raise ValueError(tr(lang, 'Select the conversion tools included with ME-Setup v0.0.5.',
                                'Sélectionnez les outils de conversion fournis avec ME-Setup v0.0.5.'))
        raise ValueError(tr(lang, 'Missing tools', 'Outils absents') + f' — {tools} — ' + ', '.join(missing))


def update_tutorial(game, output, tools_dir, dry_run, callback, cancel_event, lang, usb, ftp):
    game = Path(game).expanduser().resolve()
    scratch = Path(tempfile.gettempdir())
    tutorial_scene.inputs(game, lang)
    tutorial_scene.room(scratch, tutorial_scene.TEMP_BYTES, lang)
    steps = [tr(lang, 'Read tutorial packages', 'Lire les données du tutoriel'),
             tr(lang, 'Convert tutorial graphics', 'Convertir les graphismes du tutoriel'),
             tr(lang, 'Check the conversion', 'Contrôler la conversion'),
             tr(lang, 'Update and verify the installation', 'Mettre à jour et vérifier l’installation')]
    run = Runner(scratch, Path(tools_dir).expanduser().resolve(), cancel_event, lang)

    def progress(i):
        if callback:
            callback(i, len(steps), steps[i - 1], 100 * (i - 1) // len(steps))
        run.check()

    plan = dict(ok=True, steps=steps, chapters=['sp00'], tools=tutorial_scene.PROGRAMS,
                required_bytes=tutorial_scene.TEMP_BYTES, vita_bytes=tutorial_scene.CARD_BYTES)
    if dry_run:
        with tutorial.connect(game, output, usb, ftp, lang) as store:
            tutorial.destination(store, lang)
            store.space(tutorial_scene.CARD_BYTES, lang)
            return dict(plan, output=str(store.root))
    run.check()
    check_tools(run, tutorial_scene.PROGRAMS, lang)
    with tempfile.TemporaryDirectory(dir=scratch, prefix='me-tutorial-') as tmp:
        run.work = Path(tmp)
        recipe = Recipe(run, game, [], [], {})
        stage = run.work / 'scene'
        progress(1)
        tutorial_scene.prepare(recipe)
        progress(2)
        recipe.tutorial_scene(stage)
        progress(3)
        hashes = tutorial_scene.verify_scene(stage, lang)
        progress(4)
        with tutorial.connect(game, output, usb, ftp, lang) as store:
            count = tutorial.publish(store, stage, hashes, run.check, lang)
    done = tr(lang, 'Tutorial updated', 'Tutoriel mis à jour')
    if usb or not ftp:
        done += tr(lang, '. Safely eject any removable drive.', '. Éjectez la carte ou la clé en toute sécurité.')
    else:
        done += tr(lang, '. Stop the FTP server.', '. Arrêtez le serveur FTP.')
    if callback:
        callback(len(steps), len(steps), done, 100)
    return dict(plan, output=str(store.root), files=count, done=done)
