"""Per-type struct decoders: map an object's raw bytes back to named pegasus fields.

Field layouts are taken from the ArenaBuilder writers
(ArenaBuilder.Core/Platforms/Common/Pegasus/**) which are the ground truth for the
on-disk byte layout. Each decoder returns an ordered list of DecodedField.

A field's `link` expresses cross-object flow for the graph:
  ("object", dict_index)   direct dictionary reference (draw edge to that object)
  ("atom",   subref_index) EmbeddedData-style atom 0x00800000|idx -> subref table entry
  ("subref", subref_index) references a subreference record
  ("internal", rel_off)    relative offset pointer inside this same object
  ("string", abs_off)      resolved string location
  None                     plain scalar / inline data

Unknown types fall back to a hex/pointer-sniff view so nothing is opaque.
"""

import struct
from dataclasses import dataclass
from typing import Optional, Tuple, Any

from . import typeids

ATOM_BASE = 0x00800000


@dataclass
class DecodedField:
    offset: int          # byte offset within the object
    name: str
    kind: str            # u8/u16/u32/u64/f32/hex/matrix44/aabb/str/guid/enum...
    text: str            # human formatted value
    raw: Any = None
    link: Optional[Tuple[str, int]] = None


# ---- low level readers over an object's local byte window --------------------

def _u8(b, o):
    return b[o] if 0 <= o < len(b) else 0

def _u16(b, o):
    return struct.unpack_from(">H", b, o)[0] if o + 2 <= len(b) else 0

def _u32(b, o):
    return struct.unpack_from(">I", b, o)[0] if o + 4 <= len(b) else 0

def _u64(b, o):
    return struct.unpack_from(">Q", b, o)[0] if o + 8 <= len(b) else 0

def _f32(b, o):
    return struct.unpack_from(">f", b, o)[0] if o + 4 <= len(b) else 0.0

def _str_at(b, o, maxlen=256):
    if o < 0 or o >= len(b):
        return ""
    end = min(o + maxlen, len(b))
    i = o
    while i < end and b[i] != 0:
        i += 1
    return b[o:i].decode("ascii", "replace")


def _atom_link(value):
    """If value is an EmbeddedData atom (0x00800000|idx), return ('atom', idx)."""
    if (value & 0x00FF0000) == ATOM_BASE:
        return ("atom", value & 0xFFFF)
    return None


def _fmt_f(v):
    return f"{v:.6g}"


# ---- helpers to emit common field groups ------------------------------------

def _matrix44(b, o, name="m_Transform"):
    rows = []
    for r in range(4):
        vals = [_f32(b, o + (r * 4 + c) * 4) for c in range(4)]
        rows.append("[" + ", ".join(_fmt_f(v) for v in vals) + "]")
    return DecodedField(o, name, "matrix44", " ".join(rows), raw=None)

def _aabb(b, o, name="m_BBox"):
    mn = [_f32(b, o + i * 4) for i in range(4)]
    mx = [_f32(b, o + 16 + i * 4) for i in range(4)]
    text = f"min({_fmt_f(mn[0])},{_fmt_f(mn[1])},{_fmt_f(mn[2])}) max({_fmt_f(mx[0])},{_fmt_f(mx[1])},{_fmt_f(mx[2])})"
    return DecodedField(o, name, "aabb", text)

def _u32f(b, o, name):
    return DecodedField(o, name, "u32", f"0x{_u32(b,o):08X} ({_u32(b,o)})", raw=_u32(b, o))

def _u16f(b, o, name):
    return DecodedField(o, name, "u16", str(_u16(b, o)), raw=_u16(b, o))

def _u64f(b, o, name):
    return DecodedField(o, name, "u64", f"0x{_u64(b,o):016X}", raw=_u64(b, o))

def _f32f(b, o, name):
    return DecodedField(o, name, "f32", _fmt_f(_f32(b, o)), raw=_f32(b, o))

def _relptr(b, o, name):
    v = _u32(b, o)
    link = ("internal", v) if v != 0 else None
    return DecodedField(o, name, "relptr", f"+0x{v:X}" if v else "NULL", raw=v, link=link)

def _dictref(b, o, name, num_entries):
    v = _u32(b, o)
    # Index 0 is always VersionData in practice and is used as the "null" ref.
    link = ("object", v) if 0 < v < num_entries else None
    text = f"#{v}" if link else ("NULL" if v == 0 else f"0x{v:08X}")
    return DecodedField(o, name, "dictref", text, raw=v, link=link)


