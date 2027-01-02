#!/usr/bin/env python3
"""Add the native display lists to an owner-cooked AUI1 image."""

import argparse
import copy
import hashlib
import math
import struct
from pathlib import Path

from aui import atlas
from aui.image import ImageBuilder, read
from aui.raster import Rasterizer, apply_mask, combine, inverse, transform_point
from aui.release import LANGUAGES, placed

PAGE = struct.Struct("<IIHHBB2x")
QUAD = struct.Struct("<HH10f4B")
STATE = struct.Struct("<40sII")
FOOTER = struct.Struct("<4sIIII")
FORMATS = {"BC1": 1, "BC3": 3, "A8": 4}
# Button titles for the Vita pad. A digital stick click remains described as
# a stick click until the gameplay adapter supplies its Vita binding.
CONTROLS = {"JUMP": "Cross", "CLICKRS": "R3", "CLICKLS": "L3", "BLOCK": "Block",
            "MOVE": "left stick", "MELEE": "melee", "RANGED": "ranged attack", "WEAPON": "weapon"}


class DisplayLists(Rasterizer):
    def __init__(self, manifest, pixels, adapter, language):
        super().__init__(manifest, pixels, adapter, language)
        self.raster = Rasterizer(manifest, pixels, adapter, language)
        self.raster.pages = self.pages
        self.group = 0
        self.quads = []
        self.baked = {}

    def add(self, owner, rect, matrix, color):
        page, x, y, w, h = rect
        a, b, c, d, tx, ty = matrix
        self.quads.append(((owner, page), self.group, (tx, ty, a*w, b*w, c*h, d*h),
                           (x, y, x+w, y+h), tuple(max(0, min(255, round(v))) for v in color)))

    def bake(self, image):
        bounds = image.getbbox()
        if not bounds:
            return
        x, y, r, b = bounds
        image = image.crop(bounds)
        key = (image.size, hashlib.sha256(image.tobytes()).digest())
        self.baked.setdefault(key, image)
        self.add(("baked", key), (0, 0, 0, r-x, b-y), (1, 0, 0, 1, x, y), (255,)*4)

    def swatch(self, placement, child, owner, path, color, matrix, ancestry):
        # The root timeline parks the entire weapon tray below the stage.
        # Keep its authored horizontal layout and place the selected frame
        # below the health strip, beside the teeth counter.
        if self.raster.state.get("render_hud") and path == "main/weapen_mc":
            placement = dict(placement, matrix=(*placement["matrix"][:5], 4600))
        prior = self.group
        if not self.raster.state.get("render_hud"):
            if path in ("page_art", "txt", "chalk_ui", "changtxt"):
                self.group = 1
            if path in self.state.get("groups", {}):
                self.group = self.state["groups"][path]
        else:
            if path.startswith("main/healthy_bar/rose_") and path.count("/") == 2:
                self.group = 1 + int(path.rsplit("_", 1)[1])
            if path.startswith("main/weapen_mc/w_") and path.count("/") == 2:
                self.group = 20 + int(path.rsplit("_", 1)[1])
        layer = super().swatch(placement, child, owner, path, color, matrix, ancestry)
        self.bake(layer)
        self.group = prior
        return self.blank()

    def display(self, owner, placements, path, color, matrix, ancestry):
        masks = []
        for p in placements:
            name = p.get("name", f"@{p['depth']}")
            child_path = f"{path}/{name}" if path else name
            masks = [(depth, mask) for depth, mask in masks if p["depth"] <= depth]
            if p.get("clip_depth", 0) > p["depth"]:
                image = self.raster.swatch(p, p["id"], owner, child_path, color, matrix, ancestry)
                masks.append((p["clip_depth"], image.getchannel("A")))
            elif masks:
                image = self.raster.swatch(p, p["id"], owner, child_path, color, matrix, ancestry)
                for _, mask in masks:
                    apply_mask(image, mask)
                self.bake(image)
            else:
                self.swatch(p, p["id"], owner, child_path, color, matrix, ancestry)
        return self.blank()

    def symbol(self, owner, character, path, color, matrix, ancestry, root_frame=1):
        s = self.data["movies"][owner]["symbols"].get(str(character), {})
        if s.get("type") == "image" and not any(color[1]):
            rect = s["rect"]
            w, h = s["size"]
            self.add(owner, rect, combine(matrix, (20*w/rect[3], 0, 0, 20*h/rect[4], 0, 0)),
                     [v * 255 / 256 for v in color[0]])
            return self.blank()
        return super().symbol(owner, character, path, color, matrix, ancestry, root_frame)

    def bitmap_fill(self, owner, fill, color, matrix):
        source = self.data["movies"][owner]["symbols"].get(str(fill.get("image")), {})
        if source.get("type") != "image" or any(color[1]) or len(fill["paths"]) != 1:
            return False
        path = fill["paths"][0]
        if len(path) != 5 or path[0] != path[-1] or any(len(p) != 2 for p in path):
            return False
        inv = inverse(fill["matrix"])
        if inv is None:
            return False
        a, c, tx, b, d, ty = inv
        inv = (a, b, c, d, tx, ty)
        w, h = source["size"]
        page, x, y, rw, rh = source["rect"]
        corners = [(u * rw/w, v * rh/h) for u, v in (transform_point(inv, *p) for p in path[:4])]
        left, right = min(c[0] for c in corners), max(c[0] for c in corners)
        top, bottom = min(c[1] for c in corners), max(c[1] for c in corners)
        if left < -0.5 or top < -0.5 or right > rw+0.5 or bottom > rh+0.5:
            return False
        if right-left < 0.01 or bottom-top < 0.01:
            return False
        if any(min(abs(u-left), abs(u-right)) > 0.1 or min(abs(v-top), abs(v-bottom)) > 0.1
               for u, v in corners):
            return False
        left, top, right, bottom = max(left, 0), max(top, 0), min(right, rw), min(bottom, rh)
        transform = combine(matrix, combine(fill["matrix"], (w/rw, 0, 0, h/rh,
                                                                left*w/rw, top*h/rh)))
        self.add(owner, (page, x+left, y+top, right-left, bottom-top), transform,
                 [v * 255 / 256 for v in color[0]])
        return True

    def shape(self, owner, s, color, matrix):
        for fill in s["fills"]:
            if not self.bitmap_fill(owner, fill, color, matrix):
                self.bake(self.raster.shape(owner, dict(s, fills=[fill], lines=[]), color, matrix))
        if s["lines"]:
            self.bake(self.raster.shape(owner, dict(s, fills=[]), color, matrix))
        return self.blank()

    def read_string(self, key):
        value = super().read_string(key)
        for action, button in CONTROLS.items():
            value = value.replace(f"%{action}ICON%", button)
        return value

    def text(self, owner, s, path, color, matrix):
        numbers = self.state.get("numbers", {})
        if self.raster.state.get("render_hud") and path == "main/teeth/teeth_txt":
            numbers = {path: 30}
        if path in numbers:
            prior_group = self.group
            override = self.state["text"][path]
            for digit in range(10):
                self.group = numbers[path] + digit
                override["literal"] = str(digit)
                super().text(owner, dict(s, align="left"), path, color, matrix)
            self.group = prior_group
            return self.blank()
        return super().text(owner, s, path, color, matrix)

    def draw_glyph(self, dst, glyph, matrix, x, y, height, rgba, color):
        rect = glyph["rect"]
        if rect is None:
            return
        scale = height / self.data["fonts"]["pixels_per_em"]
        bx, by = glyph["bearing"]
        self.add(None, rect, combine(matrix, (scale, 0, 0, scale, x+bx*scale, y+by*scale)),
                 [v*m/256+a for v, m, a in zip(rgba, *color)])

    def draw(self, owner, frame, state):
        self.raster.state = self.data["movies"][owner]["states"][state]
        self.raster.language = self.language
        self.quads = []
        super().draw(owner, frame, state)
        return self.quads


