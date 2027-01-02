"""Tutorial updater acceptance tests. The FTP server only listens on loopback."""
from contextlib import contextmanager, redirect_stdout
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import socketserver
import stat
import struct
import tempfile
import threading
import unittest
from unittest.mock import patch

from test_user_setup import Handler, put, package, retail, app, pipeline, transfer, manifest, recipe
from tools.user_setup import tutorial as t, tutorial_scene as scene
from tools.user_setup.manifest import MANIFEST, RECEIPT
from collision_cook_format import cache_hash

GRAPH = 'Graph-' + 'a' * 64 + '.vtex'
PREFIX = 'ux0:/data/MirrorsEdge/'


def build(stage):
    names = [GRAPH, 'Beast-0.vtex']
    strings = b''.join(n.encode() + b'\0' for n in names)
    data = bytearray(108)
    struct.pack_into('<4sHH', data, 0, b'VSC1', 3, 96)
    struct.pack_into('<I', data, 28, 3)
    struct.pack_into('<III', data, 72, 96, 108, len(strings))
    struct.pack_into('<III', data, 96, 0, len(GRAPH) + 1, 0)
    data += strings
    put(stage / scene.SCENE, data)
    put(stage / scene.LOD, b'VSL2\2\0\0\0' + hashlib.sha256(data).digest() + bytes(16))
    put(stage / scene.VIEWS, b'camera')
    index = bytearray()
    for i, name in enumerate(names):
        put(stage / name, b'picture')
        index += struct.pack('<IIIIHHBBBB', 1, i * 16, 16, 7, 4, 4, 1, 1, 0, 1)
    index += struct.pack('<QII', 0, 32, 32)
    header = struct.pack('<4sIQ', b'VTP1', 2, cache_hash(strings))
    header += struct.pack('<Q4I', 0, 136, 0, 0, 0) + struct.pack('<Q4I', 0, 136, 32, 32, 1)
    put(stage / scene.PACK, header + struct.pack('<Q', cache_hash(header + index)) + index + bytes(32))
    put(stage / 'materials.tsv', f'material\tflags\ttexture\trule\nwall\t0\t{GRAPH}\tgraph DiffuseColor: test\n'.encode())


def snapshot(root):
    return {p.relative_to(root).as_posix(): p.read_bytes() for p in root.rglob('*') if p.is_file()}


@contextmanager
def server(files, cut=None):
    with socketserver.TCPServer(('127.0.0.1', 0), Handler) as ftp:
        ftp.shell = True
        ftp.cut = cut
        ftp.files = {PREFIX + n: data for n, data in files.items()}
        ftp.dirs = set()
        ftp.writes = []
        thread = threading.Thread(target=ftp.serve_forever, args=(.03,))
        thread.start()
        try:
            yield ftp, '%s:%d' % ftp.server_address
        finally:
            ftp.shutdown()
            thread.join()


class Cut(BaseException):
    """Simulate a stopped process, bypassing normal exception rollback."""


