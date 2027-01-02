#!/usr/bin/env python3
"""Tests for tools/amr_stage_pack.py.

All fixtures are synthetic and generated in build/host-ar/tests. Game data is
never read by these tests; the real-asset staging check is a separate manual
command documented in docs/DEPLOYMENT.md.

Run:
    python3 -m unittest discover -s tests/tool -v
"""
import json
import os
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
TOOL = REPO / "tools" / "amr_stage_pack.py"
TEST_ROOT = REPO / "build" / "host-ar" / "tests"

sys.path.insert(0, str(REPO / "tools"))
import amr_stage_pack as pack  # noqa: E402

STARTUP = pack.STARTUP_PACKAGES
CHECKPOINT = pack.CHECKPOINT_LEVELS
LEGACY = pack.LEGACY_START_LEVELS
REQUIRED_PACKAGES = list(dict.fromkeys(STARTUP + CHECKPOINT + LEGACY))
SCENE_TEXTURES = ["TexA.vtex", "TexB.vtex"]
ALICE_TEXTURES = ["AliceW_Skin_DM", "AliceW_Eye_DM", "AliceW_Cloth_DM", "AliceW_Skirt_DMA"]
AUDIO_ROWS = [
    ("Test.Sound1", "ima", 22050, 1, 512, 16, "files/w0.ima", "sfx"),
    ("Test.Sound2", "vorbis", 44100, 2, 512, 20, "files/w1.ogg", "music"),
]


def _fstring_be(text):
    raw = text.encode("latin-1")
    return struct.pack(">i", len(raw)) + raw


def make_package(path):
    body = b"".join([
        struct.pack(">IIi", 0x9E2A83C1, 690, 128),
        _fstring_be("None"),
        struct.pack(">8i", 0, 0, 0, 0, 0, 0, 0, 0),
        b"\x00" * 12,
        b"\x00" * 4,
        b"\x00" * 16,
        struct.pack(">i", 1),
        b"\x00" * 12,
        struct.pack(">iii", 6759, 107, 0),
    ])
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(body + b"\x00" * (256 - len(body)))


def make_coalesced(path):
    data = b"".join([
        struct.pack(">i", 1),
        _fstring_be("Xe-AliceGame.ini"),
        struct.pack(">i", 1),
        _fstring_be("Engine.AliceGameInfo"),
        struct.pack(">i", 1),
        _fstring_be("TestKey"),
        _fstring_be("1"),
    ])
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def make_vsc(path, version=3, binding_actor=None, binding_component=None,
             binding_level=None):
    strings = b""
    offsets = {}

    def string(text):
        nonlocal strings
        if text not in offsets:
            offsets[text] = len(strings)
            strings += text.encode("ascii") + b"\x00"
        return offsets[text]

    mat_name = string("TestMat")
    tex_offsets = [string(name) for name in SCENE_TEXTURES]
    actor = binding_actor or pack.BINDING_ACTOR
    component = binding_component or pack.BINDING_COMPONENT
    level = binding_level or pack.BINDING_LEVEL
    actor_off = string(actor)
    component_off = string(component)
    level_off = string(level)

    header_len = 96
    vertex_len = 3 * 24
    index_len = 3 * 2
    draw_len = 32
    material_len = 24
    texture_len = 4 * len(SCENE_TEXTURES)
    off_vertices = header_len
    off_indices = off_vertices + vertex_len
    off_draws = off_indices + index_len
    off_materials = off_draws + draw_len
    off_textures = off_materials + material_len
    off_strings = off_textures + texture_len
    off_lightmaps = off_strings + len(strings)
    off_binding = off_lightmaps
    total = off_binding + 4 + (76 if version == 3 else 0)

    out = bytearray(total)
    struct.pack_into("<4sHHIIIIII", out, 0, b"VSC1", version, 96, 7, 3, 3, 1, 1,
                     len(SCENE_TEXTURES))
    struct.pack_into("<6f", out, 32, -1.0, -1.0, -1.0, 1.0, 1.0, 1.0)
    struct.pack_into("<8I", out, 56, off_vertices, off_indices, off_draws, off_materials,
                     off_textures, off_strings, len(strings), 0)
    struct.pack_into("<I", out, 84, 0)
    struct.pack_into("<I", out, 88, off_lightmaps)
    struct.pack_into("<I", out, 92, off_binding if version == 3 else 0)
    for i in range(3):
        base = off_vertices + i * 24
        struct.pack_into("<3f", out, base, float(i), 0.0, 0.0)
        struct.pack_into("<HH", out, base + 12, 0, 0)
        out[base + 16:base + 20] = bytes([128, 128, 255, 0])
        struct.pack_into("<HH", out, base + 20, 0, 0)
    struct.pack_into("<3H", out, off_indices, 0, 1, 2)
    struct.pack_into("<IIIIiIiI", out, off_draws, 0, 3, 0, 3, 0, 0, -1, 1)
    struct.pack_into("<iII12s", out, off_materials, 0, 0, mat_name, b"\x00" * 12)
    for i, offset in enumerate(tex_offsets):
        struct.pack_into("<I", out, off_textures + i * 4, offset)
    out[off_strings:off_strings + len(strings)] = strings
    if version == 3:
        struct.pack_into("<I", out, off_binding, 1)
        base = off_binding + 4
        struct.pack_into("<III", out, base, actor_off, component_off, level_off)
        identity = [1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0,
                    0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0]
        struct.pack_into("<16f", out, base + 12, *identity)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(bytes(out))


