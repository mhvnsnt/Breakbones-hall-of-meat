"""Host static-state rasterizer for AUI1 display lists."""

import html
import math
import re
from functools import lru_cache

from PIL import Image, ImageChops, ImageDraw

from . import atlas
from .swf import COLOR_IDENTITY, IDENTITY, flatten


def combine(parent, child):
    a, b, c, d, x, y = parent
    e, f, g, h, u, v = child
    return (a * e + c * f, b * e + d * f, a * g + c * h, b * g + d * h,
            a * u + c * v + x, b * u + d * v + y)


def combine_color(parent, child):
    p, q = parent
    m, n = child
    return (tuple(a * b / 256 for a, b in zip(p, m)),
            tuple(a + b * c / 256 for a, b, c in zip(q, n, p)))


def transform_point(matrix, x, y):
    a, b, c, d, u, v = matrix
    return a * x + c * y + u, b * x + d * y + v


def inverse(matrix):
    a, b, c, d, x, y = matrix
    determinant = a * d - c * b
    if abs(determinant) < 1e-10:
        return None
    return (d / determinant, -c / determinant, (c * y - d * x) / determinant,
            -b / determinant, a / determinant, (b * x - a * y) / determinant)


def color_transform(image, color):
    if color == COLOR_IDENTITY:
        return image
    mul, add = color
    return Image.merge("RGBA", [channel.point([max(0, min(255, round(i * m / 256 + n)))
                                              for i in range(256)])
                                for channel, m, n in zip(image.split(), mul, add)])


def apply_mask(layer, mask):
    layer.putalpha(ImageChops.multiply(layer.getchannel("A"), mask))
    return layer


STYLE_COLORS = {3: (37, 145, 245), 4: (118, 167, 137),
                5: (255, 204, 0), 6: (255, 0, 0)}


def styled_text(value, base_color):
    value = re.sub(r"<br\s*/?>|</p>", "\n", value, flags=re.I)
    value = re.sub(r"<[^>]*>", "", value)
    value = html.unescape(value).strip()
    tokens = re.split(r"(\[/?style\d+\])", value)
    styles, glyphs = [], []
    for token in tokens:
        match = re.fullmatch(r"\[(/?)style(\d+)\]", token)
        if match:
            number = int(match[2])
            if not match[1]:
                styles.append(number)
            elif styles and styles[-1] == number:
                styles.pop()
            continue
        rgb = next((STYLE_COLORS[n] for n in reversed(styles) if n in STYLE_COLORS),
                   base_color[:3])
        glyphs.extend((character, (*rgb, base_color[3])) for character in token)
    return glyphs


