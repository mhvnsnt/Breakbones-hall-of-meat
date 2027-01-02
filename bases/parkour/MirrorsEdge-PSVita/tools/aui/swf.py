"""Read the declarative subset of SWF 8 used by the Chapter 1 GFx assets."""

import collections
import math
import struct
import zlib


IDENTITY = (1, 0, 0, 1, 0, 0)
COLOR_IDENTITY = ((256, 256, 256, 256), (0, 0, 0, 0))
SHAPE_VERSIONS = {2: 1, 22: 2, 32: 3, 83: 4}


class Reader:
    def __init__(self, data):
        self.data = data
        self.pos = self.bit = 0

    def take(self, n):
        if self.bit or n < 0 or self.pos + n > len(self.data):
            raise ValueError(f"short or unaligned record at {self.pos}, need {n} bytes")
        start = self.pos
        self.pos += n
        return self.data[start:self.pos]

    def align(self):
        if self.bit:
            self.pos += 1
            self.bit = 0

    def bits(self, n, signed=False):
        result = 0
        for _ in range(n):
            if self.pos >= len(self.data):
                raise ValueError("short bit field")
            result = (result << 1) | ((self.data[self.pos] >> (7 - self.bit)) & 1)
            self.bit += 1
            if self.bit == 8:
                self.align()
        if signed and n and result & (1 << (n - 1)):
            result -= 1 << n
        return result

    def number(self, fmt):
        return struct.unpack("<" + fmt, self.take(struct.calcsize("<" + fmt)))[0]

    def u8(self):
        return self.number("B")

    def u16(self):
        return self.number("H")

    def u32(self):
        return self.number("I")

    def i16(self):
        return self.number("h")

    def string(self):
        end = self.data.index(b"\0", self.pos)
        return self.take(end - self.pos + 1)[:-1].decode("utf-8", "replace")

    def rect(self):
        n = self.bits(5)
        values = tuple(self.bits(n, True) for _ in range(4))
        self.align()
        return values

    def matrix(self):
        a, b, c, d = IDENTITY[:4]
        if self.bits(1):
            n = self.bits(5)
            a, d = (self.bits(n, True) / 65536 for _ in range(2))
        if self.bits(1):
            n = self.bits(5)
            b, c = (self.bits(n, True) / 65536 for _ in range(2))
        n = self.bits(5)
        tx, ty = (self.bits(n, True) for _ in range(2))
        self.align()
        return a, b, c, d, tx, ty

    def color(self, alpha):
        c = list(self.take(4 if alpha else 3))
        return c if alpha else c + [255]

    def cxform(self, alpha):
        add, mul, n = self.bits(1), self.bits(1), self.bits(4)
        channels = 4 if alpha else 3
        multiplier = [self.bits(n, True) if mul else 256 for _ in range(channels)]
        offset = [self.bits(n, True) if add else 0 for _ in range(channels)]
        self.align()
        if not alpha:
            multiplier.append(256)
            offset.append(0)
        return multiplier, offset


def tags(data):
    r = Reader(data)
    while r.pos < len(data):
        record = r.u16()
        tag, size = record >> 6, record & 63
        body = r.take(size if size < 63 else r.u32())
        yield tag, body
        if tag == 0:
            return
    raise ValueError("timeline has no End tag")


def container(data):
    signature, version, expected = struct.unpack_from("<3sBI", data)
    body = data[8:]
    if signature in (b"CFX", b"CWS"):
        body = zlib.decompress(body)
    elif signature not in (b"GFX", b"FWS"):
        raise ValueError(f"unsupported GFx signature {signature!r}")
    if len(body) != expected - 8:
        raise ValueError("GFx length mismatch")
    r = Reader(body)
    stage, fps, frame_count = r.rect(), r.u16() / 256, r.u16()
    return stage, fps, frame_count, version, body[r.pos:]