def hud_state(manifest):
    hud = copy.deepcopy(manifest["movies"]["HUD"]["states"]["combat"])
    hud["render_hud"] = True
    copy_spec = hud["copy"][0]
    hud["copy"] = [dict(copy_spec, name=f"rose_{i}", x=i*620) for i in range(8)]
    hud["frames"] = {f"main/healthy_bar/rose_{i}": 9 for i in range(8)}
    for i in range(1, 5):
        path = f"main/weapen_mc/w_{i}"
        hud["frames"][path] = 2
        hud["reveal"].append(path)
    return hud


def menu_states(manifest):
    movies = manifest["movies"]
    pause = movies["inGameMenu"]["states"]["pause"]
    pause["groups"] = {f"ingamemenu/menu_{i}": 50 + i for i in range(5)}
    title = movies["title"]["states"]["menu"]
    title["groups"] = {f"playerMenu/menu_btn_{i}": 60 + i for i in range(2)}

    share = movies["uiShare"]
    prompt = next(p for p in share["symbols"]["0"]["frames"][0] if p["id"] == 261)
    share["states"]["upgrade-prompt"] = {
        "frame": 1, "display": [dict(prompt, name="prompt", matrix=(1, 0, 0, 1, 0, 0))],
        "frames": {"prompt": "weaponUpgrade", "prompt/weapon_input": "console"},
        "reveal": ["prompt/txt", "prompt/weapon_input"],
        "text": {"prompt/txt": {"key": "FlashUI_WeaponUpgrade_FirstPopup",
                                "face": "$ContentFont", "width": 9500, "height": 520}},
    }

    weapons = movies["weapons"]
    main = "weapon_tut/main"
    select = {
        "frame": 1, "frames": {"weapon_tut": 10, main: 10}, "copy": [], "groups": {},
        "hide": ["weapon_tut/upgrade"] + [f"{main}/card_{i}_{j}" for i in range(4) for j in range(4)],
        "reveal": [f"{main}/{part}" for part in ("weapons_title_txt", "youhave_title_txt", "teeth_txt")],
        "text": {f"{main}/weapons_title_txt": {"key": "FlashUI_Weapons"},
                 f"{main}/youhave_title_txt": {"key": "FlashUI_YouHave"},
                 f"{main}/teeth_txt": {"literal": "0", "face": "$ContentFont", "width": 2600},
                 f"{main}/hint/txt": {"key": "FlashUI_WeaponUpgrade_FirstHint", "width": 13000}},
        "numbers": {f"{main}/teeth_txt": 70},
    }
    # The card containers are populated at runtime in the source timeline.
    # Place the cooked card exports into the authored selector positions.
    for i, placement in enumerate(p for p in weapons["symbols"]["154"]["frames"][9]
                                  if p.get("name", "").startswith("card_btn_")):
        name = f"card_{i}"
        matrix = list(placement["matrix"])
        matrix[4] += 1560
        matrix[5] += 1500
        select["copy"].append({"path": main, "export": f"weapons_card_{i}_0",
                               "name": name, "matrix": matrix})
        select["groups"][f"{main}/{name}"] = 50 + i
        price = f"{main}/teeth_{i}_txt/txt"
        select["reveal"] += [f"{main}/teeth_{i}_txt", price]
        select["text"][price] = {"literal": "0", "width": 1900}
        select["numbers"][price] = 100 + i * 10

    # The confirmation timeline is referenced by the controller at runtime.
    detail = {
        "frame": 1, "display": [placed(114, 1, 0, 0, "backdrop"),
                                placed(174, 2, 0, 0, "confirm")],
        "frames": {"confirm": 25},
        "hide": ["confirm/cards", "confirm/weapon_txt", "confirm/hint/prefix_txt"], "copy": [], "groups": {},
        "text": {"confirm/hint/teeth_txt": {"literal": "0", "width": 2000},
                 "confirm/hint/suffix_txt": {"key": "FlashUI_Teeth", "width": 4500}},
        "numbers": {"confirm/hint/teeth_txt": 80},
        "reveal": ["confirm/hint", "confirm/hint/teeth_txt", "confirm/hint/suffix_txt"],
    }
    for i in range(4):
        label = f"weapon_{i}"
        detail["copy"].append({"path": "confirm", "export": f"weapons_card_{i}_1",
                               "name": label, "x": 16200, "y": 6700})
        detail["groups"][f"confirm/{label}"] = 90 + i
    weapons["states"].update(select=select, confirm=detail)


