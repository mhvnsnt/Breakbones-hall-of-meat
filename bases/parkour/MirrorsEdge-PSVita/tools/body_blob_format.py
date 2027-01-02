"""AMB1 body-blob preflight and pack-id binding (see src/core/body_blob.h).

The cook (build/host/amr_body_cook) writes an unbound draft whose source
identity is the .upk's size and CRC-32; this module validates a draft against
the package it will ship beside, then stamps the staged pack id into its header.
Integrity is zlib.crc32 over the header and over every stored block, so the
checks here are the same bytes the device checks, not a parallel format.
"""
import struct
import zlib
from pathlib import Path

MAGIC = b"AMB1"
VERSION = 2
SECTIONS = 3
BLOCK_BYTES = 64 * 1024
OFF_MAGIC = 0
OFF_VERSION = 4
OFF_REVISION = 8
OFF_PACK_ID = 72
OFF_EXPORT_COUNT = 136
OFF_INDEX_BYTES = 140
OFF_SECTION_COUNT = 144
OFF_BLOCK_COUNT = 148
OFF_HEADER_BYTES = 152
OFF_FILE_BYTES = 156
OFF_SOURCE_SIZE = 160
OFF_SOURCE_CRC = 168
OFF_HEADER_CRC = 172
OFF_SECTIONS = 176
SECTION_DESC = 20
BLOCK_DESC = 12
HEADER_BASE = OFF_SECTIONS + SECTIONS * SECTION_DESC


def _hex64(text):
    return len(text) == 64 and all(c in "0123456789abcdef" for c in text)


def ue3_summary(path):
    """The big-endian package summary fields this module needs."""
    d = Path(path).read_bytes()[:64 * 1024]
    if len(d) < 32:
        raise ValueError("package header is truncated")
    tag, verlic = struct.unpack_from(">II", d, 0)
    if tag != 0x9E2A83C1:
        raise ValueError("not a UE3 package")
    p = 12
    n = struct.unpack_from(">i", d, p)[0]
    p += 4
    p += -2 * n if n < 0 else n
    if p < 0 or p + 32 > len(d):
        raise ValueError("package summary outside the header")
    (flags, name_count, name_offset, export_count, export_offset, import_count, import_offset,
     depends_offset) = struct.unpack_from(">8i", d, p)
    return {
        "name_count": name_count,
        "name_offset": name_offset,
        "export_count": export_count,
        "export_offset": export_offset,
        "import_count": import_count,
        "import_offset": import_offset,
        "depends_offset": depends_offset,
    }


def table_region(file_size, summary):
    """The loader's table window: lowest table offset to the next section."""
    offsets = [summary["name_offset"], summary["import_offset"], summary["export_offset"]]
    base = max(min(offsets), 0)
    stop = file_size
    for off in offsets + [summary["depends_offset"]]:
        if off > max(offsets) and off < stop:
            stop = off
    if stop <= base:
        stop = file_size
    return base, stop


def lz4_block_decode(src, dst_size):
    """Standard LZ4 block decode; the cook only uses it for index inspection,
    but a malformed block must fail here exactly as it does on the device."""
    out = bytearray()
    at = 0
    n = len(src)
    while at < n:
        token = src[at]
        at += 1
        literal = token >> 4
        if literal == 15:
            while True:
                if at >= n:
                    raise ValueError("AMB1 LZ4 literal run")
                extra = src[at]
                at += 1
                literal += extra
                if extra != 255:
                    break
        if at + literal > n or len(out) + literal > dst_size:
            raise ValueError("AMB1 LZ4 literal")
        out += src[at:at + literal]
        at += literal
        if at == n:
            break
        if at + 2 > n:
            raise ValueError("AMB1 LZ4 offset")
        offset = src[at] | (src[at + 1] << 8)
        at += 2
        if offset == 0 or offset > len(out):
            raise ValueError("AMB1 LZ4 match offset")
        match = token & 15
        if match == 15:
            while True:
                if at >= n:
                    raise ValueError("AMB1 LZ4 match run")
                extra = src[at]
                at += 1
                match += extra
                if extra != 255:
                    break
        match += 4
        if len(out) + match > dst_size:
            raise ValueError("AMB1 LZ4 match length")
        start = len(out) - offset
        for i in range(match):
            out.append(out[start + i])
    if len(out) != dst_size:
        raise ValueError("AMB1 LZ4 block size")
    return bytes(out)