class Rasterizer:
    def __init__(self, manifest, pixels, adapter, language):
        self.data = manifest
        self.pixels = pixels
        self.adapter = adapter
        self.language = language
        self.size = tuple(manifest["canvas"])
        self.omitted = set()
        self.pages = {}
        self.state = {}

    def blank(self):
        return Image.new("RGBA", self.size)

    def swatch(self, placement, child, owner, path, color, matrix, ancestry):
        if path in self.state.get("hide", []) or placement.get("visible") is False:
            return self.blank()
        child_color = placement.get("color", COLOR_IDENTITY)
        if path in self.state.get("reveal", []):
            child_color = (tuple(child_color[0][:3]) + (256,), tuple(child_color[1][:3]) + (0,))
        color = combine_color(color, child_color)
        if color[0][3] == 0 and color[1][3] <= 0:
            return self.blank()
        transform = combine(matrix, placement.get("matrix", IDENTITY))
        return self.symbol(owner, child, path, color, transform, ancestry)

    def display(self, owner, placements, path, color, matrix, ancestry):
        result, masks = self.blank(), []
        for p in placements:
            child = p["id"]
            node = p.get("name", f"@{p['depth']}")
            child_path = f"{path}/{node}" if path else node
            masks = [(depth, mask) for depth, mask in masks if p["depth"] <= depth]
            layer = self.swatch(p, child, owner, child_path, color, matrix, ancestry)
            for _, mask in masks:
                apply_mask(layer, mask)
            if p.get("clip_depth", 0) > p["depth"]:
                masks.append((p["clip_depth"], layer.getchannel("A")))
            else:
                result.alpha_composite(layer)
        return result

    def symbol(self, owner, character, path, color, matrix, ancestry, root_frame=1):
        m = self.data["movies"][owner]
        s = m["symbols"].get(str(character))
        identity = owner, character
        if not s:
            self.omitted.add(f"{owner}:{character}")
            return self.blank()
        if identity in ancestry:
            self.omitted.add(f"recursive symbol {owner}:{character}")
            return self.blank()
        ancestry = ancestry + (identity,)
        kind = s["type"]
        if kind == "import":
            source = s.get("movie")
            target = self.data["movies"].get(source, {})
            imported = target.get("exports", {}).get(s["name"])
            if imported is not None:
                return self.symbol(source, imported, path, color, matrix, ancestry)
            self.omitted.add(f"{owner}:{s['name']}")
            return self.blank()
        if kind == "timeline":
            frames = s["frames"]
            frame = self.state.get("frames", {}).get(path, root_frame)
            if isinstance(frame, str):
                frame = s["labels"].get(frame, 1)
            placements = self.state.get("display") if not path else None
            if placements is None:
                placements = frames[min(max(1, frame), len(frames)) - 1]
            return self.display(owner, self.attach(owner, path, placements), path, color, matrix,
                                ancestry)
        if kind == "button":
            return self.display(owner, [p for p in s["states"] if p["states"] & 1], path,
                                color, matrix, ancestry)
        if kind == "shape":
            return self.shape(owner, s, color, matrix)
        if kind == "text":
            return self.text(owner, s, path, color, matrix)
        if kind == "static_text":
            return self.static_text(owner, s, color, matrix)
        if kind == "image":
            bitmap = self.bitmap(owner, s)
            logical = s["size"]
            return self.blit(color_transform(bitmap, color), combine(
                matrix, (20 * logical[0] / bitmap.width, 0, 0,
                         20 * logical[1] / bitmap.height, 0, 0)))
        return self.blank()

    def attach(self, owner, path, placements):
        additions = [p for p in self.state.get("copy", []) if p["path"] == path]
        if not additions:
            return placements
        result = list(placements)
        depth = max((p["depth"] for p in result), default=0)
        for i, placement in enumerate(additions, 1):
            character = self.data["movies"][owner]["exports"][placement["export"]]
            result.append({"id": character, "depth": depth + i, "name": placement["name"],
                           "matrix": placement.get("matrix", (*IDENTITY[:4], placement.get("x", 0),
                                                              placement.get("y", 0)))})
        return result

    def page(self, owner, number):
        key = owner, number
        if key in self.pages:
            return self.pages[key]
        item = self.data["fonts"] if owner is None else self.data["movies"][owner]
        page = item["atlases"][number]
        offset = page["offset"]
        size = page["width"], page["height"]
        expected = math.prod(size) // (2 if page["format"] == "BC1" else 1)
        if (min(size) <= 0 or max(size) > atlas.MAX_PAGE or offset < 0 or
                offset + page["bytes"] > len(self.pixels) or page["bytes"] != expected):
            raise ValueError(f"invalid atlas dimensions or extent {key}")
        image = atlas.decode_page(page["format"], self.pixels[offset:offset + page["bytes"]],
                                  *size, self.adapter)
        self.pages[key] = image
        return image

    def rect_image(self, owner, rect):
        id, x, y, w, h = rect
        page = self.page(owner, id)
        if x < 0 or y < 0 or min(w, h) <= 0 or x + w > page.width or y + h > page.height:
            raise ValueError(f"invalid atlas rectangle {owner}:{rect}")
        return page.crop((x, y, x + w, y + h))

    def bitmap(self, owner, symbol):
        return self.rect_image(owner, symbol["rect"])

    def blit(self, image, matrix, smooth=True):
        inv = inverse(matrix)
        if inv is None:
            return self.blank()
        resample = Image.Resampling.BILINEAR if smooth else Image.Resampling.NEAREST
        return image.transform(self.size, Image.Transform.AFFINE, inv, resample=resample)

    def clip_polygon(self, bounds, matrix):
        l, r, t, b = bounds
        mask = Image.new("L", self.size)
        ImageDraw.Draw(mask).polygon([transform_point(matrix, x, y)
                                      for x, y in ((l, t), (r, t), (r, b), (l, b))], fill=255)
        return mask

    def gradient(self, fill, matrix):
        # Gradient coordinates span [-16384,16384]. Build a bounded lookup
        # texture and sample it through the same affine path as bitmap fills.
        stops = fill["stops"]
        if not stops:
            return self.blank()
        first, last = stops[0], stops[-1]
        stops = [(0, first[1])] + stops + [(255, last[1])]
        ramp = []
        for x in range(256):
            for (p, a), (q, b) in zip(stops, stops[1:]):
                if p <= x <= q:
                    f = (x - p) / (q - p) if p != q else 0
                    ramp.append(tuple(round(i + (j - i) * f) for i, j in zip(a, b)))
                    break
        if fill["gradient"] == 0x10:
            pattern = Image.new("RGBA", (256, 256))
            pattern.putdata(ramp * 256)
        else:
            pattern = Image.new("RGBA", (256, 256))
            pattern.putdata([ramp[min(255, round(math.hypot(x - 128, y - 128) * 2))]
                             for y in range(256) for x in range(256)])
        return self.blit(pattern, combine(combine(matrix, fill["matrix"]),
                                          (128, 0, 0, 128, -16384, -16384)))

    def shape(self, owner, s, color, matrix):
        result = self.blank()
        transform = lambda x, y: transform_point(matrix, x, y)
        for fill in s["fills"]:
            mask = atlas.outline(self.size, fill["paths"], transform, s["winding"])
            if "image" in fill:
                symbol = self.data["movies"][owner]["symbols"].get(str(fill["image"]))
                if not symbol or symbol["type"] != "image":
                    self.omitted.add(f"{owner}:bitmap {fill['image']}")
                    continue
                bitmap = self.bitmap(owner, symbol)
                w, h = symbol["size"]
                transform_image = combine(combine(matrix, fill["matrix"]),
                                          (w / bitmap.width, 0, 0, h / bitmap.height, 0, 0))
                layer = self.blit(color_transform(bitmap, color), transform_image, fill["smooth"])
            elif "gradient" in fill:
                if fill["spread"] or fill["focus"]:
                    self.omitted.add("non-pad or focal gradients")
                layer = color_transform(self.gradient(fill, matrix), color)
            else:
                layer = color_transform(Image.new("RGBA", self.size, tuple(fill["color"])), color)
            result.alpha_composite(apply_mask(layer, mask))
        for line in s["lines"]:
            if "color" not in line:
                self.omitted.add("gradient or bitmap stroke")
                continue
            layer = self.blank()
            draw = ImageDraw.Draw(layer)
            weight = max(1, round(line["width"] * math.hypot(*matrix[:2])))
            for path in line["paths"]:
                draw.line(flatten(path, transform), fill=tuple(line["color"]), width=weight)
            result.alpha_composite(color_transform(layer, color))
        return result

    def face(self, owner, font_id=None, alias=None):
        fonts = self.data["fonts"]
        symbol = self.data["movies"][owner]["symbols"].get(str(font_id), {})
        key = fonts["aliases"].get(alias, symbol.get("face", fonts["aliases"]["$NormalFont"]))
        return key, fonts["faces"][key]

    @lru_cache(maxsize=32)
    def kern(self, face):
        font = self.data["fonts"]["faces"][face]
        return {(a, b): k for a, b, k in font["kerning"]}

    def glyphs(self, face, text, height):
        key, f = face
        glyphs = f["glyphs"]
        kern = self.kern(key)
        lookup = (glyphs.get(str(ord("?"))) or next(iter(glyphs.values()), None))
        pos = 0.0
        previous = None
        for char in text:
            cp = ord(char)
            glyph = glyphs.get(str(cp), lookup)
            if glyph is None:
                continue
            pos += kern.get((previous, cp), 0) * height / f["em"]
            yield glyph, pos
            pos += (glyph["advance"] or 0) * height / f["em"]
            previous = cp
        yield None, pos

    def draw_glyph(self, dst, glyph, matrix, x, y, height, rgba, color):
        if glyph is None or glyph["rect"] is None:
            return
        alpha = self.rect_image(None, glyph["rect"])
        rgba = tuple(rgba)
        image = Image.new("RGBA", alpha.size, rgba[:3] + (255,))
        image = color_transform(image, color)
        if rgba[3] < 255:
            alpha = alpha.point([i * rgba[3] // 255 for i in range(256)])
        apply_mask(image, alpha)
        scale = height / self.data["fonts"]["pixels_per_em"]
        bearing = glyph["bearing"]
        m = combine(matrix, (scale, 0, 0, scale, x + bearing[0] * scale, y + bearing[1] * scale))
        dst.alpha_composite(self.blit(image, m))

    def read_string(self, key):
        for lang in (self.language, "INT"):
            record = self.data["strings"][lang].get(key.lower())
            if record:
                return record["value"]
        return ""

    def text(self, owner, s, path, color, matrix):
        override = self.state.get("text", {}).get(path, {})
        key = override.get("key", s.get("localization_key"))
        initial = s.get("initial", "")
        value = self.read_string(key) if key else override.get("literal", initial)
        if not value:
            return self.blank()
        alias = re.search(r'face="([^"]+)"', initial)
        size = re.search(r'size="(\d+)"', initial)
        tint = re.search(r'color="#([0-9a-f]{6})"', initial, re.I)
        rgba = override.get("color", list(bytes.fromhex(tint[1])) + [255] if tint else s.get(
            "color", [255, 255, 255, 255]))
        face = self.face(owner, s.get("font"), override.get("face", alias[1] if alias else None))
        metrics = face[1]["metrics"]
        height = override.get("height", int(size[1]) * 20 if size else s.get("height", 360))
        left, right, top, bottom = s["bounds"]
        if "width" in override:
            right = left + override["width"]
        bounds = left, right, top, bottom
        ml, mr = s.get("margins", [0, 0])
        left += ml + 40
        right -= mr + 40
        line_height = height + s.get("leading", 0)
        ascent = height if not metrics else height * metrics["ascent"] / face[1]["em"]
        baseline = top + ascent + 40
        align = re.search(r'align="([^"]+)"', initial)
        align = s.get("align", align[1] if align else "left")
        result = self.blank()

        def run_width(line):
            return list(self.glyphs(face, line, height))[-1][1]

        styled = styled_text(value, rgba)
        plain_text = "".join(c for c, _ in styled)
        lines = []
        for paragraph in re.finditer(r"[^\n]*", plain_text):
            if not paragraph[0]:
                continue
            start = end = paragraph.start()
            for word in re.finditer(r"\S+", paragraph[0]):
                word_start = paragraph.start() + word.start()
                word_end = paragraph.start() + word.end()
                if end > start and run_width(plain_text[start:word_end]) > right - left:
                    lines.append((start, end))
                    start = word_start
                end = word_end
            lines.append((start, end))
        for start, end in lines:
            line = plain_text[start:end]
            width = run_width(line)
            x = ((left + right - width) / 2 if align == "center" else
                 right - width if align == "right" else left)
            for i, (glyph, dx) in enumerate(self.glyphs(face, line, height)):
                if glyph is not None:
                    self.draw_glyph(result, glyph, matrix, x + dx, baseline, height,
                                    styled[start + i][1], color)
            baseline += line_height
        return apply_mask(result, self.clip_polygon(bounds, matrix))

    def static_text(self, owner, s, color, matrix):
        matrix = combine(matrix, s["matrix"])
        image = self.blank()
        for run in s["runs"]:
            key, f = self.face(owner, run["font"])
            codes = self.data["movies"][owner]["symbols"][str(run["font"])].get("codes", [])
            x = run["x"]
            for index, advance in run["glyphs"]:
                if index < len(codes):
                    glyph = f["glyphs"].get(str(codes[index]))
                    self.draw_glyph(image, glyph, matrix, x, run["y"], run["height"],
                                    run["color"], color)
                x += advance
        return image

    def draw(self, owner, frame, state):
        movie = self.data["movies"][owner]
        self.state = {}
        self.omitted.clear()
        if state is not None:
            self.state = movie["states"][state]
            frame = self.state["frame"]
        if not 1 <= frame <= len(movie["symbols"]["0"]["frames"]):
            raise ValueError(f"root frame {frame} is out of range")
        left, right, top, bottom = movie["stage"]
        w, h = self.size
        sx, sy = w / (right - left), h / (bottom - top)
        view = (sx, 0, 0, sy, -left * sx, -top * sy)
        return self.symbol(owner, 0, "", COLOR_IDENTITY, view, (), frame)