class Tutorial(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        self.game = retail(self.root / 'game')
        self.output = self.root / 'copie été'
        self.folder = self.output / 'data/MirrorsEdge'
        self.stage = self.root / 'scene'
        build(self.stage)
        self.hashes = scene.verify_scene(self.stage, 'en')
        self.store = t.Disk(self.folder)
        for name in ['plain/Core.upk', 'menus/menus.meup', 'sp01_z0/zone0.levels', 'films/a', 'audio/b',
                     'sp00/characters/celeste-stand.van', 'sp00/collision/c', 'sp00/obsolete.vtex',
                     'sp00/Beast-0.vtex', 'sp00/SP00.vsc', 'sp00/SP00.vsc.vsl', 'sp00/textures.vtp',
                     *(f'sp0{i}/other' for i in range(1, 10))]:
            put(self.folder / name, name.encode())
        for zone in ('E2', 'L0'):
            put(self.folder / f'sp02/{zone}/plain/a.upk', b'same')
        files = manifest.inventory(self.folder)
        manifest.write_manifest(self.folder, files)
        put(self.folder / RECEIPT, transfer.receipt(self.folder, files))
        for name in ('save/profile.sav', 'save/settings.sav', 'cooked.rev', 'my.flag', 'sp00/test.flag'):
            put(self.folder / name, name.encode())
        self.before = snapshot(self.folder)
        self.tools = self.root / 'tools'
        for name in scene.PROGRAMS:
            put(pipeline.Runner(self.root, self.tools, None).binary(name))
        put(self.tools / 'lzo2.dll')
        self.enterContext(patch('me_unpack.decoder'))
        cooked = self.game / 'TdGame/CookedPC'
        for name in recipe.SCRIPTS + ['TdSpContent', 'TdSharedContent']:
            put(cooked / (name + '.u'), package())
        for name in recipe.TUTORIAL:
            put(cooked / 'Maps/SP00' / (name + '.me1'), package())
        put(cooked / 'Maps/SP09/unrelated.upk')
        (self.game / 'TdGame/Movies/startupmovie.bik').unlink()

    def update(self, check=lambda: None):
        return t.publish(self.store, self.stage, self.hashes, check, 'en')

    def cli(self, *args, status=0):
        with redirect_stdout(io.StringIO()) as out:
            code = app.main([*map(str, args), '--game', str(self.game), '--output', str(self.output),
                             '--tools-dir', str(self.tools), '--json'])
        self.assertEqual(code, status, out.getvalue())
        return json.loads(out.getvalue())

    def fake(self, runner, name, *args):
        if name == 'me_cook_scene':
            self.assertFalse((runner.work / 'data/game/TdGame/Movies').exists())
            self.assertFalse((runner.work / 'data/game/TdGame/CookedPC/Maps/SP09').exists())
            shutil.copytree(self.stage, args[-1])

    def test_tutorial_complete(self):
        self.update()
        after = snapshot(self.folder)
        for n in self.before:
            if not t.owned(n):
                self.assertEqual(self.before[n], after[n], n)
        self.assertNotIn('sp00/obsolete.vtex', after)
        self.assertNotIn('sp00/materials.tsv', after)
        for n in self.hashes:
            self.assertEqual(after['sp00/' + n], (self.stage / n).read_bytes())
        stage = self.folder / 'sp00'
        scene.verify_pack(stage, scene.texture_names((stage / scene.SCENE).read_bytes()))
        self.assertGreaterEqual((stage / scene.PACK).stat().st_mtime_ns,
                                max(p.stat().st_mtime_ns for p in stage.glob('*.vtex')))
        self.assertFalse(list(stage.glob('.update-*')))

    def test_tutorial_manifest(self):
        self.update()
        after = snapshot(self.folder)
        index = json.loads(after[MANIFEST])
        self.assertNotEqual(self.before[MANIFEST], after[MANIFEST])
        self.assertNotEqual(self.before[RECEIPT], after[RECEIPT])
        self.assertNotIn('sp00/obsolete.vtex', index['files'])
        for n, sha in self.hashes.items():
            self.assertEqual(index['files'].get('sp00/' + n), sha)
            self.assertEqual(index['sizes']['sp00/' + n], len(after['sp00/' + n]))
        self.assertTrue(self.cli('verify')['ok'])
        self.assertEqual(self.cli('shrink')['files'], 1)
        self.assertTrue(self.cli('verify')['ok'])
        self.assertEqual(json.loads((self.folder / MANIFEST).read_bytes())['sizes'], index['sizes'])

    def test_tutorial_invalid_manifest(self):
        with patch.object(pipeline.Runner, '__call__', autospec=True, side_effect=self.fake):
            for raw in (b'', b'{"files":', b'\xff', b'{"files":[]}'):
                put(self.folder / MANIFEST, raw)
                before = snapshot(self.folder)
                for lang, word in (('fr', 'endommagé'), ('en', 'damaged')):
                    for action in (('cook', '--tutorial-only'), ('verify',)):
                        error = self.cli(*action, '--lang', lang, status=1)['error']
                        self.assertIn(MANIFEST, error)
                        self.assertIn(word, error)
                        self.assertEqual(snapshot(self.folder), before)

    def test_tutorial_invalid_receipt(self):
        put(self.folder / RECEIPT, b'wrong')
        before = snapshot(self.folder)
        with self.assertRaisesRegex(ValueError, 'Invalid transfer receipt'):
            self.update()
        self.assertEqual(snapshot(self.folder), before)

    def test_tutorial_ftp_invalid_manifest(self):
        card = dict(self.before)
        card[MANIFEST] = b''
        with server(card) as (ftp, address), patch.object(pipeline.Runner, '__call__', autospec=True, side_effect=self.fake):
            for action in (('cook', '--tutorial-only'), ('transfer',)):
                error = self.cli(*action, '--ftp', address, '--lang', 'fr', status=1)['error']
                self.assertIn(MANIFEST, error)
                self.assertIn('endommagé', error)
                self.assertEqual(ftp.files, {PREFIX + k: v for k, v in card.items()})
                self.assertFalse(ftp.writes)

    def test_tutorial_pending_shrink(self):
        put(self.folder / '.shrink-pending/0', b'backup')
        before = snapshot(self.folder)
        with self.assertRaisesRegex(ValueError, 'Shrink'):
            self.update()
        self.assertEqual(snapshot(self.folder), before)

    def test_tutorial_future_texture(self):
        path = put(self.folder / 'sp00' / GRAPH, (self.stage / GRAPH).read_bytes())
        os.utime(path, (4070908800, 4070908800))  # 2099
        with patch.object(pipeline.Runner, '__call__', autospec=True, side_effect=self.fake):
            self.assertTrue(self.cli('cook', '--tutorial-only')['ok'])
        self.assertLessEqual(path.stat().st_mtime_ns, (path.parent / scene.PACK).stat().st_mtime_ns)

    def test_tutorial_clock(self):
        move = self.store.move
        def stale_pack(src, dst):
            move(src, dst)
            if dst == 'sp00/' + scene.PACK and '/new-' in src:
                os.utime(self.folder / dst, (946684800, 946684800))
        with patch.object(self.store, 'move', stale_pack), self.assertRaisesRegex(ValueError, 'clock'):
            self.update()
        self.assertEqual(snapshot(self.folder), self.before)

    def test_tutorial_refresh_pack(self):
        self.update()
        card = snapshot(self.folder)
        del card['sp00/' + GRAPH]
        with server(card) as (ftp, address):
            self.assertTrue(self.cli('transfer', '--ftp', address)['ok'])
            self.assertEqual(ftp.writes, [PREFIX + n for n in ('sp00/' + GRAPH, 'sp00/' + scene.PACK,
                                                               MANIFEST, RECEIPT)])

    def test_tutorial_resume_pack(self):
        self.update()
        card = snapshot(self.folder)
        del card['sp00/' + GRAPH]
        with server(card, ('RNTO', GRAPH)) as (ftp, address):
            self.cli('transfer', '--ftp', address, status=1)
            self.assertEqual(ftp.writes, [PREFIX + 'sp00/' + GRAPH])
            self.assertTrue(self.cli('transfer', '--ftp', address)['ok'])
            self.assertEqual(ftp.writes[1:], [PREFIX + n for n in ('sp00/' + scene.PACK, MANIFEST, RECEIPT)])

    def test_tutorial_prune_hash(self):
        self.update()
        card = dict(self.before)
        card['sp00/obsolete.vtex'] = b'changed'
        with server(card) as (ftp, address):
            error = self.cli('transfer', '--ftp', address, status=1)['error']
            self.assertIn('SHA-256', error)
            self.assertEqual(ftp.files[PREFIX + 'sp00/obsolete.vtex'], b'changed')
            self.assertEqual(ftp.files[PREFIX + MANIFEST], self.before[MANIFEST])

    def test_tutorial_pc(self):
        (self.folder / RECEIPT).unlink()
        with patch.object(pipeline.Runner, '__call__', autospec=True, side_effect=self.fake), patch.object(Path, 'hardlink_to', side_effect=OSError):
            self.assertTrue(self.cli('cook', '--tutorial-only')['ok'])
        self.assertTrue(self.cli('verify')['ok'])
        self.assertEqual(self.cli('shrink')['files'], 1)
        usb = self.root / 'usb'
        for n, data in self.before.items():
            put(usb / 'data/MirrorsEdge' / n, data)
        self.assertTrue(self.cli('transfer', '--usb', usb)['ok'])
        sent = usb / 'data/MirrorsEdge'
        self.assertEqual(transfer.verified_output(sent), transfer.verified_output(self.folder))
        self.assertFalse((sent / 'sp00/obsolete.vtex').exists())
        self.assertEqual((sent / 'save/profile.sav').read_bytes(), self.before['save/profile.sav'])
        with server(self.before) as (ftp, address):
            self.assertTrue(self.cli('transfer', '--ftp', address)['ok'])
            self.assertNotIn(PREFIX + 'sp00/obsolete.vtex', ftp.files)
            for n in [*('sp00/' + name for name in self.hashes), MANIFEST, RECEIPT]:
                self.assertEqual(ftp.files[PREFIX + n], (sent / n).read_bytes())

    def test_tutorial_ftp(self):
        with server(self.before) as (ftp, address), patch.object(pipeline.Runner, '__call__', autospec=True, side_effect=self.fake):
            self.assertTrue(self.cli('--tutorial-only', '--ftp', address)['ok'])
            self.assertFalse(ftp.dirs)
            self.assertNotIn(PREFIX + 'sp00/obsolete.vtex', ftp.files)
            self.assertEqual(ftp.writes[-1], PREFIX + 'sp00/textures.vtp')
            self.assertEqual(ftp.files[PREFIX + 'save/profile.sav'], b'save/profile.sav')
            self.assertEqual(ftp.files[PREFIX + 'sp00/' + GRAPH], b'picture')
            index = ftp.files[PREFIX + MANIFEST]
            self.assertEqual(ftp.files[PREFIX + RECEIPT], transfer.receipt_bytes(index, manifest.parse_manifest(index)))

    def test_tutorial_ftp_resume(self):
        with server(self.before) as (ftp, address):
            with t.connect(self.game, None, None, address, 'fr') as remote:
                original = remote.move
                def stop(src, dst):
                    original(src, dst)
                    if dst == 'sp00/' + GRAPH:
                        raise Cut
                with patch.object(remote, 'move', stop), self.assertRaises(Cut):
                    t.publish(remote, self.stage, self.hashes, lambda: None, 'fr')
            self.assertTrue(ftp.dirs)
            with t.connect(self.game, None, None, address, 'fr') as remote:
                t.recover(remote, 'fr')
            self.assertEqual(ftp.files, {PREFIX + k: v for k, v in self.before.items()})
            self.assertFalse(ftp.dirs)

    def test_tutorial_ftp_cuts(self):
        self.update()
        expected = {PREFIX + n: data for n, data in snapshot(self.folder).items()}
        for action, cuts in (
                (('cook', '--tutorial-only'), [('STOR', 'new-SP00.vsc'), ('RNTO', 'SP00.vsc'),
                                               ('DELE', 'old-SP00.vsc')]),
                (('transfer',), [('STOR', 'SP00.vsc.part'), ('DELE', 'SP00.vsc'), ('RNTO', 'SP00.vsc')])):
            for cut in cuts:
                with self.subTest(action=action, cut=cut), server(self.before, cut) as (ftp, address):
                    with patch.object(pipeline.Runner, '__call__', autospec=True, side_effect=self.fake):
                        lang = 'fr' if cut[0] == 'RNTO' else 'en'
                        args = (*action, '--ftp', address, '--lang', lang)
                        error = self.cli(*args, status=1)['error']
                        self.assertIsNone(ftp.cut)
                        self.assertIn('relancez' if lang == 'fr' else 'run it again', error)
                        self.assertTrue(self.cli(*args)['ok'])
                    self.assertEqual(ftp.files, expected)
                    self.assertFalse(any('.update-' in d for d in ftp.dirs))

    def test_tutorial_ftp_readback(self):
        with server(self.before) as (ftp, address), t.connect(self.game, None, None, address, 'en') as remote:
            original = remote.sha
            def damaged(name):
                return 'bad' if name.endswith('/new-' + GRAPH) else original(name)
            with patch.object(remote, 'sha', damaged), self.assertRaises(ValueError):
                t.publish(remote, self.stage, self.hashes, lambda: None, 'en')
            self.assertFalse(ftp.writes)
            self.assertEqual(ftp.files, {PREFIX + k: v for k, v in self.before.items()})

    def test_tutorial_ftp_disconnect(self):
        with server(self.before) as (ftp, address):
            with self.assertRaisesRegex(RuntimeError, 'Connexion FTP interrompue'):
                with t.connect(self.game, None, None, address, 'fr') as remote:
                    with patch.object(remote, 'put', side_effect=ConnectionAbortedError('[WinError 10053]')):
                        t.publish(remote, self.stage, self.hashes, lambda: None, 'fr')
            # Do not try cleanup commands on the broken connection.
            self.assertTrue(ftp.dirs)
            with t.connect(self.game, None, None, address, 'fr') as remote:
                t.recover(remote, 'fr')
            self.assertFalse(ftp.dirs)

    def test_tutorial_ftp_full(self):
        with server(self.before) as (ftp, address), t.connect(self.game, None, None, address, 'fr') as remote:
            with patch.object(remote.ftp, 'sendcmd', return_value='213 1024'), self.assertRaisesRegex(ValueError, 'Mo'):
                remote.space(scene.CARD_BYTES, 'fr')
            with patch.object(remote.ftp, 'storbinary', side_effect=OSError), self.assertRaises(OSError):
                t.publish(remote, self.stage, self.hashes, lambda: None, 'fr')
            self.assertEqual(ftp.files, {PREFIX + k: v for k, v in self.before.items()})
            self.assertFalse(ftp.dirs)

    def test_tutorial_usb(self):
        with patch.object(pipeline.Runner, '__call__', autospec=True, side_effect=self.fake):
            self.assertTrue(self.cli('plan', '--tutorial-only', '--usb', self.folder)['ok'])
            self.assertEqual(self.before, snapshot(self.folder))
            self.assertTrue(self.cli('cook', '--tutorial-only', '--usb', self.folder)['ok'])
            self.assertTrue(self.cli('verify')['ok'])
            self.assertTrue(self.cli('cook', '--tutorial-only', '--usb', self.output)['ok'])

    def test_tutorial_old(self):
        (self.stage / 'materials.tsv').unlink()
        with patch.object(pipeline.Runner, '__call__', autospec=True, side_effect=self.fake):
            for lang in ('fr', 'en'):
                result = self.cli('--tutorial-only', '--lang', lang, status=1)
                self.assertFalse(result['ok'])
                self.assertIn('v0.0.5', result['error'])
                self.assertEqual(snapshot(self.folder), self.before)

    def test_tutorial_converter_start(self):
        for lang, word in (('en', 'start'), ('fr', 'démarrer')):
            for code in (0xC0000135, -1073741515, None):
                with patch.object(pipeline.subprocess, 'Popen') as launch:
                    if code is None:
                        launch.side_effect = FileNotFoundError()
                    else:
                        process = launch.return_value
                        process.__enter__.return_value = process
                        process.poll.return_value = process.returncode = code
                    error = self.cli('cook', '--tutorial-only', '--lang', lang, status=1)['error']
                    self.assertIn('me_cook_assets', error)
                    self.assertIn(word, error)
                    self.assertIn('DLL', error)
                    self.assertEqual(snapshot(self.folder), self.before)

    def test_tutorial_links(self):
        os.link(self.folder / 'sp00/Beast-0.vtex', self.root / 'alias')
        with self.assertRaises(ValueError):
            self.update()
        self.assertEqual(snapshot(self.folder), self.before)

    def test_tutorial_save(self):
        for name in ['save', 'trial-save', 'SETTINGS.SAV']:
            with self.assertRaises(ValueError):
                t.existing(self.root / name, self.game, 'en')
        link = self.root / 'link'
        link.symlink_to(self.folder, target_is_directory=True)
        with self.assertRaises(ValueError):
            t.existing(link, self.game, 'en')

    def test_tutorial_pack(self):
        path = self.stage / scene.PACK
        raw = bytearray(path.read_bytes())
        raw[0] = 0
        struct.pack_into('<Q', raw, 64, cache_hash(raw[:64] + raw[72:136]))
        path.write_bytes(raw)
        with self.assertRaises(ValueError):
            scene.verify_scene(self.stage, 'en')

    def test_tutorial_pack_offset(self):
        path = self.stage / scene.PACK
        raw = bytearray(path.read_bytes())
        struct.pack_into('<I', raw, 48, 137)
        struct.pack_into('<Q', raw, 64, cache_hash(raw[:64] + raw[72:136]))
        path.write_bytes(raw)
        with self.assertRaisesRegex(ValueError, scene.PACK):
            scene.verify_scene(self.stage, 'en')

    def test_tutorial_lod_magic(self):
        path = self.stage / scene.LOD
        path.write_bytes(b'BAD!' + path.read_bytes()[4:])
        with self.assertRaisesRegex(ValueError, scene.LOD):
            scene.verify_scene(self.stage, 'en')

    def test_tutorial_failure(self):
        put(self.stage / scene.LOD, b'VSL2\2\0\0\0' + bytes(48))
        with self.assertRaises(ValueError):
            scene.verify_scene(self.stage, 'en')

    def test_tutorial_missing(self):
        (self.stage / GRAPH).unlink()
        with self.assertRaises(ValueError):
            scene.verify_scene(self.stage, 'en')

    def test_tutorial_size(self):
        put(self.stage / GRAPH, b'bad')
        with self.assertRaises(ValueError):
            scene.verify_scene(self.stage, 'en')

    def test_tutorial_space(self):
        for drive in (Path(tempfile.gettempdir()), self.folder):
            def usage(path):
                return type('Space', (), {'free': 1 if path == drive else 2_500_000_000})
            with patch.object(shutil, 'disk_usage', usage), patch.object(pipeline.Runner, '__call__', autospec=True, side_effect=self.fake):
                result = self.cli('--tutorial-only', '--lang', 'fr', status=1)
                self.assertIn(str(drive), result['error'])
                self.assertIn('Mo', result['error'])
                self.assertEqual(snapshot(self.folder), self.before)

    def test_tutorial_readonly(self):
        for name in ('sp00/Beast-0.vtex', 'sp00/obsolete.vtex', MANIFEST):
            (self.folder / name).chmod(stat.S_IREAD)
        put(self.folder / 'sp00/.update-crash/new/SP00.vsc')
        self.update()
        self.assertFalse(list((self.folder / 'sp00').glob('.update-*')))
        self.assertEqual((self.folder / 'sp00/Beast-0.vtex').read_bytes(), b'picture')

    def test_tutorial_backup(self):
        original = self.store.sha
        def damaged(name):
            if name.endswith('old-Beast-0.vtex') and not getattr(self, 'once', False):
                self.once = True
                return 'bad'
            return original(name)
        with patch.object(self.store, 'sha', damaged), self.assertRaises(ValueError):
            self.update()
        self.assertEqual(snapshot(self.folder), self.before)

    def test_tutorial_copy(self):
        original = t.card.sha256
        with patch.object(t.card, 'sha256', lambda p: 'bad' if p.name == 'new-' + GRAPH else original(p)):
            with self.assertRaises(ValueError):
                self.update()
        self.assertEqual(snapshot(self.folder), self.before)

    def test_tutorial_flush(self):
        with patch.object(os, 'fsync', wraps=os.fsync) as sync, patch.object(t.card, 'sha256', transfer.digest):
            self.update()
        self.assertEqual(sync.call_count, len(self.hashes) + 3)

    def test_tutorial_restore_hash(self):
        folder = self.cut()
        put(folder / 'old-SP00.vsc', b'damaged')
        before = snapshot(self.folder)
        with self.assertRaisesRegex(ValueError, 'Damaged backup'):
            t.recover(self.store, 'en')
        self.assertEqual(snapshot(self.folder), before)

    def test_tutorial_readback(self):
        original = t.card.sha256
        def damaged(path):
            return 'bad' if path == self.folder / 'sp00' / GRAPH else original(path)
        with patch.object(t.card, 'sha256', damaged), self.assertRaises(ValueError):
            self.update()
        self.assertEqual(snapshot(self.folder), self.before)

    def test_tutorial_cancel(self):
        original = self.store.sha
        seen = set()
        def mark(name):
            if (self.folder / 'sp00' / GRAPH).exists() and t.owned(name):
                seen.add(name)
            return original(name)
        def check():
            if len(seen) == len(self.hashes) + 2:
                raise InterruptedError
        with patch.object(self.store, 'sha', mark), self.assertRaises(InterruptedError):
            self.update(check)
        self.assertEqual(snapshot(self.folder), self.before)

    def cut(self):
        original = self.store.move
        def move(src, dst):
            original(src, dst)
            if dst.endswith('old-SP00.vsc'):
                raise Cut
        with patch.object(self.store, 'move', move), self.assertRaises(Cut):
            self.update()
        self.assertFalse((self.folder / 'sp00/SP00.vsc').exists())
        return next((self.folder / 'sp00').glob('.update-*'))

    def test_tutorial_resume(self):
        self.cut()
        t.recover(self.store, 'en')
        self.assertEqual(snapshot(self.folder), self.before)

    def test_tutorial_recover_first(self):
        self.cut()
        try:
            self.update()
        except ValueError as exc:
            self.fail(str(exc))
        self.assertEqual((self.folder / 'sp00/SP00.vsc').read_bytes(), (self.stage / scene.SCENE).read_bytes())

    def test_tutorial_corrupt(self):
        folder = self.cut()
        for data in (b'', b'{"old":', b'{}'):
            put(folder / t.JOURNAL, data)
            before = snapshot(self.folder)
            for lang, message in (('fr', 'Journal de reprise.*Conservez.*conversion complète'),
                                  ('en', 'recovery log.*Keep.*full conversion')):
                with self.assertRaisesRegex(ValueError, message):
                    t.recover(self.store, lang)
            self.assertEqual(before, snapshot(self.folder))

    def test_tutorial_interruptions(self):
        # Repeat from byte-identical installs. Interrupt each mutating step,
        # including every step of a rollback with all new files already live.
        for restoring in (False, True):
            for limit in range(1, 100):
                with self.subTest(restoring=restoring, limit=limit):
                    count = 0
                    class FaultDisk(t.Disk):
                        def __getattribute__(store, key):
                            fn = super().__getattribute__(key)
                            if key not in ('move', 'remove', 'put', 'mkdir', 'rmdir'):
                                return fn
                            def stop(*args):
                                nonlocal count
                                fn(*args)
                                count += 1
                                if limit == count:
                                    raise Cut
                            return stop
                    if restoring:
                        original = self.store.remove
                        def stop(name):
                            if name.endswith('/' + t.JOURNAL):
                                raise Cut
                            original(name)
                        with patch.object(self.store, 'remove', stop), self.assertRaises(Cut):
                            self.update()
                    disk = FaultDisk(self.folder)
                    try:
                        if restoring:
                            t.recover(disk, 'en')
                        else:
                            t.publish(disk, self.stage, self.hashes, lambda: None, 'en')
                    except Cut:
                        pass
                    t.recover(self.store, 'en')
                    if (self.folder / 'sp00' / GRAPH).exists():
                        self.assertFalse(restoring)
                        transfer.verified_output(self.folder)
                        self.assertFalse((self.folder / 'sp00/obsolete.vtex').exists())
                        shutil.rmtree(self.folder)
                        for name, data in self.before.items():
                            put(self.folder / name, data)
                    self.assertEqual(snapshot(self.folder), self.before)
                    if count < limit:
                        break
            self.assertLess(limit, 99)