def read_fill(r, version):
    kind = r.u8()
    if kind == 0:
        return {"color": r.color(version >= 3)}
    if 0x40 <= kind <= 0x43:
        return {"image": r.u16(), "matrix": r.matrix(), "repeat": kind in (0x40, 0x42),
                "smooth": kind in (0x40, 0x41)}
    if kind in (0x10, 0x12, 0x13):
        matrix = r.matrix()
        flags = r.u8()
        stops = [(r.u8(), r.color(version >= 3)) for _ in range(flags & 15)]
        focus = r.i16() / 256 if kind == 0x13 else 0
        return {"gradient": kind, "matrix": matrix, "stops": stops, "focus": focus,
                "spread": flags >> 6, "interpolation": (flags >> 4) & 3}
    raise ValueError(f"unknown fill {kind:#x}")


def style_count(r, version):
    n = r.u8()
    return r.u16() if n == 255 and version >= 2 else n


def styles(r, version):
    fills = [read_fill(r, version) for _ in range(style_count(r, version))]
    lines = []
    for _ in range(style_count(r, version)):
        line = {"width": r.u16()}
        if version < 4:
            line["color"] = r.color(version >= 3)
        else:
            flags = int.from_bytes(r.take(2), "big")
            line["flags"] = flags
            if (flags >> 12) & 3 == 2:
                line["miter"] = r.u16() / 256
            if flags & 0x0800:
                line["fill"] = read_fill(r, version)
            else:
                line["color"] = r.color(True)
        lines.append(line)
    return fills, lines


def contours(edges):
    """Join directed Flash edges, which can arrive out of path order."""
    starts = collections.defaultdict(collections.deque)
    for i, edge in enumerate(edges):
        starts[edge[0]].append(i)
    used = set()
    paths = []
    for i, edge in enumerate(edges):
        if i in used:
            continue
        first = edge[0]
        path = [first]
        while i not in used:
            used.add(i)
            start, end, control = edges[i]
            path.append(end if control is None else (*control, *end))
            if end == first:
                break
            queue = starts[end]
            while queue and queue[0] in used:
                queue.popleft()
            if not queue:
                break
            i = queue.popleft()
        paths.append(path)
    return paths


def edges(r, version, fills, lines, glyph=False):
    fill_count, line_count = r.bits(4), r.bits(4)
    left = right = line = x = y = fill_base = line_base = 0
    fill_edges, line_edges = collections.defaultdict(list), collections.defaultdict(list)
    while True:
        if not r.bits(1):
            flags = r.bits(5)
            if flags == 0:
                break
            if flags & 1:
                n = r.bits(5)
                x, y = r.bits(n, True), r.bits(n, True)
            if flags & 2:
                index = r.bits(fill_count)
                left = index + fill_base if index else 0
            if flags & 4:
                index = r.bits(fill_count)
                right = index + fill_base if index else 0
            if flags & 8:
                index = r.bits(line_count)
                line = index + line_base if index else 0
            if flags & 16:
                if glyph:
                    raise ValueError("unexpected styles in glyph")
                r.align()
                more_fills, more_lines = styles(r, version)
                fill_base, line_base = len(fills), len(lines)
                fills.extend(more_fills)
                lines.extend(more_lines)
                fill_count, line_count = r.bits(4), r.bits(4)
            continue
        start = x, y
        straight, n = r.bits(1), r.bits(4) + 2
        control = None
        if straight:
            if r.bits(1):
                x += r.bits(n, True)
                y += r.bits(n, True)
            elif r.bits(1):
                y += r.bits(n, True)
            else:
                x += r.bits(n, True)
        else:
            control = x + r.bits(n, True), y + r.bits(n, True)
            x, y = control[0] + r.bits(n, True), control[1] + r.bits(n, True)
        end = x, y
        if right:
            fill_edges[right].append((start, end, control))
        if left:
            fill_edges[left].append((end, start, control))
        if line:
            line_edges[line].append((start, end, control))
    r.align()
    return ([(i, contours(e)) for i, e in sorted(fill_edges.items())],
            [(i, contours(e)) for i, e in sorted(line_edges.items())])


def shape(r, version):
    bounds = r.rect()
    winding = False
    if version == 4:
        r.rect()  # edge bounds
        winding = bool(r.u8() & 4)
    fills, lines = styles(r, version)
    fill_paths, line_paths = edges(r, version, fills, lines)
    return {"type": "shape", "bounds": bounds, "winding": winding,
            "fills": [{**fills[i - 1], "paths": paths} for i, paths in fill_paths],
            "lines": [{**lines[i - 1], "paths": paths} for i, paths in line_paths]}


