"""Install only the verified data set. Never remove unrelated card contents."""
from contextlib import closing, contextmanager, redirect_stdout
import fnmatch
import ftplib
import hashlib
import io
import json
import os
from pathlib import Path
import struct
import sys
import tempfile
import zipfile

import card
from install import Console, order
from release import RECEIPT as BUILD_RECEIPT, digest, identity
from . import APP_DATA, ROOT, TITLE_ID, tr
from .manifest import (MANIFEST, ONCE, RECEIPT, apple_double, checked, desktop_file, hash_mismatch, manifest_path,
                       manifest_text, parse_manifest, plain, protected, retained, signature, verify, write_manifest)


def mac_volumes():
    try:
        volumes = list(Path('/Volumes').iterdir())
    except OSError:
        return []
    found = []
    for path in volumes:
        try:
            if not path.is_symlink() and any((path / n).is_dir() for n in ('app', 'data')):
                found.append(path)
        except OSError:
            continue
    return found


def mounts():
    if sys.platform == 'darwin':
        return mac_volumes()
    if os.name == 'nt':
        paths = (Path(f'{c}:/') for c in 'DEFGHIJKLMNOPQRSTUVWXYZ' if card.drive_type(c) == card.REMOVABLE)
    else:
        paths = [p for d in (Path('/Volumes'), Path('/media') / os.environ.get('USER', ''),
                             Path('/run/media') / os.environ.get('USER', ''), Path('/mnt'))
                 if d.is_dir() for p in d.iterdir()]
    return [p for p in paths if any((p / n).is_dir() for n in ('app', 'data'))]


def saves(root):
    result = {}
    if root.exists():
        for path in root.rglob('*'):
            plain(path)
            rel = path.relative_to(root)
            if path.is_file() and not desktop_file(path) and any(map(protected, rel.parts)):
                result[rel.as_posix()] = card.sha256(path)
    return result


def snapshot(mount, data):
    """Include standalone VitaShell save directories as well as game-local saves."""
    roots = [data, mount / 'savedata', mount / 'data/savedata', mount / 'user/00/savedata' / TITLE_ID]
    state = {}
    for folder in roots:
        if folder == data:
            state[folder] = saves(folder)
        elif folder.exists():
            state[folder] = {p: card.sha256(p) for p in plain(folder).rglob('*')
                             if plain(p).is_file() and not desktop_file(p)}
    return state


def receipt(source, files):
    return receipt_for(source / MANIFEST, files)


def receipt_for(path, files):
    return receipt_bytes(path.read_bytes(), files)


def receipt_bytes(raw, files):
    row = dict(files=len(files), manifest_sha256=hashlib.sha256(raw).hexdigest())
    row['id'] = identity(row)
    return json.dumps(row, sort_keys=True).encode()


def verified_output(folder, **kwargs):
    stamp = checked(folder, RECEIPT)
    files = verify(folder, exact=not stamp.is_file(), allow_saves=True, **kwargs)
    if stamp.exists() and stamp.read_bytes() != receipt(folder, files):
        raise ValueError('SHA-256 — ' + RECEIPT)
    return files


def finish_stage(stage, backups):
    # The old manifest is the journal for the numbered files. Remove it last.
    for backup in backups:
        backup.unlink(missing_ok=True)
    for name in (RECEIPT, MANIFEST, RECEIPT + '.old', MANIFEST + '.old'):
        (stage / name).unlink(missing_ok=True)
    stage.rmdir()


