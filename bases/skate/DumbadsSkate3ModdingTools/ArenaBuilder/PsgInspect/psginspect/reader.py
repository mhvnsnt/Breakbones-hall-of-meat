"""RW4 PSG / RX2 binary reader.

Faithful Python port of ChallengeEditor/Psg/PsgReader.cs (the authoritative reader
that correctly handles both PS3 .psg and Xbox360 .rx2). All fields big-endian.

Container layout (see PsgReader.cs header comment):
  0x20 u32 numEntries      0x24 u32 numUsed
  0x30 u32 dictStart       0x34 u32 sectionsOffset
  0x38 u32 baseField       0x44 u32 mainBase
Dictionary entry (24 bytes): ptr, reloc, size, alignment, typeIndex, typeId(raw).
SectionTypes remap: find u32==0x00010005; next two u32s are count + rel-offset to a
u32[] of real type ids; entry.typeId = typeIds[typeIndex].
BaseResource types [0x00010030..0x0001003F] use mainBase + ptr as absolute offset.
Subref section at sectionsOffset + 0x4C + len(typeIds)*4; record = (objectId, offset).
"""

import struct
from dataclasses import dataclass, field
from typing import List, Optional

from . import typeids


def _u32(data, off):
    if off < 0 or off + 4 > len(data):
        return 0
    return struct.unpack_from(">I", data, off)[0]


def _u16(data, off):
    if off < 0 or off + 2 > len(data):
        return 0
    return struct.unpack_from(">H", data, off)[0]


def _u64(data, off):
    if off < 0 or off + 8 > len(data):
        return 0
    return struct.unpack_from(">Q", data, off)[0]


@dataclass
class DictEntry:
    index: int
    ptr: int
    reloc: int
    size: int
    alignment: int
    type_index: int
    type_id: int       # remapped
    raw_type_id: int   # pre-remap

    @property
    def is_base_resource(self):
        return typeids.is_base_resource(self.type_id)

    @property
    def type_name(self):
        return typeids.type_name(self.type_id)


@dataclass
class SubreferenceRecord:
    index: int
    object_id: int   # packed (section << 22) | localIndex
    offset: int

    @property
    def section(self):
        # 0 = same-arena reference; nonzero = external arena.
        return self.object_id >> 22

    @property
    def local_index(self):
        return self.object_id & 0x3FFFFF

    @property
    def is_external(self):
        return self.section != 0


