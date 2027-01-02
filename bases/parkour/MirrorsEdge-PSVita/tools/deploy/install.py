#!/usr/bin/env python3
"""Send a release to the console, or check the one that is there.

    python install.py CONFIG.json plan
    python install.py CONFIG.json install
    python install.py CONFIG.json verify [--full]
    python install.py CONFIG.json adopt

A packed receipt selects WORK/mepak automatically. Add --mepak to require one.
An interrupted drive transfer retains a .part file. Its matching prefix is reused.

Only files with a green receipt are sent (release.py). The console keeps the manifest and the
receipt of what it holds, so an install sends the difference. The receipt goes away first and
comes back last: a console without one holds an unfinished install, and running install again
completes it. Saves are never written; the install stops if they change.

`plan` lists stale zone files that `install` will remove. `verify` and `adopt` refuse them.
Only the chapters that the configuration names are cleaned ("chapters", what the release holds).
A chapter leaves the console only when "remove_chapters" names it.
`verify` compares the receipt, data sizes and every app file. With --full it also hashes all data.
`adopt` is for a console filled by other means: it reads every file back, and writes the manifest
and the receipt only when all of them are the ones of the release. It sends nothing else.

`--drive X:` does the same on the memory card, mounted on this PC by the USB mode of VitaShell: same plan, same order,
same receipt. It refuses a drive without the app of the configuration, copies the saves to the work folder before it
writes, reads each file back from the card, never leaves the route of the automatic player there, and ejects the drive.
Wi-Fi stays the default. With the Python of Windows, `--files-at \\\\wsl.localhost\\NAME` says where the Linux paths of the
configuration begin. `--drive FOLDER` rehearses on a plain folder.

`--override REASON` accepts files without a receipt. The reason goes into the receipt.
"""
import argparse
import fnmatch
import ftplib
import hashlib
import io
import json
import re
import subprocess
import sys
import time
from pathlib import Path

import card
import mepak
from release import (EBOOT, LEVEL_PACK, MANIFEST, RECEIPT, Refused, app_inventory, app_payload,
                     check_level_pack, digests, identity, manifest_text, parse_manifest)

APP = "app0:/"
DONE = "flight.done"  # the last file of a run, for a program that knows it
LEAVE = 15  # seconds after it: the process itself still has to end
PLAYER_FILES = ("flight.route", "flight.watch")
CLOSING = 240  # seconds after the end of a run, for a program that does not write it


def launch_log(console, offset=0):
    """Reassemble a bounded launch, or apply the saved offset to an older append-only build."""
    data = console.get("boot.log") or b""
    header = b"MEDGE0001 boot"

    def split(segment):
        match = re.search(rb"^boot continuation bytes=(\d{1,5})\n", segment[:(32 << 10) + 48], re.M)
        if not match or match.start() != int(match[1]):
            return b"", segment
        return segment[:match.start()], segment[match.end():]

    prefix, tail = split(data)
    if prefix and re.match(rb"MEDGE0001 boot [^\n]* log=bounded\r?\n", prefix):
        previous = console.get("boot.log.prev") or b""
        if not previous.startswith(prefix):
            raise Refused("incomplete boot log, mismatched launch header")
        old_prefix, body = split(previous)
        if old_prefix:
            # At least three segments. The first line of the retained tail
            # may start in a discarded segment. Never splice it into the header.
            if old_prefix != prefix:
                raise Refused("incomplete boot log, mismatched continuation")
            return prefix + body + tail
        return previous + tail
    if data and header not in data:
        previous = console.get("boot.log.prev") or b""
        if not re.match(rb"MEDGE0001 boot [^\n]* log=bounded\r?\n", previous):
            raise Refused("incomplete boot log, launch header lost")
        data = previous + data
    if re.match(rb"MEDGE0001 boot [^\n]* log=bounded\r?\n", data) and data.count(header) == 1:
        return data
    return data[offset:]