def make_vtex(path, width=1, height=1):
    name = path.stem.encode("ascii")
    header = bytearray(24)
    header[0:4] = b"VTX1"
    header[4] = 1
    header[6] = 6  # G8
    struct.pack_into("<H", header, 14, len(name))
    base_offset = 24 + len(name) + 16
    base_size = width * height
    mip = struct.pack("<IIHH8s", base_offset, base_size, width, height, b"\x00" * 8)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(bytes(header) + name + mip + b"\x20" * base_size)


def make_vsk(path, texture_names):
    strings = b""
    offsets = {}

    def string(text):
        nonlocal strings
        if text not in offsets:
            offsets[text] = len(strings)
            strings += text.encode("ascii") + b"\x00"
        return offsets[text]

    bone_name = string("Bip01")
    material_name = string("TestMat")
    texture_offsets = [string(name) for name in texture_names]
    header_len = 112
    off_bones = header_len
    off_vertices = off_bones + 84
    off_indices = off_vertices + 3 * 28
    off_sections = off_indices + 3 * 2
    off_materials = off_sections + 16
    off_textures = off_materials + 12
    off_strings = off_textures + 4 * len(texture_names)
    total = off_strings + len(strings)
    out = bytearray(total)
    struct.pack_into("<4sHHIIIIIII", out, 0, b"VSK1", 1, 112, 1, 1, 3, 3, 1, 1,
                     len(texture_names))
    struct.pack_into("<6f", out, 36, -1, -1, 0, 1, 1, 1)
    struct.pack_into("<8I", out, 60, off_bones, off_vertices, off_indices, off_sections,
                     off_materials, off_textures, off_strings, len(strings))
    base = off_bones
    struct.pack_into("<IhH", out, base, bone_name, -1, 0)
    struct.pack_into("<7f", out, base + 8, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 1.0)
    struct.pack_into("<12f", out, base + 36, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0)
    for i in range(3):
        base = off_vertices + i * 28
        struct.pack_into("<3f", out, base, float(i), 0.0, 0.0)
        out[base + 12:base + 16] = bytes([128, 128, 255, 0])
        struct.pack_into("<HH", out, base + 16, 0, 0)
        out[base + 20:base + 24] = bytes([0, 0, 0, 0])
        out[base + 24:base + 28] = bytes([255, 0, 0, 0])
    struct.pack_into("<3H", out, off_indices, 0, 1, 2)
    struct.pack_into("<iIII", out, off_sections, 0, 0, 3, 0)
    struct.pack_into("<III", out, off_materials, texture_offsets[0], 0, material_name)
    for i, offset in enumerate(texture_offsets):
        struct.pack_into("<I", out, off_textures + i * 4, offset)
    out[off_strings:off_strings + len(strings)] = strings
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(bytes(out))


def make_van(path):
    name = b"TestAnim\x00"
    header_len = 48
    track = struct.pack("<HHIII", 0, 3, 2, 2, 2)
    track += struct.pack("<6f", 0.0, 0.0, 0.0, 1.0, 1.0, 1.0)
    track += struct.pack("<6h", 0, 0, 0, 0, 0, 0)
    track += struct.pack("<8h", 0, 0, 0, 0, 0, 0, 0, 0)
    off_name = header_len + len(track)
    out = bytearray(header_len)
    struct.pack_into("<4sHHIIffIII", out, 0, b"VAN1", 1, 48, 1, 2, 0.1, 30.0, 1,
                     off_name, len(name))
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(bytes(out) + track + name)


def make_gxp(path):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(b"GXP\x00" + b"\x00" * 60)


