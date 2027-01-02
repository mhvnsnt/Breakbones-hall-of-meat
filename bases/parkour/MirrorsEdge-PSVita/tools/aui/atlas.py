"""Cook GXM textures and sample the same pixels back for the host preview."""

import io
import math
import struct
import subprocess

from PIL import Image, ImageChops, ImageDraw

from .swf import flatten


MAX_PAGE = 1024
GUTTER = 4
FONT_EM_PX = 30


def power_of_two(n):
    return 1 << (max(1, n) - 1).bit_length()


def align(n, step):
    return (n + step - 1) // step * step


class Page:
    def __init__(self, limit):
        self.max_w, self.max_h = limit
        self.items = []
        self.rows = []
        self.height = self.width = 0

    def add(self, name, image, padding, alignment):
        w = align(image.width + padding * 2, alignment)
        h = align(image.height + padding * 2, alignment)
        candidates = [row for row in self.rows if row[2] >= h and row[0] + w <= self.max_w]
        if candidates:
            row = min(candidates, key=lambda row: (row[2] - h, self.max_w - row[0] - w))
        elif self.height + h <= self.max_h:
            row = [0, self.height, h]
            self.rows.append(row)
            self.height += h
        else:
            return False
        x, y = row[0] + padding, row[1] + padding
        self.items.append((name, image, x, y))
        row[0] += w
        self.width = max(self.width, row[0])
        return True

    def render(self, mode, padding):
        page = Image.new(mode, (power_of_two(self.width), power_of_two(self.height)))
        for _, image, x, y in self.items:
            if padding and mode in ("RGB", "RGBA"):
                w, h = image.size
                top = image.crop((0, 0, w, 1))
                bottom = image.crop((0, h - 1, w, h))
                strip = Image.new(mode, (w, h + 2 * padding))
                strip.paste(image, (0, padding))
                strip.paste(top.resize((w, padding)), (0, 0))
                strip.paste(bottom.resize((w, padding)), (0, h + padding))
                page.paste(strip, (x, y - padding))
                for source_x, target_x in ((0, x - padding), (w - 1, x + w)):
                    edge = strip.crop((source_x, 0, source_x + 1, strip.height))
                    page.paste(edge.resize((padding, strip.height)), (target_x, y - padding))
            else:
                page.paste(image, (x, y))
        return page


def pack(images, mode, padding, alignment, page_budget=None):
    if not images:
        return [], {}
    ordered = sorted(images.items(), key=lambda item: (-item[1].height, -item[1].width, item[0]))
    min_w = max(align(im.width + 2 * padding, alignment) for im in images.values())
    min_h = max(align(im.height + 2 * padding, alignment) for im in images.values())
    best, cost = None, None
    for w in (256, 512, MAX_PAGE):
        for h in (256, 512, MAX_PAGE):
            if w < min_w or h < min_h:
                continue
            pages = []
            for name, image in ordered:
                if not any(page.add(name, image, padding, alignment) for page in pages):
                    page = Page((w, h))
                    page.add(name, image, padding, alignment)
                    pages.append(page)
            area = sum(power_of_two(p.width) * power_of_two(p.height) for p in pages)
            rank = (area, len(pages))
            if page_budget is not None and area <= page_budget:
                rank = (0, len(pages), area)
            if cost is None or rank < cost:
                best, cost = pages, rank
    if best is None:
        raise ValueError(f"atlas item exceeds {MAX_PAGE} pixels")
    rects = {name: [i, x, y, image.width, image.height] for i, page in enumerate(best)
             for name, image, x, y in page.items}
    return [p.render(mode, padding) for p in best], rects