def _block_raw(data, block):
    raw = data[block["offset"]:block["offset"] + block["stored"]]
    if block["stored"] == block["raw"]:
        return bytes(raw)
    return lz4_block_decode(raw, block["raw"])


def _section_tail(data, table, section, first_block, want):
    """The last `want` decoded bytes of a section."""
    start_raw = section["raw"] - want
    out = bytearray()
    raw_pos = 0
    for b in range(first_block, first_block + section["blocks"]):
        block = table[b]
        if raw_pos + block["raw"] > start_raw:
            decoded = _block_raw(data, block)
            skip = max(0, start_raw - raw_pos)
            out += decoded[skip:]
            if len(out) >= want:
                break
        raw_pos += block["raw"]
    if len(out) < want:
        raise ValueError("AMB1 section tail")
    return bytes(out[:want])


def _varints(blob, count, limit):
    """Walk `count` LEB128 values; returns (values, consumed)."""
    values = []
    at = 0
    for _ in range(count):
        value = 0
        shift = 0
        while True:
            if at >= limit or shift > 28:
                raise ValueError("AMB1 index truncated")
            byte = blob[at]
            at += 1
            value |= (byte & 0x7F) << shift
            if not byte & 0x80:
                break
            shift += 7
        values.append(value)
    return values, at


