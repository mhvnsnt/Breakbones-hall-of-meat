"""Convert authored timelines and character definitions to AUI1 records."""


from . import actions
from .swf import (COLOR_IDENTITY, IDENTITY, SHAPE_VERSIONS, Reader, container,
                  edit_text, font, shape, static_text, tags)


# FILTERLIST payloads have fixed sizes except for convolution and gradients.
def filters(r):
    result = []
    for _ in range(r.u8()):
        kind = r.u8()
        sizes = {0: 23, 1: 9, 2: 15, 3: 27, 6: 80}
        if kind in sizes:
            data = r.take(sizes[kind])
        elif kind in (4, 7):
            count = r.u8()
            data = bytes([count]) + r.take(5 * count + 19)
        elif kind == 5:
            w, h = r.u8(), r.u8()
            data = bytes([w, h]) + r.take(w * h * 4 + 13)
        else:
            raise ValueError(f"unknown GFx filter {kind}")
        result.append([kind, data.hex()])
    return result


def clip_actions(r, placement, version, site, metadata, loc_keys):
    r.u16()  # reserved
    flags = r.u32 if version >= 6 else r.u16
    flags()  # union across all records
    while event_flags := flags():
        a = Reader(r.take(r.u32()))
        key = a.u8() if event_flags & 0x20000 else None
        metadata["listeners"].append({**site, "event": "clip", "flags": event_flags,
                                      "depth": placement["depth"],
                                      "keys": [key] if key is not None else []})
        actions.scanner(a.data[a.pos:], loc_keys, site, metadata)


def place(r, tag, display, version, site, metadata, loc_keys):
    if tag == 4:
        character, depth = r.u16(), r.u16()
        result = {"id": character, "depth": depth, "matrix": r.matrix()}
        if r.pos < len(r.data):
            result["color"] = r.cxform(False)
    else:
        flags = r.u8()
        extra = r.u8() if tag == 70 else 0
        depth = r.u16()
        result = dict(display.get(depth, {})) if flags & 1 else {}
        result["depth"] = depth
        if extra & 8 or (extra & 16 and flags & 2):
            result["class"] = r.string()
        if flags & 2:
            result["id"] = r.u16()
        if flags & 4:
            result["matrix"] = r.matrix()
        if flags & 8:
            result["color"] = r.cxform(True)
        if flags & 16:
            result["ratio"] = r.u16()
        if flags & 32:
            result["name"] = r.string()
        if flags & 64:
            result["clip_depth"] = r.u16()
        if extra & 1:
            result["filters"] = filters(r)
        if extra & 2:
            result["blend"] = r.u8()
        if extra & 4:
            result["cache"] = r.u8()
        if extra & 32:
            result["visible"] = bool(r.u8())
        if extra & 64:
            result["background"] = r.color(True)
        if flags & 128:
            clip_actions(r, result, version, site, metadata, loc_keys)
    if "id" not in result:
        raise ValueError(f"placement move targets empty depth {depth}")
    display[depth] = result


def button(r, tag, metadata, loc_keys, character):
    offset = 0
    if tag == 34:
        menu = bool(r.u8() & 1)
        offset = r.u16()
    else:
        menu = False
    states = []
    while flags := r.u8():
        item = {"id": r.u16(), "depth": r.u16(), "matrix": r.matrix(), "states": flags & 15}
        if tag == 34:
            item["color"] = r.cxform(True)
            if flags & 16:
                item["filters"] = filters(r)
            if flags & 32:
                item["blend"] = r.u8()
        states.append(item)
    site = {"button": character}
    if tag == 7:
        metadata["listeners"].append({**site, "event": "release", "keys": []})
        actions.scanner(r.data[r.pos:], loc_keys, site, metadata)
    elif offset:
        while True:
            start = r.pos
            size, flags = r.u16(), r.u16()
            end = start + size if size else len(r.data)
            key = (flags >> 9) & 127
            metadata["listeners"].append({**site, "event": "button", "flags": flags & 0x1ff,
                                          "keys": [key] if key else []})
            actions.scanner(r.take(end - r.pos), loc_keys, site, metadata)
            if not size:
                break
    return {"type": "button", "states": states, "track_as_menu": menu}