# =============================================================================
#  Per-type decoders.  signature: (reader, entry, body_bytes) -> [DecodedField]
# =============================================================================

def _dec_version(r, e, b):
    return [
        _u32f(b, 0x00, "m_Version"),
        _u32f(b, 0x04, "field_04"),
        _u32f(b, 0x08, "field_08"),
        _u32f(b, 0x0C, "field_0C"),
    ]


def _dec_dmodata(r, e, b):
    n = _u32(b, 0x04)
    dmos_off = _u32(b, 0x0C)
    strings_off = _u32(b, 0x10)
    out = [
        _u32f(b, 0x00, "m_TypeID"),
        _u32f(b, 0x04, "m_uiNumDMOs"),
        _u32f(b, 0x08, "m_uiNumStrings"),
        _relptr(b, 0x0C, "m_DMOs"),
        _relptr(b, 0x10, "m_StringList"),
    ]
    stride = 128
    for i in range(min(n, 64)):
        base = dmos_off + i * stride
        if base + stride > len(b):
            break
        out.append(_matrix44(b, base + 0x00, f"dmo[{i}].m_Transform"))
        out.append(_aabb(b, base + 0x40, f"dmo[{i}].m_BBox"))
        out.append(_u64f(b, base + 0x60, f"dmo[{i}].m_uiGuid"))
        out.append(_u64f(b, base + 0x68, f"dmo[{i}].m_uiGuidLocal"))
        out.append(_u64f(b, base + 0x70, f"dmo[{i}].m_uiGuidInstance"))
        out.append(_u32f(b, base + 0x78, f"dmo[{i}].m_Instance"))
        name_off = _u32(b, base + 0x7C)
        nm = _str_at(b, strings_off + name_off) if strings_off else ""
        out.append(DecodedField(base + 0x7C, f"dmo[{i}].m_Name", "str",
                                f'+0x{name_off:X} "{nm}"', raw=name_off,
                                link=("internal", strings_off + name_off)))
    return out


def _dec_instancedata(r, e, b):
    n = len(r.dict_entries)
    # Header @0x00: m_TypeID is the arena-load dispatch key. cProcessArenaAsset::ProcessInstanceList
    # (Skate2 @0x832c8908) switches on it: kAssetType_Instance_LivingWorld -> AddPresRegistryAsset
    # (registers a droppable DMO/LW model); kAssetType_Instance_Environment -> static terrain (NEVER
    # registers as a droppable -> renders empty). MUST be the LivingWorld type for a dropper DMO.
    return [
        _u32f(b, 0x00, "m_TypeID"),
        _u32f(b, 0x04, "m_uiNumInstances"),
        _u32f(b, 0x08, "m_uiNumStrings"),
        _matrix44(b, 0x20, "m_Transform"),
        _u64f(b, 0x80, "m_uiGuid"),
        _u64f(b, 0x88, "m_uiGuidLocal"),
        _dictref(b, 0xA0, "tInstance[0].m_ObjId(model)", n),
        _dictref(b, 0xA4, "tInstance[0].m_ObjId2", n),
        _dictref(b, 0xA8, "tInstance[0].m_ObjId3", n),
        _relptr(b, 0xAC, "m_Component"),
        DecodedField(0xC0, "m_ComponentName", "str", f'"{_str_at(b, 0xC0)}"'),
        # tInstance string slots +0xAC/B0/B4/B8: FOUR char* offsets the Fixup asserts non-null. Show the
        # string each points at, so numStrings (distinct strings) can be reconciled with the slots.
        DecodedField(0xB0, "tInstance.str[1]", "str", f'@+0x{_u32(b,0xB0):X} "{_str_at(b, _u32(b,0xB0))}"' if _u32(b,0xB0) else "NULL"),
        DecodedField(0xB4, "tInstance.str[2]", "str", f'@+0x{_u32(b,0xB4):X} "{_str_at(b, _u32(b,0xB4))}"' if _u32(b,0xB4) else "NULL"),
        DecodedField(0xB8, "tInstance.str[3]", "str", f'@+0x{_u32(b,0xB8):X} "{_str_at(b, _u32(b,0xB8))}"' if _u32(b,0xB8) else "NULL"),
    ]


