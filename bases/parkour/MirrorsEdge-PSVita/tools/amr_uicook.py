#!/usr/bin/env python3
"""Build a Chapter 1 AUI1 image from the owner's packages and localization."""

import argparse
import hashlib
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from PIL import Image

from aui import atlas, movie, release
from aui.image import ImageBuilder
from aui.swf import Reader


def load_strings(adapter, directory, ps3=False):
    result = {}
    for language in release.LANGUAGES:
        source = directory / f"Coalesced_{language}.bin"
        if ps3 and not source.is_file():
            source = directory / source.name.upper()
        r = Reader(subprocess.check_output([adapter, "strings", source]))
        entries, count = {}, 0
        while r.pos < len(r.data):
            package, section, key, value = (r.take(r.u32()).decode("utf-8") for _ in range(4))
            if package.lower() != "gfxui" or section.lower() != "global":
                raise ValueError(f"unexpected FlashUI section {package}.{section}")
            count += 1
            entries.setdefault(key.lower(), {"key": key, "value": value})
        result[language] = entries
        print(f"{language}: {count} FlashUI strings ({len(entries)} distinct keys)")
    return result


def import_movie(url):
    stem = Path(url).stem.lower()
    return next((name for name in release.MOVIES if name.lower() == stem), None)


def resolve_texture(item, local, shared):
    names = (Path(item["file"]).stem.lower(), item["export_name"].lower())
    for name in names:
        if name in local:
            return local[name]
    for name in names:
        if name in shared:
            return shared[name]
    raise ValueError(f"unresolved Texture2D {item['file']}")


def texture(path, asset_size):
    r = Reader(path.read_bytes())
    w, h = r.u32(), r.u32()
    source = Image.frombytes("RGBA", (w, h), r.take(w * h * 4))
    # GFx can name a different logical image size from the cooked UE3 surface.
    # Preserve that logical coordinate space in the fill matrix.
    logical_w, logical_h = asset_size
    target = (max(1, min(w, round((logical_w or w) * 0.75))),
              max(1, min(h, round((logical_h or h) * 0.75))))
    cap = min(1.0, (atlas.MAX_PAGE - 2 * atlas.GUTTER) / max(target))
    target = tuple(max(1, round(n * cap)) for n in target)
    return source.resize(target, Image.Resampling.LANCZOS)


def glyph_codepoints(strings, movies):
    points = set(range(32, 127)) | {0xfffd}
    for entries in strings.values():
        for entry in entries.values():
            points.update(map(ord, entry["value"]))
    for m in movies.values():
        for symbol in m["symbols"].values():
            if symbol["type"] == "text":
                points.update(map(ord, symbol.get("initial", "")))
            elif symbol["type"] == "static_text":
                for run in symbol["runs"]:
                    codes = m["symbols"].get(run["font"], {}).get("codes", [])
                    points.update(codes[index] for index, _ in run["glyphs"] if index < len(codes))
    return {cp for cp in points if cp >= 32}


def fill_texture_refs(m, path, local, shared, builder, adapter):
    entries = {str(id): s for id, s in m["symbols"].items() if s["type"] == "image"}
    entries.update((f"gradient:{id}", s) for id, s in m["gradients"].items())
    images = {}
    for symbol_id, symbol in entries.items():
        name = resolve_texture(symbol, local, shared)
        symbol["texture"] = name
        images[symbol_id] = texture(path / (name + ".rgba"), symbol["size"])
    pages, rects = atlas.bitmap_pages(images)
    for symbol_id, rect in rects.items():
        entries[symbol_id]["rect"] = rect
    m["atlases"] = builder.add_pages(pages, adapter)


def bind_text(m, keys):
    all_keys = {k.lower(): k for k in m["localization"]}
    for item in m["symbols"].values():
        if item["type"] != "text":
            continue
        matches = {
            k.lower() for attr in ("variable", "initial")
            for k in release.LOCALIZATION.findall(item.get(attr, ""))}
        bindings = sorted(keys[k] for k in matches if k in keys)
        item["localization_key"] = bindings[0] if len(bindings) == 1 else None
        if bindings:
            item["localization_keys"] = bindings
            all_keys.update((k.lower(), k) for k in bindings)
    for binding in m["text_bindings"]:
        timeline = m["symbols"].get(binding["timeline"]) if "timeline" in binding else None
        if not timeline or timeline["type"] != "timeline":
            continue
        frame = timeline["frames"][binding["frame"] - 1]
        for placed in frame:
            if placed.get("name") != binding["field"]:
                continue
            field = m["symbols"].get(placed["id"])
            if field and field["type"] == "text":
                field.setdefault("script_localization", []).append(binding)
    m["localization"] = sorted(all_keys.values())