class Console:
    """The few FTP operations of an install. Paths are relative to the data or app folder."""

    def __init__(self, config):
        self.config = config
        self.connect()
        self.listed = {}

    def connect(self):
        self.ftp = ftplib.FTP()
        self.ftp.connect(self.config["host"], self.config.get("port", 1337), timeout=30)
        self.ftp.login()
        self.ftp.voidcmd("TYPE I")

    def path(self, name):
        root = self.config["app" if name.startswith(APP) else "data"]
        name = name.removeprefix(APP)
        assert ".." not in name.split("/") and ":" not in name and not name.startswith("/"), name
        return root + "/" + name

    def folder(self, path, required=False):
        """Sizes by name, None for a folder. Empty when the path does not exist."""
        if path not in self.listed:
            rows = []
            try:
                self.ftp.retrlines("LIST " + path, rows.append)
            except ftplib.error_perm as e:
                if required:
                    raise Refused(f"cannot list {path}: {e}") from e
                return {}
            split = [r.split(maxsplit=8) for r in rows]
            self.listed[path] = {r[8]: None if r[0][0] == "d" else int(r[4]) for r in split
                                 if len(r) == 9 and r[8] not in (".", "..")}
        return self.listed[path]

    def size(self, name):
        parent, _, last = self.path(name).rpartition("/")
        return self.folder(parent).get(last)

    def get(self, name):
        if self.size(name) is None:
            return None
        data = io.BytesIO()
        self.ftp.retrbinary("RETR " + self.path(name), data.write, blocksize=65536)
        return data.getvalue()

    def sha256(self, name, tries=3):
        """Hash of a file, read without keeping it in memory. A dropped connection is opened again."""
        while True:
            tries -= 1
            sha = hashlib.sha256()
            try:
                self.ftp.retrbinary("RETR " + self.path(name), sha.update, blocksize=262144)
                return sha.hexdigest()
            except (OSError, EOFError, ftplib.error_temp):
                if not tries:
                    raise
                time.sleep(2)
                self.connect()

    def ensure(self, folder):
        if folder in (self.config["app"], self.config["data"]):
            return
        parent, _, last = folder.rpartition("/")
        self.ensure(parent)
        if last not in self.folder(parent):
            self.ftp.mkd(folder)
            self.folder(parent)[last] = None

    def put(self, name, data):
        parent, _, last = self.path(name).rpartition("/")
        self.ensure(parent)
        self.ftp.storbinary("STOR " + self.path(name), io.BytesIO(data), blocksize=65536)
        self.folder(parent)[last] = len(data)
        if self.ftp.size(self.path(name)) != len(data):
            # The session that sent eboot.bin was seen to give another size for minutes, while the file was whole
            # and a new session gave the right one. The content is compared at the end of the install.
            self.connect()
            size = self.ftp.size(self.path(name))
            if size != len(data):
                raise Refused(f"{name}: {size} bytes on the console, {len(data)} sent")

    def put_pack(self, name, source, expected):
        # FTP restarts an interrupted file. Keep memory bounded for large archives.
        path = self.path(name)
        with source.open("rb") as stream:
            self.ftp.storbinary("STOR " + path, stream, blocksize=262144)
        parent, _, last = path.rpartition("/")
        self.folder(parent)[last] = self.ftp.size(path)
        if self.size(name) != source.stat().st_size or self.sha256(name) != expected:
            raise Refused("read-back differs: " + name)

    def delete(self, name):
        if self.size(name) is not None:
            self.ftp.delete(self.path(name))
            parent, _, last = self.path(name).rpartition("/")
            del self.folder(parent)[last]

    def remove_stale(self, names):
        """Check each affected directory again before publishing a receipt."""
        folders = {}
        for name in names:
            parent = self.path(name).rpartition("/")[0]
            folders.setdefault(parent, []).append(name)
        for parent, paths in folders.items():
            for name in paths:
                try:
                    self.delete(name)
                except ftplib.error_perm as e:
                    raise Refused(f"cannot remove {name}: {e}") from e
            self.listed.pop(parent, None)
            remaining = self.folder(parent, required=True)
            for name in paths:
                if name.rpartition("/")[2] in remaining:
                    raise Refused("still present after removal: " + name)
                print("removed", name, flush=True)