def _dec_collisionmodel(r, e, b):
    num = _u32(b, 0x04)
    n = len(r.dict_entries)
    if num == 0xFFFFFFFF:
        # DMO variant: 12 bytes, m_pMeshTable holds Assembly dict index.
        return [
            _u32f(b, 0x00, "m_BoundingVolume"),
            DecodedField(0x04, "m_iNumMeshes", "u32", "-1 (DMO sentinel)", raw=num),
            _dictref(b, 0x08, "m_pMeshTable(Assembly)", n),
        ]
    # Regular trigger variant: 20 bytes.
    return [
        _dictref(b, 0x00, "m_BoundingVolume(Volume)", n),
        _u32f(b, 0x04, "m_iNumMeshes"),
        _relptr(b, 0x08, "m_pMeshTable"),
        _dictref(b, 0x0C, "meshTable[0](dictIdx)", n),
        _u32f(b, 0x10, "pad"),
    ]


def _dec_rendermaterial(r, e, b):
    num_mat = _u32(b, 0x00)
    num_ch = _u32(b, 0x04)
    mats_off = _u32(b, 0x08)
    ch_off = _u32(b, 0x0C)
    str_off = _u32(b, 0x10)
    out = [
        _u32f(b, 0x00, "m_uiNumMaterials"),
        _u32f(b, 0x04, "m_uiNumChannels"),
        _relptr(b, 0x08, "m_pMaterials"),
        _relptr(b, 0x0C, "m_pChannels"),
        _relptr(b, 0x10, "m_pStringList"),
    ]
    for i in range(min(num_mat, 32)):
        mb = mats_off + i * 12
        out.append(_u32f(b, mb + 0x00, f"mat[{i}].m_iNumChannels"))
        out.append(_u32f(b, mb + 0x04, f"mat[{i}].m_iFlags"))
        out.append(_relptr(b, mb + 0x08, f"mat[{i}].m_pChannels"))
    for i in range(min(num_ch, 64)):
        cb = ch_off + i * 32
        if cb + 32 > len(b):
            break
        shader_off = _u32(b, cb + 0x00)
        nm = _str_at(b, shader_off) if shader_off < len(b) else ""
        out.append(DecodedField(cb + 0x00, f"ch[{i}].m_ShaderInput", "str", f'+0x{shader_off:X} "{nm}"', raw=shader_off))
        out.append(_u16f(b, cb + 0x04, f"ch[{i}].m_uiFlags"))
        out.append(_u16f(b, cb + 0x06, f"ch[{i}].m_uiImageChannel"))
        out.append(_u64f(b, cb + 0x10, f"ch[{i}].m_uiGuid(texture)"))
        # +0x18 is a second (object-relative) string offset = the channel VALUE. ch "Name" -> material
        # instance name (e.g. "dmo_cube"); ch "AttribulatorMaterialName" -> the material CLASS / shader
        # ("dynamicobject.default", "dynamicobject.alphatest", …); texture channels -> "tex_0x…"/"default_…".
        # 0 = no value string.
        val_off = _u32(b, cb + 0x18)
        val = _str_at(b, val_off) if 0 < val_off < len(b) else ""
        out.append(DecodedField(cb + 0x18, f"ch[{i}].m_Value", "str", f'+0x{val_off:X} "{val}"', raw=val_off))
    return out


def _dec_embedded(r, e, b):
    h = _u32(b, 0x04); s = _u32(b, 0x08); g = _u32(b, 0x0C)
    hp = _u32(b, 0x14); gs = _u32(b, 0x18); gr = _u32(b, 0x1C)
    out = [
        _u32f(b, 0x00, "m_TypeID"),
        _u32f(b, 0x04, "m_iNumHotPoints"),
        _u32f(b, 0x08, "m_iNumGrindSplines"),
        _u32f(b, 0x0C, "m_iNumGrabSplines"),
        _u32f(b, 0x10, "m_iNumVisualIndicators"),
        _relptr(b, 0x14, "m_pHotPoints"),
        _relptr(b, 0x18, "m_pGrindSplines"),
        _relptr(b, 0x1C, "m_pGrabSplines"),
        _relptr(b, 0x20, "m_pVisualIndicators"),
    ]

    def _table(base, count, label):
        for i in range(min(count, 64)):
            ro = base + i * 8
            if ro + 8 > len(b):
                break
            tag = _u32(b, ro + 0x00)
            atom = _u32(b, ro + 0x04)
            link = _atom_link(atom)
            out.append(DecodedField(ro + 0x04, f"{label}[{i}].atom", "atom",
                                    f"0x{atom:08X}" + (f" -> subref[{link[1]}]" if link else ""),
                                    raw=atom, link=link))
    if hp:
        _table(hp, h, "hotpoint")
    if gs:
        _table(gs, s, "grindspline")
    if gr:
        _table(gr, g, "grabspline")
    return out