class PsgReader:
    def __init__(self, data: bytes):
        self.data = data
        self.is_xbox360 = False
        self.num_entries = 0
        self.num_used = 0
        self.dict_start = 0
        self.sections_offset = 0
        self.base_field = 0
        self.main_base = 0
        self.arena_id = 0
        self.types_list: List[int] = []
        self.types_section_offset: Optional[int] = None
        self.dict_entries: List[DictEntry] = []
        self.subreference_records: List[SubreferenceRecord] = []
        self.render_material_base: Optional[int] = None

    # ---- helpers ---------------------------------------------------------
    def u32(self, off):
        return _u32(self.data, off)

    def u16(self, off):
        return _u16(self.data, off)

    def u64(self, off):
        return _u64(self.data, off)

    def ascii_z(self, off, maxlen=512):
        if off < 0 or off >= len(self.data):
            return ""
        end = min(off + maxlen, len(self.data))
        i = off
        while i < end and self.data[i] != 0:
            i += 1
        return self.data[off:i].decode("ascii", "replace")

    # ---- detection -------------------------------------------------------
    @staticmethod
    def looks_like_psg(data) -> bool:
        if len(data) < 12:
            return False
        rw4 = data[0] == 0x89 and data[1] == 0x52 and data[2] == 0x57 and data[3] == 0x34
        ps3 = data[4] == 0x70 and data[5] == 0x73 and data[6] == 0x33 and data[7] == 0x00
        xb2 = data[4] == 0x78 and data[5] == 0x62 and data[6] == 0x32 and data[7] == 0x00
        return rw4 and (ps3 or xb2)

    @classmethod
    def parse_file(cls, path: str) -> "PsgReader":
        with open(path, "rb") as f:
            r = cls(f.read())
        r.parse()
        return r

    # ---- parse -----------------------------------------------------------
    def parse(self):
        data = self.data
        if not self.looks_like_psg(data):
            raise ValueError("Not an RW4 PSG/RX2 (magic mismatch).")
        if len(data) < 0xAC:
            raise ValueError("PSG truncated; arena header missing.")

        self.is_xbox360 = len(data) >= 8 and data[4] == 0x78 and data[5] == 0x62 and data[6] == 0x32

        self.arena_id = self.u32(0x1C)
        self.num_entries = self.u32(0x20)
        self.num_used = self.u32(0x24)
        self.dict_start = self.u32(0x30)
        self.sections_offset = self.u32(0x34)
        self.base_field = self.u32(0x38)
        main_base_hdr = self.u32(0x44)

        effective = self.num_entries
        if 0 < self.num_used <= self.num_entries:
            effective = self.num_used

        if 0 < main_base_hdr < len(data):
            self.main_base = main_base_hdr
        elif self.base_field != 0:
            self.main_base = self.base_field
        else:
            self.main_base = self.sections_offset + (0x174 if self.is_xbox360 else 0x180)

        self._build_section_types()

        if self.dict_start == 0 or self.dict_start + effective * 24 > len(data):
            raise ValueError(
                f"Dictionary out of range: dictStart=0x{self.dict_start:X}, "
                f"count={effective}, fileLen=0x{len(data):X}."
            )

        for i in range(effective):
            eo = self.dict_start + i * 24
            type_index = self.u32(eo + 0x10)
            raw_type_id = self.u32(eo + 0x14)
            type_id = self.types_list[type_index] if type_index < len(self.types_list) else raw_type_id
            self.dict_entries.append(DictEntry(
                index=i,
                ptr=self.u32(eo + 0x00),
                reloc=self.u32(eo + 0x04),
                size=self.u32(eo + 0x08),
                alignment=self.u32(eo + 0x0C),
                type_index=type_index,
                type_id=type_id,
                raw_type_id=raw_type_id,
            ))

        self._parse_subreferences()

        for e in self.dict_entries:
            if e.type_id == typeids.RENDER_MATERIAL_DATA:
                self.render_material_base = (self.main_base + e.ptr) if e.is_base_resource else e.ptr
                break

    def _build_section_types(self):
        data = self.data
        maxp = len(data) - 12
        p = 0
        while p < maxp:
            if self.u32(p) == typeids.RW_CORE_SECTIONTYPES:
                num = self.u32(p + 4)
                dict_off = self.u32(p + 8)
                tp = p + dict_off
                if tp < 0 or tp + num * 4 > len(data):
                    return
                self.types_section_offset = p
                for i in range(num):
                    self.types_list.append(self.u32(tp + i * 4))
                return
            p += 4

    def _parse_subreferences(self):
        data = self.data
        if self.sections_offset == 0 or self.sections_offset + 0x40 > len(data):
            return
        # Registry-derived offset (NOT a fixed 0x14C): sectionsStart + 0x4C + N*4.
        sub_sec = self.sections_offset + 0x4C + len(self.types_list) * 4
        if sub_sec < 0 or sub_sec + 0x1C > len(data):
            return
        records = self.u32(sub_sec + 0x14)
        num_used = self.u32(sub_sec + 0x18)
        if records == 0 or num_used == 0:
            return
        if records + num_used * 8 > len(data):
            return
        for i in range(num_used):
            ro = records + i * 8
            self.subreference_records.append(SubreferenceRecord(
                index=i,
                object_id=self.u32(ro + 0x00),
                offset=self.u32(ro + 0x04),
            ))

    # ---- object access ---------------------------------------------------
    def object_offset(self, entry: DictEntry) -> int:
        """Absolute file offset where an object's bytes begin."""
        return (self.main_base + entry.ptr) if entry.is_base_resource else entry.ptr

    def object_bytes(self, entry: DictEntry) -> bytes:
        off = self.object_offset(entry)
        if off < 0 or off > len(self.data):
            return b""
        return self.data[off:min(off + entry.size, len(self.data))]

    def find_first_by_type(self, type_id) -> Optional[DictEntry]:
        for e in self.dict_entries:
            if e.type_id == type_id:
                return e
        return None

    def find_by_type(self, type_id):
        return [e for e in self.dict_entries if e.type_id == type_id]

    def resolve_encoded_pointer(self, encoded: int):
        """Resolve an encoded pointer to (kind, target). Mirrors PsgReader.ResolveEncodedPointer.

        Returns tuple (kind, value):
          ("null", None)                     encoded == 0
          ("subref", record_index)           (encoded & 0x00FF0000) == 0x00800000
          ("dict", entry_index)              encoded is a direct dictionary index
          ("offset", abs_file_offset)        resolved subref-1 -> render material base
          (None, None)                       unresolved
        """
        if encoded == 0:
            return ("null", None)
        if (encoded & 0x00FF0000) == 0x00800000:
            ri = encoded & 0xFF
            if ri >= len(self.subreference_records):
                return (None, None)
            rec = self.subreference_records[ri]
            if rec.object_id == 1 and self.render_material_base is not None:
                return ("offset", self.render_material_base + rec.offset)
            return ("subref", ri)
        if encoded < len(self.dict_entries):
            return ("dict", encoded)
        return (None, None)