class Drive(Console):
    """The same operations on the memory card as a drive of this PC."""

    def __init__(self, config, name):
        # The route starts the automatic player by itself, so it is neither sent nor left by this way in.
        config["host_only"] = [*config.get("host_only", []), *PLAYER_FILES]
        self.config, self.listed = config, {}
        self.root, self.letter = card.root_of(name, *(config[k].partition(":")[2].strip("/") for k in ("app", "data")))

    def real(self, path):
        return self.root / path.partition(":")[2].strip("/")

    def folder(self, path, required=False):
        if path not in self.listed:
            try:
                rows = [(p.name, None if p.is_dir() else p.stat().st_size) for p in self.real(path).iterdir()]
            except OSError as e:
                if required or self.real(path).exists():
                    raise Refused(f"cannot list {path}: {e}") from e
                return {}
            self.listed[path] = dict(rows)
        return self.listed[path]

    def get(self, name):
        return None if self.size(name) is None else b"".join(card.pieces(self.real(self.path(name))))

    def sha256(self, name, tries=1):
        return card.sha256(self.real(self.path(name)))

    def ensure(self, folder):
        parent, _, last = folder.rpartition("/")
        if folder not in (self.config["app"], self.config["data"]) and self.folder(parent).get(last, 0) is not None:
            self.ensure(parent)
            self.real(folder).mkdir()
            self.folder(parent)[last] = None

    def put(self, name, data):
        parent, _, last = self.path(name).rpartition("/")
        self.ensure(parent)
        card.write(self.real(self.path(name)), data)
        self.folder(parent)[last] = len(data)

    def put_pack(self, name, source, expected):
        path = self.real(self.path(name))
        card.copy_pack(source, path, expected)
        parent, _, last = self.path(name).rpartition("/")
        self.folder(parent).pop(last + ".part", None)
        self.folder(parent)[last] = path.stat().st_size

    def delete(self, name):
        if self.size(name) is not None:
            try:
                self.real(self.path(name)).unlink()
            except OSError as e:
                raise Refused(f"cannot remove {name}: {e}") from e
            parent, _, last = self.path(name).rpartition("/")
            del self.folder(parent)[last]

    def before_writing(self, size):
        """The saves are copied to the work folder and compared, and the files fit."""
        card.check_room(self.root, size)
        there = Path(self.config["work"]).expanduser() / "saves" / time.strftime("%Y%m%d-%H%M%S")
        saves = protected(self, self.config)
        for name, sha in saves.items():
            copy = there / name
            copy.parent.mkdir(parents=True, exist_ok=True)
            copy.write_bytes(self.get(name))
            if hashlib.sha256(copy.read_bytes()).hexdigest() != sha:
                raise Refused(f"the copy of {name} differs from the card")
        print(f"{len(saves)} saves copied to {there} and compared" if saves else "no saves on the card", flush=True)
        for name in self.player_files():
            self.delete(name)

    def player_files(self):
        return [n for n in PLAYER_FILES if self.size(n) is not None]

    def leave(self):
        if not self.letter:
            return print("a folder, not a card: nothing to eject")
        left = card.eject(self.letter)
        print("NOT EJECTED: " + left if left else f"{self.letter}: is ejected, the cable may leave")


def signs_end(eboot):
    """This program writes DONE when it has closed its other files."""
    return DONE.encode() in eboot


def wait_done(connect, limit, clock=time.time, sleep=time.sleep):
    """Return when the files of the run may be read. Reads in the seconds when the program closes once left the
    console frozen, with its FTP silent, so it is asked for nothing else than the size of DONE."""
    while True:
        console = connect()
        try:
            console.ftp.size(console.path(DONE))
            break
        except ftplib.error_perm:  # not there yet
            if clock() >= limit:
                raise Refused(f"no {DONE} after the time limit: the program did not close, read nothing") from None
        finally:
            console.ftp.close()
        sleep(10)
    sleep(LEAVE)


def load(config, override=""):
    """The files to send and their receipt. Refuses anything that the receipt does not describe."""
    out, work = Path(config["out"]).expanduser(), Path(config["work"]).expanduser()
    path = work / "receipt.json"
    green = json.loads(path.read_text(encoding="utf-8")) if path.is_file() and not override else {}
    packed = green.get("mepak")
    if config.get("require_mepak") and not packed:
        raise Refused("--mepak requires a packed release receipt")
    if packed:
        if not isinstance(packed, dict) or packed.get("format") != mepak.FORMAT:
            raise Refused("unknown packed release format")
        out = work / "mepak"
    files = digests(out, skip=(RECEIPT, MANIFEST))
    text = manifest_text(files)
    sha = hashlib.sha256(text.encode()).hexdigest()
    if override:
        receipt = dict(version=2, override=override, files=len(files), manifest_sha256=sha)
    elif not path.is_file():
        raise Refused("no receipt: run release.py")
    else:
        receipt = green
        if receipt["id"] != identity(receipt):
            raise Refused("the receipt was edited")
        if "app_files" not in receipt:
            raise Refused("receipt has no app file list: rerun release.py")
        if receipt["manifest_sha256"] != sha:
            raise Refused("the files are not the ones of the receipt")
    app = app_payload(config, out, files)
    inventory = app_inventory(app)
    if override:
        receipt["app_files"] = inventory
        receipt["id"] = identity(receipt)
    elif receipt["app_files"] != inventory:
        raise Refused("the app files differ from the receipt")
    sent = set(shipped(files, config))
    archives = {p for p in files if p.endswith(".mepak")}
    if archives:
        if not packed or not archives <= sent:
            raise Refused("packed files require a complete packed release receipt")
        try:
            virtual = mepak.view(work, archives)
        except ValueError as e:
            raise Refused(str(e)) from e
        if any(f"{n[:-6]}/levels.vlp" not in virtual for n in archives if n != "base.mepak"):
            raise Refused("missing packed level directory")
        # me_stream_pack still checks the original VLP3 cook. The receipt binds
        # the resulting archive separately, including every scene and sidecar.
        check_level_pack(config, virtual, receipt)
    else:
        if packed:
            raise Refused("packed release has no archives")
        check_level_pack(config, files, receipt)
    check_level_files(files, sent)
    return out, files, text, receipt, app