def _dec_hotpoint(r, e, b):
    n = _u32(b, 0x00)
    off = _u32(b, 0x04)
    out = [_u32f(b, 0x00, "m_uiNumHotPoints"), _relptr(b, 0x04, "m_HotPoints")]
    for i in range(min(n, 32)):
        base = off + i * 112
        if base + 112 > len(b):
            break
        out.append(_matrix44(b, base, f"hp[{i}].m_Transform"))
        out.append(_aabb(b, base + 0x40, f"hp[{i}].m_BBox"))
        out.append(_u32f(b, base + 0x60, f"hp[{i}].m_eType"))
    return out


def _dec_grab(r, e, b):
    return [
        _u32f(b, 0x00, "m_uiNumGrabs"),
        _u32f(b, 0x04, "m_uiNumSplinePoints"),
        _u32f(b, 0x08, "m_uiNumApproachPoints"),
        _u32f(b, 0x0C, "m_uiNumApproachVectors"),
        _relptr(b, 0x10, "m_pGrabs"),
        _relptr(b, 0x14, "m_pSPArray"),
        _relptr(b, 0x18, "m_pAPArray"),
        _relptr(b, 0x1C, "m_pAVArray"),
    ]


def _dec_rendermodel(r, e, b):
    n = len(r.dict_entries)
    mesh_tbl = _u32(b, 0x24)
    num_meshes = _u16(b, 0x32)
    ibp_off = _u32(b, 0x20)
    out = [
        _aabb(b, 0x00, "m_BBox"),
        _relptr(b, 0x20, "m_pIBP"),
        _matrix44(b, ibp_off, "m_IBP[0]"),
        _relptr(b, 0x24, "m_pMeshTable"),
        _relptr(b, 0x28, "m_pBoneNameTable"),
        _relptr(b, 0x2C, "m_pBoneNameList"),
        _u16f(b, 0x30, "m_iNumTotalBones"),
        _u16f(b, 0x32, "m_iNumMeshes"),
        _u16f(b, 0x34, "m_iNumBones"),
        _u16f(b, 0x36, "m_iNumIslands"),
        _relptr(b, 0x38, "m_pIslandAABBs"),
        _relptr(b, 0x3C, "m_pIslandAreas"),
    ]
    # Mesh table: 8B per mesh, word0 = dict index of a RenderOptiMeshData.
    for i in range(min(num_meshes, 32)):
        out.append(_dictref(b, mesh_tbl + i * 8, f"meshTable[{i}](RenderOptiMesh)", n))
    return out


def _dec_renderoptimesh(r, e, b):
    """RenderOptiMeshData (0x00EB0023). Layout from RenderOptiMeshDataBuilder (PS3 + X360
    share offsets 0x00..0x48; only the trailing remap slot differs)."""
    n = len(r.dict_entries)

    def _atom(off, name):
        v = _u32(b, off)
        link = _atom_link(v)
        return DecodedField(off, name, "atom",
                            f"0x{v:08X}" + (f" -> subref[{link[1]}]" if link else ""),
                            raw=v, link=link)
    return [
        _aabb(b, 0x00, "m_BBox"),
        _u32f(b, 0x20, "m_uiNumVerts"),
        _atom(0x24, "m_pMaterial"),
        _dictref(b, 0x28, "m_pVertexDescriptor", n),
        _dictref(b, 0x2C, "m_pMeshHelper", n),
        _dictref(b, 0x30, "m_pIndexBuffer", n),
        _dictref(b, 0x34, "m_pVertexBuffer", n),
        _u32f(b, 0x38, "m_uiNumIslands"),
        _atom(0x3C, "m_pIslandAreas"),
        _atom(0x40, "m_pIslandAABBs"),
        _relptr(b, 0x44, "m_pIslandDrawParams"),
        _u32f(b, 0x48, "m_uiNumRemapIndices"),
        _relptr(b, 0x4C, "m_pRemapTable"),
    ]