def font(r, version):
    flags, language = r.u8(), r.u8()
    name = r.take(r.u8()).rstrip(b"\0").decode("utf-8", "replace")
    count, base = r.u16(), r.pos
    offset = r.u32 if flags & 8 else r.u16
    offsets = [offset() for _ in range(count)]
    end = offset()
    code = r.u16 if flags & 4 else r.u8
    r.pos = base + end
    codes = [code() for _ in offsets]
    metrics, kerning = None, []
    advances, bounds = [None] * count, [None] * count
    if flags & 0x80:
        metrics = {"ascent": r.i16(), "descent": r.i16(), "leading": r.i16()}
        advances = [r.i16() for _ in offsets]
        bounds = [r.rect() for _ in offsets]
        kerning = [(code(), code(), r.i16()) for _ in range(r.u16())]
    glyphs = {}
    for a, b, cp, advance, rect in zip(offsets, offsets[1:] + [end], codes, advances, bounds):
        glyph = Reader(r.data[base + a:base + b])
        paths, _ = edges(glyph, 1, [], [], glyph=True)
        glyphs[cp] = {"advance": advance, "bounds": rect,
                      "paths": [path for _, group in paths for path in group]}
    return {"type": "font", "name": name, "language": language, "bold": bool(flags & 1),
            "italic": bool(flags & 2), "em": 20480 if version == 3 else 1024,
            "metrics": metrics, "kerning": kerning, "glyphs": glyphs}


def edit_text(r):
    bounds, high, low = r.rect(), r.u8(), r.u8()
    result = {"type": "text", "bounds": bounds, "flags": (high << 8) | low}
    if high & 1:
        result["font"] = r.u16()
    if low & 128:
        result["font_class"] = r.string()
    if high & 1:
        result["height"] = r.u16()
    if high & 4:
        result["color"] = r.color(True)
    if high & 2:
        result["max_length"] = r.u16()
    if low & 32:
        result["align"] = ["left", "right", "center", "justify"][r.u8()]
        result["margins"] = [r.u16(), r.u16()]
        result["indent"], result["leading"] = r.u16(), r.i16()
    result["variable"] = r.string()
    if high & 128:
        result["initial"] = r.string()
    return result


def static_text(r, alpha):
    bounds, matrix, glyph_bits, advance_bits = r.rect(), r.matrix(), r.u8(), r.u8()
    runs = []
    state = {"x": 0, "y": 0, "color": [0, 0, 0, 255]}
    while flags := r.u8():
        if flags & 8:
            state["font"] = r.u16()
        if flags & 4:
            state["color"] = r.color(alpha)
        if flags & 1:
            state["x"] = r.i16()
        if flags & 2:
            state["y"] = r.i16()
        if flags & 8:
            state["height"] = r.u16()
        glyphs = [(r.bits(glyph_bits), r.bits(advance_bits, True)) for _ in range(r.u8())]
        r.align()
        runs.append({**state, "glyphs": glyphs})
        state["x"] += sum(advance for _, advance in glyphs)
    return {"type": "static_text", "bounds": bounds, "matrix": matrix, "runs": runs}


def flatten(path, transform, tolerance=0.25):
    """Tessellate quadratic outlines in destination pixel coordinates."""
    points = [transform(*path[0])]
    for edge in path[1:]:
        if len(edge) == 2:
            points.append(transform(*edge))
            continue
        sx, sy = points[-1]
        cx, cy = transform(*edge[:2])
        ex, ey = transform(*edge[2:])
        steps = max(2, min(64, math.ceil(math.sqrt(math.hypot(
            sx - 2 * cx + ex, sy - 2 * cy + ey) / tolerance))))
        for i in range(1, steps + 1):
            t = i / steps
            u = 1 - t
            points.append((u * u * sx + 2 * u * t * cx + t * t * ex,
                           u * u * sy + 2 * u * t * cy + t * t * ey))
    return points