def make_fixture(src, omit=(), omit_diagnostics=False, omit_audio=False,
                 scene_version=3, omit_audio_payloads=(), binding_actor=None):
    """Build a synthetic source tree. `omit` holds file basenames/labels."""
    omit = set(omit)
    packages = src / "packages"
    packages.mkdir(parents=True, exist_ok=True)
    for name in REQUIRED_PACKAGES:
        if name in omit:
            continue
        make_package(packages / (name + ".upk"))
    make_coalesced(src / "Coalesced_INT.bin")
    if "scene" not in omit:
        make_vsc(src / "vita-scene-an" / pack.SCENE_FILE, scene_version,
                 binding_actor=binding_actor)
    textures = src / "vita-textures"
    for name in SCENE_TEXTURES:
        if name not in omit:
            make_vtex(textures / name)
    skel = src / "vita-skel"
    if pack.ALICE_BODY not in omit:
        make_vsk(skel / pack.ALICE_BODY, ["AliceW_Skin_DM", "AliceW_Eye_DM"])
    for name in pack.ALICE_ANIMS_REQUIRED:
        if name not in omit:
            make_van(skel / name)
    if pack.ALICE_ANIM_DIAGNOSTIC not in omit:
        make_van(skel / pack.ALICE_ANIM_DIAGNOSTIC)
    for name in pack.ALICE_OUTFITS:
        if name in omit:
            continue
        if name == "alice_skirt.vsk":
            make_vsk(skel / name, ["AliceW_Skirt_DMA"])
        else:
            make_vsk(skel / name, ["AliceW_Cloth_DM"])
    for name in ALICE_TEXTURES:
        if name + ".vtex" not in omit:
            make_vtex(skel / "textures" / (name + ".vtex"))
    if not omit_audio:
        audio = src / "vita-audio"
        rows = ["kind\tpackage\tobject\tcodec\tsample_rate\tchannels\tframes\tbytes\tfile\t"
                "category\tloop_begin\tloop_length\tvolume\tpitch"]
        for obj, codec, rate, channels, frames, nbytes, rel, category in AUDIO_ROWS:
            rows.append("\t".join(["wave", "TestPkg", obj, codec, str(rate), str(channels),
                                   str(frames), str(nbytes), rel, category, "0", "0",
                                   "0.7500", "1.0000"]))
            if obj in omit_audio_payloads:
                continue
            payload = audio / rel
            payload.parent.mkdir(parents=True, exist_ok=True)
            payload.write_bytes(b"\x01" * nbytes)
        (audio / pack.AUDIO_MANIFEST).parent.mkdir(parents=True, exist_ok=True)
        (audio / pack.AUDIO_MANIFEST).write_text("\n".join(rows) + "\n", encoding="utf-8")
        if not omit_diagnostics:
            (audio / "audio-cues.txt").write_text("test cues\n", encoding="utf-8")
            (audio / "audio-requests.txt").write_text("test requests\n", encoding="utf-8")
    shaders = src / "shaders"
    for name, _ in pack.SHADERS:
        make_gxp(shaders / name)


def fresh_root(label):
    TEST_ROOT.mkdir(parents=True, exist_ok=True)
    return Path(tempfile.mkdtemp(prefix=label + "-", dir=str(TEST_ROOT)))


def run_cli(*args):
    proc = subprocess.run(
        [sys.executable, str(TOOL)] + [str(a) for a in args],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
    )
    return proc


def stage_cmd(src, out, *extra):
    return run_cli("stage", "--out", out, "--assets-root", src,
                   "--shaders-dir", src / "shaders", "--revision", "test-revision",
                   *extra)


def make_amb(src, name="Core", body=b"AMB1 fixture body"):
    """An unbound AMB1 draft for one fixture package: section 0 is the package's
    table window, the extra bytes are one whole-body section-1 entry, and the
    blocks are stored raw so the test needs no LZ4 encoder."""
    import zlib
    sys.path.insert(0, str(REPO / "tools"))
    import body_blob_format as bf
    upk = src / "packages" / (name + ".upk")
    data = upk.read_bytes()
    summary = bf.ue3_summary(upk)
    base, end = bf.table_region(len(data), summary)
    tables = data[base:end]
    index = b"\x01" if summary["export_count"] else b""
    sections = [tables + index, body, b""]
    if summary["export_count"] and summary["export_count"] != 1:
        raise AssertionError("fixture package has an export table this helper cannot index")
    descs = []
    for raw in sections:
        for at in range(0, len(raw), bf.BLOCK_BYTES):
            chunk = raw[at:at + bf.BLOCK_BYTES]
            descs.append((len(chunk), len(chunk), zlib.crc32(chunk) & 0xFFFFFFFF))
    payload = b"".join(chunk for raw in sections for chunk in
                       [raw[at:at + bf.BLOCK_BYTES] for at in range(0, len(raw), bf.BLOCK_BYTES)])
    header_bytes = bf.HEADER_BASE + len(descs) * bf.BLOCK_DESC
    blocks = []
    first = 0
    offset = header_bytes
    for raw in sections:
        nblocks = (len(raw) + bf.BLOCK_BYTES - 1) // bf.BLOCK_BYTES
        stored = len(raw)
        blocks.append((len(raw), nblocks, stored, first, offset))
        first += nblocks
        offset += stored
    header = bytearray(header_bytes)
    header[0:4] = b"AMB1"
    struct.pack_into("<I", header, bf.OFF_VERSION, bf.VERSION)
    header[bf.OFF_REVISION:bf.OFF_REVISION + 64] = b"a" * 64
    header[bf.OFF_PACK_ID:bf.OFF_PACK_ID + 64] = b"0" * 64
    struct.pack_into("<6I", header, bf.OFF_EXPORT_COUNT, summary["export_count"], len(index),
                     bf.SECTIONS, len(descs), header_bytes, header_bytes + len(payload))
    struct.pack_into("<Q", header, bf.OFF_SOURCE_SIZE, len(data))
    struct.pack_into("<I", header, bf.OFF_SOURCE_CRC, zlib.crc32(data) & 0xFFFFFFFF)
    for i, (raw_len, nblocks, stored, first_block, off) in enumerate(blocks):
        struct.pack_into("<5I", header, bf.OFF_SECTIONS + i * bf.SECTION_DESC, raw_len, nblocks,
                         stored, first_block, off)
    for i, (raw, stored, crc) in enumerate(descs):
        struct.pack_into("<3I", header, bf.HEADER_BASE + i * bf.BLOCK_DESC, raw, stored, crc)
    struct.pack_into("<I", header, bf.OFF_HEADER_CRC, zlib.crc32(bytes(header)) & 0xFFFFFFFF)
    bodies = src / "body-cache"
    bodies.mkdir(exist_ok=True)
    path = bodies / (name + ".amb")
    path.write_bytes(bytes(header) + payload)
    return path