def bitmap_pages(images):
    mixed_pages, mixed_rects = pack(images, "RGBA", GUTTER, 4)
    opaque, alpha = {}, {}
    for key, image in images.items():
        if image.getchannel("A").getextrema()[0] == 255:
            opaque[key] = image.convert("RGB")
        else:
            alpha[key] = image
    if not opaque:
        return mixed_pages, mixed_rects
    pages, rects = pack(alpha, "RGBA", GUTTER, 4)
    rgb, rgb_rects = pack(opaque, "RGB", GUTTER, 4)
    cost = sum(im.width * im.height for im in pages)
    cost += sum(im.width * im.height // 2 for im in rgb)
    if cost >= sum(im.width * im.height for im in mixed_pages):
        return mixed_pages, mixed_rects
    for key, (page, *rect) in rgb_rects.items():
        rects[key] = [page + len(pages), *rect]
    return pages + rgb, rects


def swizzle(adapter, pixels, w, h, stride, inverse=False):
    mode = "unswizzle" if inverse else "swizzle"
    return subprocess.check_output([adapter, mode, str(w), str(h), str(stride)], input=pixels)


def encode_page(image, adapter):
    w, h = image.size
    if image.mode == "L":
        return "A8", swizzle(adapter, image.tobytes(), w, h, 1)
    fmt, fourcc, stride = ("BC1", "DXT1", 8) if image.mode == "RGB" else ("BC3", "DXT5", 16)
    f = io.BytesIO()
    image.save(f, "DDS", pixel_format=fourcc)
    dds = f.getvalue()
    if dds[84:88] != fourcc.encode() or len(dds) != 128 + w * h * stride // 16:
        raise ValueError("Pillow with DDS block compression write support is required")
    return fmt, swizzle(adapter, dds[128:], w // 4, h // 4, stride)


def decode_page(fmt, pixels, w, h, adapter):
    if fmt == "A8":
        return Image.frombytes("L", (w, h), swizzle(adapter, pixels, w, h, 1, True))
    fourcc, stride = {"BC1": (b"DXT1", 8), "BC3": (b"DXT5", 16)}[fmt]
    header = bytearray(128)
    struct.pack_into("<4s6I", header, 0, b"DDS ", 124, 0x81007, h, w, len(pixels), 0)
    struct.pack_into("<2I4s", header, 76, 32, 4, fourcc)
    struct.pack_into("<I", header, 108, 0x1000)
    dds = bytes(header) + swizzle(adapter, pixels, w // 4, h // 4, stride, True)
    with Image.open(io.BytesIO(dds)) as im:
        return im.convert("RGBA")


def outline(size, paths, transform, winding=False):
    result = Image.new("1", size)
    if not winding:
        for path in paths:
            points = flatten(path, transform)
            if len(points) < 3:
                continue
            polygon = Image.new("1", size)
            ImageDraw.Draw(polygon).polygon(points, fill=1)
            result = ImageChops.logical_xor(result, polygon)
        return result.convert("L")
    # Scan at half pixels and count signed edge crossings for nonzero winding.
    segments = []
    for path in paths:
        points = flatten(path, transform)
        if len(points) >= 3:
            segments.extend(zip(points, points[1:] + points[:1]))
    draw = ImageDraw.Draw(result)
    for y in range(size[1]):
        sy = y + 0.5
        crossings = []
        for (x0, y0), (x1, y1) in segments:
            if min(y0, y1) <= sy < max(y0, y1):
                crossings.append((x0 + (x1 - x0) * (sy - y0) / (y1 - y0),
                                  1 if y0 < y1 else -1))
        count, start = 0, None
        for x, direction in sorted(crossings):
            if count == 0:
                start = x
            count += direction
            if count == 0:
                left = math.ceil(start - 0.5)
                right = math.ceil(x - 0.5) - 1
                if left <= right:
                    draw.line((left, y, right, y), fill=1)
    return result.convert("L")


def glyph_image(glyph, em):
    paths = glyph["paths"]
    if not paths:
        return None, [0, 0]
    scale = FONT_EM_PX / em
    samples = [p for path in paths for p in flatten(path, lambda x, y: (x * scale, y * scale))]
    left = math.floor(min(p[0] for p in samples)) - 1
    right = math.ceil(max(p[0] for p in samples)) + 1
    top = math.floor(min(p[1] for p in samples)) - 1
    bottom = math.ceil(max(p[1] for p in samples)) + 1
    size = right - left, bottom - top
    ss = 4
    image = outline((size[0] * ss, size[1] * ss), paths,
                    lambda x, y: ((x * scale - left) * ss, (y * scale - top) * ss))
    return image.resize(size, Image.Resampling.LANCZOS), [left, top]


def fonts(font_defs, codepoints):
    bitmaps, faces = {}, {}
    for key, definition in sorted(font_defs.items()):
        selected = definition["glyphs"].keys() & codepoints
        face = {k: definition[k] for k in ("name", "bold", "italic", "em", "metrics")}
        face["kerning"] = [pair for pair in definition["kerning"]
                           if pair[0] in selected and pair[1] in selected]
        face["glyphs"] = {}
        for cp in sorted(selected):
            glyph = definition["glyphs"][cp]
            image, bearing = glyph_image(glyph, definition["em"])
            if image is not None:
                bitmaps[(key, cp)] = image
            face["glyphs"][str(cp)] = {"advance": glyph["advance"], "bounds": glyph["bounds"],
                                      "bearing": bearing, "rect": None}
        faces[key] = face
    pages, rects = pack(bitmaps, "L", 1, 1, page_budget=512 * 1024)
    for (key, cp), rect in rects.items():
        faces[key]["glyphs"][str(cp)]["rect"] = rect
    return pages, faces
