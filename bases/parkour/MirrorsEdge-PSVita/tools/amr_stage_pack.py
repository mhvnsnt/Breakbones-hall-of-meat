#!/usr/bin/env python3
"""Stage and verify the complete AMR Vita data tree.

The tool is host-only. It reads the game data the runtime actually opens,
copies a bounded set into a fresh pack root, writes a machine-readable
manifest, and fails before a pack can be called ready when a required file
is missing or does not match the format/identity the Vita app reads.

Pack layout (two destinations, because the app reads two roots):

    <root>/data/amr/...          -> ux0:/data/amr/...
    <root>/app/shaders/*.gxp     -> ux0:/app/AMRV00001/shaders/*.gxp
    <root>/manifest.json         (host only)
    <root>/deployment-plan.json  (host only, written after preflight passes)

Commands:

    amr_stage_pack.py stage  --out DIR [input options]
    amr_stage_pack.py verify --pack DIR [--allow-diagnostic-omissions]

Input defaults are relative to this checkout (the tool's parent directory),
not to a user-specific absolute path. Explicit input paths are accepted.

The tool never deletes anything, never contacts a device, and creates no
installer. It is not a substitute for reading back the remote tree.
"""
import argparse
import hashlib
from body_blob_format import parse_amb, bind_amb
from collision_cook_format import parse_acc, bind_acc
import json
import os
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

MANIFEST_FORMAT = "amr-stage-pack/1"
PLAN_FORMAT = "amr-deployment-plan/1"
TOOL_NAME = "amr_stage_pack"
TOOL_VERSION = 1

PACKAGE_VERSION = 690
PACKAGE_TAG = 0x9E2A83C1
SCENE_VERSION = 3
SCENE_MAGIC = b"VSC1"
SCENE_HEADER = 96
MESH_MAGIC = b"VSK1"
ANIM_MAGIC = b"VAN1"
VTEX_MAGIC = b"VTX1"
GXP_MAGIC = b"GXP\x00"

# Startup list the app reads from ux0:data/amr/packages.txt (same order as the
# host startup commands and docs/VITA_BUILD.md).
STARTUP_PACKAGES = [
    "Core",
    "Engine",
    "GameFramework",
    "IpDrv",
    "GFxUI",
    "Kynapse",
    "AliceGame",
    "Chapter1_L1_P",
    "Chapter1_L1_Doctor_Ins",
]
# The 15 streaming levels marked loaded/visible by the chapter 1 checkpoint
# (src/core/checkpoint.cpp, docs/STREAMING.md). Doctor_Ins overlaps the startup
# list; the union below keeps one file per package.
CHECKPOINT_LEVELS = [
    "Chapter1_L1_Minge_World",
    "Chapter1_L1_Cin_114",
    "Chapter1_L1_Doctor_Ext",
    "Chapter1_L1_LSP_DocUp",
    "Chapter1_L1_Doctor_Ins",
    "Chapter1_L1_LSP_DocLow",
    "Chapter1_L1_Doctor_Ins2",
    "Chapter1_L1_Doctor_S",
    "Chapter1_L1_LSP_Road",
    "Chapter1_L1_Minge_01",
    "Chapter1_L1_LSP_Market",
    "Chapter1_L1_Minge_02",
    "Chapter1_L1_LSP_Pubs",
    "Chapter1_L1_Sound_01",
    "Chapter1_L1_Music_01",
]
# The PlayerStart path covers Doctor_Office instead of LSP_Pubs. The pack keeps
# both so a checked-in checkpoint run and the legacy start have their files.
LEGACY_START_LEVELS = ["Chapter1_L1_Doctor_Office"]

PERSISTENT_MAP = "Chapter1_L1_P"
BINDING_ACTOR = "Chapter1_L1_Doctor_Ins.TheWorld.PersistentLevel.InterpActor_0"
BINDING_COMPONENT = BINDING_ACTOR + ".StaticMeshComponent_1"
BINDING_LEVEL = "Chapter1_L1_Doctor_Ins.TheWorld.PersistentLevel"

SCENE_FILE = "Chapter1_L1.vsc"
ALICE_BODY = "alice.vsk"
ALICE_ANIMS_REQUIRED = ["alice_idle.van", "alice_run.van"]
ALICE_ANIM_DIAGNOSTIC = "alice_walk.van"
ALICE_OUTFITS = ["alice_skirt.vsk", "alice_bow.vsk", "alice_ribbon.vsk"]
AUDIO_MANIFEST = "audio-manifest.txt"
AUDIO_DIAGNOSTIC = ["audio-cues.txt", "audio-requests.txt"]
SHADERS = [
    ("tex_v.gxp", "vertex"),
    ("tex_f.gxp", "fragment"),
    ("tex_lit_v.gxp", "vertex"),
    ("tex_lit_f.gxp", "fragment"),
    ("tex_vc_v.gxp", "vertex"),
]

DATA_ROOT_REMOTE = "ux0:/data/amr"
APP_ROOT_REMOTE = "ux0:/app/AMRV00001/shaders"
DATA_PREFIX = "data/amr/"
APP_PREFIX = "app/shaders/"

ROLE_RULES = {
    "package.startup": (True, False),
    "package.checkpoint": (True, False),
    "package.legacy": (True, False),
    "package.extra": (False, False),
    "config.coalesced": (True, False),
    "config.packages_list": (True, False),
    "config.run": (True, False),
    "config.pack_id": (True, False),
    "scene.vsc": (True, False),
    "collision.cooked": (False, False),
    "cache.body": (False, False),
    "scene.texture": (True, False),
    "alice.body": (True, False),
    "alice.animation.required": (True, False),
    "alice.animation.diagnostic": (False, True),
    "alice.outfit": (True, False),
    "alice.texture": (True, False),
    "audio.manifest": (True, False),
    "audio.payload": (True, False),
    "audio.diagnostic": (False, True),
    "shader.app": (True, False),
}

ROLE_LABEL = {
    "package.startup": "startup package",
    "package.checkpoint": "checkpoint streaming package",
    "package.legacy": "legacy PlayerStart package",
    "package.extra": "extra package",
    "config.coalesced": "coalesced config",
    "config.packages_list": "package list",
    "config.run": "run config",
    "config.pack_id": "verified payload pack id",
    "scene.vsc": "level scene",
    "collision.cooked": "offline collision world",
    "cache.body": "cooked body blob",
    "scene.texture": "scene texture",
    "alice.body": "Alice body mesh",
    "alice.animation.required": "Alice animation",
    "alice.animation.diagnostic": "Alice diagnostic animation",
    "alice.outfit": "Alice outfit mesh",
    "alice.texture": "Alice texture",
    "audio.manifest": "audio manifest",
    "audio.payload": "audio payload",
    "audio.diagnostic": "audio diagnostic",
    "shader.app": "application shader",
}


class PackError(Exception):
    pass


def sha256_bytes(data):
    return hashlib.sha256(data).hexdigest()


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            block = f.read(1024 * 1024)
            if not block:
                break
            h.update(block)
    return h.hexdigest()


def read_json(path):
    try:
        with open(path, "r", encoding="utf-8") as f:
            return json.load(f)
    except FileNotFoundError:
        raise PackError("cannot open %s" % path)
    except (OSError, ValueError) as e:
        raise PackError("cannot read JSON %s: %s" % (path, e))


def canonical_json(value):
    return json.dumps(value, sort_keys=True, separators=(",", ":"), ensure_ascii=True)