def check_level_files(files, sent, *, packing=False):
    """Preserve level inputs when host-only filters are applied to the loose stage."""
    for chapter in {name.partition("/")[0] for name in files if name.count("/") == 1 and name.endswith(LEVEL_PACK)}:
        required = re.compile(re.escape(chapter) + r"/(?:levels\.(?:vlp|reach)|chapter\.tsv|[EL]\d+/.*\.vsc(?:\.vsl)?)")
        for name in files:
            if name not in sent and (required.fullmatch(name) or (packing and name == chapter + "/levels.mirror")):
                raise Refused("install would omit " + name)


# Which zone folder gives a package that several of them hold: Sp01VitaSession::prepare_chapter_content decides on
# the console, and this is its text. A test compares the two, so the loader cannot change its order alone.
LOADER_ORDER = ("std::vector<size_t> order; for (size_t i = 0; i < chapter_->zones.size(); ++i) order.push_back(i); "
                "if (chapter_->id == \"SP01b\") std::rotate(order.begin() + 1, order.begin() + 2, order.end());")


def loader_order(name):
    """Sort key: the zones of a chapter as the loader asks them, by number, with E1 last in SP01b, then its live sets."""
    zone = re.match(r"([^/]+)/([EL])([0-9]+)/", name)
    if not zone:
        return name, 0, 0, name
    return zone[1], 2 if zone[2] == "L" else zone[1] == "sp01b" and zone[3] == "1", int(zone[3]), name


# Tables that the program reads on the card, although their ending is also that of the reports, which "host_only" keeps here.
# A test reads the sources and fails when the program opens another one.
RUNTIME = re.compile(r"[^/]+/chapter\.tsv|particles/(?:looks|shapes)\.tsv|films/films\.tsv|(?:[^/]+/)+characters/marks\.tsv")


def shipped(files, config):
    """Data files only. The executable and VPK contents go to the app folder separately."""
    seen, names = {}, []
    for name in sorted(files, key=loader_order):
        if name == EBOOT or name.lower().endswith(".vpk"):
            continue
        if name.endswith(tuple(config.get("host_only", []))) and not RUNTIME.fullmatch(name):
            continue
        if any(fnmatch.fnmatch(name, p) for p in config.get("once", [])):
            first = seen.setdefault((name.partition("/")[0], name.rpartition("/")[2]), name)
            if files[first] != files[name]:
                raise Refused(f"{first} and {name} should be the same file")
            if first != name:
                continue
        names.append(name)
    return names


def order(name):
    """Indexes after the files they name."""
    return (name.endswith((".gen", ".vsc", ".sources", ".id")), name)


def on_card(config):
    """The names of the receipt and the manifest on the console. A package that goes on top of a release has its own."""
    name = config.get("package", "build")
    if not re.fullmatch(r"[a-z0-9_]+", name):
        raise Refused("not the name of a package: " + name)
    return name + ".receipt", name + ".manifest"


def check_base(console, receipt):
    """A package that goes on top of a release needs that very one: its files are made for one exact program."""
    if "base" in receipt:
        there = json.loads(console.get(RECEIPT) or b"null")
        if not there or there["id"] != receipt["base"]:
            raise Refused(f"this package goes on top of {receipt['base']}, and the console holds {there and there['id']}")


def left_behind(console, receipt):
    """Packages on the console that went on top of another release: the program refuses their files."""
    for name, size in sorted(console.folder(console.config["data"]).items()):
        if "base" not in receipt and size is not None and name.endswith(".receipt") and name != RECEIPT:
            if json.loads(console.get(name)).get("base") != receipt["id"]:
                yield name.removesuffix(".receipt")


def console_state(console):
    """Manifest of the console, and whether a receipt says that it is complete."""
    receipt_name, manifest_name = on_card(console.config)
    text = console.get(manifest_name)
    if text is None:
        return {}, None
    receipt = console.get(receipt_name)
    receipt = json.loads(receipt) if receipt else None
    if receipt and receipt["manifest_sha256"] != hashlib.sha256(text).hexdigest():
        raise Refused("the console manifest is not the one of its receipt")
    return parse_manifest(text.decode()), receipt


