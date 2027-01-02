"""Public player setup tests. All data is synthesized in temporary directories."""
import hashlib
import io
import json
import os
from pathlib import Path
import runpy
import socket
import socketserver
import struct
import subprocess
import sys
import tempfile
import threading
import unittest
from unittest.mock import patch
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.user_setup import app, detect, manifest, pipeline, recipe, transfer, tutorial
from tools.user_setup.manifest import MANIFEST, RECEIPT, inventory, publish, verify
from install import shipped

# AppleDouble v2 with one Finder info entry.
APPLEDOUBLE = struct.pack('>II16sHIII32s', 0x00051607, 0x00020000, b'Mac OS X', 1, 9, 38, 32, b'')
EDGE_STAND = 'sp01_z0/scene/characters/celeste-stand.van'
TRAINING_STAND = 'sp00/characters/celeste-stand.van'


def put(path, data=b'example'):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    return path


def package(tag=0x9E2A83C1, licensee=43):
    return struct.pack('<21I', tag, 536 | licensee << 16, 84, *([0] * 18))


def sfo(title=b'MEDGE0001', key=b'TITLE_ID', fmt=0x204):
    # A single string field with a 12-byte allocation, as in a Vita PSF.
    return (struct.pack('<5I', 0x46535000, 0x101, 36, 48, 1)
            + struct.pack('<HHIII', 0, fmt, len(title) + 1, 12, 0)
            + key.ljust(12, b'\0') + title.ljust(12, b'\0'))


def retail(root, codes=('INT',)):
    td = root / 'TdGame'
    for name in ('Core.u', 'Engine.u', 'TdGame.u', 'Maps/SP00/Tutorial_p.me1'):
        put(td / 'CookedPC' / name, package())
    for code in codes:
        put(td / 'Localization' / code / f'TdGame.{code}')
        if code not in ('POR', 'CZE', 'HUN'):
            put(td / f'CookedPC/Maps/SP00/Tutorial_p_LOC_{code}.upk', package())
            put(td / f'CookedPC/Maps/SP00/Tutorial_Aud_LOC_{code}.upk', package())
    put(td / 'Movies/startupmovie.bik')
    put(td / 'Config/DefaultEngine.ini')
    put(root / 'Engine/Config/BaseEngine.ini', b'Language=INT')
    return root


class MacAudit(unittest.TestCase):
    def test_windows_text(self):
        with tempfile.TemporaryDirectory() as root:
            out = Path(root)
            for name in ('scene.meta', 'languages.txt', 'zone0.levels', 'sample.vsc.views'):
                path = put(out / name, b'first\nsecond\r\n')
                recipe.windows_text(path)
                self.assertEqual(path.read_bytes(), b'first\r\nsecond\r\n')
            for name in ('audio-manifest.txt', 'movie.vsc', 'films.tsv', 'marks.tsv', 'cast.list', 'crowd.list', 'package.upk'):
                path = put(out / name, b'keep\n')
                recipe.windows_text(path)
                self.assertEqual(path.read_bytes(), b'keep\n')

    def test_macos_scene_scratch_and_views(self):
        with tempfile.TemporaryDirectory() as root:
            work = Path(root)
            stage = work / 'scene'
            textures = work / 'sp00-vtex'
            views = stage / 'SP00.vsc.views'

            def run(name, *args):
                if name == 'me_cook_assets':
                    put(textures / 'raw.vtex')
                elif name == 'me_cook_scene':
                    self.assertTrue((textures / 'raw.vtex').is_file())
                    put(views, b'camera\n')
                else:
                    self.assertFalse(textures.exists())
                    self.assertEqual(views.read_bytes(), b'camera\n')

            run.work = work
            with patch.object(sys, 'platform', 'darwin'):
                recipe.Recipe(run, work, [], [], {}).tutorial_scene(stage)
            self.assertEqual(views.read_bytes(), b'camera\r\n')

    def test_macos_frozen_lzo(self):
        unpack = recipe.me_unpack
        with patch.object(sys, 'platform', 'darwin'), patch.object(sys, 'frozen', True, create=True), \
                patch.object(sys, 'executable', '/release folder/ME-Setup'), patch.object(unpack.ct, 'CDLL') as load:
            unpack.decoder.cache_clear()
            self.addCleanup(unpack.decoder.cache_clear)
            unpack.decoder()
            load.assert_called_once_with('/release folder/cook-tools/liblzo2.dylib')

    def test_macos_opcodes(self):
        from tools.user_setup.audit_macos import instruction_counts
        sample = ('0000000100001234\tfmadd\ts0, s1, s1, s0\n'
                  '0000000100001238\tfmaxnm.4s\tv4, v0, v16\n'
                  '000000010000123c\tfminnm\ts0, s1, s2\n'
                  '0000000100001240\tbl\t_fmadd\n')
        self.assertEqual(instruction_counts(sample), dict(fmadd=1, fmaxnm=1, fminnm=1))
        with self.assertRaises(ValueError):
            instruction_counts('(__TEXT,__text) section')

    def test_deployment_target(self):
        from tools.user_setup.audit_macos import deployment_target
        command = 'Load command 2\n  cmd LC_BUILD_VERSION\n  cmdsize 32\n platform 1\n'
        for value in ('11.0', '12.6.1', '13.0', '13.0.0'):
            self.assertEqual(deployment_target(command + '  minos ' + value + '\n sdk 27.3', 'app'), value)
        for value in ('13.0.1', '13.1', '14.0', '27.3', 'invalid', ''):
            with self.subTest(value=value), self.assertRaises(ValueError):
                deployment_target(command + '  minos ' + value, 'app')
        valid = command + '  minos 13.0\n'
        for bad in ('', command, valid * 2, valid.replace('platform 1', 'platform 2')):
            with self.assertRaises(ValueError):
                deployment_target(bad, 'app')