def external_image(r):
    character, fmt, width, height = r.u32(), r.u16(), r.u16(), r.u16()
    export_name = r.take(r.u8()).decode("utf-8")
    filename = r.take(r.u8()).decode("utf-8")
    return character, {"type": "image", "size": [width, height], "export_name": export_name,
                       "file": filename, "source_format": fmt}


def timeline(movie, data, character, count, version, loc_keys):
    display, frames, labels = {}, [], {}
    for tag, payload in tags(data):
        r = Reader(payload)
        site = {"timeline": character, "frame": len(frames) + 1}
        metadata = movie["_actions"]
        try:
            if tag == 1:
                frames.append([display[k] for k in sorted(display)])
            elif tag in (4, 26, 70):
                place(r, tag, display, version, site, metadata, loc_keys)
            elif tag in (5, 28):
                if tag == 5:
                    r.u16()
                display.pop(r.u16(), None)
            elif tag == 43:
                labels[r.string()] = site["frame"]
            elif tag == 39:
                child = r.u16()
                child_count = r.u16()
                timeline(movie, payload[4:], child, child_count, version, loc_keys)
            elif tag in SHAPE_VERSIONS:
                key = r.u16()
                movie["symbols"][key] = shape(r, SHAPE_VERSIONS[tag])
            elif tag == 37:
                key = r.u16()
                movie["symbols"][key] = edit_text(r)
            elif tag in (11, 33):
                key = r.u16()
                movie["symbols"][key] = static_text(r, tag == 33)
            elif tag in (48, 75):
                key = r.u16()
                movie["symbols"][key] = font(r, 3 if tag == 75 else 2)
            elif tag in (7, 34):
                key = r.u16()
                movie["symbols"][key] = button(r, tag, metadata, loc_keys, key)
            elif tag == 1009:
                key, image = external_image(r)
                movie["symbols"][key] = image
            elif tag == 1003:
                gradient, fmt, width = r.u16(), r.u16(), r.u16()
                filename = r.take(r.u8()).decode("utf-8")
                movie["gradients"][gradient] = {"size": [width, None], "file": filename,
                                                "export_name": "", "source_format": fmt}
            elif tag == 56:
                for _ in range(r.u16()):
                    key = r.u16()
                    movie["exports"][r.string()] = key
            elif tag in (57, 71):
                url = r.string()
                if tag == 71:
                    r.take(2)
                for _ in range(r.u16()):
                    key = r.u16()
                    movie["symbols"][key] = {"type": "import", "url": url, "name": r.string()}
            elif tag == 78:
                key = r.u16()
                movie["scale9"][key] = r.rect()
            elif tag == 12:
                actions.scanner(payload, loc_keys, site, metadata)
            elif tag == 59:
                site = {"timeline": r.u16(), "frame": 1, "init": True}
                actions.scanner(payload[r.pos:], loc_keys, site, metadata)
            elif tag not in (0, 9, 69, 74, 1000):
                movie["unhandled_tags"].add(tag)
        except (ValueError, KeyError, IndexError) as error:
            raise ValueError(f"tag {tag}, timeline {character}, frame {site['frame']}: {error}") from error
    if len(frames) != count:
        raise ValueError(f"timeline {character} declares {count} frames, found {len(frames)}")
    movie["symbols"][character] = {"type": "timeline", "labels": labels, "frames": frames}


def parse(data, keys):
    stage, fps, count, version, body = container(data)
    movie = {"stage": stage, "fps": fps, "symbols": {}, "exports": {}, "scale9": {}, "gradients": {},
             "unhandled_tags": set(),
             "_actions": {"functions": set(), "fscommands": set(), "localization": set(),
                          "listeners": [], "text_bindings": []}}
    timeline(movie, body, 0, count, version, keys)
    movie["unhandled_tags"] = sorted(movie["unhandled_tags"])
    metadata = movie.pop("_actions")
    movie.update({key: sorted(value) if isinstance(value, set) else value
                  for key, value in metadata.items()})
    return movie