def write_json(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        json.dump(value, f, indent=2, sort_keys=True, ensure_ascii=True)
        f.write("\n")


def safe_rel_path(value, what="path"):
    """Return a normalized POSIX relative path or raise PackError."""
    if not isinstance(value, str) or not value:
        raise PackError("%s is not a non-empty string" % what)
    if "\x00" in value or "\\" in value:
        raise PackError("%s contains a forbidden character: %r" % (what, value))
    if value.startswith("/") or value.startswith("~"):
        raise PackError("%s is absolute or home-relative: %r" % (what, value))
    if re.match(r"^[A-Za-z]:", value):
        raise PackError("%s starts with a drive letter: %r" % (what, value))
    parts = value.split("/")
    if any(part in ("", ".", "..") for part in parts):
        raise PackError("%s is not a normalized relative path: %r" % (what, value))
    return value


def resolve_under(root, rel, what="path"):
    rel = safe_rel_path(rel, what)
    root_real = os.path.realpath(str(root))
    target = os.path.join(str(root), *rel.split("/"))
    target_real = os.path.realpath(target)
    if os.path.commonpath([root_real, target_real]) != root_real:
        raise PackError("%s escapes the pack root: %s" % (what, rel))
    return Path(target)


def source_label(path, repo, assets_root):
    """A stable, non-user-specific label for a source input."""
    path = Path(path).resolve()
    for base, prefix in ((assets_root, ""), (repo, "")):
        try:
            rel = path.relative_to(Path(base).resolve())
            return rel.as_posix()
        except ValueError:
            continue
    return "external/" + path.name


def git_revision(repo):
    try:
        out = subprocess.check_output(
            ["git", "-C", str(repo), "rev-parse", "HEAD"],
            stderr=subprocess.DEVNULL,
        )
    except (OSError, subprocess.CalledProcessError):
        return None
    return out.decode("ascii", "replace").strip()


def git_dirty(repo):
    try:
        out = subprocess.check_output(
            ["git", "-C", str(repo), "status", "--porcelain", "--untracked-files=no"],
            stderr=subprocess.DEVNULL,
        )
    except (OSError, subprocess.CalledProcessError):
        return None
    return bool(out.strip())


# ---------------------------------------------------------------------------
# Format readers. These are deliberately strict about the fields the Vita
# readers use, but do not duplicate the renderer's GPU work.
# ---------------------------------------------------------------------------


def _fs_big(path, size_hint=8192):
    with open(path, "rb") as f:
        return f.read(size_hint)


def parse_ue3_package(path):
    d = _fs_big(path, 64 * 1024)
    if len(d) < 32:
        raise PackError("package header is truncated")
    tag, verlic = struct.unpack_from(">II", d, 0)
    if tag != PACKAGE_TAG:
        raise PackError("bad package tag 0x%08X" % tag)
    version = verlic & 0xFFFF
    licensee = verlic >> 16
    if version != PACKAGE_VERSION:
        raise PackError("package version %d (required %d)" % (version, PACKAGE_VERSION))
    header_size = struct.unpack_from(">i", d, 8)[0]
    if header_size <= 0 or header_size > os.path.getsize(path):
        raise PackError("bad package summary size %d" % header_size)
    p = 12
    if p + 4 > len(d):
        raise PackError("truncated package folder string")
    n = struct.unpack_from(">i", d, p)[0]
    p += 4
    if n < 0:
        p += -2 * n
    else:
        p += n
    if p < 0 or p > len(d):
        raise PackError("package folder string outside the header")
    # package flags, name, export/import/depends offsets (8 words)
    p += 4 * 8
    p += 4 * 3  # import/export GUID table
    p += 4      # thumbnail table
    p += 16     # package GUID
    if p + 4 > len(d):
        raise PackError("truncated generation count")
    gens = struct.unpack_from(">i", d, p)[0]
    p += 4
    if gens < 0 or gens > 1024:
        raise PackError("implausible generation count %d" % gens)
    p += 12 * gens
    if p + 12 > len(d):
        raise PackError("truncated package tail")
    engine_version, cooker_version = struct.unpack_from(">ii", d, p)
    compression = struct.unpack_from(">I", d, p + 8)[0]
    if compression != 0:
        raise PackError("package is compressed (compression flags 0x%X)" % compression)
    return {
        "kind": "ue3-package",
        "version": version,
        "licensee": licensee,
        "engine_version": engine_version,
        "cooker_version": cooker_version,
        "header_bytes": header_size,
    }


class _BE:
    def __init__(self, data, path):
        self.d = data
        self.p = 0
        self.path = path

    def need(self, n):
        if n < 0 or self.p + n > len(self.d):
            raise PackError("%s: truncated at offset %d" % (self.path, self.p))

    def i32(self):
        self.need(4)
        v = struct.unpack_from(">i", self.d, self.p)[0]
        self.p += 4
        return v

    def u32(self):
        self.need(4)
        v = struct.unpack_from(">I", self.d, self.p)[0]
        self.p += 4
        return v

    def text(self):
        n = self.i32()
        if n == 0:
            return ""
        if n > 0:
            self.need(n)
            s = self.d[self.p:self.p + n].decode("latin-1").rstrip("\x00")
            self.p += n
            return s
        if n == -2147483648:
            raise PackError("%s: bad FString length" % self.path)
        n = -n
        self.need(2 * n)
        s = self.d[self.p:self.p + 2 * n].decode("utf-16-le", "replace").rstrip("\x00")
        self.p += 2 * n
        return s


def parse_coalesced(path):
    data = Path(path).read_bytes()
    if len(data) < 4:
        raise PackError("empty coalesced file")
    r = _BE(data, str(path))
    files = r.i32()
    if files < 0 or files > 100000:
        raise PackError("implausible coalesced file count %d" % files)
    sections = 0
    keys = 0
    for _ in range(files):
        r.text()
        sc = r.i32()
        if sc < 0 or sc > 1000000:
            raise PackError("implausible coalesced section count %d" % sc)
        for _ in range(sc):
            r.text()
            kc = r.i32()
            if kc < 0 or kc > 1000000:
                raise PackError("implausible coalesced key count %d" % kc)
            for _ in range(kc):
                r.text()
                r.text()
                keys += 1
            sections += 1
    if r.p != len(data):
        raise PackError("coalesced container has %d trailing byte(s)" % (len(data) - r.p))
    return {
        "kind": "ue3-coalesced",
        "file_count": files,
        "sections": sections,
        "keys": keys,
    }


def _pool_string(d, base, end, offset):
    if offset == 0xFFFFFFFF:
        return ""
    start = base + offset
    if start >= end or end > len(d):
        raise PackError("string offset %d outside the string pool" % offset)
    nul = d.find(b"\x00", start, end)
    if nul < 0:
        raise PackError("unterminated string at pool offset %d" % offset)
    return d[start:nul].decode("ascii", "replace")


def parse_vsc(path, require_version=None):
    d = Path(path).read_bytes()
    if len(d) < SCENE_HEADER or d[:4] != SCENE_MAGIC:
        raise PackError("not a VSC1 scene")
    version, header_size = struct.unpack_from("<HH", d, 4)
    if version not in (1, 2, 3) or header_size < SCENE_HEADER or header_size > len(d):
        raise PackError("unsupported VSC1 version %d header %d" % (version, header_size))
    flags = struct.unpack_from("<I", d, 8)[0]
    vertex_count, index_count, draw_count, material_count, texture_count = struct.unpack_from(
        "<5I", d, 12
    )
    off_vertices, off_indices, off_draws, off_materials, off_textures = struct.unpack_from(
        "<5I", d, 56
    )
    off_strings, string_bytes = struct.unpack_from("<II", d, 76)
    lightmap_count = struct.unpack_from("<I", d, 84)[0] if version >= 2 else 0
    off_lightmaps = struct.unpack_from("<I", d, 88)[0] if version >= 2 else 0
    tables = [
        (off_vertices, vertex_count * 24, "vertex"),
        (off_indices, index_count * 2, "index"),
        (off_draws, draw_count * 32, "draw"),
        (off_materials, material_count * 24, "material"),
        (off_textures, texture_count * 4, "texture"),
        (off_strings, string_bytes, "string"),
    ]
    if version >= 2 and lightmap_count:
        tables.append((off_lightmaps, lightmap_count * 56, "lightmap"))
    for offset, length, name in tables:
        if offset + length > len(d):
            raise PackError("%s table outside the scene file" % name)
    strings_end = off_strings + string_bytes
    textures = []
    for i in range(texture_count):
        offset = struct.unpack_from("<I", d, off_textures + 4 * i)[0]
        name = _pool_string(d, off_strings, strings_end, offset)
        if not name:
            raise PackError("empty scene texture name")
        if not name.endswith(".vtex") or "/" in name or "\\" in name:
            raise PackError("scene texture name is not a plain .vtex: %r" % name)
        textures.append(name)
    if len(set(textures)) != len(textures):
        raise PackError("scene texture table contains duplicates")
    materials = []
    for i in range(material_count):
        base = off_materials + 24 * i
        texture_index = struct.unpack_from("<i", d, base)[0]
        mflags = struct.unpack_from("<I", d, base + 4)[0]
        name = _pool_string(d, off_strings, strings_end, struct.unpack_from("<I", d, base + 8)[0])
        if texture_index < -1 or texture_index >= texture_count:
            raise PackError("scene material %d texture index out of range" % i)
        materials.append({"texture": texture_index, "flags": mflags, "name": name})
    for i in range(draw_count):
        base = off_draws + 32 * i
        first_index, count, first_vertex = struct.unpack_from("<III", d, base)
        vertex_n = struct.unpack_from("<I", d, base + 12)[0]
        material = struct.unpack_from("<i", d, base + 16)[0]
        lightmap = struct.unpack_from("<i", d, base + 24)[0]
        if first_index + count > index_count or first_vertex + vertex_n > vertex_count:
            raise PackError("scene draw %d range out of bounds" % i)
        if material < -1 or material >= material_count:
            raise PackError("scene draw %d material index out of range" % i)
        if lightmap < -1 or lightmap >= lightmap_count:
            raise PackError("scene draw %d lightmap index out of range" % i)
    binding = None
    if version == 3:
        table_offset = struct.unpack_from("<I", d, 92)[0]
        if table_offset + 4 > len(d):
            raise PackError("scene binding header outside the file")
        count = struct.unpack_from("<I", d, table_offset)[0]
        if count > 1 or table_offset + 4 + count * 76 > len(d):
            raise PackError("unsupported or truncated scene binding table")
        if count == 1:
            base = table_offset + 4
            actor = _pool_string(d, off_strings, strings_end, struct.unpack_from("<I", d, base)[0])
            component = _pool_string(
                d, off_strings, strings_end, struct.unpack_from("<I", d, base + 4)[0]
            )
            level = _pool_string(
                d, off_strings, strings_end, struct.unpack_from("<I", d, base + 8)[0]
            )
            if not actor or not component or not level:
                raise PackError("scene binding identity has an empty part")
            vals = struct.unpack_from("<16f", d, base + 12)
            if any(v != v or v in (float("inf"), float("-inf")) for v in vals):
                raise PackError("scene binding matrix is not finite")
            if vals[3] != 0.0 or vals[7] != 0.0 or vals[11] != 0.0 or vals[15] != 1.0:
                raise PackError("scene binding matrix is not affine")
            binding = {"actor": actor, "component": component, "level": level}
    if require_version is not None and version != require_version:
        raise PackError(
            "scene version %d (required %d with a runtime binding)" % (version, require_version)
        )
    return {
        "kind": "vsc1",
        "version": version,
        "header_size": header_size,
        "flags": flags,
        "vertices": vertex_count,
        "indices": index_count,
        "draws": draw_count,
        "materials": material_count,
        "textures": textures,
        "binding": binding,
    }


def parse_vsk(path):
    d = Path(path).read_bytes()
    if len(d) < 112 or d[:4] != MESH_MAGIC:
        raise PackError("not a VSK1 mesh")
    version, header = struct.unpack_from("<HH", d, 4)
    if version != 1 or header < 92 or header > len(d):
        raise PackError("unsupported VSK1 header")
    flags = struct.unpack_from("<I", d, 8)[0]
    bones, vertices, indices, sections, materials, textures = struct.unpack_from("<6I", d, 12)
    if not (flags & 1):
        raise PackError("VSK1 does not declare 16-bit indices")
    if (
        bones == 0
        or bones > 4096
        or vertices == 0
        or vertices > 200000
        or indices == 0
        or indices > 2000000
        or sections > 256
        or materials > 256
        or textures > 256
    ):
        raise PackError("implausible VSK1 counts")
    off_bones, off_vertices, off_indices, off_sections, off_materials, off_textures, off_strings, string_bytes = struct.unpack_from(
        "<8I", d, 60
    )
    strings_end = off_strings + string_bytes
    if strings_end > len(d):
        raise PackError("VSK1 string pool outside the file")
    if (
        off_bones + bones * 84 > len(d)
        or off_vertices + vertices * 28 > len(d)
        or off_indices + indices * 2 > len(d)
        or off_sections + sections * 16 > len(d)
        or off_materials + materials * 12 > len(d)
        or off_textures + textures * 4 > len(d)
    ):
        raise PackError("VSK1 table outside the file")
    for i in range(bones):
        parent = struct.unpack_from("<h", d, off_bones + i * 84 + 4)[0]
        if parent != -1 and (parent < 0 or parent >= i):
            raise PackError("VSK1 bone parent order is broken at %d" % i)
    tex_names = []
    for i in range(textures):
        offset = struct.unpack_from("<I", d, off_textures + 4 * i)[0]
        name = _pool_string(d, off_strings, strings_end, offset)
        if name:
            tex_names.append(name)
    mat_textures = []
    for i in range(materials):
        base = off_materials + i * 12
        offset = struct.unpack_from("<I", d, base)[0]
        name = _pool_string(d, off_strings, strings_end, offset)
        if name and name not in tex_names:
            raise PackError("VSK1 material texture is not in the texture table")
        mat_textures.append(name)
    return {
        "kind": "vsk1",
        "version": version,
        "bones": bones,
        "vertices": vertices,
        "indices": indices,
        "sections": sections,
        "materials": materials,
        "textures": tex_names,
    }


def parse_van(path):
    d = Path(path).read_bytes()
    if len(d) < 48 or d[:4] != ANIM_MAGIC:
        raise PackError("not a VAN1 animation")
    version, header = struct.unpack_from("<HH", d, 4)
    if version != 1 or header < 48 or header > len(d):
        raise PackError("unsupported VAN1 header")
    tracks, frames = struct.unpack_from("<II", d, 8)
    duration, rate = struct.unpack_from("<ff", d, 16)
    flags = struct.unpack_from("<I", d, 24)[0]
    name_offset, name_bytes = struct.unpack_from("<II", d, 28)
    if (
        tracks == 0
        or tracks > 4096
        or frames == 0
        or not (duration > 0.0)
        or not (flags & 1)
        or name_offset + name_bytes > len(d)
    ):
        raise PackError("unsupported VAN1 header values")
    at = header
    max_bone = -1
    keys = 0
    for i in range(tracks):
        if at + 40 > len(d):
            raise PackError("VAN1 track %d outside the file" % i)
        bone, tflags = struct.unpack_from("<HH", d, at)
        tframes, pos_keys, rot_keys = struct.unpack_from("<III", d, at + 4)
        at += 40
        if bone >= 4096 or pos_keys > frames or rot_keys > frames:
            raise PackError("VAN1 track %d has implausible counts" % i)
        if at + pos_keys * 6 + rot_keys * 8 > len(d):
            raise PackError("VAN1 track %d keys outside the file" % i)
        at += pos_keys * 6 + rot_keys * 8
        keys += pos_keys + rot_keys
        max_bone = max(max_bone, bone)
    return {
        "kind": "van1",
        "version": version,
        "tracks": tracks,
        "frames": frames,
        "duration": round(float(duration), 6),
        "rate": round(float(rate), 6),
        "keys": keys,
        "max_bone": max_bone,
    }


def _vtex_level_bytes(fmt, width, height):
    if fmt == 1:
        return ((width + 3) // 4) * ((height + 3) // 4) * 8
    if fmt in (2, 3):
        return ((width + 3) // 4) * ((height + 3) // 4) * 16
    if fmt in (4, 5, 8):
        return width * height * 4
    if fmt == 6:
        return width * height
    if fmt == 7:
        return width * height * 8
    return 0


def parse_vtex(path):
    d = Path(path).read_bytes()
    if len(d) < 24 or d[:4] != VTEX_MAGIC:
        raise PackError("not a VTX1 texture")
    fmt = d[6]
    flags = d[7]
    name_len = struct.unpack_from("<H", d, 14)[0]
    mip_at = 24 + name_len
    if mip_at + 16 > len(d):
        raise PackError("VTX1 mip table outside the file")
    base_offset, base_size = struct.unpack_from("<II", d, mip_at)
    width, height = struct.unpack_from("<HH", d, mip_at + 8)
    expected = _vtex_level_bytes(fmt, width, height)
    if (
        fmt not in (1, 2, 3, 4, 5, 6, 7, 8)
        or width == 0
        or height == 0
        or base_size == 0
        or (expected != 0 and expected != base_size)
    ):
        raise PackError("VTX1 base level is invalid (%dx%d format %d, %d B)"
                        % (width, height, fmt, base_size))
    if base_offset + base_size > len(d):
        raise PackError("VTX1 base payload outside the file")
    return {
        "kind": "vita-texture",
        "container": "VTX1",
        "format": fmt,
        "flags": flags,
        "width": width,
        "height": height,
        "base_bytes": base_size,
    }


def parse_audio_manifest(path):
    try:
        text = Path(path).read_text(encoding="utf-8")
    except (OSError, UnicodeDecodeError) as e:
        raise PackError("cannot read audio manifest: %s" % e)
    rows = []
    keys = set()
    files = set()
    for number, line in enumerate(text.splitlines(), 1):
        if not line or line.startswith("#"):
            continue
        if line.startswith("kind\t"):
            continue
        f = line.split("\t")
        if len(f) < 14 or f[0] != "wave":
            raise PackError("audio manifest line %d is not a 14-column wave row" % number)
        package, obj, codec = f[1], f[2], f[3]
        if not package or not obj:
            raise PackError("audio manifest line %d has an empty package/object id" % number)
        if codec not in ("ima", "vorbis"):
            raise PackError("audio manifest line %d has unsupported codec %r" % (number, codec))
        try:
            rate = int(f[4])
            channels = int(f[5])
            frames = int(f[6])
            nbytes = int(f[7])
            loop_begin = int(f[10])
            loop_length = int(f[11])
            volume = float(f[12])
            pitch = float(f[13])
        except ValueError:
            raise PackError("audio manifest line %d has a non-numeric field" % number)
        if rate <= 0 or channels not in (1, 2, 4, 6, 8) or frames <= 0 or nbytes <= 0:
            raise PackError("audio manifest line %d has implausible audio values" % number)
        if loop_begin < 0 or loop_length < 0:
            raise PackError("audio manifest line %d has a negative loop point" % number)
        if not (volume == volume and pitch == pitch):
            raise PackError("audio manifest line %d has a non-finite volume/pitch" % number)
        rel = safe_rel_path(f[8], "audio payload path")
        key = package + "|" + obj
        if key in keys:
            raise PackError("audio manifest has duplicate wave id %s" % key)
        if rel in files:
            raise PackError("audio manifest reuses payload %s" % rel)
        keys.add(key)
        files.add(rel)
        rows.append({
            "package": package,
            "object": obj,
            "codec": codec,
            "file": rel,
            "bytes": nbytes,
            "rate": rate,
            "channels": channels,
            "frames": frames,
        })
    if not rows:
        raise PackError("audio manifest has no wave rows")
    return {
        "kind": "amr-audio-manifest",
        "waves": len(rows),
        "payload_bytes": sum(r["bytes"] for r in rows),
        "payloads": len(files),
        "codecs": {
            "ima": sum(1 for r in rows if r["codec"] == "ima"),
            "vorbis": sum(1 for r in rows if r["codec"] == "vorbis"),
        },
        "rows": rows,
    }


def parse_packages_list(path):
    text = Path(path).read_text(encoding="utf-8")
    names = []
    for number, raw in enumerate(text.splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if line.endswith(".upk"):
            raise PackError("packages list line %d has a .upk suffix" % number)
        if not re.match(r"^[A-Za-z0-9_]+$", line):
            raise PackError("packages list line %d is not a package name: %r" % (number, line))
        names.append(line)
    return names


def parse_run_cfg(path):
    values = {}
    for number, raw in enumerate(Path(path).read_text(encoding="utf-8").splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split(None, 1)
        if len(parts) == 1 and "=" in parts[0]:
            key, value = parts[0].split("=", 1)
        elif len(parts) == 2:
            key, value = parts
        else:
            raise PackError("run config line %d is not key/value" % number)
        key = key.strip().lower()
        value = value.strip()
        if not key:
            raise PackError("run config line %d has an empty key" % number)
        if key in values:
            raise PackError("run config repeats key %r" % key)
        values[key] = value
    start = values.get("start", "checkpoint")
    if start not in ("checkpoint", "playerstart"):
        raise PackError("run config start is not checkpoint|playerstart: %r" % start)
    mode = values.get("mode", "headless")
    if mode not in ("headless", "game", "scene"):
        raise PackError("run config mode is not headless|game|scene: %r" % mode)
    return {"start": start, "mode": mode}


def parse_gxp(path, stage):
    size = Path(path).stat().st_size
    d = _fs_big(path, 16)
    if d[:4] != GXP_MAGIC:
        raise PackError("not a GXP shader")
    if size <= 0 or size > 64 * 1024:
        raise PackError("bad shader size %d" % size)
    return {"kind": "gxp", "stage": stage}


# ---------------------------------------------------------------------------
# Pack construction
# ---------------------------------------------------------------------------


class StageResult:
    def __init__(self):
        self.entries = []
        self.missing = []
        self.omissions = []
        self.errors = []
        self.configuration = None
        self.identity = None


def _entry(path, destination, role, source, src_path, fmt, generated=False):
    required, diagnostic = ROLE_RULES[role]
    return {
        "path": path,
        "destination": destination,
        "role": role,
        "source": source,
        "generated": generated,
        "required": required,
        "diagnostic": diagnostic,
        "size": Path(src_path).stat().st_size,
        "sha256": sha256_file(src_path),
        "format": fmt,
    }


def _role_path(role, name=None):
    if role.startswith("package."):
        return DATA_PREFIX + "packages/" + name + ".upk"
    if role == "config.coalesced":
        return DATA_PREFIX + "Coalesced_INT.bin"
    if role == "config.packages_list":
        return DATA_PREFIX + "packages.txt"
    if role == "config.pack_id":
        return DATA_PREFIX + "pack-id"
    if role == "config.run":
        return DATA_PREFIX + "run.cfg"
    if role == "collision.cooked":
        return DATA_PREFIX + "collision/world.acc"
    if role == "cache.body":
        if not name:
            raise PackError("cache.body needs a package name")
        return DATA_PREFIX + "packages/" + name + ".amb"
    if role == "scene.vsc":
        return DATA_PREFIX + SCENE_FILE
    if role == "scene.texture":
        return DATA_PREFIX + "vita-textures/" + name
    if role == "alice.body":
        return DATA_PREFIX + "alice/" + ALICE_BODY
    if role in ("alice.animation.required", "alice.animation.diagnostic"):
        return DATA_PREFIX + "alice/" + name
    if role == "alice.outfit":
        return DATA_PREFIX + "alice/" + name
    if role == "alice.texture":
        return DATA_PREFIX + "alice/textures/" + name
    if role == "audio.manifest":
        return DATA_PREFIX + "vita-audio/" + AUDIO_MANIFEST
    if role == "audio.payload":
        return DATA_PREFIX + "vita-audio/" + name
    if role == "audio.diagnostic":
        return DATA_PREFIX + "vita-audio/" + name
    if role == "shader.app":
        return APP_PREFIX + name
    raise PackError("unknown role %r" % role)


def _copy_entry(result, role, src, name=None, source=None, fmt=None):
    path = _role_path(role, name)
    if not Path(src).is_file():
        result.missing.append({
            "path": path,
            "role": role,
            "reason": "source missing: %s" % (source or Path(src).name),
        })
        return None
    if source is None:
        source = Path(src).name
    entry = _entry(path, "data" if path.startswith(DATA_PREFIX) else "app",
                   role, source, src, fmt)
    dest = result.out_root / path
    dest.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(str(src), str(dest))
    result.entries.append(entry)
    return entry


def _copy_generated(result, path, data, role):
    full = result.out_root / path
    full.parent.mkdir(parents=True, exist_ok=True)
    full.write_bytes(data)
    entry = {
        "path": path,
        "destination": "data" if path.startswith(DATA_PREFIX) else "app",
        "role": role,
        "source": None,
        "generated": True,
        "required": ROLE_RULES[role][0],
        "diagnostic": ROLE_RULES[role][1],
        "size": len(data),
        "sha256": sha256_bytes(data),
        "format": {"kind": "text"},
    }
    result.entries.append(entry)
    return entry


def _find_default_coalesced(repo, assets):
    candidates = [
        assets / "Coalesced_INT.bin",
        repo.parent / "mac-run" / "game" / "AliceGame" / "CookedXenon" / "Coalesced_INT.bin",
    ]
    return next((p for p in candidates if p.is_file()), candidates[0])


def _find_default_scene(assets):
    candidates = [
        assets / "vita-scene-an" / SCENE_FILE,
        assets / "vita-scene" / SCENE_FILE,
    ]
    return next((p for p in candidates if p.is_file()), candidates[0])


def stage(args):
    repo = args.repo
    assets = args.assets_root
    result = StageResult()
    result.out_root = args.out
    result.configuration = build_configuration(args)

    if args.out.exists():
        if not args.out.is_dir():
            raise PackError("output path exists and is not a directory: %s" % args.out)
        if any(args.out.iterdir()):
            raise PackError("output directory is not empty (use a fresh directory): %s" % args.out)
    else:
        args.out.mkdir(parents=True)

    revision = args.revision or git_revision(repo)
    if not revision:
        raise PackError("no source revision: run in the git checkout or pass --revision")
    if not re.match(r"^[A-Za-z0-9][A-Za-z0-9._+-]{0,127}$", revision):
        raise PackError("source revision is not a safe identifier: %r" % revision)
    source_block = {
        "revision": revision,
        "revision_source": "explicit" if args.revision else "git",
        "worktree_dirty": git_dirty(repo) if args.revision is None else None,
    }

    # Packages: the required union first, then optional extras.
    package_names = list(dict.fromkeys(STARTUP_PACKAGES + CHECKPOINT_LEVELS
                                       + LEGACY_START_LEVELS))
    startup_set = set(STARTUP_PACKAGES)
    checkpoint_set = set(CHECKPOINT_LEVELS)
    legacy_set = set(LEGACY_START_LEVELS)
    package_infos = []
    staged_package_names = set()
    for name in package_names:
        src = args.packages_dir / (name + ".upk")
        try:
            fmt = parse_ue3_package(src)
        except (OSError, PackError) as e:
            if src.is_file():
                result.errors.append("package %s: %s" % (name, e))
                result.missing.append({
                    "path": _role_path("package.startup", name),
                    "role": "package.startup" if name in startup_set else
                            "package.checkpoint" if name in checkpoint_set else
                            "package.legacy",
                    "reason": "invalid package: %s" % e,
                })
            else:
                role = ("package.startup" if name in startup_set else
                        "package.checkpoint" if name in checkpoint_set else
                        "package.legacy")
                result.missing.append({
                    "path": _role_path(role, name),
                    "role": role,
                    "reason": "source missing: %s" % args.packages_dir.name + "/" + name + ".upk",
                })
            continue
        role = ("package.startup" if name in startup_set else
                "package.checkpoint" if name in checkpoint_set else
                "package.legacy")
        label = source_label(src, repo, assets)
        entry = _copy_entry(result, role, src, name=name, source=label, fmt=fmt)
        if entry:
            staged_package_names.add(name)
            package_infos.append(fmt)
    if args.all_packages:
        for src in sorted(args.packages_dir.glob("*.upk")):
            name = src.stem
            if name in staged_package_names:
                continue
            try:
                fmt = parse_ue3_package(src)
            except (OSError, PackError) as e:
                result.errors.append("extra package %s: %s" % (name, e))
                continue
            entry = _copy_entry(result, "package.extra", src, name=name,
                                source=source_label(src, repo, assets), fmt=fmt)
            if entry:
                package_infos.append(fmt)
    if package_infos:
        versions = {(p["version"], p["licensee"], p["engine_version"], p["cooker_version"])
                    for p in package_infos}
        if len(versions) != 1:
            result.errors.append("package formats differ: %s" % sorted(versions))
        elif versions.pop() != (PACKAGE_VERSION, 0, 6759, 107):
            result.errors.append("unexpected package identity: %s" % sorted(versions))

    # Coalesced config.
    coalesced = args.coalesced
    config_fmt = None
    try:
        config_fmt = parse_coalesced(coalesced)
    except (OSError, PackError) as e:
        result.errors.append("coalesced config: %s" % e)
        result.missing.append({
            "path": _role_path("config.coalesced"),
            "role": "config.coalesced",
            "reason": "cannot read config: %s" % e,
        })
    else:
        _copy_entry(result, "config.coalesced", coalesced,
                    source=source_label(coalesced, repo, assets), fmt=config_fmt)

    # Generated package list and run config.
    packages_text = "".join(name + "\n" for name in STARTUP_PACKAGES).encode("ascii")
    _copy_generated(result, _role_path("config.packages_list"), packages_text,
                    "config.packages_list")
    run_text = (
        "# AMR Vita run: 900 ticks, forward for frames 30..150, pose every 30 frames.\n"
        "ticks 900\n"
        "input forward:30-150\n"
        "every 30\n"
        "dt 1/30\n"
    ).encode("ascii")
    _copy_generated(result, _role_path("config.run"), run_text, "config.run")

    # Scene and its textures are derived from the file's texture table.
    scene = args.scene
    scene_info = None
    try:
        scene_info = parse_vsc(scene)
    except (OSError, PackError) as e:
        result.errors.append("scene: %s" % e)
        result.missing.append({
            "path": _role_path("scene.vsc"),
            "role": "scene.vsc",
            "reason": "cannot read scene: %s" % e,
        })
    else:
        _copy_entry(result, "scene.vsc", scene, source=source_label(scene, repo, assets),
                    fmt=scene_info)
    scene_textures = scene_info["textures"] if scene_info else []
    scene_texture_infos = []
    for name in scene_textures:
        src = args.textures_dir / name
        try:
            fmt = parse_vtex(src)
        except (OSError, PackError) as e:
            result.errors.append("scene texture %s: %s" % (name, e))
            result.missing.append({
                "path": _role_path("scene.texture", name),
                "role": "scene.texture",
                "reason": "cannot read texture: %s" % e,
            })
            continue
        entry = _copy_entry(result, "scene.texture", src, name=name,
                            source=source_label(src, repo, assets), fmt=fmt)
        if entry:
            scene_texture_infos.append(fmt)

    # Alice body, outfit and animation files. Textures are the union named by
    # the valid VSK1 files, not the whole source folder.
    alice_infos = {"body": None, "outfits": {}, "animations": {}}
    alice_texture_names = []
    body = args.alice_dir / ALICE_BODY
    try:
        body_fmt = parse_vsk(body)
    except (OSError, PackError) as e:
        result.errors.append("Alice body: %s" % e)
        result.missing.append({
            "path": _role_path("alice.body"),
            "role": "alice.body",
            "reason": "cannot read mesh: %s" % e,
        })
    else:
        _copy_entry(result, "alice.body", body, source=source_label(body, repo, assets),
                    fmt=body_fmt)
        alice_infos["body"] = body_fmt
        alice_texture_names.extend(body_fmt["textures"])
    for name in ALICE_ANIMS_REQUIRED:
        src = args.alice_dir / name
        try:
            fmt = parse_van(src)
        except (OSError, PackError) as e:
            result.errors.append("Alice animation %s: %s" % (name, e))
            result.missing.append({
                "path": _role_path("alice.animation.required", name),
                "role": "alice.animation.required",
                "reason": "cannot read animation: %s" % e,
            })
            continue
        _copy_entry(result, "alice.animation.required", src, name=name,
                    source=source_label(src, repo, assets), fmt=fmt)
        alice_infos["animations"][name] = fmt
    walk = args.alice_dir / ALICE_ANIM_DIAGNOSTIC
    if walk.is_file():
        try:
            fmt = parse_van(walk)
        except (OSError, PackError) as e:
            result.errors.append("Alice diagnostic animation %s: %s" % (walk.name, e))
        else:
            _copy_entry(result, "alice.animation.diagnostic", walk, name=walk.name,
                        source=source_label(walk, repo, assets), fmt=fmt)
            alice_infos["animations"][walk.name] = fmt
    else:
        result.omissions.append({
            "path": _role_path("alice.animation.diagnostic", walk.name),
            "role": "alice.animation.diagnostic",
            "reason": "source missing (diagnostic-only)",
        })
    for name in ALICE_OUTFITS:
        src = args.alice_dir / name
        try:
            fmt = parse_vsk(src)
        except (OSError, PackError) as e:
            result.errors.append("Alice outfit %s: %s" % (name, e))
            result.missing.append({
                "path": _role_path("alice.outfit", name),
                "role": "alice.outfit",
                "reason": "cannot read mesh: %s" % e,
            })
            continue
        _copy_entry(result, "alice.outfit", src, name=name,
                    source=source_label(src, repo, assets), fmt=fmt)
        alice_infos["outfits"][name] = fmt
        alice_texture_names.extend(fmt["textures"])
    alice_texture_names = list(dict.fromkeys(alice_texture_names))
    alice_texture_infos = []
    for name in alice_texture_names:
        src = args.alice_textures_dir / (name + ".vtex")
        try:
            fmt = parse_vtex(src)
        except (OSError, PackError) as e:
            result.errors.append("Alice texture %s: %s" % (name, e))
            result.missing.append({
                "path": _role_path("alice.texture", name + ".vtex"),
                "role": "alice.texture",
                "reason": "cannot read texture: %s" % e,
            })
            continue
        entry = _copy_entry(result, "alice.texture", src, name=name + ".vtex",
                            source=source_label(src, repo, assets), fmt=fmt)
        if entry:
            alice_texture_infos.append(fmt)

    # Audio manifest and every payload it references.
    audio_info = None
    try:
        audio_info = parse_audio_manifest(args.audio_dir / AUDIO_MANIFEST)
    except (OSError, PackError) as e:
        result.errors.append("audio manifest: %s" % e)
        result.missing.append({
            "path": _role_path("audio.manifest"),
            "role": "audio.manifest",
            "reason": "cannot read manifest: %s" % e,
        })
    else:
        _copy_entry(result, "audio.manifest", args.audio_dir / AUDIO_MANIFEST,
                    source=source_label(args.audio_dir / AUDIO_MANIFEST, repo, assets),
                    fmt=audio_info)
    audio_payload_infos = []
    if audio_info:
        for row in audio_info["rows"]:
            src = args.audio_dir / row["file"]
            try:
                actual_size = src.stat().st_size
            except OSError:
                actual_size = -1
            if actual_size != row["bytes"]:
                reason = ("payload missing" if actual_size < 0 else
                          "payload is %d B, manifest says %d B" % (actual_size, row["bytes"]))
                result.errors.append("audio %s: %s" % (row["file"], reason))
                result.missing.append({
                    "path": _role_path("audio.payload", row["file"]),
                    "role": "audio.payload",
                    "reason": reason,
                })
                continue
            fmt = {"kind": "audio-payload", "codec": row["codec"]}
            entry = _copy_entry(result, "audio.payload", src, name=row["file"],
                                source=source_label(src, repo, assets), fmt=fmt)
            if entry:
                audio_payload_infos.append(fmt)
    for name in AUDIO_DIAGNOSTIC:
        src = args.audio_dir / name
        if src.is_file():
            entry = _copy_entry(result, "audio.diagnostic", src, name=name,
                                source=source_label(src, repo, assets),
                                fmt={"kind": "text"})
            if entry:
                entry["format"] = {"kind": "text"}
        else:
            result.omissions.append({
                "path": _role_path("audio.diagnostic", name),
                "role": "audio.diagnostic",
                "reason": "source missing (diagnostic-only)",
            })

    # Application shaders go to app0:shaders, never into the data root.
    shader_infos = []
    for name, stage_name in SHADERS:
        src = args.shaders_dir / name
        try:
            fmt = parse_gxp(src, stage_name)
        except (OSError, PackError) as e:
            result.errors.append("shader %s: %s" % (name, e))
            result.missing.append({
                "path": _role_path("shader.app", name),
                "role": "shader.app",
                "reason": "cannot read shader: %s" % e,
            })
            continue
        entry = _copy_entry(result, "shader.app", src, name=name,
                            source=source_label(src, repo, assets), fmt=fmt)
        if entry:
            shader_infos.append(fmt)

    # The content id excludes its two carriers to avoid self-reference. Both
    # carriers are still individually SHA256-verified manifest entries.
    payload_id = pack_id(result.entries)
    _copy_generated(result, _role_path("config.pack_id"),
                    (payload_id + "\n").encode("ascii"), "config.pack_id")
    collision = args.collision or args.assets_root / "collision" / "world.acc"
    if collision.is_file() or args.collision is not None:
        try:
            path = _role_path("collision.cooked")
            destination = args.out / path
            fmt = bind_acc(collision, destination, payload_id,
                           args.out / DATA_PREFIX / "packages",
                           args.out / DATA_PREFIX / "Coalesced_INT.bin")
            result.entries.append(_entry(path, "data", "collision.cooked",
                source_label(collision, repo, assets), destination, fmt, generated=True))
        except (OSError, ValueError) as e:
            result.errors.append("collision: %s" % e)

    # Cooked body blobs (src/core/body_blob.h): one draft per staged package,
    # bound to the payload id exactly as the collision cache is. A package
    # without a draft simply ships without one and the loader reads it as
    # before, so a missing cook never blocks a pack.
    if args.bodies_dir is not None:
        for name in sorted(staged_package_names):
            draft = args.bodies_dir / (name + ".amb")
            if not draft.is_file():
                continue
            try:
                path = _role_path("cache.body", name)
                destination = args.out / path
                fmt = bind_amb(draft, destination, payload_id,
                               args.out / DATA_PREFIX / "packages")
                result.entries.append(_entry(path, "data", "cache.body",
                    source_label(draft, repo, assets), destination, fmt, generated=True))
            except (OSError, ValueError) as e:
                result.errors.append("bodies %s: %s" % (name, e))

    result.identity = build_identity(
        result.configuration, scene_info, package_infos, config_fmt,
        scene_texture_infos, alice_infos, alice_texture_infos, audio_info,
        audio_payload_infos, shader_infos)
    result.configuration["config_id"] = sha256_bytes(
        canonical_json(result.configuration).encode("utf-8")
    )
    manifest = {
        "manifest_format": MANIFEST_FORMAT,
        "tool": {"name": TOOL_NAME, "version": TOOL_VERSION},
        "source": source_block,
        "configuration": result.configuration,
        "identity": result.identity,
        "entries": sorted(result.entries, key=lambda e: e["path"]),
        "missing": result.missing,
        "omissions": result.omissions,
        "stage_errors": result.errors,
        "pack_id": pack_id(result.entries),
    }
    write_json(args.out / "manifest.json", manifest)
    print("staged %d file(s), %d missing, %d diagnostic omission(s)"
          % (len(result.entries), len(result.missing), len(result.omissions)))
    if result.errors:
        for line in result.errors:
            print("stage error: " + line, file=sys.stderr)

    # Preflight is part of stage. A plan is written only after it passes.
    verification = verify_pack(args.out, args, manifest=manifest,
                               warn_missing_plan=False)
    print_verification(verification, args)
    if verification["status"] == "not-ready":
        return 1
    if verification["status"] == "ready-with-diagnostic-omissions" and not args.allow_diagnostic_omissions:
        return 1
    plan = build_plan(args.out, manifest, verification, args)
    write_json(args.out / "deployment-plan.json", plan)
    print("manifest: %s" % (args.out / "manifest.json"))
    print("plan: %s" % (args.out / "deployment-plan.json"))
    return 0


# ---------------------------------------------------------------------------
# Identity
# ---------------------------------------------------------------------------


def build_configuration(args):
    return {
        "startup_packages": STARTUP_PACKAGES,
        "checkpoint_levels": CHECKPOINT_LEVELS,
        "legacy_start_levels": LEGACY_START_LEVELS,
        "required_packages": list(dict.fromkeys(
            STARTUP_PACKAGES + CHECKPOINT_LEVELS + LEGACY_START_LEVELS)),
        "map": PERSISTENT_MAP,
        "scene_file": SCENE_FILE,
        "scene_required_version": args.scene_version,
        "binding_actor": args.binding_actor,
        "binding_component": args.binding_component,
        "binding_level": args.binding_level,
        "start_modes": ["checkpoint", "playerstart"],
        "default_start": "checkpoint",
        "texture_dir": "vita-textures",
        "alice_dir": "alice",
        "audio_dir": "vita-audio",
        "audio_manifest": AUDIO_MANIFEST,
        "shader_files": [name for name, _ in SHADERS],
        "pack_id_algorithm": "sha256-content-entries-v2",
        "remote_data_root": DATA_ROOT_REMOTE,
        "remote_app_root": APP_ROOT_REMOTE,
    }


def build_identity(configuration, scene, packages, config, scene_textures,
                   alice, alice_textures, audio, audio_payloads, shaders):
    package_identity = None
    if packages:
        package_identity = {
            "count": len(packages),
            "version": packages[0]["version"],
            "licensee": packages[0]["licensee"],
            "engine_version": packages[0]["engine_version"],
            "cooker_version": packages[0]["cooker_version"],
        }
    texture_formats = {}
    base_bytes = 0
    for t in scene_textures:
        key = str(t["format"])
        texture_formats[key] = texture_formats.get(key, 0) + 1
        base_bytes += t["base_bytes"]
    return {
        "scene": None if not scene else {
            "version": scene["version"],
            "header_size": scene["header_size"],
            "flags": scene["flags"],
            "vertices": scene["vertices"],
            "indices": scene["indices"],
            "draws": scene["draws"],
            "materials": scene["materials"],
            "texture_count": len(scene["textures"]),
            "binding": scene["binding"],
        },
        "packages": package_identity,
        "config": None if not config else {
            "format": "ue3-coalesced-be",
            "files": config["file_count"],
            "sections": config["sections"],
            "keys": config["keys"],
        },
        "scene_textures": {
            "count": len(scene_textures),
            "formats": texture_formats,
            "base_bytes": base_bytes,
        },
        "alice": {
            "body": None if not alice["body"] else {
                "bones": alice["body"]["bones"],
                "vertices": alice["body"]["vertices"],
                "indices": alice["body"]["indices"],
                "sections": alice["body"]["sections"],
                "textures": alice["body"]["textures"],
            },
            "outfits": {
                name: {
                    "bones": info["bones"],
                    "vertices": info["vertices"],
                    "indices": info["indices"],
                    "textures": info["textures"],
                }
                for name, info in sorted(alice["outfits"].items())
            },
            "animations": {
                name: {
                    "tracks": info["tracks"],
                    "frames": info["frames"],
                    "duration": info["duration"],
                    "max_bone": info["max_bone"],
                }
                for name, info in sorted(alice["animations"].items())
            },
            "texture_count": len(alice_textures),
        },
        "audio": None if not audio else {
            "waves": audio["waves"],
            "payloads": audio["payloads"],
            "payload_bytes": audio["payload_bytes"],
            "codecs": audio["codecs"],
            "staged_payloads": len(audio_payloads),
        },
        "shaders": {
            "count": len(shaders),
            "stages": {fmt["stage"]: sum(1 for f in shaders if f["stage"] == fmt["stage"])
                       for fmt in shaders},
        },
    }


# ---------------------------------------------------------------------------
# Verification
# ---------------------------------------------------------------------------


def _sha_ok(value):
    return isinstance(value, str) and re.match(r"^[0-9a-f]{64}$", value) is not None


def _load_manifest(pack, manifest=None):
    if manifest is None:
        path = pack / "manifest.json"
        manifest = read_json(path)
    if not isinstance(manifest, dict):
        raise PackError("manifest root is not an object")
    if manifest.get("manifest_format") != MANIFEST_FORMAT:
        raise PackError("unsupported manifest format %r" % manifest.get("manifest_format"))
    for key in ("source", "configuration", "identity", "entries", "missing", "omissions",
                "stage_errors", "pack_id"):
        if key not in manifest:
            raise PackError("manifest is missing %r" % key)
    if not isinstance(manifest["entries"], list):
        raise PackError("manifest entries is not a list")
    if not isinstance(manifest["configuration"], dict):
        raise PackError("manifest configuration is not an object")
    if not isinstance(manifest["source"], dict):
        raise PackError("manifest source is not an object")
    return manifest


def _expected_entry(path, role, required, diagnostic):
    return {
        "path": path,
        "role": role,
        "required": required,
        "diagnostic": diagnostic,
    }


def verify_pack(pack, args, manifest=None, warn_missing_plan=True):
    errors = []
    warnings = []
    pack = Path(pack)
    try:
        manifest = _load_manifest(pack, manifest)
    except PackError as e:
        return {
            "status": "not-ready",
            "errors": [str(e)],
            "warnings": [],
            "files": 0,
            "bytes": 0,
        }
    config = manifest["configuration"]
    entries = manifest["entries"]
    entry_map = {}
    existing_paths = set()
    allowed_diag_missing = bool(args.allow_diagnostic_omissions)

    def err(message):
        errors.append(message)

    def warn(message):
        warnings.append(message)

    # Source identity.
    revision = manifest["source"].get("revision")
    if not isinstance(revision, str) or not re.match(r"^[A-Za-z0-9][A-Za-z0-9._+-]{0,127}$",
                                                    revision):
        err("source revision is missing or invalid")
    if args.expect_source_revision and revision != args.expect_source_revision:
        err("source revision %r does not match expected %r"
            % (revision, args.expect_source_revision))

    # Configuration identity and the expected integration constants.
    expected_config = {
        "startup_packages": STARTUP_PACKAGES,
        "checkpoint_levels": CHECKPOINT_LEVELS,
        "legacy_start_levels": LEGACY_START_LEVELS,
        "required_packages": list(dict.fromkeys(
            STARTUP_PACKAGES + CHECKPOINT_LEVELS + LEGACY_START_LEVELS)),
        "map": PERSISTENT_MAP,
        "scene_file": SCENE_FILE,
        "scene_required_version": args.scene_version,
        "binding_actor": args.binding_actor,
        "binding_component": args.binding_component,
        "binding_level": args.binding_level,
        "start_modes": ["checkpoint", "playerstart"],
        "default_start": "checkpoint",
        "texture_dir": "vita-textures",
        "alice_dir": "alice",
        "audio_dir": "vita-audio",
        "audio_manifest": AUDIO_MANIFEST,
        "shader_files": [name for name, _ in SHADERS],
        "pack_id_algorithm": "sha256-content-entries-v2",
        "remote_data_root": DATA_ROOT_REMOTE,
        "remote_app_root": APP_ROOT_REMOTE,
    }
    for key, value in expected_config.items():
        if config.get(key) != value:
            err("configured %s does not match the integration (%r != %r)"
                % (key, config.get(key), value))
    config_id = config.get("config_id")
    computed_config_id = sha256_bytes(canonical_json(
        {k: v for k, v in config.items() if k != "config_id"}).encode("utf-8"))
    if config_id != computed_config_id:
        err("configuration id does not match its content")
    if args.expect_config_id and config_id != args.expect_config_id:
        err("configuration id %r does not match expected %r"
            % (config_id, args.expect_config_id))

    # Entries: schema, path safety and hash.
    total_bytes = 0
    for index, entry in enumerate(entries):
        if not isinstance(entry, dict):
            err("entry %d is not an object" % index)
            continue
        path = entry.get("path")
        try:
            safe_rel_path(path, "entry path")
        except PackError as e:
            err(str(e))
            continue
        if path in entry_map:
            err("duplicate entry path %s" % path)
            continue
        entry_map[path] = entry
        role = entry.get("role")
        if role not in ROLE_RULES:
            err("entry %s has unknown role %r" % (path, role))
            continue
        required, diagnostic = ROLE_RULES[role]
        if entry.get("required") is not required:
            err("entry %s role %s has required=%r" % (path, role, entry.get("required")))
        if entry.get("diagnostic") is not diagnostic:
            err("entry %s role %s has diagnostic=%r"
                % (path, role, entry.get("diagnostic")))
        destination = entry.get("destination")
        if path.startswith(DATA_PREFIX):
            if destination != "data":
                err("entry %s has destination %r, expected data" % (path, destination))
        elif path.startswith(APP_PREFIX):
            if destination != "app":
                err("entry %s has destination %r, expected app" % (path, destination))
        else:
            err("entry %s is outside the two pack destinations" % path)
            continue
        source = entry.get("source")
        if source is not None:
            try:
                safe_rel_path(source, "entry source")
            except PackError as e:
                err("%s: %s" % (path, e))
        size = entry.get("size")
        digest = entry.get("sha256")
        if not isinstance(size, int) or size < 0:
            err("entry %s has invalid size" % path)
            continue
        if not _sha_ok(digest):
            err("entry %s has invalid sha256" % path)
            continue
        try:
            full = resolve_under(pack, path, "entry path")
        except PackError as e:
            err("%s: %s" % (path, e))
            continue
        if full.is_symlink():
            err("entry %s is a symlink (outside-root link rejected)" % path)
            continue
        if not full.is_file():
            if diagnostic and allowed_diag_missing:
                warn("diagnostic file missing (explicitly allowed): %s" % path)
                continue
            if diagnostic:
                err("diagnostic file missing (pass --allow-diagnostic-omissions "
                    "to accept): %s" % path)
            elif required:
                err("required file missing: %s" % path)
            else:
                warn("optional file missing: %s" % path)
            continue
        existing_paths.add(path)
        actual_size = full.stat().st_size
        if actual_size != size:
            err("size mismatch for %s: %d != %d" % (path, actual_size, size))
            continue
        actual_digest = sha256_file(full)
        if actual_digest != digest:
            err("sha256 mismatch for %s" % path)
            continue
        total_bytes += size

    # Unexpected files in the two destination trees are not part of the pack.
    if pack.is_dir():
        actual_paths = set()
        for sub in ("data", "app"):
            base = pack / sub
            if not base.exists():
                continue
            for dirpath, dirnames, filenames in os.walk(base, followlinks=False):
                for name in filenames:
                    full = Path(dirpath) / name
                    rel = full.relative_to(pack).as_posix()
                    actual_paths.add(rel)
        declared = set(entry_map)
        for path in sorted(actual_paths - declared):
            err("undeclared file in the pack: %s" % path)

    # Every entry's manifest format must match the bytes on disk.
    def read_entry(path):
        full = resolve_under(pack, path, "entry path")
        return full

    expected_payload_id = pack_id(entries)
    stamp_path = DATA_PREFIX + "pack-id"
    stamp_entry = entry_map.get(stamp_path)
    if not stamp_entry or stamp_entry.get("role") != "config.pack_id":
        err("pack-id file/role missing")
    else:
        try:
            if read_entry(stamp_path).read_bytes() != (expected_payload_id+"\n").encode("ascii"):
                err("pack-id content does not match payload entries")
            if stamp_entry.get("format") != {"kind": "text"}:
                err("pack-id format record mismatch")
        except OSError as e:
            err("pack-id: %s" % e)
    if any(e.get("role")=="config.pack_id" and p!=stamp_path for p,e in entry_map.items()):
        err("pack-id role has unexpected path")

    collision_path = DATA_PREFIX + "collision/world.acc"
    collision_entries = [p for p, e in entry_map.items() if e.get("role") == "collision.cooked"]
    if collision_entries and collision_entries != [collision_path]:
        err("collision role must name collision/world.acc")
    if collision_path in entry_map:
        try:
            fmt = parse_acc(read_entry(collision_path), pack / DATA_PREFIX / "packages",
                            pack / DATA_PREFIX / "Coalesced_INT.bin", expected_payload_id)
            if entry_map[collision_path].get("role") != "collision.cooked":
                err("collision role mismatch")
            if entry_map[collision_path].get("format") != fmt:
                err("collision format record mismatch")
        except (OSError, ValueError) as e:
            err("collision: %s" % e)

    # Cooked body blobs: identity, source package and every block CRC.
    package_dir = pack / DATA_PREFIX / "packages"
    for path, entry in sorted(entry_map.items()):
        if entry.get("role") != "cache.body":
            continue
        stem = Path(path).stem
        if path != DATA_PREFIX + "packages/" + stem + ".amb":
            err("cache.body entry is not <package>.amb: %s" % path)
            continue
        if not (package_dir / (stem + ".upk")).is_file():
            err("cache.body has no staged package: %s" % path)
            continue
        try:
            fmt = parse_amb(read_entry(path), package_dir, expected_payload_id)
            if entry.get("format") != fmt:
                err("bodies format record mismatch for %s" % path)
        except (OSError, ValueError) as e:
            err("bodies %s: %s" % (path, e))

    # Packages.
    startup_set = set(STARTUP_PACKAGES)
    checkpoint_set = set(CHECKPOINT_LEVELS)
    legacy_set = set(LEGACY_START_LEVELS)
    package_infos = []
    role_packages = {"package.startup": set(), "package.checkpoint": set(),
                     "package.legacy": set(), "package.extra": set()}
    for path, entry in entry_map.items():
        role = entry.get("role")
        if not role.startswith("package."):
            continue
        full = read_entry(path)
        try:
            if full.is_file():
                fmt = parse_ue3_package(full)
                package_infos.append(fmt)
                if entry.get("format") != fmt:
                    err("package format record mismatch for %s" % path)
        except (OSError, PackError) as e:
            err("package %s: %s" % (path, e))
            continue
        name = Path(path).stem
        if Path(path).name != name + ".upk":
            err("package entry is not named <Name>.upk: %s" % path)
        if entry.get("source") and Path(entry["source"]).name != name + ".upk":
            err("package %s source id %r does not name the same package"
                % (path, entry["source"]))
        role_packages[role].add(name)
    if role_packages["package.startup"] != startup_set:
        err("startup package set does not match packages.txt authority: missing %s, extra %s"
            % (sorted(startup_set - role_packages["package.startup"]),
               sorted(role_packages["package.startup"] - startup_set)))
    expected_checkpoint = checkpoint_set - startup_set
    if role_packages["package.checkpoint"] != expected_checkpoint:
        err("checkpoint package set is incomplete: missing %s, extra %s"
            % (sorted(expected_checkpoint - role_packages["package.checkpoint"]),
               sorted(role_packages["package.checkpoint"] - expected_checkpoint)))
    expected_legacy = legacy_set - startup_set - checkpoint_set
    if role_packages["package.legacy"] != expected_legacy:
        err("legacy package set is incomplete: missing %s, extra %s"
            % (sorted(expected_legacy - role_packages["package.legacy"]),
               sorted(role_packages["package.legacy"] - expected_legacy)))
    required_names = set(config.get("required_packages", []))
    for name in sorted(required_names):
        expected = DATA_PREFIX + "packages/" + name + ".upk"
        entry = entry_map.get(expected)
        if not entry:
            err("required package is not in the manifest: %s" % expected)
        elif entry.get("role") not in ("package.startup", "package.checkpoint",
                                       "package.legacy"):
            err("required package has an extra role: %s" % expected)

    # packages.txt must name the same startup list in the same order.
    list_entry = entry_map.get(DATA_PREFIX + "packages.txt")
    if not list_entry:
        err("package list is missing from the manifest")
    else:
        try:
            names = parse_packages_list(read_entry(DATA_PREFIX + "packages.txt"))
        except (OSError, PackError) as e:
            err("package list: %s" % e)
        else:
            if names != STARTUP_PACKAGES:
                err("package list %r does not match the configured startup list" % names)

    # run.cfg start mode.
    run_entry = entry_map.get(DATA_PREFIX + "run.cfg")
    if not run_entry:
        err("run config is missing from the manifest")
    else:
        try:
            parse_run_cfg(read_entry(DATA_PREFIX + "run.cfg"))
        except (OSError, PackError) as e:
            err("run config: %s" % e)

    # Coalesced config.
    config_info = None
    coalesced_entry = entry_map.get(DATA_PREFIX + "Coalesced_INT.bin")
    if not coalesced_entry:
        err("coalesced config is missing from the manifest")
    else:
        try:
            config_info = parse_coalesced(read_entry(DATA_PREFIX + "Coalesced_INT.bin"))
            if coalesced_entry.get("format") != config_info:
                err("coalesced format record mismatch")
        except (OSError, PackError) as e:
            err("coalesced config: %s" % e)

    # Scene format, version, binding and texture table.
    scene_info = None
    scene_entry = entry_map.get(DATA_PREFIX + SCENE_FILE)
    if not scene_entry:
        err("scene file is missing from the manifest")
    else:
        try:
            scene_info = parse_vsc(read_entry(DATA_PREFIX + SCENE_FILE))
        except (OSError, PackError) as e:
            err("scene: %s" % e)
        else:
            if scene_entry.get("format") != scene_info:
                err("scene format record mismatch")
            if scene_info["version"] != args.scene_version:
                err("scene version %d does not match required %d"
                    % (scene_info["version"], args.scene_version))
            binding = scene_info["binding"]
            if binding is None:
                err("scene has no runtime binding (v3 binding table required)")
            else:
                if binding["actor"] != args.binding_actor:
                    err("scene binding actor %r does not match configured source id %r"
                        % (binding["actor"], args.binding_actor))
                if binding["component"] != args.binding_component:
                    err("scene binding component %r does not match configured source id %r"
                        % (binding["component"], args.binding_component))
                if binding["level"] != args.binding_level:
                    err("scene binding level %r does not match configured source id %r"
                        % (binding["level"], args.binding_level))
    scene_textures = scene_info["textures"] if scene_info else []
    scene_texture_infos = []
    expected_scene_textures = set()
    for name in scene_textures:
        expected_scene_textures.add(DATA_PREFIX + "vita-textures/" + name)
    actual_scene_textures = set(
        path for path, entry in entry_map.items()
        if entry.get("role") == "scene.texture" and path in existing_paths)
    if scene_info and actual_scene_textures != expected_scene_textures:
        err("scene texture set does not match the scene table: missing %s, extra %s"
            % (sorted(expected_scene_textures - actual_scene_textures),
               sorted(actual_scene_textures - expected_scene_textures)))
    for name in scene_textures:
        path = DATA_PREFIX + "vita-textures/" + name
        entry = entry_map.get(path)
        if not entry:
            continue
        full = read_entry(path)
        try:
            if full.is_file():
                fmt = parse_vtex(full)
                scene_texture_infos.append(fmt)
                if entry.get("format") != fmt:
                    err("scene texture format record mismatch for %s" % path)
        except (OSError, PackError) as e:
            err("scene texture %s: %s" % (name, e))

    # Alice body, animations, outfits and their referenced textures.
    alice = {"body": None, "outfits": {}, "animations": {}}
    body_path = DATA_PREFIX + "alice/" + ALICE_BODY
    body_entry = entry_map.get(body_path)
    if not body_entry:
        err("Alice body is missing from the manifest")
    else:
        full = read_entry(body_path)
        try:
            if full.is_file():
                alice["body"] = parse_vsk(full)
                if body_entry.get("format") != alice["body"]:
                    err("Alice body format record mismatch")
        except (OSError, PackError) as e:
            err("Alice body: %s" % e)
    body_bones = alice["body"]["bones"] if alice["body"] else None
    for name in ALICE_ANIMS_REQUIRED:
        path = DATA_PREFIX + "alice/" + name
        entry = entry_map.get(path)
        if not entry:
            err("required Alice animation is missing from the manifest: %s" % name)
            continue
        full = read_entry(path)
        try:
            if full.is_file():
                fmt = parse_van(full)
                alice["animations"][name] = fmt
                if entry.get("format") != fmt:
                    err("Alice animation format record mismatch for %s" % name)
                if body_bones is not None and fmt["max_bone"] >= body_bones:
                    err("Alice animation %s drives bone %d, body has %d"
                        % (name, fmt["max_bone"], body_bones))
        except (OSError, PackError) as e:
            err("Alice animation %s: %s" % (name, e))
    walk_path = DATA_PREFIX + "alice/" + ALICE_ANIM_DIAGNOSTIC
    walk_entry = entry_map.get(walk_path)
    if walk_entry:
        full = read_entry(walk_path)
        try:
            if full.is_file():
                fmt = parse_van(full)
                alice["animations"][ALICE_ANIM_DIAGNOSTIC] = fmt
                if walk_entry.get("format") != fmt:
                    err("Alice diagnostic animation format record mismatch")
        except (OSError, PackError) as e:
            err("Alice diagnostic animation: %s" % e)
    else:
        omitted = any(o.get("role") == "alice.animation.diagnostic"
                      for o in manifest.get("omissions", []))
        if omitted:
            if allowed_diag_missing:
                warn("diagnostic-only Alice animation omitted (explicitly allowed)")
            else:
                err("diagnostic-only Alice animation omitted (pass "
                    "--allow-diagnostic-omissions to accept)")
    for name in ALICE_OUTFITS:
        path = DATA_PREFIX + "alice/" + name
        entry = entry_map.get(path)
        if not entry:
            err("Alice outfit is missing from the manifest: %s" % name)
            continue
        full = read_entry(path)
        try:
            if full.is_file():
                fmt = parse_vsk(full)
                alice["outfits"][name] = fmt
                if entry.get("format") != fmt:
                    err("Alice outfit format record mismatch for %s" % name)
        except (OSError, PackError) as e:
            err("Alice outfit %s: %s" % (name, e))
    alice_texture_names = []
    if alice["body"]:
        alice_texture_names.extend(alice["body"]["textures"])
    for info in alice["outfits"].values():
        alice_texture_names.extend(info["textures"])
    alice_texture_names = list(dict.fromkeys(alice_texture_names))
    expected_alice_textures = set(
        DATA_PREFIX + "alice/textures/" + name + ".vtex" for name in alice_texture_names)
    actual_alice_textures = set(
        path for path, entry in entry_map.items()
        if entry.get("role") == "alice.texture" and path in existing_paths)
    if (alice["body"] or alice["outfits"]) and actual_alice_textures != expected_alice_textures:
        err("Alice texture set does not match the meshes: missing %s, extra %s"
            % (sorted(expected_alice_textures - actual_alice_textures),
               sorted(actual_alice_textures - expected_alice_textures)))
    alice_texture_infos = []
    for name in alice_texture_names:
        path = DATA_PREFIX + "alice/textures/" + name + ".vtex"
        entry = entry_map.get(path)
        if not entry:
            continue
        full = read_entry(path)
        try:
            if full.is_file():
                fmt = parse_vtex(full)
                alice_texture_infos.append(fmt)
                if entry.get("format") != fmt:
                    err("Alice texture format record mismatch for %s" % name)
        except (OSError, PackError) as e:
            err("Alice texture %s: %s" % (name, e))

    # Audio manifest and payloads.
    audio_info = None
    audio_payload_infos = []
    audio_entry = entry_map.get(DATA_PREFIX + "vita-audio/" + AUDIO_MANIFEST)
    if not audio_entry:
        err("audio manifest is missing from the manifest")
    else:
        full = read_entry(DATA_PREFIX + "vita-audio/" + AUDIO_MANIFEST)
        try:
            if full.is_file():
                audio_info = parse_audio_manifest(full)
                if audio_entry.get("format") != audio_info:
                    err("audio manifest format record mismatch")
        except (OSError, PackError) as e:
            err("audio manifest: %s" % e)
    expected_audio = set()
    if audio_info:
        for row in audio_info["rows"]:
            path = DATA_PREFIX + "vita-audio/" + row["file"]
            expected_audio.add(path)
            entry = entry_map.get(path)
            if not entry:
                err("audio payload is not in the manifest: %s" % row["file"])
                continue
            full = read_entry(path)
            if full.is_file() and full.stat().st_size != row["bytes"]:
                err("audio payload %s is %d B, audio manifest says %d B"
                    % (row["file"], full.stat().st_size, row["bytes"]))
            audio_payload_infos.append({"kind": "audio-payload", "codec": row["codec"]})
            if entry.get("format") != {"kind": "audio-payload", "codec": row["codec"]}:
                err("audio payload format record mismatch for %s" % row["file"])
    actual_audio = set(
        path for path, entry in entry_map.items()
        if entry.get("role") == "audio.payload" and path in existing_paths)
    if audio_info and actual_audio != expected_audio:
        err("audio payload set does not match the manifest: missing %s, extra %s"
            % (sorted(expected_audio - actual_audio), sorted(actual_audio - expected_audio)))
    for name in AUDIO_DIAGNOSTIC:
        path = DATA_PREFIX + "vita-audio/" + name
        if path in entry_map:
            continue
        omitted = any(o.get("role") == "audio.diagnostic" and o.get("path") == path
                      for o in manifest.get("omissions", []))
        if omitted:
            if allowed_diag_missing:
                warn("diagnostic-only audio file omitted (explicitly allowed): %s" % name)
            else:
                err("diagnostic-only audio file omitted: %s (pass "
                    "--allow-diagnostic-omissions to accept)" % name)

    # Application shaders.
    shader_infos = []
    expected_shaders = {APP_PREFIX + name for name, _ in SHADERS}
    actual_shaders = set(
        path for path, entry in entry_map.items() if entry.get("role") == "shader.app")
    if actual_shaders != expected_shaders:
        err("shader set does not match the application: missing %s, extra %s"
            % (sorted(expected_shaders - actual_shaders),
               sorted(actual_shaders - expected_shaders)))
    for name, stage_name in SHADERS:
        path = APP_PREFIX + name
        entry = entry_map.get(path)
        if not entry:
            continue
        full = read_entry(path)
        try:
            if full.is_file():
                fmt = parse_gxp(full, stage_name)
                shader_infos.append(fmt)
                if entry.get("format") != fmt:
                    err("shader format record mismatch for %s" % name)
        except (OSError, PackError) as e:
            err("shader %s: %s" % (name, e))

    # Manifest-level missing/omission/stage-error records.
    for item in manifest.get("missing", []):
        if not isinstance(item, dict):
            err("malformed missing record")
            continue
        err("staging recorded a missing %s: %s (%s)"
            % (item.get("role"), item.get("path"), item.get("reason")))
    for item in manifest.get("omissions", []):
        if not isinstance(item, dict):
            err("malformed omission record")
            continue
        role = item.get("role")
        if role not in ROLE_RULES or not ROLE_RULES[role][1]:
            err("manifest declares an omission for a non-diagnostic role: %r" % role)
        elif not allowed_diag_missing:
            err("diagnostic-only omission: %s (pass --allow-diagnostic-omissions to accept)"
                % item.get("path"))
        else:
            warn("diagnostic-only omission allowed: %s" % item.get("path"))
    for line in manifest.get("stage_errors", []):
        err("staging error: %s" % line)

    # Identity, config id and pack id are checked last so their diagnostics do
    # not hide the actionable content errors.
    computed_identity = build_identity(
        config,
        scene_info,
        package_infos,
        config_info,
        scene_texture_infos,
        alice,
        alice_texture_infos,
        audio_info,
        audio_payload_infos,
        shader_infos,
    )
    # A tolerated diagnostic omission changes neither the stage-time identity
    # nor the entries; compare it when no diagnostic file went missing.
    tolerated_missing = allowed_diag_missing and any(
        (e.get("diagnostic") and not resolve_under(pack, p, "entry path").is_file())
        for p, e in entry_map.items()
    )
    if not tolerated_missing:
        if computed_identity != manifest.get("identity"):
            err("identity block does not match the staged files")
    if manifest.get("pack_id") != pack_id(entries):
        err("pack id does not match the manifest entries")

    # Optional host plan must not add, remove or rename uploads.
    plan_path = pack / "deployment-plan.json"
    if plan_path.is_file():
        try:
            plan = read_json(plan_path)
            check_plan(plan, manifest, entry_map, pack, errors)
        except PackError as e:
            err("deployment plan: %s" % e)
    else:
        if warn_missing_plan:
            warn("deployment plan is absent (stage writes one after a passing preflight)")
    if errors:
        status = "not-ready"
    elif any(w.startswith("diagnostic") for w in warnings):
        status = "ready-with-diagnostic-omissions"
    else:
        status = "ready"
    return {
        "status": status,
        "errors": errors,
        "warnings": warnings,
        "files": len(entries),
        "bytes": total_bytes,
        "config_id": config_id,
        "pack_id": manifest.get("pack_id"),
        "scene_version": scene_info["version"] if scene_info else None,
        "audio_waves": audio_info["waves"] if audio_info else 0,
    }


def pack_id(entries):
    h = hashlib.sha256()
    for entry in sorted(entries, key=lambda e: e.get("path", "")):
        path = entry.get("path", "")
        if entry.get("role") in ("config.pack_id", "collision.cooked", "cache.body"):
            continue
        digest = entry.get("sha256", "")
        if not isinstance(path, str) or not isinstance(digest, str):
            continue
        h.update((path + "\x00" + digest + "\n").encode("utf-8"))
    return h.hexdigest()


def check_plan(plan, manifest, entry_map, pack, errors):
    if not isinstance(plan, dict) or plan.get("plan_format") != PLAN_FORMAT:
        raise PackError("unsupported plan format")
    if plan.get("remote_state") != "unknown":
        errors.append("deployment plan claims a known remote state")
    if plan.get("device_actions") not in ([], None):
        errors.append("deployment plan contains device actions")
    mkdir = plan.get("mkdir", {})
    if not isinstance(mkdir, dict):
        errors.append("deployment plan mkdir block is malformed")
    else:
        if mkdir.get("assumed") is not False:
            errors.append("deployment plan assumes directory creation")
        if mkdir.get("support") != "unknown":
            errors.append("deployment plan claims unknown MKD support")
    manifest_path = pack / "manifest.json"
    if plan.get("manifest_sha256") != sha256_file(manifest_path):
        errors.append("deployment plan does not match the manifest bytes")
    files = plan.get("files")
    if not isinstance(files, list):
        errors.append("deployment plan file list is malformed")
        return
    planned = {}
    for item in files:
        if not isinstance(item, dict):
            errors.append("deployment plan has a malformed file record")
            continue
        local = item.get("local")
        remote = item.get("remote")
        if not isinstance(local, str) or local in planned:
            errors.append("deployment plan has a duplicate or malformed local path")
            continue
        planned[local] = item
        if local not in entry_map:
            errors.append("deployment plan uploads an undeclared file: %s" % local)
            continue
        entry = entry_map[local]
        expected_remote = remote_path_for(local)
        if remote != expected_remote:
            errors.append("deployment plan remote path mismatch for %s" % local)
        if item.get("size") != entry.get("size"):
            errors.append("deployment plan size mismatch for %s" % local)
        if item.get("sha256") != entry.get("sha256"):
            errors.append("deployment plan hash mismatch for %s" % local)
        if item.get("role") != entry.get("role"):
            errors.append("deployment plan role mismatch for %s" % local)
    if not files or files[-1].get("local") != DATA_PREFIX + "pack-id":
        errors.append("deployment plan must publish pack-id last")
    missing = set(entry_map) - set(planned)
    # Diagnostic omissions are allowed to be absent from the upload plan.
    for path in sorted(missing):
        if entry_map[path].get("diagnostic"):
            continue
        errors.append("deployment plan omits %s" % path)
    declared_dirs = {remote_path_for(p).rsplit("/", 1)[0] for p in planned}
    listed_dirs = set()
    for item in plan.get("directories", []):
        if isinstance(item, dict):
            listed_dirs.add(item.get("remote"))
        else:
            errors.append("deployment plan directory record is malformed")
    for remote in sorted(declared_dirs - listed_dirs):
        errors.append("deployment plan does not list required directory %s" % remote)


def remote_path_for(local):
    if local.startswith(DATA_PREFIX):
        return DATA_ROOT_REMOTE + "/" + local[len(DATA_PREFIX):]
    if local.startswith(APP_PREFIX):
        return APP_ROOT_REMOTE + "/" + local[len(APP_PREFIX):]
    raise PackError("path has no remote destination: %s" % local)


def build_plan(pack, manifest, verification, args):
    files = []
    for entry in sorted(manifest["entries"], key=lambda e: e["path"]):
        files.append({
            "local": entry["path"],
            "remote": remote_path_for(entry["path"]),
            "size": entry["size"],
            "sha256": entry["sha256"],
            "role": entry["role"],
            "diagnostic": entry["diagnostic"],
        })
    directories = {}
    for item in files:
        remote_dir = item["remote"].rsplit("/", 1)[0]
        current = directories.setdefault(remote_dir, {"remote": remote_dir, "files": 0,
                                                      "bytes": 0})
        current["files"] += 1
        current["bytes"] += item["size"]
    # Include the destination roots even if a directory has no direct files.
    for remote in (DATA_ROOT_REMOTE, DATA_ROOT_REMOTE + "/packages",
                   DATA_ROOT_REMOTE + "/vita-textures", DATA_ROOT_REMOTE + "/alice",
                   DATA_ROOT_REMOTE + "/alice/textures", DATA_ROOT_REMOTE + "/vita-audio",
                   DATA_ROOT_REMOTE + "/vita-audio/files",
                   APP_ROOT_REMOTE):
        directories.setdefault(remote, {"remote": remote, "files": 0, "bytes": 0})
    samples = []
    for role in ("package.checkpoint", "config.coalesced", "config.packages_list", "config.pack_id",
                 "collision.cooked", "scene.vsc", "scene.texture", "alice.body", "alice.outfit",
                 "alice.animation.required", "alice.texture", "audio.manifest",
                 "audio.payload", "shader.app"):
        for item in files:
            if item["role"] == role:
                samples.append({
                    "remote": item["remote"],
                    "sha256": item["sha256"],
                    "size": item["size"],
                })
                break
    mandatory = {
        "packages": DATA_ROOT_REMOTE + "/packages",
        "scene": DATA_ROOT_REMOTE,
        "collision": DATA_ROOT_REMOTE + "/collision",
        "textures": DATA_ROOT_REMOTE + "/vita-textures",
        "alice": DATA_ROOT_REMOTE + "/alice",
        "audio": DATA_ROOT_REMOTE + "/vita-audio",
        "shaders": APP_ROOT_REMOTE,
    }
    checklist = [
        "Host pack only: this file does not prove anything about the current "
        "remote tree.",
        "Before upload, LIST each required directory below. MKD support is "
        "unknown and is not assumed; create missing directories only after "
        "confirming the server accepts MKD, then LIST again.",
        "Upload exactly the files listed, in the listed batches; do not delete or "
        "replace unrelated files.",
        "After upload, LIST each remote directory and compare the name set and "
        "byte sizes with this plan.",
        "RETR the readback samples below and compare SHA256 locally; a listing "
        "alone is not a content check.",
        "Record the remote readback (directory listings, sample hashes, server "
        "and time) in the run receipt. Leave remote_state unknown in this plan "
        "until that receipt exists.",
    ]
    files.sort(key=lambda item: (item["role"] == "config.pack_id", item["local"]))
    return {
        "plan_format": PLAN_FORMAT,
        "manifest_sha256": sha256_file(pack / "manifest.json"),
        "source_revision": manifest["source"].get("revision"),
        "local_verification": verification["status"],
        "remote_state": "unknown",
        "asserts_remote_state": False,
        "device_actions": [],
        "mkdir": {
            "assumed": False,
            "support": "unknown",
            "required_directories": sorted(directories),
        },
        "data_root": DATA_ROOT_REMOTE,
        "app_root": APP_ROOT_REMOTE,
        "directories": [directories[d] for d in sorted(directories)],
        "batches": {
            "packages": {"remote": DATA_ROOT_REMOTE + "/packages", "files": sum(
                1 for f in files if f["local"].startswith(DATA_PREFIX + "packages/"))},
            "config_scene": {"remote": DATA_ROOT_REMOTE, "files": sum(
                1 for f in files if f["local"] in (
                    DATA_PREFIX + "Coalesced_INT.bin", DATA_PREFIX + "packages.txt",
                    DATA_PREFIX + "run.cfg", DATA_PREFIX + "pack-id", DATA_PREFIX + SCENE_FILE))},
            "collision": {"remote": DATA_ROOT_REMOTE + "/collision", "files": sum(
                1 for f in files if f["role"] == "collision.cooked")},
            "textures": {"remote": DATA_ROOT_REMOTE + "/vita-textures", "files": sum(
                1 for f in files if f["role"] == "scene.texture")},
            "alice": {"remote": DATA_ROOT_REMOTE + "/alice", "files": sum(
                1 for f in files if f["local"].startswith(DATA_PREFIX + "alice/"))},
            "audio": {"remote": DATA_ROOT_REMOTE + "/vita-audio", "files": sum(
                1 for f in files if f["local"].startswith(DATA_PREFIX + "vita-audio/"))},
            "shaders": {"remote": APP_ROOT_REMOTE, "files": sum(
                1 for f in files if f["role"] == "shader.app")},
        },
        "files": files,
        "totals": {"files": len(files), "bytes": sum(f["size"] for f in files)},
        "readback_samples": samples,
        "readback_checklist": checklist,
    }


def print_verification(verification, args):
    if args.json:
        print(json.dumps(verification, indent=2, sort_keys=True))
        return
    print("preflight: %s" % verification["status"])
    print("  files %d, bytes %d" % (verification["files"], verification["bytes"]))
    if verification.get("config_id"):
        print("  config id %s" % verification["config_id"])
    limit = 40
    for line in verification["errors"][:limit]:
        print("  error: " + line, file=sys.stderr)
    if len(verification["errors"]) > limit:
        print("  ... %d more error(s); use --json for the full list"
              % (len(verification["errors"]) - limit), file=sys.stderr)
    for line in verification["warnings"]:
        print("  warning: " + line, file=sys.stderr)


# ---------------------------------------------------------------------------
# Command line
# ---------------------------------------------------------------------------


def _default_paths(repo):
    assets = repo.parent / "amr-data"
    return {
        "assets_root": assets,
        "packages_dir": assets / "packages",
        "coalesced": None,
        "scene": None,
        "textures_dir": assets / "vita-textures",
        "alice_dir": assets / "vita-skel",
        "alice_textures_dir": assets / "vita-skel" / "textures",
        "audio_dir": assets / "vita-audio",
        "shaders_dir": repo / "shaders",
    }


def _add_expectation_args(parser):
    parser.add_argument("--scene-version", type=int, default=SCENE_VERSION,
                        help="required VSC1 version (default %(default)s)")
    parser.add_argument("--binding-actor", default=BINDING_ACTOR)
    parser.add_argument("--binding-component", default=BINDING_COMPONENT)
    parser.add_argument("--binding-level", default=BINDING_LEVEL)
    parser.add_argument("--expect-source-revision")
    parser.add_argument("--expect-config-id")
    parser.add_argument("--allow-diagnostic-omissions", action="store_true",
                        help="accept missing diagnostic-only files explicitly")
    parser.add_argument("--json", action="store_true")


def main(argv=None):
    repo = Path(__file__).resolve().parent.parent
    defaults = _default_paths(repo)
    parser = argparse.ArgumentParser(
        description="Stage and preflight the AMR Vita data tree (host only).")
    sub = parser.add_subparsers(dest="command", required=True)

    stage_p = sub.add_parser("stage", help="write a fresh pack root")
    stage_p.add_argument("--out", required=True, type=Path)
    stage_p.add_argument("--assets-root", type=Path, default=defaults["assets_root"])
    stage_p.add_argument("--packages-dir", type=Path, default=None)
    stage_p.add_argument("--coalesced", type=Path, default=None)
    stage_p.add_argument("--scene", type=Path, default=None)
    stage_p.add_argument("--collision", type=Path, default=None,
                         help="optional ACC1 world (default assets-root/collision/world.acc)")
    stage_p.add_argument("--bodies-dir", type=Path, default=None,
                         help="optional AMB1 body-blob drafts, one <package>.amb per "
                              "package (default assets-root/body-cache)")
    stage_p.add_argument("--textures-dir", type=Path, default=None)
    stage_p.add_argument("--alice-dir", type=Path, default=None)
    stage_p.add_argument("--alice-textures-dir", type=Path, default=None)
    stage_p.add_argument("--audio-dir", type=Path, default=None)
    stage_p.add_argument("--shaders-dir", type=Path, default=defaults["shaders_dir"])
    stage_p.add_argument("--revision", help="explicit source revision id")
    stage_p.add_argument("--all-packages", action="store_true",
                         help="also stage packages the current scenario does not require")
    _add_expectation_args(stage_p)

    verify_p = sub.add_parser("verify", help="verify a pack independently")
    verify_p.add_argument("--pack", required=True, type=Path)
    _add_expectation_args(verify_p)

    args = parser.parse_args(argv)
    args.repo = repo
    if args.command == "stage":
        if args.packages_dir is None:
            args.packages_dir = args.assets_root / "packages"
        if args.textures_dir is None:
            args.textures_dir = args.assets_root / "vita-textures"
        if args.alice_dir is None:
            args.alice_dir = args.assets_root / "vita-skel"
        if args.alice_textures_dir is None:
            args.alice_textures_dir = args.alice_dir / "textures"
        if args.audio_dir is None:
            args.audio_dir = args.assets_root / "vita-audio"
        if args.coalesced is None:
            args.coalesced = _find_default_coalesced(repo, args.assets_root)
        if args.scene is None:
            args.scene = _find_default_scene(args.assets_root)
        if args.bodies_dir is None:
            args.bodies_dir = args.assets_root / "body-cache"
    try:
        if args.command == "stage":
            return stage(args)
        verification = verify_pack(args.pack, args)
        print_verification(verification, args)
        return 0 if verification["status"] != "not-ready" else 1
    except PackError as e:
        print("error: %s" % e, file=sys.stderr)
        return 2
    except OSError as e:
        print("error: %s" % e, file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