class Setup(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        self.game = retail(self.root / "GOG Games/Mirror's Edge")
        self.output = self.root / 'ux0_data_ready'
        self.src = self.output / 'data/MirrorsEdge'
        self.usb = self.root / 'usb'
        self.dest = self.usb / 'data/MirrorsEdge'

    def stage(self):
        put(self.src / 'plain/a.upk', b'abcdef')
        put(self.src / 'languages.txt', b'INT\n')
        publish(self.src)
        (self.usb / 'app').mkdir(parents=True)

    def legacy(self, different=False):
        put(self.src / 'sp01b/E1/plain/a.upk', b'abc')
        put(self.src / 'sp01b/E3/plain/a.upk', b'abc')
        put(self.src / 'sp02/E2/plain/a.upk', b'defg')
        put(self.src / 'sp02/L0/plain/a.upk', b'defX' if different else b'defg')
        files = inventory(self.src)
        return put(self.src / MANIFEST, json.dumps({'files': files}).encode())

    def test_once_loader(self):
        patterns = ['sp01b/E*.upk']
        for chapter in ['sp01b', *(f'sp0{i}' for i in range(2, 10))]:
            if chapter != 'sp01b':
                patterns.append(chapter + '/[EL]*.upk')
            for zone in ('L0', 'E10', 'E2', 'E1'):
                put(self.src / chapter / zone / 'plain/a.upk', chapter.encode())
                put(self.src / chapter / zone / 'plain/a.amb', zone.encode())
        for folder in ('plain', 'sp00/E1', 'sp01_z0/E2', 'sp10/E2', 'sp10/E3'):
            put(self.src / folder / 'a.upk', folder.encode())
        before = inventory(self.src)
        expected = set(shipped(before, {'once': patterns}))
        self.assertIn('sp01b/E2/plain/a.upk', expected)
        self.assertIn('sp01b/L0/plain/a.upk', expected)
        self.assertIn('sp09/E1/plain/a.upk', expected)
        kept = publish(self.src)
        self.assertEqual(set(kept), expected)
        self.assertEqual(inventory(self.src), kept)
        self.assertEqual(verify(self.src), kept)
        for name in before.keys() - expected:
            chapter = name.split('/')[0]
            zone = 'E2' if chapter == 'sp01b' else 'E1'
            self.assertEqual(before[name], kept[f'{chapter}/{zone}/plain/a.upk'])
            self.assertEqual(before[name], hashlib.sha256(chapter.encode()).hexdigest())

    def test_once_conflict(self):
        self.legacy(different=True)
        before = inventory(self.src)
        with self.assertRaisesRegex(ValueError, 'SHA-256.*sp02'):
            publish(self.src)
        self.assertEqual(before, inventory(self.src))
        with self.assertRaisesRegex(ValueError, 'SHA-256.*sp02/E2/plain/a.upk.*sp02/L0/plain/a.upk.*verify.*cook'):
            transfer.shrink(self.output)
        self.assertEqual(verify(self.src), before)

    def test_training_stand(self):
        source = put(self.src / EDGE_STAND, b'animation')
        target = self.src / TRAINING_STAND
        recipe.training_stand(self.src)
        self.assertTrue(target.is_file())
        self.assertEqual(target.read_bytes(), source.read_bytes())
        with patch('shutil.copyfile') as copy:
            recipe.training_stand(self.src)
            copy.assert_not_called()
        target.write_bytes(b'changed')
        with self.assertRaisesRegex(ValueError, TRAINING_STAND):
            recipe.training_stand(self.src)
        self.assertEqual(target.read_bytes(), b'changed')

    def test_training_missing(self):
        for existing in (False, True):
            if existing:
                put(self.src / TRAINING_STAND)
            with self.assertRaisesRegex(ValueError, EDGE_STAND):
                recipe.training_stand(self.src)
            self.assertEqual((self.src / TRAINING_STAND).exists(), existing)

    def test_training_shrink(self):
        source = put(self.src / EDGE_STAND, b'animation')
        recipe.training_stand(self.src)
        target = self.src / TRAINING_STAND
        self.assertTrue(target.is_file())
        before = target.stat()
        self.legacy()
        self.assertIn(TRAINING_STAND, manifest.retained(inventory(self.src)))
        self.assertEqual(transfer.shrink(self.output)['files'], 2)
        self.assertTrue(target.is_file())
        files = verify(self.src)
        self.assertIn(TRAINING_STAND, files)
        self.assertEqual(files[TRAINING_STAND], hashlib.sha256(source.read_bytes()).hexdigest())
        self.assertTrue(os.path.samestat(before, target.stat()))
        self.assertEqual(target.stat().st_mtime_ns, before.st_mtime_ns)

    def test_shrink_manifest(self):
        index = self.legacy()
        transfer.shrink(self.output)
        expected = {'sp01b/E3/plain/a.upk', 'sp02/E2/plain/a.upk'}
        self.assertEqual(set(json.loads(index.read_bytes())['files']), expected)
        self.assertEqual(set(verify(self.src)), expected)

    def test_shrink_cli(self):
        index = self.legacy()
        original = index.read_bytes()

        def cli(action, *args):
            run = subprocess.run([sys.executable, '-S', '-m', 'tools.user_setup', '--cli', action,
                                  '--output', self.output, '--json', *args], cwd=ROOT, capture_output=True)
            self.assertEqual(run.returncode, 0, run.stderr + run.stdout)
            return json.loads(run.stdout)

        plan = cli('shrink', '--dry-run')
        self.assertEqual((plan['files'], plan['bytes'], plan['dry_run']), (2, 7, True))
        self.assertEqual(index.read_bytes(), original)
        self.assertEqual(len(verify(self.src)), 4)
        result = cli('shrink')
        self.assertEqual((result['files'], result['bytes'], result['dry_run']), (2, 7, False))
        current = index.read_bytes()
        self.assertEqual(cli('verify')['files'], 2)
        self.assertEqual(cli('shrink')['files'], 0)
        self.assertEqual(index.read_bytes(), current)

    def test_shrink_usb(self):
        self.legacy()
        (self.usb / 'app').mkdir(parents=True)
        transfer.local(self.output, self.usb)
        save = put(self.dest / 'save/slot', b'keep')
        other = put(self.dest / 'sp02/L1/plain/a.upk', b'untracked')
        stamp = self.dest / RECEIPT
        old = stamp.read_bytes()
        stamp.write_bytes(b'bad')
        with self.assertRaisesRegex(ValueError, RECEIPT):
            transfer.shrink(self.usb)
        stamp.write_bytes(old)
        self.assertEqual(transfer.shrink(self.usb)['files'], 2)
        self.assertEqual(save.read_bytes(), b'keep')
        self.assertEqual(other.read_bytes(), b'untracked')
        files = verify(self.dest, exact=False)
        self.assertEqual(len(files), 2)
        self.assertEqual(stamp.read_bytes(), transfer.receipt(self.dest, files))
        self.assertEqual(transfer.shrink(self.usb)['bytes'], 0)
        # A manual copy with a save has no setup.receipt.
        put(self.src / 'save/slot', b'keep')
        self.assertEqual(transfer.shrink(self.output)['files'], 2)
        self.assertEqual((self.src / 'save/slot').read_bytes(), b'keep')
        self.assertFalse((self.src / RECEIPT).exists())
        self.assertEqual(len(transfer.verified_output(self.src)), 2)

    def test_shrink_bad_hash(self):
        index = self.legacy()
        before = index.read_bytes()
        changed = put(self.src / 'sp02/L0/plain/a.upk', b'defX')
        with self.assertRaisesRegex(ValueError, 'SHA-256.*sp02/L0/plain/a.upk.*verify.*cook'):
            transfer.shrink(self.output)
        self.assertEqual(index.read_bytes(), before)
        self.assertEqual(changed.read_bytes(), b'defX')
        self.assertEqual(len(inventory(self.src)), 4)

    def test_shrink_rollback(self):
        self.legacy()
        (self.usb / 'app').mkdir(parents=True)
        transfer.local(self.output, self.usb)
        original = {p: p.read_bytes() for p in self.dest.rglob('*') if p.is_file()}
        rename = Path.rename

        def fail_receipt(path, target):
            if target == self.dest / RECEIPT:
                raise OSError('USB write failed')
            return rename(path, target)

        with patch.object(Path, 'rename', fail_receipt), self.assertRaisesRegex(OSError, 'USB write failed'):
            transfer.shrink(self.usb)
        self.assertEqual(original, {p: p.read_bytes() for p in self.dest.rglob('*') if p.is_file()})
        self.assertEqual(transfer.shrink(self.usb)['files'], 2)

    def test_shrink_confirmation(self):
        for lang, word in [('en', 'backup'), ('fr', 'sauvegarde')]:
            for answer in (False, True):
                with patch('tkinter.messagebox.askyesno', return_value=answer) as ask, \
                        patch.object(transfer, 'shrink', return_value=dict(files=0, bytes=0, dry_run=False)) as run:
                    app.request_shrink(self.output / 'test/..', lang, lambda job: job(), None, None)
                    ask.assert_called_once()
                    for text in (str(self.output), 'SHA-256', '.upk', word):
                        self.assertIn(text, ask.call_args.args[1])
                    self.assertEqual(run.call_count, int(answer))
                    if answer:
                        self.assertEqual(run.call_args.args[0], self.output)

    def test_shrink_missing(self):
        for action in (transfer.shrink, lambda root: verify(root / 'data/MirrorsEdge')):
            with self.assertRaisesRegex(ValueError, 'setup.manifest.json.*USB.*data/MirrorsEdge.*racine'):
                action(self.src)
        with patch.object(detect, 'free_space', return_value=1):
            self.assertIn(' Go)', detect.validate(self.game, self.output, 'fr')['errors'][-1])

    def test_shrink_interrupted(self):
        # Kill the child after an actual rename, bypassing all finally/atexit handlers.
        self.legacy()
        for stop in ('0', MANIFEST + '.old', RECEIPT + '.old', RECEIPT):
            with self.subTest(stop=stop):
                root = self.usb / stop
                (root / 'app').mkdir(parents=True)
                transfer.local(self.output, root)
                folder = root / 'data/MirrorsEdge'
                save = put(folder / 'save/slot', b'keep')
                script = """
import os, sys
from pathlib import Path
from tools.user_setup import transfer
rename = Path.rename
def crash(source, target):
    result = rename(source, target)
    if target.name == sys.argv[2]:
        os._exit(79)
    return result
Path.rename = crash
transfer.shrink(sys.argv[1])
"""
                run = subprocess.run([sys.executable, '-c', script, root, stop], cwd=ROOT)
                self.assertEqual(run.returncode, 79)
                before = {p: p.read_bytes() for p in folder.rglob('*') if p.is_file()}
                with self.assertRaisesRegex(ValueError, 'shrink'):
                    transfer.shrink(root, dry_run=True)
                self.assertEqual(before, {p: p.read_bytes() for p in folder.rglob('*') if p.is_file()})
                transfer.shrink(root)
                self.assertEqual(len(transfer.verified_output(folder)), 2)
                self.assertFalse(list(folder.glob('.shrink-*')))
                self.assertEqual(save.read_bytes(), b'keep')

    def test_shrink_recovery_preserves_unknown(self):
        self.legacy()
        stage = self.src / '.shrink-manual'
        unique = put(stage / '0', b'unique')
        (self.src / 'sp01b/E1/plain/a.upk').unlink()
        with self.assertRaises(ValueError):
            transfer.shrink(self.output)
        self.assertTrue(unique.is_file())
        self.assertEqual(unique.read_bytes(), b'unique')

    def test_shrink_interrupted_preparation(self):
        self.legacy()
        stage = self.src / '.shrink-before-move'
        put(stage / MANIFEST, b'{')
        self.assertEqual(transfer.shrink(self.output)['files'], 2)
        self.assertFalse(stage.exists())

    def test_shrink_foreign_receipt(self):
        self.legacy()
        stage = self.src / '.shrink-unknown'
        other = put(stage / (RECEIPT + '.old'), b'unrelated')
        with self.assertRaises(ValueError):
            transfer.shrink(self.output)
        self.assertEqual(other.read_bytes(), b'unrelated')
        self.assertFalse((self.src / RECEIPT).exists())

    def test_upgrade_usb(self):
        self.legacy()
        (self.usb / 'app').mkdir(parents=True)
        transfer.local(self.output, self.usb)
        (self.dest / RECEIPT).unlink()  # manual install or interrupted transfer
        other = put(self.dest / 'sp02/L9/plain/a.upk', b'defg')
        save = put(self.dest / 'save/slot', b'save')
        transfer.shrink(self.output)
        self.assertEqual(transfer.local(self.output, self.usb)['bytes'], 0)
        self.assertFalse((self.dest / 'sp01b/E1/plain/a.upk').exists())
        self.assertFalse((self.dest / 'sp02/L0/plain/a.upk').exists())
        self.assertEqual(transfer.verified_output(self.dest), verify(self.src))
        self.assertEqual(other.read_bytes(), b'defg')
        self.assertEqual(save.read_bytes(), b'save')

    def test_upgrade_partial(self):
        self.legacy()
        (self.usb / 'app').mkdir(parents=True)
        transfer.local(self.output, self.usb)
        for name in ('sp02/E2/plain/a.upk', 'sp02/L0/plain/a.upk'):
            (self.src / name).unlink()
        publish(self.src)
        transfer.local(self.output, self.usb)
        self.assertFalse((self.dest / 'sp01b/E1/plain/a.upk').exists())
        for name in ('sp02/E2/plain/a.upk', 'sp02/L0/plain/a.upk'):
            self.assertEqual((self.dest / name).read_bytes(), b'defg')

    def test_upgrade_changed(self):
        self.legacy()
        (self.usb / 'app').mkdir(parents=True)
        transfer.local(self.output, self.usb)
        transfer.shrink(self.output)
        unique = put(self.dest / 'sp02/L0/plain/a.upk', b'defX')
        with self.assertRaisesRegex(ValueError, 'SHA-256.*sp02/L0/plain/a.upk.*verify.*cook'):
            transfer.local(self.output, self.usb)
        self.assertEqual(unique.read_bytes(), b'defX')
        self.assertEqual(len(json.loads((self.dest / MANIFEST).read_bytes())['files']), 4)
        unique.write_bytes(b'defg')
        transfer.local(self.output, self.usb)
        self.assertFalse(unique.exists())

    def test_upgrade_ftp(self):
        self.legacy()
        prefix = 'ux0:/data/MirrorsEdge/'
        with socketserver.TCPServer(('127.0.0.1', 0), Handler) as server:
            server.files, server.writes = {}, []
            address = '%s:%d' % server.server_address
            thread = threading.Thread(target=server.serve_forever, args=(.03,))
            thread.start()
            try:
                transfer.ftp(self.output, address)
                transfer.shrink(self.output)
                keeper = prefix + 'sp01b/E3/plain/a.upk'
                duplicate = prefix + 'sp01b/E1/plain/a.upk'
                server.files[keeper] = b'abX'  # same size and valid receipt
                with self.assertRaisesRegex(ValueError, 'SHA-256.*sp01b/E3/plain/a.upk.*verify.*cook'):
                    transfer.ftp(self.output, address)
                self.assertEqual(server.files[duplicate], b'abc')
                server.files[keeper] = b'abc'
                transfer.ftp(self.output, address)
                self.assertNotIn(duplicate, server.files)
                self.assertNotIn(prefix + 'sp02/L0/plain/a.upk', server.files)
                self.assertEqual(server.files[keeper], b'abc')
                self.assertEqual(server.files[prefix + RECEIPT], transfer.receipt(self.src, verify(self.src)))
            finally:
                server.shutdown()
                thread.join(2)

    def test_shrink_changed_or_cancelled(self):
        index = self.legacy()
        original = index.read_bytes()
        event = threading.Event()
        with self.assertRaises(InterruptedError):
            transfer.shrink(self.output, callback=lambda *_: event.set(), cancel_event=event)
        self.assertEqual(len(verify(self.src)), 4)

        first = next(iter(json.loads(original)['files']))

        def changed(i, *_):
            if i == 2:
                put(self.src / first, b'changed during verification')

        with self.assertRaisesRegex(ValueError, 'Changed'):
            transfer.shrink(self.output, callback=changed)
        self.assertEqual(index.read_bytes(), original)
        self.assertEqual(len(inventory(self.src)), 4)

    def test_shrink_unsafe(self):
        index = self.legacy()
        files = verify(self.src)
        for bad in ('sp01b/E3/save/a.upk', 'sp01b/E3/../a.upk', 'sp01b/e3/plain/a.upk'):
            edited = {**files, bad: files['sp01b/E3/plain/a.upk']}
            index.write_text(json.dumps({'files': edited}), encoding='utf-8')
            (self.src / RECEIPT).write_bytes(transfer.receipt(self.src, edited))
            with self.assertRaises(ValueError):
                transfer.shrink(self.output)
            self.assertEqual(inventory(self.src), files)

    def test_space_by_chapter(self):
        with patch.object(detect, 'free_space', return_value=100 * 10**9):
            base, part, full = [pipeline.cook(self.game, self.output, self.root, chapters=c, dry_run=True)
                                for c in ('base', 'sp02', 'all')]
        self.assertLess(base['required_bytes'], part['required_bytes'])
        self.assertLess(part['required_bytes'], full['required_bytes'])
        self.assertGreater(full['required_bytes'], 40 * 10**9)
        self.assertEqual((base['vita_bytes'], full['vita_bytes']), (4_000_000_000, 19_600_000_000))

    @patch.object(detect, 'free_space', lambda _: 100 * 10**9)
    def test_vdf(self):
        library = self.root / 'Library Two'
        game = retail(library / 'steamapps/common/MiRRors EdGe')
        steam = self.root / 'Steam'
        path = put(steam / 'steamapps/libraryfolders.vdf', (
            r'"LibraryFolders" { "0" { "path" "C:\\Games\\Steam" "apps" { "123" "456" }}'
            f' "1" {{ "path" "{library}" }} // comment\n "2" "/missing" }}').encode())
        self.assertEqual(detect.libraries(path), [Path(r'C:\Games\Steam'), library, Path('/missing')])
        self.assertEqual(list(detect.steam_games(steam)), [game])
        self.assertFalse(detect.libraries(self.root / 'absent'))
        report = detect.validate(game, self.output)
        self.assertTrue(report['ok'], report)
        self.assertEqual(report['voice_langs'], ['INT'])
        self.assertEqual(report['text_langs'], ['INT'])

    @patch.object(detect, 'free_space', lambda _: 100 * 10**9)
    def test_gog(self):
        codes = 'INT FRA DEU ESN ITA JPN POL POR CZE HUN RUS'.split()
        report = detect.validate(retail(self.game, codes), self.output)
        self.assertTrue(report['ok'], report)
        self.assertCountEqual(report['text_langs'], codes)
        self.assertCountEqual(report['voice_langs'], set(codes) - {'POR', 'CZE', 'HUN'})

    def test_version(self):
        put(self.game / 'TdGame/CookedPC/Core.u', package(licensee=44))
        r = detect.validate(self.game, self.output)
        self.assertFalse(r['ok'])
        self.assertIn('536, 44', str(r['errors']))

    def test_invalid(self):
        path = put(self.game / 'TdGame/CookedPC/Engine.u', package(tag=1))
        (self.game / 'TdGame/Movies/startupmovie.bik').unlink()
        (self.game / 'TdGame/Movies').rmdir()
        for lang in ('fr', 'en'):
            r = detect.validate(self.game, self.output, lang)
            self.assertFalse(r['ok'])
            self.assertIn('tag', str(r['errors']))
            self.assertIn('Movies', str(r['errors']))
        path.unlink()
        with patch('shutil.disk_usage') as space:
            space.return_value.free = 0
            errors = str(detect.validate(self.game, self.output)['errors'])
            self.assertIn('Engine.u', errors)
            self.assertIn('space', errors)

    @patch.object(detect, 'free_space', lambda _: 100 * 10**9)
    def test_plan(self):
        p = pipeline.cook(self.game, self.output, self.root, dry_run=True)
        self.assertIn('sp09', p['chapters'])
        self.assertFalse(self.output.exists())
        with self.assertRaises(ValueError):
            pipeline.cook(self.game, self.output, self.root, dry_run=True, voice_langs='FRA')
        with self.assertRaises(ValueError):
            pipeline.cook(self.game, self.output, self.root, dry_run=True, chapters='../outside')

    @patch.object(detect, 'free_space', lambda _: 100 * 10**9)
    def test_selection(self):
        retail(self.game, ['FRA', 'INT', 'POR', 'JPN'])
        plan = pipeline.cook(self.game, self.output, self.root, dry_run=True, text_langs='POR,FRA',
                             voice_langs='INT', chapters='SP03,sp03')
        self.assertEqual(plan['voice_langs'], ['INT'])
        self.assertEqual(plan['text_langs'], ['POR', 'FRA'])
        self.assertEqual(plan['chapters'], ['sp00', 'sp01a', 'sp01b', 'sp03'])
        with self.assertRaises(ValueError):
            pipeline.cook(self.game, self.output, self.root, dry_run=True, text_langs='JPN')
        with self.assertRaisesRegex(ValueError, 'Missing tools'):
            pipeline.cook(self.game, self.output, self.root)
        self.assertFalse(self.output.exists())

    def test_unselected_voice(self):
        report = detect.validate(retail(self.game, ['INT', 'FRA']), self.output)
        with self.assertRaisesRegex(ValueError, 'FRA'):
            pipeline.select(report, 'INT', 'INT,FRA', 'base', 'en')
        self.assertEqual(pipeline.select(report, 'FRA', 'INT', 'base', 'en')[1], ['INT'])

    def test_discovery(self):
        ea = retail(self.root / 'EA Games/Mirrors Edge')
        origin = retail(self.root / 'Origin Games/Mirrors Edge')
        with patch.object(Path, 'home', return_value=self.root):
            games = detect.find()
        self.assertEqual(games[ea], 'EA App')
        self.assertEqual(games[origin], 'Origin')
        self.assertEqual(games[self.game], 'GOG')

    def test_bundle(self):
        bundle = runpy.run_path(str(ROOT / 'tools/user_setup/hook-tools.user_setup.py'))
        resources = {Path(p).relative_to(ROOT).as_posix() for p, _ in bundle['datas']}
        self.assertTrue(all((ROOT / p).is_file() for p in resources))
        self.assertTrue({'tools/' + name + '.py' for name in pipeline.HELPERS} <= resources)
        self.assertFalse(any(Path(p).suffix in ('.upk', '.me1', '.bik', '.vpk') for p in resources))

    def test_volumes(self):
        volumes = self.root / 'Volumes'
        vita = volumes / 'Vita USB'
        (vita / 'app').mkdir(parents=True)
        (volumes / 'Unrelated').mkdir()
        with patch.object(transfer.sys, 'platform', 'darwin'), patch.object(
                transfer, 'Path', side_effect=lambda name: volumes if name == '/Volumes' else Path(name)):
            self.assertEqual(transfer.mounts(), [vita])
            (volumes / 'Second/data').mkdir(parents=True)
            with self.assertRaisesRegex(ValueError, 'USB'):
                transfer.local(self.output, 'auto')

    def test_usb(self):
        self.stage()
        for name in ('profile.sav', 'save/settings.sav', 'savedata/sub/slot'):
            put(self.dest / name, b'keep')
        private = self.usb / 'user/00/savedata/MEDGE0001'
        put(private / 'profile.sav', b'private')
        self.assertIn(private, transfer.snapshot(self.usb, self.dest))
        before = transfer.saves(self.dest)
        self.assertEqual(len(before), 3)
        info = transfer.local(self.output, self.usb)
        self.assertEqual(info['bytes'], 10)
        self.assertEqual(before, transfer.saves(self.dest))
        self.assertEqual((private / 'profile.sav').read_bytes(), b'private')
        self.assertEqual((self.dest / 'profile.sav').read_bytes(), b'keep')
        self.assertEqual((self.dest / 'save/settings.sav').read_bytes(), b'keep')
        self.assertTrue((self.dest / RECEIPT).is_file())
        self.assertEqual(verify(self.dest, exact=False), inventory(self.src))
        with self.assertRaises(ValueError):
            transfer.local(self.output, self.root / 'empty')
        self.assertEqual(transfer.local(self.output, self.root / 'export', usb=False)['bytes'], 10)

    def test_difference(self):
        self.stage()
        transfer.local(self.output, self.usb)
        with patch.object(transfer.card, 'copy_pack', side_effect=AssertionError('recopy')):
            self.assertEqual(transfer.local(self.output, self.usb)['bytes'], 0)
        put(self.dest / 'plain/a.upk', b'broken')
        self.assertEqual(transfer.local(self.output, self.usb)['bytes'], 6)
        self.assertEqual((self.dest / 'plain/a.upk').read_bytes(), b'abcdef')

    def test_disk_listing(self):
        scene = self.dest / 'sp00'
        put(scene / 'wall.vtex', b'wall')
        put(scene / '._wall.vtex', APPLEDOUBLE)
        put(scene / '._notes', b'keep')
        (scene / '.update-stuck').mkdir()
        (scene / '._folder').mkdir()
        self.assertEqual(tutorial.Disk(self.dest).listing('sp00'),
                         {'wall.vtex': 4, '._notes': 4, '.update-stuck': None, '._folder': None})

    def test_disk_cleanup(self):
        store = tutorial.Disk(self.dest)
        folder = 'sp00/.update-stuck'
        stage = self.dest / folder
        put(stage / 'old-wall.vtex')
        put(stage / '._old-wall.vtex', APPLEDOUBLE)
        put(stage / '._orphan', APPLEDOUBLE)
        # Some macOS filesystems silently discard AppleDouble at rmdir.
        # Require the directory to be empty before the system call.
        rmdir = Path.rmdir

        def empty(path):
            self.assertEqual(list(path.iterdir()), [])
            rmdir(path)

        try:
            with patch.object(Path, 'rmdir', empty):
                tutorial.cleanup(store, folder)
        except (ValueError, OSError) as exc:
            self.fail(str(exc))
        self.assertFalse(stage.exists())

    def test_disk_unexpected(self):
        folder = 'sp00/.update-stuck'
        stage = self.dest / folder
        backup = put(stage / 'old-wall.vtex')
        for name in ('notes.txt', '._notes', '._old-wall.vtex'):
            other = put(stage / name, b'keep')
            with self.assertRaises(ValueError):
                tutorial.cleanup(tutorial.Disk(self.dest), folder)
            self.assertTrue(backup.exists())
            self.assertEqual(other.read_bytes(), b'keep')
            other.unlink()

    def test_disk_resume(self):
        from test_user_setup_tutorial import build
        for name in ('menus/menus.meup', 'plain/a', 'sp01_z0/a', 'sp00/SP00.vsc',
                     'sp00/SP00.vsc.vsl', 'sp00/textures.vtp', 'sp00/wall.vtex'):
            put(self.src / name)
        publish(self.src)
        (self.usb / 'app').mkdir(parents=True)
        transfer.local(self.output, self.usb)
        scene = self.dest / 'sp00'
        stage = scene / '.update-stuck'
        put(scene / '._wall.vtex', APPLEDOUBLE)
        put(stage / 'old-wall.vtex')
        put(stage / 'old-._wall.vtex', APPLEDOUBLE)
        put(stage / '._old-._wall.vtex', APPLEDOUBLE)
        put(stage / '._orphan', APPLEDOUBLE)
        with patch.object(pipeline.tutorial_scene, 'inputs'), patch.object(pipeline.tutorial_scene, 'prepare'), \
                patch.object(pipeline, 'check_tools'), patch.object(recipe.Recipe, 'tutorial_scene', side_effect=build), \
                patch('sys.stdout', new_callable=io.StringIO) as log:
            code = app.main(['cook', '--tutorial-only', '--game', str(self.game), '--usb', str(self.usb), '--json'])
            self.assertEqual(code, 0, log.getvalue())
            self.assertFalse(list(scene.glob('.update-*')))
            self.assertEqual(app.main(['verify', '--output', str(self.usb), '--json']), 0, log.getvalue())
        self.assertTrue(list(scene.glob('Graph-*.vtex')))

    def test_disk_manifest(self):
        self.stage()
        expected = inventory(self.src)
        put(self.src / 'plain/._a.upk', APPLEDOUBLE)
        self.assertEqual(inventory(self.src), expected)
        self.assertEqual(verify(self.src), expected)
        put(self.src / 'plain/._notes', b'keep')
        with self.assertRaises(ValueError):
            verify(self.src)

    def test_disk_transfer(self):
        self.stage()
        before = put(self.dest / '._languages.txt', APPLEDOUBLE)
        save = put(self.dest / 'save/._slot', APPLEDOUBLE)
        copy = transfer.card.copy_pack

        def write(source, target, expected):
            copy(source, target, expected)
            put(target.with_name('._' + target.name), APPLEDOUBLE)

        with patch.object(sys, 'platform', 'darwin'), patch.object(transfer.card, 'copy_pack', write):
            transfer.local(self.output, self.usb)
        self.assertEqual(set(self.usb.rglob('._*')), {before, save})
        self.assertEqual(transfer.verified_output(self.dest), inventory(self.src))

    def test_desktop_files(self):
        self.stage()
        expected = verify(self.src)
        put(self.src / 'plain/Thumbs.db')
        self.assertEqual(publish(self.src), expected)
        put(self.src / '.DS_Store')
        metadata = self.dest / 'save/.DS_Store'
        transfer.local(self.output, self.usb, callback=lambda *_: put(metadata))
        self.assertEqual(verify(self.dest, exact=False), expected)
        self.assertFalse((self.dest / 'plain/Thumbs.db').exists())
        self.assertFalse((self.dest / '.DS_Store').exists())
        put(self.src / 'extra.upk')
        with self.assertRaises(ValueError):
            verify(self.src)

    def test_build_receipt(self):
        self.stage()
        for expected in (10, 0):
            stamp = put(self.dest / 'build.receipt')
            self.assertEqual(transfer.local(self.output, self.usb)['bytes'], expected)
            self.assertFalse(stamp.exists())
            self.assertTrue((self.dest / RECEIPT).is_file())
        save = put(self.dest / 'save/slot', b'keep')
        (self.dest / 'build.receipt').symlink_to(save)
        with self.assertRaises(ValueError):
            transfer.local(self.output, self.usb)
        self.assertEqual(save.read_bytes(), b'keep')

    def test_readback(self):
        self.stage()
        copy = transfer.card.copy_pack

        def damaged(source, target, expected):
            copy(source, target, expected)
            if target.name == 'a.upk':
                target.write_bytes(b'broken')

        with patch.object(transfer.card, 'copy_pack', damaged):
            with self.assertRaisesRegex(ValueError, 'SHA-256'):
                transfer.local(self.output, self.usb)
        self.assertFalse((self.dest / RECEIPT).exists())

    def test_part(self):
        self.stage()
        part = put(self.dest / 'plain/a.upk.part', b'abc')
        self.assertEqual(transfer.local(self.output, self.usb)['bytes'], 7)
        self.assertFalse(part.exists())
        self.assertEqual((self.dest / 'plain/a.upk').read_bytes(), b'abcdef')

    def test_profile(self):
        self.stage()
        target = put(self.dest / 'profile.sav', b'keep')
        put(self.src / 'profile.sav', b'overwrite')
        with self.assertRaises(ValueError):
            publish(self.src)
            transfer.local(self.output, self.usb)
        self.assertEqual(target.read_bytes(), b'keep')

    def test_save_link_and_change(self):
        self.stage()
        target = put(self.dest / 'save/settings.sav', b'keep')
        part = self.dest / 'languages.txt.part'
        os.link(target, part)
        with self.assertRaises(ValueError):
            transfer.local(self.output, self.usb)
        self.assertEqual(target.read_bytes(), b'keep')
        part.unlink()
        with self.assertRaisesRegex(ValueError, 'sauvegarde'):
            transfer.local(self.output, self.usb, callback=lambda *_: target.write_bytes(b'changed elsewhere'))
        self.assertFalse((self.dest / RECEIPT).exists())

    def test_unsafe(self):
        self.stage()
        for name in ('../savedata', 'plain/SETTINGS.SAV', 'save/a', 'savedata/x',
                     'x\\..\\profile.sav', 'C:/save', '/x', 'profile.sav.', 'a.part'):
            with self.subTest(name=name), self.assertRaises(ValueError):
                put(self.src / MANIFEST, json.dumps({'files': {name: '0' * 64}}).encode())
                transfer.local(self.output, self.usb)
        publish(self.src)
        target = put(self.root / 'outside/a.upk', b'keep')
        self.dest.mkdir(parents=True)
        (self.dest / 'plain').symlink_to(target.parent, target_is_directory=True)
        with self.assertRaises(ValueError):
            transfer.local(self.output, self.usb)
        self.assertEqual(target.read_bytes(), b'keep')

    def test_cli(self):
        self.stage()
        for lang in ('fr', 'en'):
            for action in ('detect', 'plan', 'verify'):
                argv = ['--cli', action, '--output', self.output, '--lang', lang, '--json']
                if action != 'verify':
                    argv += ['--game', self.game, '--chapters', 'base']
                run = subprocess.run([sys.executable, '-S', '-m', 'tools.user_setup', *argv],
                                     cwd=ROOT, capture_output=True, text=True, env=dict(os.environ, DISPLAY=''))
                self.assertEqual(run.returncode, 0, run.stderr + run.stdout)
                result = json.loads(run.stdout)
                self.assertTrue(result['ok'])
                self.assertEqual(result['message'], 'Succès' if lang == 'fr' else 'Success')
        put(self.src / 'languages.txt', b'bad')
        with self.assertRaises(ValueError):
            verify(self.src)

    def test_headless(self):
        command = [sys.executable, '-S', '-c',
                   "import sys; sys.modules['tkinter']=None; from tools.user_setup.app import main; sys.exit(main([]))"]
        run = subprocess.run(command, cwd=ROOT, capture_output=True, text=True)
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertIn('detect', run.stdout)
        run = subprocess.run([sys.executable, '-m', 'tools.user_setup', 'cook', '--dry-run', '--chapters', 'base',
                              '--game', self.game, '--output', self.output, '--json'],
                             cwd=ROOT, capture_output=True, text=True)
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertTrue(json.loads(run.stdout)['ok'])
        self.assertFalse(self.output.exists())

    def test_default_language(self):
        for args, language in (([], 'en'), (['--lang', 'fr'], 'fr')):
            with patch.object(app, 'gui', return_value=True) as gui:
                self.assertEqual(app.main(args), 0)
                self.assertEqual(gui.call_args.args[0].lang, language)

    def test_output_home(self):
        self.stage()
        env = dict(os.environ, HOME=str(self.root), USERPROFILE=str(self.root))
        with patch.dict(os.environ, env), patch.object(detect, 'free_space', return_value=1 << 40) as space:
            detect.validate(self.game, '~/ux0_data_ready')
            space.assert_called_once_with(self.output)
            self.assertEqual(transfer.local('~/ux0_data_ready', self.usb)['bytes'], 10)
        run = subprocess.run([sys.executable, '-m', 'tools.user_setup', 'verify', '--output',
                              '~/ux0_data_ready', '--json'], cwd=ROOT, env=env, capture_output=True, text=True)
        self.assertEqual(run.returncode, 0, run.stderr + run.stdout)
        self.assertEqual(json.loads(run.stdout)['message'], 'Success')

    def fake_tools(self, slow=False):
        from tools.user_setup.recipe import PROGRAMS, SCRIPTS, TUTORIAL, MENU
        cooked = self.game / 'TdGame/CookedPC'
        for name in SCRIPTS + ['TdSharedContent', 'TdSpContent', 'IpDrv', 'Fp', 'TdMenuContent']:
            put(cooked / (name + '.u'), package())
        for name in TUTORIAL:
            put(cooked / 'Maps/SP00' / (name + '.me1'), package())
        for name in MENU:
            put(cooked / 'UI' / (name + '.upk'), package())
        for name in ('Audio/int/A_VO_SP_Static', 'EngineFonts', 'EngineResources', 'Audio/A_HUD'):
            put(cooked / (name + '.upk'), package())
        for i in range(21):
            put(cooked / f'Maps/Menu/TdMainMenu_Audio{i}.me1', package())
        tools = self.root / 'cook tools'
        put(tools / 'generated/collision_revision.h', b'#define AMR_COLLISION_REVISION "' + b'0' * 64 + b'"')
        if os.name == 'nt':
            # Windows needs native launchers for scripts invoked by the helpers.
            from pip._vendor.distlib.scripts import ScriptMaker
            maker = ScriptMaker(str(self.root), str(tools))
            put(tools / 'lzo2.dll')
            self.enterContext(patch('me_unpack.decoder'))  # fixtures are uncompressed
        for program in PROGRAMS:
            script = 'import time\ntime.sleep(15)\n' if slow and program == 'amr_body_cook' else FAKE
            if os.name == 'nt':
                put(self.root / program, ('#!python\n' + script).encode())
                maker.make(program)
            else:
                put(tools / program, (f'#!{sys.executable}\n' + script).encode()).chmod(0o755)
        return tools

    def test_cook(self):
        tools = self.fake_tools()
        run = pipeline.Runner.__call__
        steps = []

        def synthetic(runner, name, *args, **kwargs):
            # Retail graph discovery and the retail completeness oracle require
            # authored maps. Simulate only those boundaries, run every converter.
            if name == 'me_sp01_graph':
                put(args[1] / 'plain/level.upk', package())
                return
            if name == 'me_chapter_table':
                put(args[-1], b'chapter\tSP02\tExample\tExample_p\t1\n')
                return
            if name == 'me_campaign_survey':
                self.assertEqual(args[-2:], ('--jobs', '1'))
                put(args[1] / 'chapters.tsv', b'chapter\tSP02\tExample\tExample_p\t1\nlive\t0\n')
                put(args[1] / 'Example_p/plain/Example_p.upk', package())
                put(args[1] / 'Example_p/texture-views/view')
                return
            if name == 'deploy/recipes/complete':
                self.assertIn('INT', args)
                self.assertTrue((runner.work / 'out/sp00/source-map.csv').is_file())
                return
            run(runner, name, *args, **kwargs)

        with patch.object(pipeline.Runner, '__call__', synthetic):
            result = pipeline.cook(self.game, self.output, tools, chapters='sp02',
                                   callback=lambda *args: steps.append(args))
        self.assertEqual(steps[-1][-1], 100)
        self.assertEqual(result['chapters'], ['sp00', 'sp01a', 'sp01b', 'sp02'])
        files = verify(self.src)
        self.assertEqual(len(files), result['files'])
        self.assertIn(EDGE_STAND, files)
        self.assertIn(TRAINING_STAND, files)
        self.assertEqual(files[TRAINING_STAND], hashlib.sha256((self.src / EDGE_STAND).read_bytes()).hexdigest())
        self.assertIn('sp02/E0/plain/shared.upk', files)
        self.assertFalse((self.src / 'sp02/L0/plain/shared.upk').exists())
        # The Windows and macOS player archives must publish the same bytes.
        expected = b'INT\r\n' if sys.platform in ('darwin', 'win32') else b'INT\n'
        self.assertEqual((self.src / 'languages.txt').read_bytes(), expected)
        self.assertEqual((self.src / 'plain/Core.upk').read_bytes(), package())
        self.assertEqual({p.name for p in (self.src / 'menus/city').iterdir()},
                         {'TdMainMenu.vsc', 'TdMainMenu.vsc.vsl', 'tile.vtex'})
        self.assertFalse(any(n.endswith(('.csv', 'material-graph.tsv', 'report.txt', '.sha256', 'sp01-characters.txt'))
                             or Path(n).name.startswith('cast-') for n in files))
        for name in ('audio/INT/audio.vap', 'sp01b/levels.vlp', 'sp01_z0/audio/INT/audio.vst',
                     'sp01_z0/plain/Arriving.amb', 'sp00/characters/marks.tsv', 'particles/looks.tsv', 'films/films.tsv',
                     'menus/me-boot.id', 'films/startupmovie.mp4', 'sp02/chapter.tsv', 'sp02/levels.vlp'):
            self.assertIn(name, files)
        with self.assertRaises(ValueError):
            pipeline.cook(self.game, self.output, tools)
        put(self.src / 'sp01b/levels.vlp', b'bad')
        with self.assertRaisesRegex(ValueError, 'SHA-256'):
            verify(self.src)

    def test_edge_int_only(self):
        # All three Edge boots (first zone, arriving collisions, second scene)
        # must work with just the base texts, independent of the audio loop.
        source = (ROOT / 'tools/me_sp01_cook.cpp').read_text(encoding='utf-8')
        calls = [line.strip() for line in source.splitlines() if 'sp01::boot(rt, data.string(), plain,' in line]
        self.assertCountEqual(calls, [f'sp01::boot(rt, data.string(), plain, {zone}, "INT");'
                                      for zone in ('first', 'last', 'last')])

    def test_edge_bodies(self):
        run = pipeline.Runner(self.root, self.fake_tools(), None)
        recipe = pipeline.Recipe(run, self.game, ['INT'], ['INT'], {})
        recipe.prepare()
        original = pipeline.Runner.__call__

        def edge(runner, name, *args, **kwargs):
            if name == 'me_sp01_graph':
                return
            if name == 'amr_body_cook':
                self.assertEqual(args[-2:], ('--pack-id', 'controlled'))
            if name == 'me_stream_pack':
                first = recipe.out / 'sp01_z0'
                initial = set((first / 'zone0.levels').read_text(encoding='ascii').split())
                last = set((first / 'zone2.levels').read_text(encoding='ascii').split())
                self.assertEqual(last - initial, {'Arriving'})
                packages = {p.stem for p in (first / 'plain').glob('*.upk')}
                self.assertTrue(initial | last <= packages)
                self.assertEqual({p.stem for p in (first / 'plain').glob('*.amb')}, packages)
            original(runner, name, *args, **kwargs)

        with patch.object(pipeline.Runner, '__call__', edge):
            recipe.edge()
        self.assertEqual((recipe.out / 'sp01_z0/plain/me-boot.id').read_bytes(), b'controlled\n')

    @patch.object(detect, 'free_space', lambda _: 100 * 10**9)
    def test_cancel(self):
        tools = self.fake_tools(slow=True)
        event = threading.Event()
        timer = threading.Timer(.4, event.set)
        timer.start()
        self.addCleanup(timer.cancel)
        with self.assertRaises(InterruptedError):
            pipeline.cook(self.game, self.output, tools, cancel_event=event)
        timer.join()
        self.assertEqual(list(self.output.iterdir()), [])

    def test_vpk(self):
        path = put(self.root / 'bad.vpk', b'not a zip')
        with patch.object(transfer, 'Vita') as connect:
            for entry in (None, 'eboot.bin', 'sce_sys/param.sfo'):
                if entry:
                    with zipfile.ZipFile(path, 'w') as archive:
                        archive.writestr(entry, b'test')
                with self.subTest(entry=entry), self.assertRaises(ValueError):
                    transfer.ftp(None, 'localhost', path)
            for metadata in (b'metadata', sfo(b'OTHER0001'), sfo(b'medge0001'), sfo(b'MEDGE0001X'),
                             sfo(key=b'OTHER_ID'), sfo(fmt=0x404), sfo()[:-1]):
                with zipfile.ZipFile(path, 'w') as archive:
                    archive.writestr('eboot.bin', b'program')
                    archive.writestr('sce_sys/param.sfo', metadata)
                with self.subTest(metadata=metadata), self.assertRaises(ValueError):
                    transfer.ftp(None, 'localhost', path)
            connect.assert_not_called()

    def test_ftp_delete_replies(self):
        with patch.object(transfer.Vita, 'connect'):
            vita = transfer.Vita(dict(data='ux0:'))
        with patch.object(vita, 'ftp', create=True) as ftp:
            for status in ('200', '226', '250'):
                ftp.voidcmd.return_value = status + ' File deleted.'
                vita.remove('data/file')
                ftp.voidcmd.assert_called_with('DELE ux0:/data/file')
            ftp.voidcmd.return_value = '213 42'
            with self.assertRaises(transfer.ftplib.error_reply):
                vita.remove('data/file')

    def test_ftp(self):
        self.stage()
        with socketserver.TCPServer(('127.0.0.1', 0), Handler) as server:
            server.files = {'ux0:/data/MirrorsEdge/plain/a.upk.part': b'abc', 'ux0:/data/MirrorsEdge/save/profile.sav': b'keep'}
            stamp = 'ux0:/data/MirrorsEdge/build.receipt'
            server.files[stamp] = b'old'
            put(self.src / 'plain/.DS_Store')
            server.writes = []
            address = '%s:%d' % server.server_address
            thread = threading.Thread(target=server.serve_forever, args=(.03,))
            thread.start()
            try:
                self.assertEqual(transfer.ftp(self.output, address)['bytes'], 7)
                self.assertNotIn(stamp, server.files)
                self.assertNotIn('ux0:/data/MirrorsEdge/plain/.DS_Store', server.files)
                self.assertEqual(server.writes[-1], 'ux0:/data/MirrorsEdge/' + RECEIPT)
                self.assertEqual(server.files['ux0:/data/MirrorsEdge/plain/a.upk'], b'abcdef')
                server.writes.clear()
                server.files[stamp] = b'old'
                self.assertEqual(transfer.ftp(self.output, address)['bytes'], 0)
                self.assertNotIn(stamp, server.files)
                self.assertEqual(server.writes, [])
                server.files['ux0:/data/MirrorsEdge/plain/a.upk'] = b'cut'
                self.assertEqual(transfer.ftp(self.output, address)['bytes'], 6)
                put(self.src / 'plain/a.upk', b'update')
                publish(self.src)
                self.assertEqual(transfer.ftp(self.output, address)['bytes'], 6)
                self.assertEqual(server.files['ux0:/data/MirrorsEdge/plain/a.upk'], b'update')
                vpk = self.root / 'test.vpk'
                with zipfile.ZipFile(vpk, 'w') as archive:
                    archive.writestr('eboot.bin', b'program')
                    archive.writestr('sce_sys/param.sfo', sfo())
                server.files[stamp] = b'unchanged'
                self.assertEqual(transfer.ftp(None, address, vpk)['bytes'], vpk.stat().st_size)
                self.assertEqual(server.files['ux0:/me_vita.vpk'], vpk.read_bytes())
                self.assertEqual(server.files[stamp], b'unchanged')
                self.assertEqual(server.files['ux0:/data/MirrorsEdge/save/profile.sav'], b'keep')
            finally:
                server.shutdown()
                thread.join(2)
                self.assertFalse(thread.is_alive())


class Handler(socketserver.StreamRequestHandler):
    """Loopback sockets with an in-memory disk and optional VitaShell replies."""
    def handle(self):
        files = self.server.files
        shell = getattr(self.server, 'shell', False)
        reply = lambda line: self.wfile.write((line + '\r\n').encode())
        reply('220 ready')
        offset = 0
        for line in self.rfile:
            op, _, arg = line.decode().strip().partition(' ')
            cut = getattr(self.server, 'cut', None) == (op, arg.rsplit('/', 1)[-1])
            if cut:
                self.server.cut = None
            if op == 'USER':
                reply('331 need pass' if shell else '230 ok')
            elif op == 'PASS':
                reply('230 ok')
            elif op == 'TYPE':
                reply('200 ok')
            elif op == 'SIZE':
                reply(f'213 {len(files[arg])}' if arg in files else '550 absent')
            elif op == 'PASV':
                listener = socket.create_server(('127.0.0.1', 0))
                listener.settimeout(4)
                hi, lo = divmod(listener.getsockname()[1], 256)
                reply(f'227 (127,0,0,1,{hi},{lo})')
            elif op == 'REST':
                offset = int(arg)
                reply('350 ok')
            elif op in ('STOR', 'RETR', 'LIST'):
                reply('150 data')
                with listener, listener.accept()[0] as stream:
                    if op == 'LIST':
                        # libftpvita 77a1d39 tests path+1, falling back to
                        # the current directory (devices) for a bare ux0:.
                        prefix = arg.strip('/') + '/' if not shell or arg.startswith('/') else ''
                        rows = {}
                        for path in [*files, *getattr(self.server, 'dirs', ())]:
                            if path.startswith(prefix):
                                child, sep, _ = path[len(prefix):].partition('/')
                                directory = sep or path not in files
                                rows[child] = ('d' if directory else '-', len(files.get(path, b'')))
                        for name, (kind, size) in rows.items():
                            stream.sendall(f'{kind}rw-r--r-- 1 ftp ftp {size} Jan 01 00:00 {name}\r\n'.encode())
                    elif op == 'STOR':
                        with stream.makefile('rb') as data:
                            chunk = data.read()
                            files[arg] = files.get(arg, b'')[:offset] + (chunk[:len(chunk) // 2] if cut else chunk)
                            if cut:
                                return
                    else:
                        stream.sendall(files[arg])
                offset = 0
                reply('226 done')
            elif op == 'RNFR':
                old = arg
                reply('350 ok')
            elif op == 'RNTO':
                if shell and arg in files:
                    reply('550 Error renaming the file.')
                    reply('226 Rename completed.')
                    continue
                self.server.writes.append(arg)
                files[arg] = files.pop(old)
                if cut:
                    return
                reply('226 Rename completed.' if shell else '250 ok')
            elif op == 'DELE':
                if arg not in files:
                    reply('550 Could not')
                    continue
                del files[arg]
                if cut:
                    return
                reply('226 File deleted.' if shell else '250 ok')
            elif op == 'MKD':
                if hasattr(self.server, 'dirs'):
                    self.server.dirs.add(arg)
                reply('257 created')
            elif op == 'RMD':
                self.server.dirs.remove(arg)
                reply('250 ok')
            else:
                reply('502 Sorry, command not implemented.' if shell else '200 ok')


FAKE = """
import os, sys
from pathlib import Path
prog = Path(sys.argv[0]).stem
a = sys.argv[1:]
assert os.environ['JOBS'] == '1'
def put(path):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(b'AMB1' + bytes(4) + b'0' * 64 if path.suffix == '.amb' else b'controlled')
if prog == 'amr_body_cook':
    for path in Path(a[1]).glob('*.upk'):
        put(path.with_suffix('.amb'))
elif prog == 'me_cook_collision' and a[0] != 'title':
    import hashlib
    put(Path(a[1]) / 'test.alc')
    row = '0' * 128
    key = hashlib.sha256(('ME-ALC-SAMPLES-1:' + '0' * 64 + row).encode()).hexdigest()
    Path(os.environ['ME_ALC_SEED_OUT']).write_bytes((row + key).encode())
elif prog == 'me_cook_scene':
    put(Path(a[2]) / 'SP00.vsc')
    for name in ('source-map.csv', 'material-graph.tsv', 'report.txt', 'scene.sha256', 'sp01-characters.txt'):
        put(Path(a[2]) / name)
elif prog == 'me_cook_particles':
    put(Path(a[2]) / 'looks.tsv')
elif prog == 'me_cook_audio':
    code = 'INT' if '--menus' in a else a[a.index('--lang')+1]
    put(Path(a[1]) / code / 'audio.vap')
elif prog == 'me_cook_captions':
    put(Path(a[3]) / 'audio.vst')
elif prog == 'me_cook_characters' and a[0] == '--cast':
    put(Path(a[-1]) / 'cast.tsv')
elif prog == 'me_cook_characters' and a[0] == '--sp01':
    put(Path(a[-1]) / 'celeste-stand.van')
elif prog == 'me_cook_characters' and a[0] == '--marks':
    put(Path(a[2]) / 'marks.tsv')
elif prog == 'me_sp01_cook':
    if '--zone' in a:
        first = Path(a[1]) / 'sp01_z0'
        for name in ('me-boot.id', 'First.upk', 'First.amb', 'Arriving.upk'):
            put(first / 'plain' / name)
        (first / 'zone0.levels').write_bytes(b'First')
        (first / 'zone2.levels').write_bytes(b'First Arriving')
        put(Path(a[1]) / 'sp01_z2/zone2.levels')
    elif '--backdrop' in a:
        for name in ('TdMainMenu.vsc', 'TdMainMenu.vsc.vsl', 'tile.vtex', 'extra.bin', 'materials.tsv'):
            put(Path(a[1]) / 'tdmainmenu/E0/scene' / name)
    else:
        chapter = a[a.index('--chapter')+1]
        if chapter == 'sp02':
            assert a[a.index('--set')+1] == 'E0,L0'
            for zone in ('E0', 'L0'):
                put(Path(a[1]) / chapter / zone / 'plain/shared.upk')
        put(Path(a[1]) / chapter / 'E0/zone.levels')
elif prog == 'me_stream_cook':
    if a[0] == '--chapters':
        a = a[2:]
    put(Path(a[2]) / 'levels.reach')
elif prog == 'me_stream_pack':
    if a[0] == '--chapters':
        a = a[2:]
    if not a[0].startswith('--'):
        put(a[2])
elif prog == 'ffprobe':
    print('{"streams":[{"codec_type":"video","duration":"2","r_frame_rate":"30/1","codec_name":"h264",'
          '"profile":"Main","level":31,"width":960,"height":544,"pix_fmt":"yuv420p","nb_frames":"60","nb_read_packets":"60"}]}')
elif prog == 'ffmpeg':
    put(a[-1])
"""

if __name__ == '__main__':
    unittest.main()