def _dec_meshhelper(r, e, b):
    """MeshHelper (0x00020081): counts + dict indices of the index/vertex buffers."""
    n = len(r.dict_entries)
    nib = _u32(b, 0x00)
    nvb = _u32(b, 0x04)
    out = [
        _u32f(b, 0x00, "m_uiNumIndexBuffers"),
        _u32f(b, 0x04, "m_uiNumVertexBuffers"),
    ]
    o = 0x08
    for i in range(min(nib, 16)):
        out.append(_dictref(b, o, f"m_pIndexBuffer[{i}]", n)); o += 4
    for i in range(min(nvb, 16)):
        out.append(_dictref(b, o, f"m_pVertexBuffer[{i}]", n)); o += 4
    return out


def _dec_vertexbuffer(r, e, b):
    return [
        _u32f(b, 0x00, "D3DResource.Common"),
        _u32f(b, 0x04, "RefCount"),
        _u32f(b, 0x20, "m_bufferSize"),
        _u32f(b, 0x24, "m_type"),
    ]


def _dec_indexbuffer(r, e, b):
    return [
        _u32f(b, 0x00, "D3DResource.Common"),
        _u32f(b, 0x04, "RefCount"),
        _u32f(b, 0x1C, "Size"),
        _u32f(b, 0x20, "m_numIndices"),
    ]


def _dec_volume(r, e, b):
    n = len(r.dict_entries)
    vtype = _u32(b, 0x40)
    tname = {4: "BOX", 6: "AGGREGATE"}.get(vtype, str(vtype))
    out = [
        _matrix44(b, 0x00, "m_Matrix"),
        DecodedField(0x40, "m_Type", "enum", tname, raw=vtype),
    ]
    if vtype == 6:
        # AGGREGATE: 0x44 holds a dict index of the ClusteredMesh/aggregate.
        out.append(_dictref(b, 0x44, "m_pAggregate", n))
    else:
        out += [
            _f32f(b, 0x44, "halfExtentX"),
            _f32f(b, 0x48, "halfExtentY"),
            _f32f(b, 0x4C, "halfExtentZ"),
            _f32f(b, 0x50, "radius"),
        ]
    return out


def _dec_splinedata(r, e, b):
    num_splines = _u32(b, 0x00)
    num_seg = _u32(b, 0x04)
    splines_off = _u32(b, 0x08)
    seg_off = _u32(b, 0x0C)
    out = [
        _u32f(b, 0x00, "m_uiNumSplines"),
        _u32f(b, 0x04, "m_uiNumSegments"),
        _relptr(b, 0x08, "m_pSplines"),
        _relptr(b, 0x0C, "m_pSegments"),
    ]
    for i in range(min(num_splines, 32)):
        base = splines_off + i * 0x20
        if base + 0x20 > len(b):
            break
        out.append(_u64f(b, base + 0x00, f"spline[{i}].m_uiGuid"))
        out.append(_u64f(b, base + 0x08, f"spline[{i}].m_uiGuidLocal"))
        out.append(_relptr(b, base + 0x14, f"spline[{i}].m_Head"))
        out.append(_relptr(b, base + 0x18, f"spline[{i}].m_Tail"))
    return out


def _dec_trigger(r, e, b):
    n = len(r.dict_entries)
    ninst = _u32(b, 0x04)
    inst_off = _u32(b, 0x0C)
    str_off = _u32(b, 0x10)
    out = [
        _u32f(b, 0x00, "m_TypeID"),
        _u32f(b, 0x04, "m_uiNumInstances"),
        _u32f(b, 0x08, "m_uiNumStrings"),
        _relptr(b, 0x0C, "m_pInstances"),
        _relptr(b, 0x10, "m_pStringList"),
    ]
    for i in range(min(ninst, 32)):
        base = inst_off + i * 0xF0
        if base + 0xF0 > len(b):
            break
        out.append(_aabb(b, base + 0x40, f"inst[{i}].m_BBox"))
        out.append(_u64f(b, base + 0xB0, f"inst[{i}].m_uiGuid"))
        out.append(_u32f(b, base + 0xD8, f"inst[{i}].m_TriggerType"))
        out.append(_dictref(b, base + 0xDC, f"inst[{i}].m_pCModel", n))
        name_off = _u32(b, base + 0xE0)
        nm = _str_at(b, str_off + name_off) if str_off else ""
        out.append(DecodedField(base + 0xE0, f"inst[{i}].m_Name", "str",
                                f'+0x{name_off:X} "{nm}"', raw=name_off))
    return out