def recover(folder, stage, cancel_event):
    """Replay the original sorted move list, including stages left by older builds."""
    plain(stage)
    entries = {p.name: plain(p) for p in stage.iterdir()}
    if not entries:
        stage.rmdir()
        return
    old = entries.get(MANIFEST + '.old')
    raw = (old or manifest_path(folder)).read_bytes()
    files = parse_manifest(raw)
    sizes = json.loads(raw).get('sizes')
    kept = retained(files)
    moves = {str(i): name for i, name in enumerate(sorted(files.keys() - kept.keys()))}
    allowed = {MANIFEST, RECEIPT, MANIFEST + '.old', RECEIPT + '.old', *moves}
    if entries.keys() - allowed or any(not p.is_file() for p in entries.values()):
        raise ValueError(f'Unexpected files / fichiers inattendus — {stage}')
    current = checked(folder, MANIFEST)
    stamp = checked(folder, RECEIPT)
    pending = entries.get(MANIFEST)
    # Before the first move a power cut can leave either metadata file truncated.
    preparing = entries.keys() <= {MANIFEST, RECEIPT}
    if pending:
        text = pending.read_text(encoding='utf-8')
        if not (preparing and manifest_text(kept, sizes).startswith(text)) and parse_manifest(text) != kept:
            raise ValueError(str(pending))
    if RECEIPT in entries:
        expected = receipt_for(pending or current, kept)
        raw = entries[RECEIPT].read_bytes()
        if raw != expected and not (preparing and expected.startswith(raw)):
            raise ValueError(str(stage))
    if RECEIPT + '.old' in entries:
        if not old or entries[RECEIPT + '.old'].read_bytes() != receipt_for(old, files):
            raise ValueError(str(stage))
        if RECEIPT in entries and stamp.exists():
            raise ValueError(str(stamp))
    if old and current.exists() and parse_manifest(current.read_bytes()) != kept:
        raise ValueError(str(current))
    committed = old and current.exists() and RECEIPT not in entries
    if committed:
        # A crash may have happened halfway through deleting the backups.
        if verify(folder, exact=False, cancel_event=cancel_event) != kept:
            raise ValueError(str(current))
        if (stamp.exists() or RECEIPT + '.old' in entries) and (
                not stamp.exists() or stamp.read_bytes() != receipt(folder, kept)):
            raise ValueError(str(stamp))
    backups = []
    for number, name in moves.items():
        check_cancel(cancel_event)
        if number not in entries:
            continue
        backup = entries[number]
        target = checked(folder, name)
        if target.exists() or digest(backup) != files[name]:
            raise ValueError(f'SHA-256 — {backup}')
        if committed:
            backups.append(backup)
        else:
            backup.rename(target)
    if not committed:
        # Keep the new receipt paired with its manifest even if rollback is interrupted.
        if old and current.exists():
            current.rename(stage / MANIFEST)
        for name in (RECEIPT, MANIFEST):
            if name + '.old' in entries:
                entries[name + '.old'].replace(checked(folder, name))
    finish_stage(stage, backups)


def shrink(output, dry_run=False, callback=None, cancel_event=None):
    """Only prune verified, manifest-owned packages. Leave saves and other card files alone."""
    root = plain(Path(output).expanduser()).resolve()
    folder = checked(root, APP_DATA)
    if folder.is_relative_to(ROOT) or any(protected(p) or p == '.git' for p in root.parts):
        raise ValueError(str(root))
    for stage in folder.glob('.shrink-*'):
        if dry_run:
            raise ValueError(f'Run shrink first / Relancez la réduction — {stage}')
        recover(folder, stage, cancel_event)
    manifest_path(folder)
    metadata = [MANIFEST]
    if checked(folder, RECEIPT).exists():
        metadata.append(RECEIPT)
    snapshots = {name: signature(checked(folder, name)) for name in metadata}
    files = verified_output(folder, cancel_event=cancel_event, callback=callback, snapshots=snapshots)
    kept = retained(files)
    remove = files.keys() - kept.keys()
    size = sum(snapshots[name][2] for name in remove)
    result = dict(ok=True, output=str(folder), dry_run=dry_run, files=len(remove), bytes=size)
    check_cancel(cancel_event)
    if dry_run or not remove:
        return result
    # Do not let TemporaryDirectory delete backups if a rollback itself fails.
    stage = Path(tempfile.mkdtemp(dir=folder, prefix='.shrink-'))
    backups = []
    try:
        sizes = json.loads(manifest_path(folder).read_bytes()).get('sizes')
        write_manifest(stage, kept, sizes)
        if RECEIPT in metadata:
            (stage / RECEIPT).write_bytes(receipt(stage, kept))
        for name, before in snapshots.items():
            if signature(checked(folder, name)) != before:
                raise ValueError(f'Changed / modifié — {name}')
        check_cancel(cancel_event)
    except BaseException:
        finish_stage(stage, [])
        raise
    try:
        for i, name in enumerate(sorted(remove)):
            backup = stage / str(i)
            checked(folder, name).rename(backup)
            backups.append(backup)
        for name in metadata:
            target = checked(folder, name)
            target.rename(stage / (name + '.old'))
            (stage / name).rename(target)
    except BaseException:
        recover(folder, stage, None)
        raise
    finish_stage(stage, backups)
    return result