def make_acc(src):
    from collision_cook_format import cache_hash
    import hashlib
    def text(s):
        raw = s.encode('utf-8')
        return struct.pack('<I', len(raw)) + raw
    source = (src / 'packages/Core.upk').read_bytes()
    config = (src / 'Coalesced_INT.bin').read_bytes()
    key = (text('0'*64) + text('0'*64) + struct.pack('<I', 1) + text('Chapter1_L1_P') +
           struct.pack('<I', 1) + text('Core') +
           struct.pack('<Q', len(source)) + hashlib.sha256(source).digest() +
           struct.pack('<Q', len(config)) + hashlib.sha256(config).digest())
    identity_size = len(key)
    key += b'\0' * (-len(key) % 4)
    header = bytearray(144)
    header[:4] = b'ACC1'
    struct.pack_into('<9I', header, 4, 3, 144, 144+len(key)+72, len(key), 0, 0, 0, 0, 0)
    struct.pack_into('<I', header, 136, identity_size)
    struct.pack_into('<I', header, 140, 6)
    table = b''.join(struct.pack('<3I', 0, 0, 0) for _ in range(6))
    struct.pack_into('<Q', header, 128, cache_hash(header[:128]+header[136:]+key+table))
    path = src / 'collision/world.acc'
    path.parent.mkdir()
    path.write_bytes(header+key+table)
    return path