def _dec_simplemappedarray(r, e, b):
    n = len(r.dict_entries)
    nvol = _u32(b, 0x28)
    vol_off = _u32(b, 0x30)
    out = [
        _aabb(b, 0x00, "m_BBox"),
        _u32f(b, 0x24, "m_numTagBits"),
        _u32f(b, 0x28, "m_numVolumes"),
        _relptr(b, 0x30, "m_pVolumes"),
    ]
    for i in range(min(nvol, 64)):
        base = vol_off + i * 96
        if base + 96 > len(b):
            break
        vtype = _u32(b, base + 0x40)
        if vtype == 6:
            # AGGREGATE child: @0x44 is a dict index of the wrapped aggregate
            # (a ClusteredMesh or a nested SimpleMappedArray).
            tgt = _u32(b, base + 0x44)
            link = ("object", tgt) if 0 < tgt < n else None
            tname = r.dict_entries[tgt].type_name if link else "?"
            out.append(DecodedField(base + 0x44, f"vol[{i}].m_pAggregate", "dictref",
                                    f"#{tgt} ({tname})" if link else f"0x{tgt:08X}",
                                    raw=tgt, link=link))
        else:
            out.append(DecodedField(base, f"vol[{i}](BOX)", "vol",
                                    f"half=({_fmt_f(_f32(b,base+0x44))},"
                                    f"{_fmt_f(_f32(b,base+0x48))},{_fmt_f(_f32(b,base+0x4C))}) "
                                    f"grp={_u32(b,base+0x54)} surf={_u32(b,base+0x58)}"))
    return out


def _dec_bittable(r, e, b):
    asize = _u32(b, 0x08)
    out = [
        _u32f(b, 0x00, "m_rows"),
        _u32f(b, 0x04, "m_columns"),
        _u32f(b, 0x08, "m_arraySize"),
    ]
    for i in range(min(asize, 16)):
        out.append(_u32f(b, 0x0C + i * 4, f"m_array[{i}]"))
    return out


def _dec_assemblydef(r, e, b):
    n = len(r.dict_entries)
    return [
        _relptr(b, 0x00, "m_pPartDef"),
        _u32f(b, 0x04, "m_numParts"),
        _u32f(b, 0x08, "m_numJoints"),
        _u32f(b, 0x18, "m_numDrives"),
        _dictref(b, 0x28, "m_cullingTable(BitTable)", n),
        _dictref(b, 0x30, "PartDef.m_volume(Volume)", n),
        _f32f(b, 0x4C, "mInvMass"),
        _f32f(b, 0x80, "material.staticFriction"),
        _f32f(b, 0x84, "material.dynamicFriction"),
        _f32f(b, 0x88, "material.restitution"),
        _u32f(b, 0x90, "m_isStaticBody"),
    ]


def _dec_wplayer(r, e, b):
    n = len(r.dict_entries)
    return [
        _dictref(b, 0x00, "m_pQuadTree", n),
        _dictref(b, 0x04, "m_pDictionary", n),
        _u64f(b, 0x08, "m_iLayerTypeGuid"),
    ]


def _dec_wpquadtree(r, e, b):
    return [
        _f32f(b, 0x00, "root.subtractor.x"),
        _f32f(b, 0x04, "root.subtractor.z"),
        _f32f(b, 0x10, "root.halfWidth.x"),
        _f32f(b, 0x14, "root.halfWidth.z"),
        _u32f(b, 0x20, "m_uiNumNodes"),
        _relptr(b, 0x24, "m_pRootNode"),
    ]


def _dec_wpdict(r, e, b):
    return [
        _u32f(b, 0x00, "m_NumTotalEntries"),
        _u32f(b, 0x04, "m_NumEntryTableSlots"),
        _u32f(b, 0x08, "m_eType"),
        _relptr(b, 0x0C, "m_pEntryTable"),
        _relptr(b, 0x10, "m_pEntries"),
    ]


def _dec_aipath(r, e, b):
    npaths = _u32(b, 0x00)
    paths_off = _u32(b, 0x04)
    out = [
        _u32f(b, 0x00, "m_uiNumOfPaths"),
        _relptr(b, 0x04, "m_pPaths"),
    ]
    for i in range(min(npaths, 16)):
        base = paths_off + i * 0x60
        if base + 0x60 > len(b):
            break
        out.append(_aabb(b, base + 0x00, f"path[{i}].m_BBox"))
        out.append(_u32f(b, base + 0x34, f"path[{i}].m_uiNumNodes"))
        out.append(_relptr(b, base + 0x30, f"path[{i}].m_pNodes"))
    return out