def writable(root, name):
    path = checked(root, name)
    for p in (path, plain(path.with_name(path.name + '.part'))):
        if p.exists() and (not p.is_file() or p.stat().st_nlink != 1):
            raise ValueError(f'Unsafe / interdit — {p}')
    return path


def prune_textures(previous, files, read_hash, delete, cancel_event):
    # A full transfer from an updated PC copy must also retire old tutorial
    # textures. Only delete an exact match for a previously installed file.
    if {'sp00/SP00.vsc', 'sp00/SP00.vsc.vsl', 'sp00/textures.vtp'} <= files.keys():
        present = {name.casefold() for name in files}
        for name in sorted(previous):
            if (not name.startswith('sp00/') or name.count('/') != 1
                    or not name.endswith('.vtex') or name.casefold() in present):
                continue
            check_cancel(cancel_event)
            actual = read_hash(name)
            if actual is not None:
                if actual != previous[name]:
                    raise hash_mismatch(name)
                check_cancel(cancel_event)
                delete(name)


def prune_previous(previous, files, read_hash, delete, cancel_event):
    """Only retire old loader duplicates whose original keeper is still installed."""
    if not previous or previous == files:
        return
    prune_textures(previous, files, read_hash, delete, cancel_event)
    kept = retained(previous)
    first = {(n.partition('/')[0], n.rpartition('/')[2]): n for n in kept
             if any(fnmatch.fnmatch(n, pattern) for pattern in ONCE)}
    installed = {n.casefold() for n in files}
    verified = set()
    for name in sorted(previous.keys() - kept.keys()):
        check_cancel(cancel_event)
        if name.casefold() in installed:
            continue
        keeper = first.get((name.partition('/')[0], name.rpartition('/')[2]))
        expected = previous[name]
        if files.get(keeper) != expected:
            continue
        actual = read_hash(name)
        if actual is None:  # already removed before a disconnect
            continue
        if actual != expected:
            raise hash_mismatch(name)
        if keeper not in verified and read_hash(keeper) != expected:
            raise hash_mismatch(keeper)
        verified.add(keeper)
        check_cancel(cancel_event)
        delete(name)


@contextmanager
def created_on_disk(path):
    # On FAT, macOS can write provenance metadata even for byte-only
    # copies. Only remove a sidecar created by this write, never sweep
    # the volume or remove pre-existing metadata.
    if sys.platform != 'darwin':
        yield
        return
    sidecar = path.with_name('._' + path.name)
    existed = os.path.lexists(sidecar)
    yield
    if not existed and apple_double(sidecar):
        sidecar.unlink(missing_ok=True)


def make_directories(path):
    if not path.exists():
        make_directories(path.parent)
        with created_on_disk(path):
            path.mkdir()