def repack_sampled_pages(lists, raster, builder, adapter):
    """Retile sampled rectangles, keeping fractional UVs and gutters."""
    result = {}
    lists = list(lists)
    for owner in ("HUD", "uiShare", "weapons", "title", "upgradePrompt"):
        images = {}
        for movie, commands in lists:
            for (source, page), _, _, uv, _ in commands:
                if packed_owner(source, movie) != owner:
                    continue
                bounds = (math.floor(uv[0]), math.floor(uv[1]),
                          math.ceil(uv[2]), math.ceil(uv[3]))
                key = (page, bounds)
                if key not in images:
                    images[key] = raster.page(source, page).crop(bounds)
        packed, rects = atlas.bitmap_pages(images)
        descriptors = builder.add_pages(packed, adapter)
        for key, (index, x, y, _, _) in rects.items():
            left, top, _, _ = key[1]
            result[(owner, *key)] = index, descriptors[index], x - left, y - top
    return result


def packed_owner(owner, movie):
    return "upgradePrompt" if owner == movie == "uiShare" else owner


def build(source, output, adapter):
    manifest, pixels = read(source)
    if manifest.get("native_display_lists"):
        raise ValueError("use the original AUI1 cook as the source")
    builder = ImageBuilder()
    builder.payload.extend(pixels)
    pages, page_index, quads, states = [], {}, bytearray(), {}
    raster = DisplayLists(manifest, pixels, adapter, "INT")

    def get_page(key, descriptor):
        if key not in page_index:
            page_index[key] = len(pages)
            pages.append((descriptor, key[0] is None or
                          (key[0] in ("HUD", "uiShare") and key[1] == "repacked")))
        return page_index[key]

    manifest["movies"]["HUD"]["states"]["native"] = hud_state(manifest)
    menu_states(manifest)
    movie_lists = {}
    for name, movie in manifest["movies"].items():
        if name == "HUD":
            selectors = [("HUD", "native", "INT")]
        elif name == "inGameMenu":
            selectors = [(f"{name}:{lang}:1", "pause", lang) for lang in LANGUAGES]
        elif name == "weapons":
            selectors = [(f"{name}:{lang}:{n}", state, lang) for lang in LANGUAGES
                         for n, state in enumerate(("select", "confirm"), 1)]
        elif name == "title":
            selectors = [(f"titlePlayerMenu:{lang}:{n}", state, lang) for lang in LANGUAGES
                         for n, state in enumerate(("menu", "new-game"), 1)]
        elif name == "uiShare":
            selectors = [(f"upgradePrompt:{lang}:1", "upgrade-prompt", lang) for lang in LANGUAGES]
        elif name.startswith("weaponFound_"):
            lang = name.split("_")[-1]
            selectors = [(f"weaponFound:{lang}:{state}", state, lang) for state in movie["states"]]
        else:
            selectors = [(f"{name}:{lang}:{state[4:]}", state, lang)
                         for state in movie["states"] if state.startswith("page")
                         for lang in LANGUAGES]
        if not selectors:
            continue
        raster.baked = {}
        # Movie-local fallback pages retain vector fills and clipped shapes.
        lists = [(key, raster_draw) for key, state, lang in selectors
                 for raster_draw in [draw_list(raster, name, state, lang)]]
        fallback_pages, fallback_rects = atlas.bitmap_pages(raster.baked)
        fallback_pages = builder.add_pages(fallback_pages, adapter)
        if name == "HUD":
            groups = {q[1] for _, commands in lists for q in commands}
            if not set(range(21, 25)) <= groups:
                raise ValueError(f"missing visible weapon states in HUD groups {groups}")
        movie_lists[name] = lists, fallback_pages, fallback_rects

    packed = repack_sampled_pages(((name, commands) for name, (lists, _, _) in movie_lists.items()
                                  for _, commands in lists), raster, builder, adapter)
    for name, (lists, fallback_pages, fallback_rects) in movie_lists.items():
        for key, commands in lists:
            start = len(quads) // QUAD.size
            for (owner, page), group, xy, uv, color in commands:
                if isinstance(owner, tuple):
                    index, x, y, w, h = fallback_rects[owner[1]]
                    descriptor = fallback_pages[index]
                    pg = get_page((name, "fallback", index), descriptor)
                    uv = (x, y, x + w, y + h)
                elif owner in ("HUD", "uiShare", "weapons", "title"):
                    owner = packed_owner(owner, name)
                    bounds = (math.floor(uv[0]), math.floor(uv[1]),
                              math.ceil(uv[2]), math.ceil(uv[3]))
                    index, descriptor, dx, dy = packed[owner, page, bounds]
                    pg = get_page((owner, "repacked", index), descriptor)
                    uv = (uv[0] + dx, uv[1] + dy, uv[2] + dx, uv[3] + dy)
                else:
                    table = manifest["fonts"] if owner is None else manifest["movies"][owner]
                    descriptor = table["atlases"][page]
                    pg = get_page((owner, page), descriptor)
                uv = tuple(v / descriptor["width" if i % 2 == 0 else "height"]
                           for i, v in enumerate(uv))
                quads += QUAD.pack(pg, group, *xy, *uv, *color)
            states[key] = (start, len(commands))

    offset = len(builder.payload)
    for page, pinned in pages:
        builder.payload += PAGE.pack(page["offset"], page["bytes"], page["width"],
                                     page["height"], FORMATS[page["format"]], pinned)
    for key, (start, length) in sorted(states.items()):
        builder.payload += STATE.pack(key.encode("ascii"), start, length)
    builder.payload += quads
    builder.payload += FOOTER.pack(b"UID1", offset, len(pages), len(states), len(quads)//QUAD.size)
    manifest["native_display_lists"] = {"version": 1, "states": len(states)}
    output.parent.mkdir(parents=True, exist_ok=True)
    print(f"{builder.write(output, manifest)}  {output}")
    print(f"{len(states)} display lists, {len(pages)} atlas pages, {len(quads)//QUAD.size} quads")


def draw_list(raster, name, state, language):
    raster.language = language
    return raster.draw(name, 1, state)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--adapter", type=Path, required=True)
    args = parser.parse_args()
    build(args.source, args.output, args.adapter.resolve())


if __name__ == "__main__":
    main()