def _dec_clusteredmesh(r, e, b):
    """ClusteredMesh (0x00080006) header + embedded KDTree. Offsets from
    PsgStructureDecoder.DecodeClusteredMeshHeader / DecodeKdTreeHeader."""
    kd_off = _u32(b, 0x30)
    out = [
        _u32f(b, 0x24, "m_numTagBits"),
        _u32f(b, 0x28, "m_totalTris"),
        _relptr(b, 0x30, "m_pKdTree"),
        _relptr(b, 0x34, "m_pClusters"),
        _u64f(b, 0x38, "m_clusterParams"),
        _u32f(b, 0x40, "m_numClusters"),
        _u32f(b, 0x50, "m_totalSize"),
    ]
    if 0 < kd_off and kd_off + 0x0C <= len(b):
        out += [
            _u32f(b, kd_off + 0x00, "kdTree.m_branchOffset"),
            _u32f(b, kd_off + 0x04, "kdTree.m_numBranches"),
            _u32f(b, kd_off + 0x08, "kdTree.m_numEntries"),
        ]
    return out


def _dec_irradiance(r, e, b):
    nprobes = _u32(b, 0x00)
    return [
        _u32f(b, 0x00, "m_uiNumProbes"),
        _relptr(b, 0x04, "m_pProbes"),
        DecodedField(0x08, "note", "info", f"{nprobes} SH probes x 0xA0 bytes"),
    ]


def _dec_vertexdescriptor(r, e, b):
    """VertexDescriptor (0x000200E9). X360 form: 16B header + N x 16B elements + stride bytes.
    (PS3 form is 8B-per-element; detected by the header constant.)"""
    num = _u16(b, 0x08)
    out = [
        _u32f(b, 0x00, "m_d3dVertexDeclaration"),
        _u32f(b, 0x04, "m_typesFlags"),
        _u16f(b, 0x08, "m_numElements"),
        _u16f(b, 0x0C, "m_instanceStreams"),
    ]
    usage_names = {0: "POSITION", 5: "TEXCOORD", 6: "TANGENT", 7: "BINORMAL"}
    for i in range(min(num, 16)):
        eo = 0x10 + i * 16
        if eo + 16 > len(b):
            break
        stream = _u16(b, eo + 0x00)
        offset = _u16(b, eo + 0x02)
        fmt = _u32(b, eo + 0x04)
        usage = _u8(b, eo + 0x09)
        uidx = _u8(b, eo + 0x0A)
        etype = _u8(b, eo + 0x0B)
        out.append(DecodedField(eo, f"elem[{i}]", "vtxelem",
                                f"stream={stream} off={offset} fmt=0x{fmt:08X} "
                                f"usage={usage_names.get(usage, usage)}[{uidx}] type={etype}"))
    return out


def _dec_toc(r, e, b):
    """TableOfContents. Header (20B): count, m_pArray, m_pNames, typeCount, m_pTypeMap.
    Entries (24B): nameOrHash, marker, guid(8), typeId, m_ObjectPtr(dict index)."""
    n = len(r.dict_entries)
    count = _u32(b, 0x00)
    arr_off = _u32(b, 0x04)
    out = [
        _u32f(b, 0x00, "m_uiItemsCount"),
        _relptr(b, 0x04, "m_pArray"),
        _relptr(b, 0x08, "m_pNames"),
        _u32f(b, 0x0C, "m_uiTypeCount"),
        _relptr(b, 0x10, "m_pTypeMap"),
    ]
    # Fall back to offset-0 entry array for older/collision TOCs that start at 0.
    if arr_off == 0 or arr_off + count * 24 > len(b):
        arr_off = 0x14 if count and 0x14 + count * 24 <= len(b) else 0
    for i in range(min(count, 256)):
        base = arr_off + i * 24
        if base + 24 > len(b):
            break
        guid = _u64(b, base + 0x08)
        tid = _u32(b, base + 0x10)
        ptr = _u32(b, base + 0x14)
        link = ("object", ptr) if 0 < ptr < n else None
        out.append(DecodedField(base, f"toc[{i}].{typeids.type_name(tid)}", "toc",
                                f"guid=0x{guid:016X} -> obj#{ptr}", raw=(guid, tid, ptr), link=link))
    return out