# The game discovers these files even when neither manifest names them. Only
# descend into known build folders. Never prune a whole zone or follow a path
# from a previous manifest. alc3.strict is a switch, like the .flag files.
COLLISION = r"alc3\.(?:sources|receipt)"
SCENE = r"(?:[\w.-]+\.vsc(?:\.vsl)?|scene\.meta|textures\.vtp(?:\.gen)?)"
# Sp01VitaCharacters probes optional rigs and enumerates cooked weapon exports.
CHARACTERS = (r"cast\.list|bodies\.list|weapon-paths\.list|body-[\w-]+\.vsk|weapon-[\w.-]+-[1-9][0-9]*\.vsk|"
              r"(?:celeste|cop-(?:patrol|swat))(?:\.vsk|-stand\.van)|"
              r"(?:cop-patrol-(?:head[45]|riot)|cop-support|helicopter|bag|pigeon|kate)\.vsk")


LANGUAGES = ("FRA", "INT", "DEU", "ESN", "ITA", "POL", "RUS", "CZE", "HUN", "POR")  # tools/me_languages.py
CHAPTER = re.compile(r"sp00|sp01_z0|sp01_z2|sp01b|sp0[2-9]")


def chapters_in(names):
    return {n.partition("/")[0] for n in names if "/" in n and CHAPTER.fullmatch(n.partition("/")[0])} | {
        n[:-6] for n in names if n.endswith(".mepak") and mepak.STORY.fullmatch(n[:-6])}


def packed_paths(config, owned):
    packs = [n for n in owned if n.endswith(".mepak")]
    if not packs:
        return set()
    try:
        return mepak.view(Path(config["work"]).expanduser(), packs)
    except ValueError as e:
        raise Refused(str(e)) from e


def cleaned_chapters(config, owned):
    """The chapters whose unlisted files may go. The configuration names what the release holds, so a chapter that a
    recipe lost or gained by mistake is refused, and another chapter on the console is never touched unasked."""
    if config.get("chapters") is None:
        raise Refused("the configuration names no chapters: list the ones of this release under \"chapters\"")
    held = chapters_in(set(owned) | packed_paths(config, owned))
    named, removed = set(config["chapters"]), set(config.get("remove_chapters", []))
    for name in sorted(named | removed):
        if not CHAPTER.fullmatch(name):
            raise Refused("unknown chapter " + name)
    for name in sorted(held - named):
        raise Refused(f"{name} is in the release and the configuration does not name it")
    for name in sorted(named - held):
        raise Refused(f"{name} is named and the release holds none of it; to remove a chapter, use \"remove_chapters\"")
    for name in sorted(held & removed):
        raise Refused(f"{name} is in the release and in remove_chapters")
    return named | removed


def stale_zone_files(console, owned):
    """Find unowned files that can activate a zone or override its cooked data."""
    data, cleaned = console.config["data"], cleaned_chapters(console.config, owned)
    protected = tuple(p.rstrip("/").casefold() + "/" for p in console.config.get("protect", []))
    stale = []
    virtual = packed_paths(console.config, owned)
    if virtual:
        # Loose overrides are intentional. Never erase an untracked or edited
        # file. A bypass flag keeps the entire existing loose installation.
        if console.size("loose_files.flag") is not None:
            print("loose_files.flag present: archives disabled, keeping loose files")
        else:
            old, _ = console_state(console)
            for name in sorted(virtual.intersection(old) - owned):
                if console.size(name) is None:
                    continue
                if name.casefold().startswith(protected):
                    raise Refused("packed file in protected folder: " + name)
                if console.sha256(name) == old[name]:
                    stale.append(name)
                else:
                    print("keeping edited loose override", name)
        owned = owned | virtual

    def scan(folder, pattern):
        rows = console.folder(data + "/" + folder, required=True)
        for name, size in rows.items():
            path = folder + "/" + name
            if size is not None and re.fullmatch(pattern, name) and path not in owned:
                if path.casefold().startswith(protected):
                    raise Refused("stale zone file in protected folder: " + path)
                stale.append(path)
        return {name for name, size in rows.items() if size is None}

    def zone(folder, markers):
        dirs = scan(folder, markers + "|" + COLLISION + r"|stream-[^/\\:\r\n]*\.txt")
        if "plain" in dirs:
            scan(folder + "/plain", r"me-boot\.id|[\w.-]+\.amb")
        if "scene" in dirs:
            scene = scan(folder + "/scene", SCENE)
            if "characters" in scene:
                scan(folder + "/scene/characters", CHARACTERS)
        return dirs

    for chapter, size in console.folder(data, required=True).items():
        if size is not None and chapter.endswith(".mepak") and chapter not in owned:
            stem = chapter[:-6]
            if stem in cleaned or (stem == "base" and "package" not in console.config):
                previous, _ = console_state(console)
                if chapter not in previous and stem not in console.config.get("remove_chapters", []):
                    raise Refused("unmanaged archive would shadow loose data: " + chapter)
                stale.append(chapter)
        if size is not None or chapter not in cleaned:
            continue
        if chapter == "sp00":
            dirs = scan(chapter, r"SP00\.vsc(?:\.vsl)?|textures\.vtp")
            if "collision" in dirs:
                scan(chapter + "/collision", COLLISION)
            continue
        if chapter in ("sp01_z0", "sp01_z2"):
            dirs = zone(chapter, r"zone[02]\.levels")
        else:
            dirs = scan(chapter, r"levels\.vlp")
            for name in dirs:
                if re.fullmatch(r"E[0-9]+", name):
                    zone(chapter + "/" + name, r"zone\.levels")
            if "textures" in dirs:
                scan(chapter + "/textures", r"textures\.gen")
            if "screens" in dirs:
                scan(chapter + "/screens", r"[0-9a-f]{16}\.film")
            if "characters" in dirs:
                scan(chapter + "/characters", CHARACTERS)
        if "audio" in dirs:
            audio = chapter + "/audio"
            languages = console.folder(data + "/" + audio, required=True)
            for lang, size in languages.items():
                if size is None and lang in LANGUAGES:
                    scan(audio + "/" + lang, r"audio\.vap|audio\.vst|audio-manifest\.txt")
    return sorted(stale)


