"""Recoverable update of the loose tutorial scene on PC, mounted media or FTP."""
from contextlib import contextmanager
import ftplib
import json
import os
from pathlib import Path
import re
import shutil
import stat
import time
import uuid

import card
from release import digest
from . import APP_DATA, ROOT, tr, transfer
from .manifest import MANIFEST, RECEIPT, apple_double, checked, plain, protected, safe, parse_manifest
from .tutorial_scene import SCENE, LOD, PACK, VIEWS, CARD_BYTES, room

METADATA = (MANIFEST, RECEIPT)
JOURNAL = 'rollback.json'


def owned(name):
    if name in METADATA:
        return True
    if not name.startswith('sp00/') or name.count('/') != 1:
        return False
    if name[5:] not in (SCENE, LOD, PACK, VIEWS) and not name.lower().endswith('.vtex'):
        return False
    safe(name)
    return True


def existing(output, game, lang):
    path = Path(output).expanduser().absolute()
    for parent in (*reversed(path.parents), path):
        plain(parent)
    path = path.resolve()
    root = path if (path / 'sp00').is_dir() else checked(path, APP_DATA)
    if (root.is_relative_to(ROOT) or root.is_relative_to(game) or game.is_relative_to(root)
            or any(protected(p) or p.casefold() == '.git' for p in root.parts)):
        raise ValueError(tr(lang, 'Choose an external installation', 'Choisissez une installation externe'))
    return root


class Disk:
    def __init__(self, root):
        self.root = root

    def path(self, name):
        path = checked(self.root, name)
        if path.exists() and (not path.is_file() or path.stat().st_nlink != 1):
            raise ValueError(str(path))
        return path

    def listing(self, folder=''):
        path = checked(self.root, folder)
        if not path.is_dir():
            return {}
        return {p.name: None if p.is_dir() else p.stat().st_size
                for p in path.iterdir() if not apple_double(p)}

    def size(self, name):
        path = self.path(name)
        return path.stat().st_size if path.exists() else None

    def read(self, name):
        return self.path(name).read_bytes()

    def sha(self, name):
        return card.sha256(self.path(name))

    def put(self, source, name, sha):
        path = self.path(name)
        with transfer.created_on_disk(path), source.open('rb') as src, path.open('xb') as dst:
            shutil.copyfileobj(src, dst)
            dst.flush()
            os.fsync(dst.fileno())
        if card.sha256(path) != sha:
            raise ValueError(name)

    def move(self, src, dst):
        source, target = self.path(src), self.path(dst)
        if target.exists():
            raise FileExistsError(target)
        source.rename(target)

    def remove(self, name):
        path = self.path(name)
        if not path.stat().st_mode & stat.S_IWRITE:
            path.chmod(stat.S_IREAD | stat.S_IWRITE)
        path.unlink()

    def mkdir(self, name):
        checked(self.root, name).mkdir()

    def rmdir(self, name):
        # Only private update directories reach here, including legacy
        # old/new subfolders. Unlinking a sibling can already remove its
        # metadata on macOS, so rescan for orphans after normal cleanup.
        folder = checked(self.root, name)
        for path in folder.iterdir():
            if apple_double(path):
                path.unlink(missing_ok=True)
        folder.rmdir()

    def space(self, needed, lang):
        room(self.root, needed, lang)


class Remote:
    def __init__(self, vita):
        self.vita = vita
        self.root = vita.config['data']
        self.ftp = vita.ftp
        self.path = vita.path
        self.size = vita.size
        self.read = vita.get

    def listing(self, folder=''):
        path = self.path(folder) if folder else self.root
        self.vita.listed.clear()
        rows = self.vita.folder(path, required=True)
        self.ftp.voidcmd('TYPE I')
        return rows

    def sha(self, name):
        return self.vita.sha256(name, tries=1)

    def put(self, source, name, sha):
        # The entire directory is private until the journal rename. No REST
        # and no deletion of a live target if RNTO fails.
        with source.open('rb') as stream:
            self.ftp.storbinary('STOR ' + self.path(name), stream, 262144)
        if self.size(name) != source.stat().st_size or self.sha(name) != sha:
            raise ValueError(name)

    def move(self, src, dst):
        self.vita.move(src, dst)

    def remove(self, name):
        self.vita.remove(name)

    def mkdir(self, name):
        self.ftp.mkd(self.path(name))

    def rmdir(self, name):
        self.ftp.rmd(self.path(name))

    def space(self, needed, lang):
        # Some FTP servers do not implement AVBL. Staging and reading back
        # the complete update before moving any live file is mandatory too.
        try:
            answer = self.ftp.sendcmd('AVBL ' + self.root)
        except ftplib.error_perm:
            return
        if answer.startswith('213 ') and int(answer.split()[1]) < needed:
            raise ValueError(tr(lang, f'{self.root} — need {needed / 1e6:.0f} MB',
                                f'{self.root} — {needed / 1e6:.0f} Mo requis'))