def local(output, mount, usb=True, callback=None, cancel_event=None):
    if usb and str(mount) == 'auto':
        options = mounts()
        if len(options) != 1:
            raise ValueError(f'USB — {options}')
        mount = options[0]
    root = plain(Path(mount).expanduser()).resolve()
    src = checked(Path(output).expanduser().resolve(), APP_DATA)
    dst = checked(root, APP_DATA)
    if (root.is_relative_to(ROOT) or dst.is_relative_to(src) or src.is_relative_to(dst)
            or any(protected(p) for p in root.parts)):
        raise ValueError(str(root))
    if usb:
        if (root == Path(root.anchor) and (os.name != 'nt' or card.drive_type(root.drive[0]) != card.REMOVABLE)
                or not any(plain(root / n).is_dir() for n in ('app', 'data'))):
            raise ValueError(f'VitaShell USB — {root} (app/ | data/)')
    files = verified_output(src, cancel_event=cancel_event)
    before = snapshot(root, dst)
    stamp = writable(dst, RECEIPT)
    build = writable(dst, BUILD_RECEIPT)
    manifest = writable(dst, MANIFEST)
    previous = parse_manifest(manifest.read_bytes()) if manifest.is_file() else {}
    data = receipt(src, files)
    todo = []
    for name in sorted(files, key=transfer_order):
        check_cancel(cancel_event)
        target = writable(dst, name)
        if not target.is_file() or card.sha256(target) != files[name]:
            todo.append(name)
    refresh_pack(todo, files)
    check_cancel(cancel_event)
    if not todo and manifest.is_file() and digest(manifest) == digest(src / MANIFEST) and stamp.is_file() and stamp.read_bytes() == data:
        if snapshot(root, dst) != before:
            raise ValueError('Save / sauvegarde — SHA-256')
        build.unlink(missing_ok=True)
        return dict(ok=True, files=0, bytes=0)
    root.mkdir(exist_ok=True, parents=True)
    card.check_room(root, sum((src / n).stat().st_size for n in todo))
    make_directories(dst)
    build.unlink(missing_ok=True)
    stamp.unlink(missing_ok=True)
    sent = 0
    try:
        for i, name in enumerate(todo, 1):
            progress(callback, cancel_event, i, len(todo), name)
            source, target = src / name, writable(dst, name)
            make_directories(target.parent)
            sent += copy(source, target, files[name])
            if card.sha256(target) != files[name]:
                raise ValueError(f'SHA-256 — {name}')
        check_cancel(cancel_event)

        def read_hash(name):
            path = writable(dst, name)
            return card.sha256(path) if path.is_file() else None

        # Keep the old index until cleanup succeeds, even when the receipt is gone.
        prune_previous(previous, files, read_hash, lambda n: writable(dst, n).unlink(), cancel_event)
        copy(src / MANIFEST, writable(dst, MANIFEST), digest(src / MANIFEST))
        if receipt(dst, files) != data:
            raise ValueError(f'SHA-256 — {MANIFEST}')
    finally:
        if snapshot(root, dst) != before:
            raise ValueError('Save / sauvegarde — SHA-256')
    check_cancel(cancel_event)
    part = writable(dst, RECEIPT).with_name(stamp.name + '.part')
    card.write(part, data)
    with created_on_disk(stamp):
        part.replace(stamp)
    return dict(ok=True, files=len(todo), bytes=sent)


def transfer_order(name):
    return name == 'sp00/textures.vtp', order(name)


def refresh_pack(todo, files, *, incomplete=False):
    pack = 'sp00/textures.vtp'
    # A previous FTP attempt may have finished the last texture but lost
    # the connection before refreshing an otherwise byte-identical pack.
    textures = files if incomplete else todo
    if pack in files and pack not in todo and any(n.startswith('sp00/') and n.endswith('.vtex') for n in textures):
        todo.append(pack)


def copy(source, target, expected):
    # card.copy_pack reports its verified resume position on stdout. Keep CLI
    # JSON clean, and charge only the bytes following that position.
    with created_on_disk(target), redirect_stdout(io.StringIO()) as log:
        card.copy_pack(source, target, expected)
    message = log.getvalue()
    offset = int(message.rpartition(' at byte ')[2]) if message else 0
    return source.stat().st_size - offset


def check_cancel(cancel):
    if cancel and cancel.is_set():
        raise InterruptedError('Cancelled / annulé')