def parse_amb(path, package_dir=None, expected_pack_id=None, revision=None):
    data = Path(path).read_bytes()
    if len(data) < HEADER_BASE or data[:4] != MAGIC:
        raise ValueError("not an AMB1 body blob")
    version = struct.unpack_from("<I", data, OFF_VERSION)[0]
    if version != VERSION:
        raise ValueError("AMB1 version %d (required %d)" % (version, VERSION))
    core_revision = data[OFF_REVISION:OFF_REVISION + 64].decode("ascii", "replace")
    pack_id = data[OFF_PACK_ID:OFF_PACK_ID + 64].decode("ascii", "replace")
    if not _hex64(core_revision) or not _hex64(pack_id):
        raise ValueError("AMB1 revision/pack-id text")
    if revision is not None and core_revision != revision:
        raise ValueError("AMB1 core revision mismatch")
    (export_count, index_bytes, section_count, block_count, header_bytes, file_bytes,
     source_lo, source_hi, source_crc,
     header_crc) = struct.unpack_from("<10I", data, OFF_EXPORT_COUNT)
    source_size = source_lo | (source_hi << 32)
    if section_count != SECTIONS:
        raise ValueError("AMB1 section count")
    if not 0 < block_count <= (1 << 20):
        raise ValueError("AMB1 block count")
    if header_bytes != HEADER_BASE + block_count * BLOCK_DESC:
        raise ValueError("AMB1 header size")
    if file_bytes != len(data):
        raise ValueError("AMB1 file size")
    # The header CRC covers the identity fields and the block table.
    header = bytearray(data[:header_bytes])
    struct.pack_into("<I", header, OFF_HEADER_CRC, 0)
    if zlib.crc32(bytes(header)) & 0xFFFFFFFF != header_crc:
        raise ValueError("AMB1 header CRC mismatch")
    table = []
    stored_total = 0
    for i in range(block_count):
        raw, stored, crc = struct.unpack_from("<3I", data, HEADER_BASE + i * BLOCK_DESC)
        if not 0 < raw <= BLOCK_BYTES or not 0 < stored <= raw:
            raise ValueError("AMB1 block table")
        table.append({"raw": raw, "stored": stored, "crc": crc, "offset": header_bytes + stored_total})
        stored_total += stored
    if header_bytes + stored_total != file_bytes:
        raise ValueError("AMB1 block total")
    # Every stored block is checked: the same bytes the device decodes.
    for block in table:
        got = zlib.crc32(data[block["offset"]:block["offset"] + block["stored"]]) & 0xFFFFFFFF
        if got != block["crc"]:
            raise ValueError("AMB1 block CRC mismatch")
    sections = []
    expect_block = 0
    expect_off = header_bytes
    for s in range(SECTIONS):
        raw_len, nblocks, ncomp, first_block, payload_off = struct.unpack_from(
            "<5I", data, OFF_SECTIONS + s * SECTION_DESC)
        if raw_len > 64 * 1024 * 1024:
            raise ValueError("AMB1 section size")
        if nblocks != (raw_len + BLOCK_BYTES - 1) // BLOCK_BYTES:
            raise ValueError("AMB1 section block count")
        if first_block != expect_block or payload_off != expect_off:
            raise ValueError("AMB1 section order")
        raw_sum = sum(b["raw"] for b in table[first_block:first_block + nblocks])
        stored_sum = sum(b["stored"] for b in table[first_block:first_block + nblocks])
        if raw_sum != raw_len or stored_sum != ncomp:
            raise ValueError("AMB1 section total")
        sections.append({"raw": raw_len, "stored": ncomp, "blocks": nblocks, "offset": payload_off})
        expect_block += nblocks
        expect_off += ncomp
    if expect_block != block_count:
        raise ValueError("AMB1 block coverage")
    if index_bytes > sections[0]["raw"]:
        raise ValueError("AMB1 index size")
    # The index names, per export, which section holds its body; the section-2
    # lengths it carries must add up to that section exactly.
    index = _section_tail(data, table, sections[0], 0, index_bytes) if index_bytes else b""
    values, used = _varints(index, export_count, len(index))
    if used != index_bytes:
        raise ValueError("AMB1 index length")
    prefix_bytes = sum(v - 1 for v in values if v > 1)
    if prefix_bytes != sections[2]["raw"]:
        raise ValueError("AMB1 prefix total")
    wholes = sum(1 for v in values if v == 1)
    prefixes = sum(1 for v in values if v > 1)
    if expected_pack_id is not None and pack_id != expected_pack_id:
        raise ValueError("AMB1 pack-id mismatch")
    source = None
    if package_dir is not None:
        stem = Path(path).stem
        source = Path(package_dir) / (stem + ".upk")
        blob = source.read_bytes()
        if len(blob) != source_size or zlib.crc32(blob) & 0xFFFFFFFF != source_crc:
            raise ValueError("AMB1 source mismatch: " + stem)
        summary = ue3_summary(source)
        if summary["export_count"] != export_count:
            raise ValueError("AMB1 export count does not match " + stem)
    return {
        "magic": "AMB1",
        "version": version,
        "core_revision": core_revision,
        "pack_id": pack_id,
        "pack_id_offset": OFF_PACK_ID,
        "header_bytes": header_bytes,
        "export_count": export_count,
        "wholes": wholes,
        "prefixes": prefixes,
        "blocks": block_count,
        "sections": sections,
        "stored_bytes": stored_total,
        "raw_bytes": sum(s["raw"] for s in sections),
        "source_size": source_size,
        "source_crc32": "%08x" % source_crc,
    }


def bind_amb(source, destination, pack_id, package_dir=None):
    """Validate a draft against its package, then stamp `pack_id` and rewrite the
    header CRC. The payload blocks are untouched, so their CRCs stay valid."""
    if not _hex64(pack_id):
        raise ValueError("pack id must be 64 lowercase hex characters")
    info = parse_amb(source, package_dir)
    data = bytearray(Path(source).read_bytes())
    data[OFF_PACK_ID:OFF_PACK_ID + 64] = pack_id.encode("ascii")
    struct.pack_into("<I", data, OFF_HEADER_CRC, 0)
    header_crc = zlib.crc32(bytes(data[:info["header_bytes"]])) & 0xFFFFFFFF
    struct.pack_into("<I", data, OFF_HEADER_CRC, header_crc)
    Path(destination).parent.mkdir(parents=True, exist_ok=True)
    Path(destination).write_bytes(bytes(data))
    info["pack_id"] = pack_id
    return info