def check_zones(stale):
    if stale:
        raise Refused("unlisted zone files: " + ", ".join(stale))


def app_changes(console, inventory):
    """Compare actual bytes even if the previous receipt says the app is complete."""
    changes = {}
    for name, info in inventory.items():
        size = console.size(APP + name)
        if size is None:
            changes[name] = "missing"
        elif size != info["size"]:
            changes[name] = "size differs"
        else:
            try:
                if console.sha256(APP + name) != info["sha256"]:
                    changes[name] = "SHA-256 differs"
            except ftplib.error_perm as e:
                raise Refused(f"cannot read {APP}{name}: {e}") from e
    return changes


def check_app(changes):
    if changes:
        raise Refused(", ".join(f"{APP}{name}: {reason}" for name, reason in changes.items()))


def difference(console, out, files, config, inventory, *, repair=False):
    names = shipped(files, config)
    if repair and any(name.endswith(".mepak") for name in names):
        # Validate ownership before any writes. Delay hashing loose overrides
        # until after the transfer, just before deciding which may be deleted.
        cleaned_chapters(config, set(names))
        stale = None
    else:
        stale = stale_zone_files(console, set(names))
    there, receipt = console_state(console)
    todo, equal = [], []
    for k in names:
        same = console.size(k) == (out / k).stat().st_size
        if same and k.endswith(".mepak") and (repair or not receipt):
            # A full read-back failure must be repairable by rerunning install.
            if console.sha256(k) == files[k]:
                equal.append(k)
            else:
                todo.append(k)
            continue
        if same and k not in there and console.sha256(k) == files[k]:
            equal.append(k)  # left by an install that stopped or was taken back: no manifest names it, so its bytes were read
        elif not same or there.get(k) != files[k]:
            todo.append(k)
    if equal:
        print(f"{len(equal)} files, {sum((out / k).stat().st_size for k in equal) / 1e6:.0f} MB: already on the console and equal, read back and not sent",
              flush=True)
    return sorted(todo, key=order), app_changes(console, inventory), stale, receipt


def protected(console, config):
    """Hash of every file that an install must leave alone."""
    state = {}
    for folder in config.get("protect", []):
        for name, size in sorted(console.folder(config["data"] + "/" + folder).items()):
            if size is not None:
                state[folder + "/" + name] = hashlib.sha256(console.get(folder + "/" + name)).hexdigest()
    return state