def progress(callback, cancel, i, count, label):
    if callback:
        callback(i, count, label, 100 * i // count)
    check_cancel(cancel)


class Vita(Console):
    """Use the deployer's FTP login, paths and streaming reads."""
    def folder(self, path, required=False):
        # libftpvita skips the leading slash when looking up LIST paths.
        return super().folder('/' + path.lstrip('/'), required)

    def remove(self, name):
        # ftplib.delete rejects VitaShell's successful 226 response.
        reply = self.ftp.voidcmd('DELE ' + self.path(name))
        if reply[:3] not in ('200', '226', '250'):
            raise ftplib.error_reply(reply)

    def move(self, src, dst, *, replace=False):
        # A failed RNTO can leave an extra 226 queued on VitaShell. Only
        # replace verified transfer targets. Tutorial backups must be unique.
        if self.size(dst) is not None:
            if not replace:
                raise FileExistsError(dst)
            self.remove(dst)
        self.ftp.rename(self.path(src), self.path(dst))

    def size(self, name):
        try:
            return self.ftp.size(self.path(name))
        except ftplib.error_perm as exc:
            if not str(exc).startswith('550'):
                raise
            return None

    def ensure_path(self, name):
        parent = self.config['data']
        for part in name.split('/')[:-1]:
            parent += '/' + part
            if parent not in self.listed:
                try:
                    self.ftp.mkd(parent)
                except ftplib.error_perm as exc:
                    if not str(exc).startswith('550'):
                        raise
                self.listed[parent] = True

    def previous(self, prefix):
        """Only a completed transfer permits skipping reads of unchanged files."""
        raw = self.get(prefix + MANIFEST)
        files = parse_manifest(raw) if raw is not None else {}
        try:
            stamp = json.loads(self.get(prefix + RECEIPT) or b'null')
            if (isinstance(stamp, dict) and raw and identity(stamp) == stamp.get('id')
                    and hashlib.sha256(raw).hexdigest() == stamp.get('manifest_sha256')):
                return files, True
        except (ValueError, KeyError, TypeError):
            pass
        return files, False

    def send(self, name, stream, length, sha):
        self.ensure_path(name)
        part = name + '.part'
        offset = self.size(part) or 0
        if offset and offset <= length:
            prefix = hashlib.sha256()
            left = offset
            while left:
                chunk = stream.read(min(left, card.BLOCK))
                if not chunk:
                    raise ValueError(f'Changed / modifié — {name}')
                prefix.update(chunk)
                left -= len(chunk)
            if self.sha256(part, tries=1) != prefix.hexdigest():
                offset = 0
        else:
            offset = 0
        stream.seek(offset)
        if offset < length or not length:
            try:
                self.ftp.storbinary('STOR ' + self.path(part), stream, 262144, rest=offset or None)
            except ftplib.error_perm:
                if not offset:
                    raise
                stream.seek(0)
                offset = 0
                self.ftp.storbinary('STOR ' + self.path(part), stream, 262144)
        if self.size(part) != length or self.sha256(part, tries=1) != sha:
            raise ValueError(f'SHA-256 — {part}')
        self.move(part, name, replace=True)
        if self.size(name) != length:
            raise ValueError(name)
        return length - offset


def check_title(sfo):
    """Match the updater's PSF bounds and require one exact TITLE_ID string."""
    if len(sfo) < 20 or sfo[:8] != b'\0PSF\1\1\0\0':
        raise ValueError('Invalid param.sfo')
    keys, data, count = struct.unpack_from('<III', sfo, 8)
    if not 20 + 16 * count <= keys <= data <= len(sfo):
        raise ValueError('Invalid param.sfo tables')
    found = False
    for i in range(count):
        key, fmt, size, capacity, offset = struct.unpack_from('<HHIII', sfo, 20 + 16 * i)
        end = sfo.find(b'\0', keys + key, data)
        if end < 0 or size > capacity or data + offset + capacity > len(sfo):
            raise ValueError('Invalid param.sfo entry')
        if sfo[keys + key:end] == b'TITLE_ID':
            value = sfo[data + offset:data + offset + size]
            if found or fmt != 0x204 or value != TITLE_ID.encode('ascii') + b'\0':
                raise ValueError(f'Expected TITLE_ID {TITLE_ID}')
            found = True
    if not found:
        raise ValueError('Missing TITLE_ID')


def validate_vpk(path):
    if path.suffix.lower() != '.vpk' or not path.is_file():
        raise ValueError(str(path))
    try:
        with zipfile.ZipFile(path) as archive:
            names = [name.casefold() for name in archive.namelist()]
            for name in ('eboot.bin', 'sce_sys/param.sfo'):
                if names.count(name) != 1 or not archive.getinfo(name).file_size:
                    raise ValueError(f'Invalid VPK entry — {name}')
            if archive.getinfo('sce_sys/param.sfo').file_size >= 16384:
                raise ValueError('Oversized param.sfo')
            check_title(archive.read('sce_sys/param.sfo'))
            if archive.testzip() is not None:
                raise ValueError(f'Invalid VPK — {path}')
    except (zipfile.BadZipFile, KeyError) as exc:
        raise ValueError(f'Invalid VPK — {path} — {exc}') from exc


def disconnected(exc):
    return (isinstance(exc, (EOFError, ConnectionError, TimeoutError))
            or isinstance(exc, ftplib.error_temp) and str(exc)[:3] in ('421', '425', '426'))


@contextmanager
def session(address, data, lang):
    host, _, port = address.partition(':')
    try:
        vita = Vita(dict(host=host, port=int(port or 1337), data=data))
        with closing(vita.ftp):
            yield vita
    except (EOFError, OSError, ftplib.error_temp) as exc:
        if not disconnected(exc):
            raise
        raise RuntimeError(tr(lang, 'FTP connection lost. Check VitaShell and run it again.',
                              'Connexion FTP interrompue. Vérifiez VitaShell et relancez l’opération.')) from exc


def ftp(output, address, vpk=None, callback=None, cancel_event=None, lang='en'):
    base = 'ux0:/'
    if vpk:
        vpk = Path(vpk).expanduser()
        validate_vpk(vpk)
    else:
        source = checked(Path(output).expanduser().resolve(), APP_DATA)
        files = verified_output(source, cancel_event=cancel_event)
    with session(address, base.rstrip('/'), lang) as vita:
        if vpk:
            with vpk.open('rb') as stream:
                sent = vita.send('me_vita.vpk', stream, vpk.stat().st_size, digest(vpk))
            return dict(ok=True, files=1, bytes=sent, path=base + 'me_vita.vpk')
        prefix = APP_DATA + '/'
        stamp = prefix + RECEIPT
        data = receipt(source, files)
        previous, complete = vita.previous(prefix)
        todo = []
        for name in sorted(files, key=transfer_order):
            check_cancel(cancel_event)
            remote = prefix + name
            if (vita.size(remote) != (source / name).stat().st_size
                    or ((not complete or previous.get(name) != files[name])
                        and vita.sha256(remote, tries=1) != files[name])):
                todo.append(name)
        refresh_pack(todo, files, incomplete=not complete)
        check_cancel(cancel_event)
        if vita.size(prefix + BUILD_RECEIPT) is not None:
            vita.remove(prefix + BUILD_RECEIPT)
        if not todo and previous == files and vita.get(stamp) == data:
            return dict(ok=True, files=0, bytes=0)
        if vita.size(stamp) is not None:
            vita.remove(stamp)
        sent = 0
        for i, name in enumerate(todo, 1):
            progress(callback, cancel_event, i, len(todo), name)
            path = source / name
            with path.open('rb') as stream:
                sent += vita.send(prefix + name, stream, path.stat().st_size, files[name])

        def read_hash(name):
            remote = prefix + name
            return None if vita.size(remote) is None else vita.sha256(remote, tries=1)

        prune_previous(previous, files, read_hash, lambda n: vita.remove(prefix + n), cancel_event)
        for name, payload in ((prefix + MANIFEST, (source / MANIFEST).read_bytes()), (stamp, data)):
            check_cancel(cancel_event)
            vita.send(name, io.BytesIO(payload), len(payload), hashlib.sha256(payload).hexdigest())
        return dict(ok=True, files=len(todo), bytes=sent)