def _dec_assembly(r, e, b):
    # rw::physics::Assembly, 144 B. Layout from AssemblyBuilder.cs.
    n = len(r.dict_entries)
    out = [
        _dictref(b, 0x00, "m_cullingTable(BitTable)", n),
        _dictref(b, 0x04, "m_definition(AssemblyDefinition)", n),
        _relptr(b, 0x08, "m_partList"),
        _u32f(b, 0x14, "m_worldIndex"),
        _u32f(b, 0x18, "m_groupID"),
        _u32f(b, 0x1C, "m_numParts"),
    ]
    # Part physics subref atoms (LTM/inertia/material) at 0x74/0x78/0x80.
    for off, nm in ((0x74, "part.LTM"), (0x78, "part.inertia"), (0x80, "part.material")):
        v = _u32(b, off)
        link = _atom_link(v)
        out.append(DecodedField(off, nm, "atom",
                                f"0x{v:08X}" + (f" -> subref[{link[1]}]" if link else ""),
                                raw=v, link=link))
    return out


# ---- generic fallback -------------------------------------------------------

def _dec_generic(r, e, b):
    """Hex/word view for types without a schema.

    Display-only: NEVER emits a graph link. Float data frequently contains the
    0x008000xx bit pattern and small integers, so link-sniffing here produces
    false edges. We only annotate ("atom?" / "dict?") as a hint for the reader.
    """
    out = []
    n = len(r.dict_entries)
    for o in range(0, min(len(b), 0x400), 4):
        v = _u32(b, o)
        note = ""
        if (v & 0x00FF0000) == ATOM_BASE:
            note = f"  atom? subref[{v & 0xFFFF}]"
        elif 0 < v < n:
            note = f"  dict? #{v}"
        out.append(DecodedField(o, f"+0x{o:X}", "u32",
                                f"0x{v:08X} ({v})  {_fmt_f(_f32(b,o))}f{note}", raw=v, link=None))
    return out


DECODERS = {
    typeids.VERSION_DATA: _dec_version,
    typeids.DMO_DATA: _dec_dmodata,
    typeids.INSTANCE_DATA: _dec_instancedata,
    typeids.COLLISION_MODEL_DATA: _dec_collisionmodel,
    typeids.RENDER_MATERIAL_DATA: _dec_rendermaterial,
    typeids.EMBEDDED_DATA: _dec_embedded,
    typeids.HOTPOINT_DATA: _dec_hotpoint,
    typeids.GRAB_DATA: _dec_grab,
    typeids.RENDER_MODEL_DATA: _dec_rendermodel,
    typeids.RENDER_OPTIMESH_DATA: _dec_renderoptimesh,
    typeids.MESH_HELPER: _dec_meshhelper,
    typeids.VERTEX_BUFFER: _dec_vertexbuffer,
    typeids.INDEX_BUFFER: _dec_indexbuffer,
    typeids.VOLUME: _dec_volume,
    typeids.TABLE_OF_CONTENTS: _dec_toc,
    typeids.ASSEMBLY: _dec_assembly,
    typeids.SPLINE_DATA: _dec_splinedata,
    typeids.TRIGGER_INSTANCE_DATA: _dec_trigger,
    typeids.SIMPLE_MAPPED_ARRAY: _dec_simplemappedarray,
    typeids.BIT_TABLE: _dec_bittable,
    typeids.ASSEMBLY_DEFINITION: _dec_assemblydef,
    typeids.VERTEX_DESCRIPTOR: _dec_vertexdescriptor,
    typeids.WORLDPAINTER_LAYER: _dec_wplayer,
    typeids.WORLDPAINTER_QUADTREE: _dec_wpquadtree,
    typeids.WORLDPAINTER_DICTIONARY: _dec_wpdict,
    typeids.AIPATH_DATA: _dec_aipath,
    typeids.IRRADIANCE_DATA: _dec_irradiance,
    typeids.CLUSTERED_MESH: _dec_clusteredmesh,
}


def decode_object(reader, entry):
    """Return (fields, is_known) for a dictionary entry."""
    b = reader.object_bytes(entry)
    dec = DECODERS.get(entry.type_id)
    if dec is not None:
        try:
            return dec(reader, entry, b), True
        except Exception as ex:  # never let a bad schema kill the view
            return [DecodedField(0, "<decode error>", "err", str(ex))] + _dec_generic(reader, entry, b), False
    return _dec_generic(reader, entry, b), False