def install(console, config, override=""):
    out, files, text, receipt, app = load(config, override)
    check_base(console, receipt)
    todo, changed, stale, old = difference(console, out, files, config, receipt["app_files"], repair=True)
    before = protected(console, config)
    if isinstance(console, Drive):
        room = sum((out / k).stat().st_size for k in todo) + sum(len(app[k]) for k in changed)
        for k in todo:
            if k.endswith(".mepak"):
                room -= min(console.size(k + ".part") or 0, (out / k).stat().st_size)
        console.before_writing(room)
    receipt_name, manifest_name = on_card(config)
    console.delete(receipt_name)
    console.delete(DONE)
    # The old manifest is the only durable ownership record for loose files.
    # Keep it and the loose data through every archive's complete read-back.
    # An interruption during cleanup still leaves the remaining names there.
    pending = []
    for name in todo:
        if name.endswith(".mepak"):
            console.put_pack(name, out / name, files[name])
        else:
            pending.append(name)
    if stale is None:
        console.listed.clear()
        stale = stale_zone_files(console, set(shipped(files, config)))
    console.remove_stale(stale)
    whole = {k: files[k] for k in shipped(files, config) if k not in pending}
    console.put(manifest_name, manifest_text(whole).encode())
    for i, name in enumerate(pending, 1):
        data = (out / name).read_bytes()
        if hashlib.sha256(data).hexdigest() != files[name]:
            raise Refused(f"{name} changed during the install")
        console.put(name, data)
        whole[name] = files[name]
        if i % 25 == 0:
            console.put(manifest_name, manifest_text(whole).encode())
            print(f"{i}/{len(pending)} {name}", flush=True)
    wrong = [k for k in pending if hashlib.sha256(console.get(k)).hexdigest() != files[k]]
    if wrong:
        raise Refused("read-back differs: " + ", ".join(wrong[:5]))
    for name in sorted(changed, key=lambda n: (n == EBOOT, n)):
        console.put(APP + name, app[name])
    check_app(app_changes(console, {name: receipt["app_files"][name] for name in changed}))
    if protected(console, config) != before:
        raise Refused("a protected file changed")
    console.put(manifest_name, text.encode())
    console.put(receipt_name, json.dumps(receipt).encode())
    print(f"installed {receipt['id']}, {len(todo) + len(changed)} files sent and read back"
          + (f", was {old['id']}" if old else ""))
    write_card(console, config, receipt)
    say_left_behind(console, receipt)


def check_shadows(console, config, names):
    """Inspect only directories that can contain an archive member, including unlisted files."""
    virtual = packed_paths(config, names)
    if not virtual or console.size("loose_files.flag") is not None:
        return
    tree = {}
    for member in virtual:
        node = tree
        for part in member.casefold().split("/"):
            node = node.setdefault(part, {})
    pending = [("", tree)]
    while pending:
        prefix, node = pending.pop()
        for name, size in console.folder(config["data"] + prefix, required=True).items():
            child = node.get(name.casefold())
            if child is None:
                continue
            path = prefix + "/" + name
            if size is None and child:
                pending.append((path, child))
            elif size is not None and not child:
                raise Refused("loose file shadows a packed member: " + path[1:])


def read_back(console, out, files, config, inventory):
    """Finish the full read-back after checking the app files."""
    names = shipped(files, config)
    check_shadows(console, config, names)
    wrong = [k for k in names if console.size(k) != (out / k).stat().st_size]
    if wrong:
        raise Refused(f"{len(wrong)} files have another size: " + ", ".join(wrong[:5]))
    total, done, begin, shown = sum((out / k).stat().st_size for k in names), 0, time.monotonic(), 0
    for i, name in enumerate(names, 1):
        if console.sha256(name) != files[name]:
            raise Refused("read-back differs: " + name)
        done += (out / name).stat().st_size
        if time.monotonic() - shown > 30:
            shown = time.monotonic()
            print(f"{i}/{len(names)} {done / 1e6:.0f}/{total / 1e6:.0f} MB, "
                  f"{done / 1e6 / max(shown - begin, 1):.1f} MB/s", flush=True)
    total += sum(info["size"] for info in inventory.values())
    print(f"{len(names) + len(inventory)} files read back, {total / 1e6:.0f} MB, all equal")


def say_left_behind(console, receipt):
    for name in left_behind(console, receipt):
        print(f"LEFT OF ANOTHER RELEASE: {name}. Install its package of this release too")


def write_card(console, config, receipt):
    """The card file of the configuration: the next package may not lack what this release holds (gates/lineage.py)."""
    if config.get("card") and "base" not in receipt and not (isinstance(console, Drive) and not console.letter):  # a folder is a rehearsal
        text = json.dumps(dict(commit=receipt.get("commit", ""), receipt=receipt["id"], installed=time.strftime("%Y-%m-%d %H:%M")))
        Path(config["card"]).expanduser().write_text(text + "\n", encoding="utf-8")


def adopt(console, config):
    out, files, text, receipt, _ = load(config)
    check_base(console, receipt)
    check_zones(stale_zone_files(console, set(shipped(files, config))))
    before = protected(console, config)
    check_app(app_changes(console, receipt["app_files"]))
    read_back(console, out, files, config, receipt["app_files"])
    if protected(console, config) != before:
        raise Refused("a protected file changed")
    receipt_name, manifest_name = on_card(config)
    console.delete(receipt_name)
    console.put(manifest_name, text.encode())
    console.put(receipt_name, json.dumps(receipt).encode())
    write_card(console, config, receipt)
    say_left_behind(console, receipt)
    print("the console holds", receipt["id"])