@contextmanager
def connect(game, output, usb, ftp, lang):
    if ftp:
        with transfer.session(ftp, 'ux0:/' + APP_DATA, lang) as vita:
            yield Remote(vita)
    else:
        if usb == 'auto':
            options = transfer.mounts()
            if len(options) != 1:
                raise ValueError(tr(lang, 'Select the USB drive', 'Sélectionnez le lecteur USB'))
            usb = options[0]
        yield Disk(existing(usb or output, game, lang))


def destination(store, lang):
    top = store.listing()
    if any(n.startswith('.shrink-') for n in top):
        raise ValueError(tr(lang, 'Run Shrink again first.', 'Relancez la réduction des données avant la mise à jour.'))
    if (any(top.get(n, 0) is not None for n in ('plain', 'menus', 'sp01_z0', 'sp00'))
            or not (store.size('menus.meup') or store.size('menus/menus.meup'))
            or not all(store.size('sp00/' + n) for n in (SCENE, LOD, PACK))):
        raise ValueError(tr(lang, 'Select an existing v0.0.3 or v0.0.4 installation.',
                            'Sélectionnez une installation existante v0.0.3 ou v0.0.4.'))
    return {'sp00/' + n for n in store.listing('sp00') if owned('sp00/' + n)}


def sequence(names):
    return sorted(names, key=lambda n: (n == 'sp00/' + PACK, n in METADATA, n))


def slot(folder, kind, name):
    return folder + '/' + kind + '-' + name.removeprefix('sp00/')


def cleanup(store, folder):
    entries = store.listing(folder)
    for name, size in entries.items():
        kind, _, leaf = name.partition('-')
        key = leaf if leaf in METADATA else 'sp00/' + leaf
        if size is None or (name != 'pending' and (kind not in ('old', 'new') or not owned(key))):
            raise ValueError(folder)
    for name in entries:
        store.remove(folder + '/' + name)
    store.rmdir(folder)


def rollback(store, folder, lang):
    journal = folder + '/' + JOURNAL
    try:
        record = json.loads(store.read(journal))
        old, new = record['old'], record['new']
        for entries in (old, new):
            if (not isinstance(entries, dict) or not all('sp00/' + n in entries for n in (SCENE, LOD, PACK))
                    or len({n.casefold() for n in entries}) != len(entries)
                    or any(not owned(n) or not re.fullmatch('[a-f0-9]{64}', sha) for n, sha in entries.items())):
                raise ValueError
    except (ValueError, KeyError, TypeError) as exc:
        raise ValueError(tr(lang, 'Damaged recovery log. Keep the backup folder. Restore the files manually '
                            'or run a full conversion in a new folder.',
                            'Journal de reprise endommagé. Conservez le dossier de sauvegarde. Restaurez les '
                            'fichiers manuellement ou relancez une conversion complète dans un nouveau dossier.')
                         + f' — {folder}') from exc
    # Recovery can itself stop between any two renames. Validate the entire
    # old set before consuming any backup, including files already restored.
    restore = {}
    for name, expected in old.items():
        backup = slot(folder, 'old', name)
        if store.size(backup) is not None:
            restore[name] = backup
        if store.sha(restore.get(name, name)) != expected:
            raise ValueError(tr(lang, 'Damaged backup', 'Sauvegarde endommagée') + f' — {folder}')
    for name in sequence(new.keys() - old.keys()):
        if store.size(name) is not None:
            store.remove(name)
    for name in sequence(restore):
        if store.size(name) is not None:
            store.remove(name)
        store.move(restore[name], name)
        if store.sha(name) != old[name]:
            raise ValueError(folder)
    store.remove(journal)
    cleanup(store, folder)


