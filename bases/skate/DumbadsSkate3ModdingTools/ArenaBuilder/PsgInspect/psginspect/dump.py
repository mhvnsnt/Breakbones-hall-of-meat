"""CLI dump: object values mapped back to their struct, plus the flow graph."""

import json

from . import typeids
from .graph import build_graph


def dump_text(reader, show_fields=True, show_edges=True):
    lines = []
    plat = "Xbox360 (rx2)" if reader.is_xbox360 else "PS3 (psg)"
    lines.append(f"Platform : {plat}")
    lines.append(f"ArenaId  : 0x{reader.arena_id:08X}")
    lines.append(f"Objects  : {reader.num_used} used / {reader.num_entries} slots")
    lines.append(f"DictStart: 0x{reader.dict_start:X}   Sections: 0x{reader.sections_offset:X}   "
                 f"MainBase: 0x{reader.main_base:X}")
    lines.append(f"TypeReg  : {len(reader.types_list)} types   Subrefs: {len(reader.subreference_records)}")
    lines.append("")

    lines.append("TYPE REGISTRY")
    for i, tid in enumerate(reader.types_list):
        lines.append(f"  [{i:2}] 0x{tid:08X}  {typeids.type_name(tid)}")
    lines.append("")

    nodes, edges = build_graph(reader, include_system=False, decode=show_fields)

    lines.append("OBJECTS")
    for nd in nodes:
        if nd.kind != "object":
            continue
        br = " [BaseResource]" if nd.is_base_resource else ""
        kn = "" if nd.is_known else "  (generic decode)"
        lines.append(f"  #{nd.index:<2} {nd.label.split(' ',1)[1]:<24} "
                     f"off=0x{reader.object_offset(reader.dict_entries[nd.index]):06X} "
                     f"size=0x{nd.size:X}{br}{kn}")
        if show_fields:
            for f in nd.fields:
                link = ""
                if f.link:
                    link = f"   -> {f.link[0]}:{f.link[1]}"
                lines.append(f"        +0x{f.offset:04X}  {f.name:<32} {f.kind:<8} {f.text}{link}")
    lines.append("")

    lines.append("SUBREFERENCE TABLE")
    for s in reader.subreference_records:
        tgt = reader.dict_entries[s.object_id].type_name if s.object_id < len(reader.dict_entries) else "?"
        lines.append(f"  [{s.index:2}] -> obj#{s.object_id} ({tgt}) +0x{s.offset:X}")
    lines.append("")

    if show_edges:
        lines.append("OBJECT FLOW (field-driven edges)")
        for e in edges:
            si = e.src.replace("obj", "#")
            di = e.dst.replace("obj", "#")
            lines.append(f"  {si} --{e.kind}:{e.label}--> {di}")

    return "\n".join(lines)


def dump_strings(data, min_len=4):
    """Printable-ASCII run extractor (replacement for the `strings` binary, which isn't always
    installed). Each run >= min_len chars is printed with its file offset."""
    lines = []
    cur = bytearray()
    start = 0
    for i, byte in enumerate(data):
        if 0x20 <= byte < 0x7F:
            if not cur:
                start = i
            cur.append(byte)
        else:
            if len(cur) >= min_len:
                lines.append(f"0x{start:06X}  {cur.decode('latin1')}")
            cur = bytearray()
    if len(cur) >= min_len:
        lines.append(f"0x{start:06X}  {cur.decode('latin1')}")
    return "\n".join(lines)


def dump_diff(ra, rb, label_a="A", label_b="B", only_diffs=True):
    """Object-by-object, field-by-field comparison of two PSG/RX2 files. Objects are matched by dict
    index; fields by (offset, name). Prints only differing fields (unless only_diffs=False), plus
    object-set / type / size differences. Built for 'go object by object comparing every field'."""
    na, _ = build_graph(ra, include_system=False, decode=True)
    nb, _ = build_graph(rb, include_system=False, decode=True)
    oa = {n.index: n for n in na if n.kind == "object"}
    ob = {n.index: n for n in nb if n.kind == "object"}

    lines = [f"DIFF   A = {label_a}", f"       B = {label_b}", ""]
    if ra.types_list != rb.types_list:
        lines.append(f"TYPE REGISTRY DIFFERS: A has {len(ra.types_list)} types, B has {len(rb.types_list)}")
        lines.append("")

    for idx in sorted(set(oa) | set(ob)):
        a = oa.get(idx)
        b = ob.get(idx)
        if a and not b:
            lines.append(f"#{idx:<2} {a.label}: ONLY IN A")
            continue
        if b and not a:
            lines.append(f"#{idx:<2} {b.label}: ONLY IN B")
            continue

        diffs = []
        an = a.label.split(' ', 1)[1] if ' ' in a.label else a.label
        bn = b.label.split(' ', 1)[1] if ' ' in b.label else b.label
        if a.type_id != b.type_id:
            diffs.append(f"    TYPE:  A=0x{a.type_id:08X} ({an})  B=0x{b.type_id:08X} ({bn})")
        if a.size != b.size:
            diffs.append(f"    size:  A=0x{a.size:X}  B=0x{b.size:X}")

        fa = {(f.offset, f.name): f for f in (a.fields or [])}
        fb = {(f.offset, f.name): f for f in (b.fields or [])}
        for k in sorted(set(fa) | set(fb)):
            x = fa.get(k)
            y = fb.get(k)
            off, name = k
            if x and y:
                if x.text != y.text:
                    diffs.append(f"    +0x{off:04X} {name:<28} A={x.text!r}  B={y.text!r}")
            elif x:
                diffs.append(f"    +0x{off:04X} {name:<28} ONLY IN A ({x.text})")
            else:
                diffs.append(f"    +0x{off:04X} {name:<28} ONLY IN B ({y.text})")

        if diffs or not only_diffs:
            lines.append(f"#{idx:<2} {an}:")
            lines.extend(diffs if diffs else ["    (identical fields)"])
    return "\n".join(lines)


def dump_json(reader):
    nodes, edges = build_graph(reader, include_system=True, decode=True)
    obj = {
        "platform": "xbox360" if reader.is_xbox360 else "ps3",
        "arena_id": reader.arena_id,
        "num_entries": reader.num_entries,
        "num_used": reader.num_used,
        "main_base": reader.main_base,
        "type_registry": [
            {"index": i, "type_id": tid, "name": typeids.type_name(tid)}
            for i, tid in enumerate(reader.types_list)
        ],
        "subrefs": [
            {"index": s.index, "object_id": s.object_id, "offset": s.offset}
            for s in reader.subreference_records
        ],
        "nodes": [
            {
                "id": n.id, "kind": n.kind, "label": n.label, "category": n.category,
                "index": n.index, "type_id": n.type_id, "size": n.size, "ptr": n.ptr,
                "is_base_resource": n.is_base_resource, "is_known": n.is_known,
                "fields": [
                    {"offset": f.offset, "name": f.name, "kind": f.kind,
                     "text": f.text, "link": list(f.link) if f.link else None}
                    for f in (n.fields or [])
                ] if n.kind == "object" else None,
            }
            for n in nodes
        ],
        "edges": [
            {"src": e.src, "dst": e.dst, "label": e.label, "kind": e.kind}
            for e in edges
        ],
    }
    return json.dumps(obj, indent=2)