class StagePackTests(unittest.TestCase):
    def test_native_rgba16f_texture_size(self):
        path = fresh_root('rgba16f') / 'HDR.vtex'
        name = b'HDR'
        header = bytearray(24)
        struct.pack_into('<4sHBBHHHHHHHH', header, 0, b'VTX1', 1, 7, 0,
                         2, 1, 1, len(name), 2, 1, 0, 0)
        offset = 24 + len(name) + 16
        payload = struct.pack('<8e', 0, .5, 16, 1, 0, 1, 32, 1)
        path.write_bytes(bytes(header) + name + struct.pack('<IIHHI', offset, len(payload), 2, 1, 0) + payload)
        info = pack.parse_vtex(path)
        self.assertEqual(info['format'], 7)
        self.assertEqual((info['width'], info['height']), (2, 1))
        bad = bytearray(path.read_bytes())
        struct.pack_into('<I', bad, 24 + len(name) + 4, 8)
        path.write_bytes(bad)
        with self.assertRaises(pack.PackError):
            pack.parse_vtex(path)

    def test_rgb9e5_lightmap_native_payload_size(self):
        root = Path(tempfile.mkdtemp(prefix="amr-stage-shared-"))
        path = root / "shared.vtex"
        name = b"shared"
        offset = (24 + len(name) + 16 + 15) // 16 * 16
        data = bytearray(offset + 8 * 8 * 4)
        struct.pack_into("<4sHBB8H", data, 0, b"VTX1", 1, 8, 0, 8, 8, 1, len(name), 8, 8, 0, 0)
        data[24:24+len(name)] = name
        struct.pack_into("<IIHHI", data, 24+len(name), offset, 8*8*4, 8, 8, 0)
        path.write_bytes(data)
        info = pack.parse_vtex(path)
        self.assertEqual(info['format'], 8)
        self.assertEqual(info['base_bytes'], 8*8*4)

    def test_collision_staged_and_verified(self):
        root = fresh_root('collision-ok')
        src, out = root / 'src', root / 'pack'
        make_fixture(src)
        make_acc(src)
        result = stage_cmd(src, out)
        self.assertEqual(result.returncode, 0, result.stdout+result.stderr)
        manifest = json.loads((out / 'manifest.json').read_text())
        entry = [e for e in manifest['entries'] if e['role']=='collision.cooked'][0]
        self.assertEqual(entry['path'], 'data/amr/collision/world.acc')
        plan = json.loads((out / 'deployment-plan.json').read_text())
        self.assertEqual(plan['batches']['collision']['files'], 1)
        self.assertEqual(run_cli('verify', '--pack', out).returncode, 0)

    def test_collision_rejects_source_mutation(self):
        root = fresh_root('collision-stale')
        src, out = root / 'src', root / 'pack'
        make_fixture(src)
        make_acc(src)
        path = src / 'packages/Core.upk'
        data = bytearray(path.read_bytes())
        data[-1] ^= 1
        path.write_bytes(data)
        result = stage_cmd(src, out)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('ACC1 source mismatch', result.stdout+result.stderr)

    def test_collision_rejects_corruption(self):
        root = fresh_root('collision-corrupt')
        src, out = root / 'src', root / 'pack'
        make_fixture(src)
        path = make_acc(src)
        data = bytearray(path.read_bytes())
        data[-1] ^= 1
        path.write_bytes(data)
        result = stage_cmd(src, out)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('ACC1 payload hash mismatch', result.stdout+result.stderr)

    def test_bodies_staged_and_bound_to_the_pack_id(self):
        root = fresh_root('bodies-ok')
        src, out = root / 'src', root / 'pack'
        make_fixture(src)
        make_amb(src)
        result = stage_cmd(src, out)
        self.assertEqual(result.returncode, 0, result.stdout+result.stderr)
        manifest = json.loads((out / 'manifest.json').read_text())
        entry = [e for e in manifest['entries'] if e['role'] == 'cache.body'][0]
        self.assertEqual(entry['path'], 'data/amr/packages/Core.amb')
        self.assertEqual(entry['required'], False)
        self.assertEqual(entry['format']['pack_id'], manifest['pack_id'])
        self.assertEqual(entry['format']['version'], 2)
        # The staged draft carries the bound id, not the draft's zeros.
        from body_blob_format import parse_amb
        staged = out / 'data/amr/packages/Core.amb'
        info = parse_amb(staged, out / 'data/amr/packages', manifest['pack_id'])
        self.assertEqual(info['pack_id'], manifest['pack_id'])
        self.assertEqual(result.returncode, 0)
        self.assertEqual(run_cli('verify', '--pack', out).returncode, 0)
        plan = json.loads((out / 'deployment-plan.json').read_text())
        self.assertEqual(plan['batches']['packages']['files'],
                         len([e for e in manifest['entries']
                              if e['path'].startswith('data/amr/packages/')]))

    def test_body_blob_rejects_source_mutation(self):
        root = fresh_root('bodies-stale')
        src, out = root / 'src', root / 'pack'
        make_fixture(src)
        make_amb(src)
        path = src / 'packages/Core.upk'
        data = bytearray(path.read_bytes())
        data[-1] ^= 1
        path.write_bytes(data)
        result = stage_cmd(src, out)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('AMB1 source mismatch', result.stdout+result.stderr)

    def test_body_blob_rejects_corruption(self):
        root = fresh_root('bodies-corrupt')
        src, out = root / 'src', root / 'pack'
        make_fixture(src)
        path = make_amb(src, body=b"AMB1 fixture body")
        data = bytearray(path.read_bytes())
        data[-3] ^= 0x40
        path.write_bytes(data)
        result = stage_cmd(src, out)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('AMB1 block CRC mismatch', result.stdout+result.stderr)

    def test_bound_body_blob_cannot_name_another_pack(self):
        root = fresh_root('bodies-wrong-id')
        src, out = root / 'src', root / 'pack'
        make_fixture(src)
        make_amb(src)
        self.assertEqual(stage_cmd(src, out).returncode, 0)
        from body_blob_format import bind_amb
        staged = out / 'data/amr/packages/Core.amb'
        bind_amb(staged, staged, '1' * 64, out / 'data/amr/packages')
        mpath = out / 'manifest.json'
        manifest = json.loads(mpath.read_text())
        entry = next(e for e in manifest['entries'] if e['role'] == 'cache.body')
        entry['sha256'] = pack.sha256_file(staged)
        entry['format'] = None
        mpath.write_text(json.dumps(manifest))
        result = run_cli('verify', '--pack', out)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('AMB1 pack-id mismatch', result.stdout+result.stderr)

    def test_pack_id_is_manifest_role_and_last_publish_file(self):
        root = fresh_root('pack-id')
        src, out = root / 'src', root / 'pack'
        make_fixture(src)
        make_acc(src)
        result = stage_cmd(src, out)
        self.assertEqual(result.returncode, 0, result.stdout+result.stderr)
        manifest = json.loads((out / 'manifest.json').read_text())
        plan = json.loads((out / 'deployment-plan.json').read_text())
        stamp = out / 'data/amr/pack-id'
        self.assertEqual(stamp.read_text(), manifest['pack_id']+'\n')
        entry = next(e for e in manifest['entries'] if e['role']=='config.pack_id')
        self.assertEqual(entry['sha256'], pack.sha256_file(stamp))
        self.assertEqual(plan['files'][-1]['role'], 'config.pack_id')
        from collision_cook_format import parse_acc
        info = parse_acc(out/'data/amr/collision/world.acc')
        self.assertEqual(info['pack_id'], manifest['pack_id'])
        for source in info['sources']:
            staged = next(e for e in manifest['entries']
                          if e['path']=='data/amr/packages/'+source['name']+'.upk')
            self.assertEqual(source['size'], staged['size'])
            self.assertEqual(source['sha256'], staged['sha256'])

    def test_pack_id_content_cannot_be_laundered_by_manifest_hash(self):
        root = fresh_root('wrong-stamp')
        src, out = root / 'src', root / 'pack'
        make_fixture(src)
        self.assertEqual(stage_cmd(src, out).returncode, 0)
        stamp = out / 'data/amr/pack-id'
        stamp.write_text('0'*64+'\n')
        mpath = out/'manifest.json'
        manifest = json.loads(mpath.read_text())
        next(e for e in manifest['entries'] if e['role']=='config.pack_id')['sha256'] = pack.sha256_file(stamp)
        mpath.write_text(json.dumps(manifest))
        result = run_cli('verify', '--pack', out)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('pack-id content does not match', result.stdout+result.stderr)

    def test_bound_cache_cannot_name_another_pack(self):
        root = fresh_root('wrong-cache-id')
        src, out = root / 'src', root / 'pack'
        make_fixture(src)
        make_acc(src)
        self.assertEqual(stage_cmd(src, out).returncode, 0)
        from collision_cook_format import bind_acc
        cache = out/'data/amr/collision/world.acc'
        fmt = bind_acc(cache, cache, '1'*64, out/'data/amr/packages', out/'data/amr/Coalesced_INT.bin')
        mpath = out/'manifest.json'
        manifest = json.loads(mpath.read_text())
        entry = next(e for e in manifest['entries'] if e['role']=='collision.cooked')
        entry['sha256'] = pack.sha256_file(cache)
        entry['format'] = fmt
        mpath.write_text(json.dumps(manifest))
        result = run_cli('verify', '--pack', out)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('ACC1 pack-id mismatch', result.stdout+result.stderr)

    def test_plan_cannot_publish_pack_id_first(self):
        root = fresh_root('early-stamp')
        src, out = root / 'src', root / 'pack'
        make_fixture(src)
        self.assertEqual(stage_cmd(src, out).returncode, 0)
        path = out/'deployment-plan.json'
        plan = json.loads(path.read_text())
        plan['files'].insert(0, plan['files'].pop())
        path.write_text(json.dumps(plan))
        result = run_cli('verify', '--pack', out)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('publish pack-id last', result.stdout+result.stderr)

    def test_success_stage_and_independent_verify(self):
        root = fresh_root("ok")
        src = root / "src"
        make_fixture(src)
        out = root / "pack"
        p = stage_cmd(src, out)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertTrue((out / "manifest.json").is_file())
        self.assertTrue((out / "deployment-plan.json").is_file())
        v = run_cli("verify", "--pack", out)
        self.assertEqual(v.returncode, 0, v.stdout + v.stderr)
        m = json.loads((out / "manifest.json").read_text())
        self.assertEqual(len(m["entries"]), 52)
        self.assertEqual(m["identity"]["scene"]["version"], 3)
        self.assertEqual(m["identity"]["packages"]["count"], 24)
        self.assertEqual(m["identity"]["audio"]["waves"], 2)
        self.assertEqual(m["identity"]["scene_textures"]["count"], 2)
        self.assertEqual(m["identity"]["alice"]["texture_count"], 4)
        plan = json.loads((out / "deployment-plan.json").read_text())
        self.assertEqual(plan["totals"]["files"], 52)
        self.assertEqual(plan["remote_state"], "unknown")
        self.assertFalse(plan["mkdir"]["assumed"])
        self.assertEqual(plan["device_actions"], [])

    def test_injected_missing_pubs_fails(self):
        root = fresh_root("no-pubs")
        src = root / "src"
        make_fixture(src, omit={"Chapter1_L1_LSP_Pubs"})
        out = root / "pack"
        p = stage_cmd(src, out)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("LSP_Pubs", p.stdout + p.stderr)
        self.assertFalse((out / "deployment-plan.json").exists())
        v = run_cli("verify", "--pack", out)
        self.assertNotEqual(v.returncode, 0)
        self.assertIn("LSP_Pubs", v.stderr + v.stdout)

    def test_injected_missing_outfit_fails(self):
        root = fresh_root("no-outfit")
        src = root / "src"
        make_fixture(src, omit={"alice_skirt.vsk"})
        out = root / "pack"
        p = stage_cmd(src, out)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("alice_skirt.vsk", p.stdout + p.stderr)
        v = run_cli("verify", "--pack", out)
        self.assertNotEqual(v.returncode, 0)
        self.assertIn("alice_skirt.vsk", v.stderr + v.stdout)

    def test_injected_missing_audio_payload_fails(self):
        root = fresh_root("no-audio")
        src = root / "src"
        make_fixture(src, omit_audio_payloads={"Test.Sound2"})
        out = root / "pack"
        p = stage_cmd(src, out)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("files/w1.ogg", p.stdout + p.stderr)
        v = run_cli("verify", "--pack", out)
        self.assertNotEqual(v.returncode, 0)
        self.assertIn("files/w1.ogg", v.stderr + v.stdout)

    def test_previous_incomplete_console_inventory_is_rejected(self):
        # The 2026-11-14 console tree had no LSP_Pubs, no outfit meshes and no
        # audio directory (REPORT-INTEGRATED-CONSOLE.md). This fixture models
        # exactly those omissions.
        root = fresh_root("previous-inventory")
        src = root / "src"
        make_fixture(src, omit={"Chapter1_L1_LSP_Pubs", "alice_skirt.vsk",
                                "alice_bow.vsk", "alice_ribbon.vsk"},
                     omit_audio=True)
        out = root / "pack"
        p = stage_cmd(src, out)
        text = p.stdout + p.stderr
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("LSP_Pubs", text)
        self.assertIn("alice_skirt.vsk", text)
        self.assertIn("audio", text.lower())
        self.assertFalse((out / "deployment-plan.json").exists())

    def test_wrong_scene_version_fails(self):
        root = fresh_root("scene-v2")
        src = root / "src"
        make_fixture(src, scene_version=2)
        out = root / "pack"
        p = stage_cmd(src, out)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("scene version 2", p.stdout + p.stderr)
        v = run_cli("verify", "--pack", out)
        self.assertNotEqual(v.returncode, 0)
        self.assertIn("scene version 2", v.stderr + v.stdout)

    def test_manifest_path_traversal_rejected(self):
        root = fresh_root("traversal")
        src = root / "src"
        make_fixture(src)
        out = root / "pack"
        self.assertEqual(stage_cmd(src, out).returncode, 0)
        mpath = out / "manifest.json"
        m = json.loads(mpath.read_text())
        m["entries"][0]["path"] = "../outside.upk"
        mpath.write_text(json.dumps(m, indent=2) + "\n")
        v = run_cli("verify", "--pack", out)
        self.assertNotEqual(v.returncode, 0)
        self.assertIn("normalized relative path", v.stderr + v.stdout)

    def test_manifest_absolute_path_rejected(self):
        root = fresh_root("absolute")
        src = root / "src"
        make_fixture(src)
        out = root / "pack"
        self.assertEqual(stage_cmd(src, out).returncode, 0)
        mpath = out / "manifest.json"
        m = json.loads(mpath.read_text())
        m["entries"][0]["path"] = "/etc/passwd"
        mpath.write_text(json.dumps(m, indent=2) + "\n")
        v = run_cli("verify", "--pack", out)
        self.assertNotEqual(v.returncode, 0)
        self.assertIn("absolute", v.stderr + v.stdout)

    def test_malformed_manifest_rejected(self):
        root = fresh_root("malformed")
        src = root / "src"
        make_fixture(src)
        out = root / "pack"
        self.assertEqual(stage_cmd(src, out).returncode, 0)
        (out / "manifest.json").write_text("{not json\n")
        v = run_cli("verify", "--pack", out)
        self.assertNotEqual(v.returncode, 0)
        self.assertIn("cannot read JSON", v.stderr + v.stdout)

    def test_symlink_outside_root_rejected(self):
        root = fresh_root("symlink")
        src = root / "src"
        make_fixture(src)
        out = root / "pack"
        self.assertEqual(stage_cmd(src, out).returncode, 0)
        outside = root / "outside.upk"
        outside.write_bytes(b"outside data")
        target = out / "data" / "amr" / "packages" / "Core.upk"
        target.unlink()
        os.symlink(str(outside), str(target))
        v = run_cli("verify", "--pack", out)
        self.assertNotEqual(v.returncode, 0)
        self.assertIn("escapes the pack root", v.stderr + v.stdout)

    def test_audio_manifest_traversal_rejected(self):
        root = fresh_root("audio-traversal")
        src = root / "src"
        make_fixture(src)
        out = root / "pack"
        self.assertEqual(stage_cmd(src, out).returncode, 0)
        path = out / "data" / "amr" / "vita-audio" / pack.AUDIO_MANIFEST
        text = path.read_text()
        text = text.replace("files/w1.ogg", "../../outside.ogg")
        path.write_text(text)
        v = run_cli("verify", "--pack", out)
        self.assertNotEqual(v.returncode, 0)
        self.assertIn("normalized relative path", v.stderr + v.stdout)

    def test_mismatched_source_revision_rejected(self):
        root = fresh_root("revision")
        src = root / "src"
        make_fixture(src)
        out = root / "pack"
        self.assertEqual(stage_cmd(src, out).returncode, 0)
        v = run_cli("verify", "--pack", out, "--expect-source-revision", "deadbeef")
        self.assertNotEqual(v.returncode, 0)
        self.assertIn("does not match expected", v.stderr + v.stdout)

    def test_mismatched_config_id_rejected(self):
        root = fresh_root("config-id")
        src = root / "src"
        make_fixture(src)
        out = root / "pack"
        self.assertEqual(stage_cmd(src, out).returncode, 0)
        v = run_cli("verify", "--pack", out, "--expect-config-id", "0" * 64)
        self.assertNotEqual(v.returncode, 0)
        self.assertIn("does not match expected", v.stderr + v.stdout)

    def test_diagnostic_omission_requires_explicit_flag(self):
        root = fresh_root("diagnostic")
        src = root / "src"
        make_fixture(src, omit_diagnostics=True)
        out = root / "pack"
        p = stage_cmd(src, out)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("diagnostic", (p.stdout + p.stderr).lower())
        self.assertFalse((out / "deployment-plan.json").exists())
        v = run_cli("verify", "--pack", out)
        self.assertNotEqual(v.returncode, 0)
        v2 = run_cli("verify", "--pack", out, "--allow-diagnostic-omissions")
        self.assertEqual(v2.returncode, 0, v2.stdout + v2.stderr)
        self.assertIn("ready-with-diagnostic-omissions", v2.stdout)
        out2 = root / "pack-allowed"
        p2 = stage_cmd(src, out2, "--allow-diagnostic-omissions")
        self.assertEqual(p2.returncode, 0, p2.stdout + p2.stderr)
        self.assertTrue((out2 / "deployment-plan.json").is_file())

    def test_undeclared_file_rejected(self):
        root = fresh_root("undeclared")
        src = root / "src"
        make_fixture(src)
        out = root / "pack"
        self.assertEqual(stage_cmd(src, out).returncode, 0)
        (out / "data" / "amr" / "unexpected.bin").write_bytes(b"x")
        v = run_cli("verify", "--pack", out)
        self.assertNotEqual(v.returncode, 0)
        self.assertIn("undeclared file", v.stderr + v.stdout)

    def test_mismatched_scene_binding_rejected(self):
        root = fresh_root("binding")
        src = root / "src"
        make_fixture(src, binding_actor="Chapter1_L1_Doctor_Ins.TheWorld.PersistentLevel.InterpActor_9")
        out = root / "pack"
        p = stage_cmd(src, out)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("scene binding actor", p.stdout + p.stderr)
        v = run_cli("verify", "--pack", out)
        self.assertNotEqual(v.returncode, 0)
        self.assertIn("scene binding actor", v.stderr + v.stdout)

    def test_package_source_id_mismatch_rejected(self):
        root = fresh_root("source-id")
        src = root / "src"
        make_fixture(src)
        out = root / "pack"
        self.assertEqual(stage_cmd(src, out).returncode, 0)
        mpath = out / "manifest.json"
        m = json.loads(mpath.read_text())
        for entry in m["entries"]:
            if entry["path"].endswith("Core.upk"):
                entry["source"] = "packages/Engine.upk"
        mpath.write_text(json.dumps(m, indent=2) + "\n")
        v = run_cli("verify", "--pack", out)
        self.assertNotEqual(v.returncode, 0)
        self.assertIn("does not name the same package", v.stderr + v.stdout)

    def test_plan_tamper_rejected(self):
        root = fresh_root("plan")
        src = root / "src"
        make_fixture(src)
        out = root / "pack"
        self.assertEqual(stage_cmd(src, out).returncode, 0)
        ppath = out / "deployment-plan.json"
        plan = json.loads(ppath.read_text())
        plan["files"][0]["remote"] = "ux0:/wrong/" + plan["files"][0]["local"].rsplit("/", 1)[-1]
        ppath.write_text(json.dumps(plan, indent=2) + "\n")
        v = run_cli("verify", "--pack", out)
        self.assertNotEqual(v.returncode, 0)
        self.assertIn("remote path mismatch", v.stderr + v.stdout)


if __name__ == "__main__":
    unittest.main()