def cook(args, path):
    strings = load_strings(args.adapter, args.coalesced, args.ps3)
    keys = {k: row["key"] for entries in strings.values() for k, row in entries.items()}
    files = [*release.MOVIES.values(), release.FONT_LIBRARY]
    packages = sorted({name.split(".")[0] for name in files})
    platform = ["--ps3"] if args.ps3 else []
    subprocess.run([args.adapter, "extract", args.packages, args.textures, path, *platform, *packages],
                   input=("\n".join(files) + "\n").encode(), check=True)
    parsed = {}
    for name, raw_path in (*release.MOVIES.items(), ("fonts", release.FONT_LIBRARY)):
        data = (path / (raw_path + ".gfx")).read_bytes()
        try:
            parsed[name] = movie.parse(data, keys)
        except ValueError as exc:
            raise ValueError(f"{raw_path}: {exc}") from exc
        parsed[name]["source"] = raw_path
        parsed[name]["source_sha256"] = hashlib.sha256(data).hexdigest()
    library = parsed.pop("fonts")
    aliases = library["exports"]
    faces = {f"library:{c}": library["symbols"][c] for c in aliases.values()}
    fallback = {(f["name"], f["bold"], f["italic"]): key for key, f in faces.items()}
    for name, m in parsed.items():
        if name == "title":
            release.trim_title(m)
        bind_text(m, keys)
        m["states"] = release.states(name, m, keys)
        for listener in m["listeners"]:
            if listener["event"] in ("key_up", "key_down") and listener.get("timeline") == 0:
                if name in release.CHALKBOARDS or name.startswith("weaponFound_"):
                    listener["states"] = sorted(m["states"])
        for id, item in m["symbols"].items():
            if item["type"] == "font":
                face = f"{name}:{id}"
                codes = list(item["glyphs"])
                if codes:
                    faces[face] = item.copy()
                else:
                    face = fallback.get((item["name"], item["bold"], item["italic"]),
                                        f"library:{aliases['$NormalFont']}")
                item.clear()
                item.update(type="font", face=face, codes=codes)
            if item["type"] == "import":
                if Path(item["url"]).stem.lower() == "gfxfontlib":
                    if item["name"] in aliases:
                        item["face"] = f"library:{aliases[item['name']]}"
                else:
                    item["movie"] = import_movie(item["url"])
    builder = ImageBuilder()
    font_images, font_faces = atlas.fonts(faces, glyph_codepoints(strings, parsed))
    font_pages = builder.add_pages(font_images, args.adapter)
    atlas_total = 0
    references = {
        label: {ref.rsplit(".", 1)[-1].lower(): ref
                for ref in (path / (raw + ".refs")).read_text().splitlines()}
        for label, raw in release.MOVIES.items()}
    # GFx inserts common button image IDs into films that never ship their own
    # copies. Resolve those names through the physical UI share references.
    shared = {**references["HUD"], **references["uiShare"]}
    for name, m in parsed.items():
        try:
            fill_texture_refs(m, path, references[name], shared, builder, args.adapter)
        except ValueError as exc:
            raise ValueError(f"{name}: {exc}") from exc
        size = sum(page["bytes"] for page in m["atlases"])
        atlas_total += size
        print(f"{name}: {len(m['atlases'])} atlas pages, {size} bytes")
    manifest = {"canvas": [960, 544], "movies": parsed, "strings": strings,
                "fonts": {"pixels_per_em": atlas.FONT_EM_PX, "faces": font_faces,
                          "source_sha256": library["source_sha256"],
                          "aliases": {alias: f"library:{c}" for alias, c in aliases.items()},
                          "atlases": font_pages}}
    digest = builder.write(args.output, manifest)
    print(f"Bitmap atlas total: {atlas_total} bytes")
    print(f"Font atlases: {sum(p['bytes'] for p in font_pages)} bytes in {len(font_pages)} pages")
    print(f"SHA-256 {digest}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--adapter", type=Path, required=True, help="host amr_ui_source executable")
    parser.add_argument("--packages", type=Path, required=True, help="owner's unpacked .upk files")
    parser.add_argument("--textures", type=Path, required=True, help="owner's .tfc directory")
    parser.add_argument("--ps3", action="store_true", help="use CookedPS3 texture caches and localization")
    parser.add_argument("--coalesced", type=Path, required=True, help="Coalesced_LANGUAGE.bin folder")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    args.adapter = args.adapter.resolve()
    start = time.monotonic()
    try:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="amr-uicook-", dir=args.output.parent) as temp:
            cook(args, Path(temp))
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        print(f"amr_uicook: {exc}", file=sys.stderr)
        return 1
    print(f"Cook time: {time.monotonic() - start:.3f} s")
    return 0


if __name__ == "__main__":
    sys.exit(main())