def recover(store, lang):
    if 'sp00' not in store.listing():
        return
    for name in store.listing('sp00'):
        if not re.fullmatch(r'\.update-[a-zA-Z0-9_-]+', name):
            continue
        folder = 'sp00/' + name
        entries = store.listing(folder)
        if JOURNAL in entries:
            rollback(store, folder, lang)
        elif isinstance(store, Disk) and entries.keys() <= {'old', 'new'}:
            # Earlier previews used nested old/new directories.
            for part in entries:
                child = folder + '/' + part
                paths = store.listing(child)
                for leaf in paths:
                    if leaf not in (SCENE, LOD, PACK, 'sha256.json'):
                        raise ValueError(folder)
                for leaf in paths:
                    store.remove(child + '/' + leaf)
                store.rmdir(child)
            store.rmdir(folder)
        else:
            cleanup(store, folder)


def metadata(store, work, sources, hashes, lang):
    stamp = store.size(RECEIPT) is not None
    if store.size(MANIFEST) is None:
        if stamp:
            raise ValueError(MANIFEST)
        return
    raw = store.read(MANIFEST)
    files = parse_manifest(raw)
    if stamp and store.read(RECEIPT) != transfer.receipt_bytes(raw, files):
        raise ValueError(tr(lang, 'Invalid transfer receipt', 'Reçu de transfert invalide'))
    updated = {n: sha for n, sha in files.items() if not owned(n)}
    updated.update(hashes)
    index = json.loads(raw)
    index['files'] = updated
    sizes = {n: s for n, s in index.get('sizes', {}).items() if n in updated}
    sizes.update({n: p.stat().st_size for n, p in sources.items()})
    index['sizes'] = sizes
    path = work / MANIFEST
    path.write_text(json.dumps(index, sort_keys=True, indent=2) + '\n', encoding='utf-8')
    sources[MANIFEST] = path
    if stamp:
        sources[RECEIPT] = work / RECEIPT
        sources[RECEIPT].write_bytes(transfer.receipt_for(path, updated))
    for name in METADATA:
        if name in sources:
            hashes[name] = digest(sources[name])


def publish(store, stage, scene, check, lang):
    recover(store, lang)
    previous = destination(store, lang)
    sources = {'sp00/' + n: stage / n for n in scene}
    new = {'sp00/' + n: sha for n, sha in scene.items()}
    metadata(store, stage.parent, sources, new, lang)
    previous.update(n for n in METADATA if n in sources)
    old = {}
    for name in previous:
        check()
        old[name] = store.sha(name)
    # Keep identical loose files in place. The pack always gets a fresh
    # timestamp after the last changed texture, even on a repair.
    for name in previous.intersection(new):
        if (name.endswith('.vtex') and old[name] == new[name]
                and (not isinstance(store, Disk) or store.path(name).stat().st_mtime_ns <= time.time_ns())):
            del old[name], new[name]
    total = sum(sources[name].stat().st_size for name in new)
    store.space(max(CARD_BYTES, 2 * total + 24_000_000), lang)
    folder = 'sp00/.update-' + uuid.uuid4().hex
    journal = folder + '/' + JOURNAL
    record = stage.parent / JOURNAL
    record.write_text(json.dumps(dict(old=old, new=new)), encoding='utf-8')
    check()
    store.mkdir(folder)
    try:
        for name in sequence(new):
            check()
            store.put(sources[name], slot(folder, 'new', name), new[name])
        store.put(record, folder + '/pending', digest(record))
        check()
        store.move(folder + '/pending', journal)
    except Exception as exc:
        # A broken control connection cannot establish the state of the
        # last rename. The next session will inspect the journal instead.
        if isinstance(store, Remote) and transfer.disconnected(exc):
            raise
        if store.size(journal) is None:
            cleanup(store, folder)
        raise
    try:
        for name in sequence(old):
            check()
            backup = slot(folder, 'old', name)
            store.move(name, backup)
            if store.sha(backup) != old[name]:
                raise ValueError(name)
        for name in sequence(new):
            check()
            store.move(slot(folder, 'new', name), name)
        for name, sha in new.items():
            check()
            if store.sha(name) != sha:
                raise ValueError(tr(lang, 'Update verification failed', 'Échec de la vérification'))
        if isinstance(store, Disk):
            stamp = store.path('sp00/' + PACK).stat().st_mtime_ns
            if any(store.path(n).stat().st_mtime_ns > stamp for n in sources if n.endswith('.vtex')):
                raise ValueError(tr(lang, 'Check the drive clock.', 'Vérifiez la date du lecteur.'))
        check()
        store.remove(journal)
    except Exception as exc:
        if isinstance(store, Remote) and transfer.disconnected(exc):
            raise
        if store.size(journal) is not None:
            rollback(store, folder, lang)
        raise
    cleanup(store, folder)
    return len(new)