def verify(console, config, full=False):
    """Check the receipt, every app file and the sizes of all shipped data."""
    out, files, _, receipt, _ = load(config)
    check_base(console, receipt)
    todo, changed, stale, there = difference(console, out, files, config, receipt["app_files"])
    check_zones(stale)
    check_app(changed)
    if there and "app_files" not in there:
        raise Refused("console receipt has no app file list: reinstall the release")
    if not there or there["id"] != receipt["id"]:
        raise Refused(f"the console holds {there and there['id']}, not {receipt['id']}")
    if there != receipt:
        raise Refused("the console receipt was edited")
    if isinstance(console, Drive) and console.player_files():
        raise Refused("the automatic player would start: " + ", ".join(console.player_files()))
    if todo:
        raise Refused(f"{len(todo)} files differ: " + ", ".join(todo[:5]))
    if full:
        read_back(console, out, files, config, receipt["app_files"])
    print("the console holds", receipt["id"])


def at_wsl(config, folder):
    """The configuration names Linux paths, and this is the Python of Windows: folder is \\\\wsl.localhost\\NAME."""
    distro = re.fullmatch(r"[\\/]{2}wsl(?:\.localhost|\$)[\\/]([\w.-]+)[\\/]?", folder)
    if not distro:
        raise SystemExit("--files-at wants \\\\wsl.localhost\\NAME")
    folder = folder.rstrip("/\\")
    config["work"], config["out"] = folder + config["work"], folder + config["out"]
    config["cook"]["tools"] = [folder + p for p in config["cook"]["tools"]]
    if drive := re.match(r"/mnt/([a-z])/", config.get("card", "")):
        config["card"] = drive[1] + ":/" + config["card"][7:]
    config["files_at"], config["linux"] = folder + "/", ["wsl.exe", "-d", distro[1], "--exec"]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("config")
    parser.add_argument("action", choices=("plan", "install", "verify", "adopt"))
    parser.add_argument("--mepak", action="store_true", help="require a packed receipt (otherwise detected automatically)")
    parser.add_argument("--full", action="store_true", help="verify: read every file back")
    parser.add_argument("--override", default="", metavar="REASON")
    parser.add_argument("--drive", metavar="X:", help="the memory card as a drive of this PC, in place of Wi-Fi")
    parser.add_argument("--files-at", default="", metavar="FOLDER", help="with --drive: where the paths of the configuration begin")
    a = parser.parse_args()
    config = json.loads(Path(a.config).read_text(encoding="utf-8"))
    if a.mepak:
        config["require_mepak"] = True
    shell = ["bash", "-c"]
    if a.files_at:
        at_wsl(config, a.files_at)
        shell = [*config["linux"], *shell]
    try:
        if a.action in ("install", "adopt") and config.get("guard"):
            # For example: is the console reserved for this work?
            if subprocess.run([*shell, config["guard"]]).returncode:
                raise Refused("the guard command refused the console")
        console = Drive(config, a.drive) if a.drive else Console(config)
        if a.action == "plan":
            out, files, _, receipt, app = load(config, a.override)
            todo, changed, stale, there = difference(console, out, files, config, receipt["app_files"])
            for name in [*stale, *(console.player_files() if a.drive else [])]:
                print("would remove", name)
            there_too = {n for n, s in console.folder(config["data"], required=True).items() if s is None and CHAPTER.fullmatch(n)}
            there_too |= chapters_in(console.folder(config["data"]))
            if there_too - cleaned_chapters(config, shipped(files, config)):
                print("left alone:", ", ".join(sorted(there_too - cleaned_chapters(config, shipped(files, config)))))
            say_left_behind(console, receipt)
            for name, reason in changed.items():
                print(f"{APP}{name}: {reason}")
            size = sum((out / k).stat().st_size for k in todo) + sum(len(app[k]) for k in changed)
            print(f"console {there and there['id']}, release {receipt['id']}: "
                  f"{len(todo) + len(changed)} files, {size / 1e6:.0f} MB, {len(stale)} removals")
        elif a.action == "install":
            install(console, config, a.override)
        elif a.action == "adopt":
            adopt(console, config)
        else:
            verify(console, config, a.full)
        if a.drive and a.action != "plan":
            console.leave()
    except Refused as e:
        print("refused:", e, file=sys.stderr)
        return 1
    except OSError as e:
        if not a.drive:
            raise
        print(f"refused: the drive stopped: {e}. Without a receipt the install is not complete: run the same command again", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
