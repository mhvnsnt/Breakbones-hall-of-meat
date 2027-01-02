"""Build a node/edge graph of object flow from a parsed PsgReader.

Nodes:
  object nodes  - one per dictionary entry (the pegasus objects)
  system nodes  - ArenaHeader, TypeRegistry, SubrefTable (the container machinery)

Edges express flow:
  ref     object -> object   direct dictionary reference from a decoded field
  atom    object -> object   EmbeddedData atom resolved through the subref table
  subref  SubrefTable -> object   a subreference record targets a location in object
  typed   object -> TypeRegistry  object's type-registry slot
  contains ArenaHeader -> object   dictionary membership
"""

from dataclasses import dataclass, field as dc_field
from typing import List, Optional, Any

from . import typeids, structmap


@dataclass
class Node:
    id: str
    kind: str            # "object" | "system"
    label: str
    category: str
    index: Optional[int] = None
    type_id: Optional[int] = None
    size: int = 0
    ptr: int = 0
    is_base_resource: bool = False
    is_known: bool = True
    fields: List[structmap.DecodedField] = dc_field(default_factory=list)
    extra: Any = None


@dataclass
class Edge:
    src: str
    dst: str
    label: str
    kind: str            # ref | atom | subref | typed | contains


def build_graph(reader, include_system=True, decode=True):
    nodes: List[Node] = []
    edges: List[Edge] = []

    # ---- object nodes -------------------------------------------------------
    for e in reader.dict_entries:
        fields = []
        known = True
        if decode:
            fields, known = structmap.decode_object(reader, e)
        nodes.append(Node(
            id=f"obj{e.index}",
            kind="object",
            label=f"#{e.index} {e.type_name}",
            category=typeids.category(e.type_id),
            index=e.index,
            type_id=e.type_id,
            size=e.size,
            ptr=e.ptr,
            is_base_resource=e.is_base_resource,
            is_known=known,
            fields=fields,
        ))

    # ---- field-driven object -> object edges --------------------------------
    for e in reader.dict_entries:
        src = f"obj{e.index}"
        for fld in (nodes[e.index].fields or []):
            if not fld.link:
                continue
            kind, val = fld.link
            if kind == "object" and val is not None and val < len(reader.dict_entries):
                edges.append(Edge(src, f"obj{val}", fld.name, "ref"))
            elif kind == "atom" and val is not None and val < len(reader.subreference_records):
                rec = reader.subreference_records[val]
                if not rec.is_external and rec.local_index < len(reader.dict_entries):
                    edges.append(Edge(src, f"obj{rec.local_index}",
                                      f"{fld.name} (subref[{val}]+0x{rec.offset:X})", "atom"))

    # ---- positional BaseResource pooling ------------------------------------
    # VB/IB/Texture data lives in a BaseResource pool the engine wires at load via
    # m_baseResources[N] (no on-disk pointer). Stock layout places each pool
    # immediately before its consumer (composer StockObjectOrder: BR,VB,BR,IB).
    # We infer consumer -> nearest-preceding-BaseResource and mark it inferred.
    consumers = (typeids.VERTEX_BUFFER, typeids.INDEX_BUFFER, typeids.TEXTURE)
    last_br = None
    for ent in reader.dict_entries:
        if ent.is_base_resource:
            last_br = ent.index
        elif ent.type_id in consumers and last_br is not None:
            edges.append(Edge(f"obj{ent.index}", f"obj{last_br}", "data (baseres)", "baseres"))

    if not include_system:
        return nodes, edges

    # ---- system nodes -------------------------------------------------------
    header = Node(
        id="sys_header", kind="system", label="ArenaHeader / Dictionary", category="core",
        extra={
            "arena_id": reader.arena_id,
            "platform": "Xbox360 (rx2)" if reader.is_xbox360 else "PS3 (psg)",
            "num_entries": reader.num_entries,
            "num_used": reader.num_used,
            "dict_start": reader.dict_start,
            "sections_offset": reader.sections_offset,
            "main_base": reader.main_base,
        },
    )
    typereg = Node(
        id="sys_typereg", kind="system", label=f"TypeRegistry ({len(reader.types_list)})",
        category="core",
        extra=[(i, tid, typeids.type_name(tid)) for i, tid in enumerate(reader.types_list)],
    )
    subtable = Node(
        id="sys_subref", kind="system", label=f"SubrefTable ({len(reader.subreference_records)})",
        category="subref",
        extra=[(s.index, s.object_id, s.offset) for s in reader.subreference_records],
    )
    nodes.extend([header, typereg, subtable])

    for e in reader.dict_entries:
        edges.append(Edge("sys_header", f"obj{e.index}", "", "contains"))
        edges.append(Edge(f"obj{e.index}", "sys_typereg", f"ti={e.type_index}", "typed"))

    # Incoming side: an object's atom field (0x00800000|idx) references a subref
    # record. Wire each atom source INTO the table so it isn't an orphan hub.
    for e in reader.dict_entries:
        for fld in (nodes[e.index].fields or []):
            if fld.link and fld.link[0] == "atom":
                edges.append(Edge(f"obj{e.index}", "sys_subref",
                                  f"{fld.name} -> [{fld.link[1]}]", "subref"))

    # Outgoing side: each subref record targets a location in an object.
    for s in reader.subreference_records:
        if not s.is_external and s.local_index < len(reader.dict_entries):
            edges.append(Edge("sys_subref", f"obj{s.local_index}",
                              f"[{s.index}]+0x{s.offset:X}", "subref"))

    return nodes, edges
