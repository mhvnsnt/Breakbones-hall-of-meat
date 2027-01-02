"""Headless display list, GFx input and scriptable UnrealScript boundary."""

from __future__ import annotations

from dataclasses import dataclass, replace
import math
import re

import detmath
from avm import Clip, Object, VM, NAN, UNDEFINED, as_string, integer, number, truth


TICK_RATE = 30
OP_BUDGET = 500_000


@dataclass
class Timer:
    owner: object
    function: object
    args: list
    period: int
    due: int
    repeat: bool


@dataclass
class Placed:
    character: int
    name: str | None
    props: dict
    token: tuple


def json_value(value, active=()):
    if value is UNDEFINED:
        return {"$avm1": "undefined"}
    if isinstance(value, float) and not math.isfinite(value):
        return {"$avm1": as_string(value)}
    if isinstance(value, Object):
        if isinstance(value, Clip):
            return {"$avm1": "movieclip", "path": as_string(value)}
        if value.kind == "function" or value in active:
            return {"$avm1": "function" if value.kind == "function" else "cycle"}
        active += (value,)
        if value.kind == "array":
            return [json_value(v, active) for v in value.items]
        return {key: json_value(item, active) for key, item in value.props.items()}
    return value


def json_equal(left, right):
    """JSON number spellings may differ. Booleans are distinct from numbers."""
    if type(left) in (int, float) and type(right) in (int, float):
        return left == right
    if type(left) is not type(right):
        return False
    if isinstance(left, dict):
        return left.keys() == right.keys() and all(json_equal(left[key], right[key]) for key in left)
    if isinstance(left, list):
        return len(left) == len(right) and all(json_equal(a, b) for a, b in zip(left, right))
    return left == right


class Player(VM):
    def __init__(self, movie, imports=None, responses=None, seed=1, variables=None):
        super().__init__()
        self.movie = movie
        self.imports = imports or {}
        self.responses = responses or {}
        self.rng = seed & 0xFFFFFFFF or 1
        self.tick = 0
        self.events = []
        self.listeners = {}
        self.key_code = 0.0
        self.pressed = set()
        self.timers = {}
        self.next_timer = 1
        self.next_instance = 1
        self.initialized = set()
        self.pending_loads = {}
        self.budget = OP_BUDGET
        self.timeline_depth = 0
        self.setup()
        self.global_object.props.update((key, self.from_json(value))
                                        for key, value in (variables or {}).items())
        self.root = Clip(self.clip_proto, "", None, movie.root, 0)
        self.goto(self.root, 1, True)

    @property
    def ms(self):
        return self.tick * 1000 // TICK_RATE

    def emit(self, channel, name, args):
        self.events.append({
            "tick": self.tick, "channel": channel, "name": as_string(name),
            "args": [json_value(arg) for arg in args],
        })

    def fscommand(self, args):
        self.emit("FSCommand", args[0], [as_string(args[1]) if len(args) > 1 else ""])
        return UNDEFINED

    def url(self, url, target):
        if url.lower().startswith("fscommand:"):
            self.fscommand([url[len("fscommand:"):], target])
        else:
            raise ValueError(f"unsupported GetURL: {url}")

    def external(self, args):
        if not args:
            return UNDEFINED
        name, args = as_string(args[0]), args[1:]
        self.emit("ExternalInterface", name, args)
        response = self.responses.get(name, UNDEFINED)
        if isinstance(response, dict) and "$cases" in response:
            values = [json_value(arg) for arg in args]
            response = next((case["return"] for case in response["$cases"]
                             if json_equal(case["args"], values)), response.get("$default", UNDEFINED))
        return self.from_json(response)

    def rng_next(self, *_):
        self.rng ^= (self.rng << 13) & 0xFFFFFFFF
        self.rng ^= self.rng >> 17
        self.rng ^= (self.rng << 5) & 0xFFFFFFFF
        return self.rng / 4294967296

    def register_timer(self, args, repeat):
        if args and isinstance(args[0], Object) and args[0].kind == "function":
            fn, delay, *extra = args
            owner = UNDEFINED
        else:
            owner, fn, delay, *extra = args
        period = max(1, integer(delay))
        token = self.next_timer
        self.next_timer += 1
        self.timers[token] = Timer(owner, fn, extra, period, self.ms + period, repeat)
        return float(token)

    def clear_timer(self, _, args):
        if args:
            self.timers.pop(integer(args[0]), None)
        return UNDEFINED

    def listener(self, args, add):
        if args and isinstance(args[0], Object):
            if add:
                self.listeners[args[0]] = None
            else:
                self.listeners.pop(args[0], None)
        return UNDEFINED

    def key(self, edge, code):
        if edge not in ("down", "up") or type(code) is not int or not 0 <= code <= 255:
            raise ValueError(f"invalid GFx key event: {edge} {code}")
        self.key_code = float(code)
        if edge == "down":
            self.pressed.add(code)
        else:
            self.pressed.discard(code)
        event = "onKeyDown" if edge == "down" else "onKeyUp"
        for listener in tuple(self.listeners):
            if listener in self.listeners and self.live(listener):
                self.call(self.get(listener, event), listener, [])

    def live(self, obj):
        while isinstance(obj, Clip):
            if not obj.live:
                return False
            obj = obj.parent
        return True

    def resolve(self, symbol):
        seen = set()
        while symbol and symbol.imported:
            url, name = symbol.imported
            if (url, name) in seen:
                raise ValueError(f"cyclic movie import: {url} {name}")
            seen.add((url, name))
            if url.rsplit("/", 1)[-1].lower() == "gfxfontlib.swf":
                return None
            library = self.imports.get(url)
            if library is None:
                raise ValueError(f"missing movie import {url!r} for {name!r}")
            if name not in library.exports:
                raise ValueError(f"{library.path}: no exported symbol {name!r}")
            symbol = library.symbols.get(library.exports[name])
        return symbol

    def attach(self, parent, linkage, name, depth, init=None):
        source = parent.symbol.movie if parent.symbol else self.movie
        ident = source.exports.get(linkage)
        if ident is None:
            self.missing[f"attachMovie {linkage}"] += 1
            return UNDEFINED
        return self.create(parent, name, depth, self.resolve(source.symbols.get(ident)), init)

    def create(self, parent, name, depth, symbol=None, init=None, props=None):
        if depth in parent.children:
            self.remove(parent.children[depth])
        clip = Clip(self.clip_proto, name, parent, symbol, depth)
        parent.children[depth] = clip
        if name:
            parent.props[name] = clip
        if props is not None:
            clip.props.update(props)
        if isinstance(init, Object):
            clip.props.update(init.props)
        if symbol:
            key = symbol.movie.path, symbol.id
            if key not in self.initialized:
                self.initialized.add(key)
                for block in symbol.movie.inits.get(symbol.id, []):
                    self.script(block, clip)
        if clip.frames:
            self.goto(clip, 1, True)
        return clip

    def remove(self, clip):
        if not isinstance(clip, Clip) or clip.parent is None:
            return UNDEFINED
        self.listeners.pop(clip, None)
        self.pending_loads.pop(clip, None)
        for child in tuple(clip.children.values()):
            self.remove(child)
        if clip.parent.props.get(clip.name) is clip:
            del clip.parent.props[clip.name]
        if clip.parent.children.get(clip.depth) is clip:
            del clip.parent.children[clip.depth]
        clip.live = False
        return UNDEFINED

    def swap(self, clip, other):
        if not isinstance(clip, Clip) or not clip.parent:
            return UNDEFINED
        children = clip.parent.children
        depth = other.depth if isinstance(other, Clip) and other.parent is clip.parent else integer(other)
        if depth == clip.depth:
            return UNDEFINED
        previous = children.pop(depth, None)
        if previous:
            previous.depth = clip.depth
            children[clip.depth] = previous
        else:
            children.pop(clip.depth, None)
        children[depth] = clip
        clip.depth = depth
        return UNDEFINED

    def apply_display(self, clip, start, end):
        # Reconstruct the authored display list on seeks. Compare placement
        # identity so a surviving clip keeps its script properties and playhead.
        previous = clip.authored
        desired = dict(previous) if start else {}
        changes = {}
        for index in range(start, end):
            for ordinal, entry in enumerate(clip.frames[index].display):
                if isinstance(entry, int):
                    desired.pop(entry, None)
                    continue
                old = desired.get(entry.depth) if entry.move else None
                if entry.character is not None:
                    props = {**(old.props if old else {}), **entry.props}
                    desired[entry.depth] = Placed(entry.character, entry.name or (old.name if old else None),
                                                  props, (index, ordinal))
                elif old:
                    desired[entry.depth] = replace(old, name=entry.name or old.name,
                                                   props={**old.props, **entry.props})
                    changes.setdefault(entry.depth, {}).update(entry.props)
        for depth, (entry, child) in tuple(clip.placements.items()):
            want = desired.get(depth)
            if not want or want.token != entry.token:
                self.remove(child)
                del clip.placements[depth]
        for depth, entry in sorted(desired.items()):
            if depth in clip.placements:
                old, child = clip.placements[depth]
                if not start:
                    for key in dict.fromkeys((*old.props, *entry.props)):
                        if old.props.get(key) != entry.props.get(key):
                            self.put(child, key, entry.props.get(key, UNDEFINED))
                else:
                    child.props.update(changes.get(depth, {}))
                if entry.name and child.name != entry.name:
                    if clip.props.get(child.name) is child:
                        del clip.props[child.name]
                    clip.props[entry.name] = child
                    child.name = entry.name
            else:
                symbol = self.resolve(clip.symbol.movie.symbols.get(entry.character))
                # Anonymous shapes have no script identity and only affect drawing.
                if (symbol and symbol.frames) or entry.name:
                    child = self.create(clip, entry.name or self.instance_name(), depth, symbol,
                                        props=entry.props)
                else:
                    continue
            clip.placements[depth] = entry, child
        clip.authored = desired

    def instance_name(self):
        name = f"instance{self.next_instance}"
        self.next_instance += 1
        return name

    def goto(self, clip, destination, playing):
        if not isinstance(clip, Clip):
            return UNDEFINED
        if isinstance(destination, str):
            prefix, sep, suffix = destination.rpartition(":")
            if sep:
                clip, _ = self.lookup((clip,), prefix)
                return self.goto(clip, suffix, playing)
            if clip.symbol and destination in clip.symbol.labels:
                destination = clip.symbol.labels[destination]
        frame = max(1, min(len(clip.frames), integer(destination)))
        clip.playing = playing
        if not clip.frames or frame == clip.frame or not self.live(clip):
            return UNDEFINED
        if self.timeline_depth >= 64:
            raise ValueError("AVM1 timeline recursion exceeded")
        self.timeline_depth += 1
        try:
            old_frame, clip.frame = clip.frame, frame
            self.apply_display(clip, old_frame if frame > old_frame else 0, frame)
            for block in clip.frames[frame - 1].scripts:
                self.script(block, clip)
                if clip.frame != frame or not self.live(clip):
                    break
        finally:
            self.timeline_depth -= 1
        return UNDEFINED

    def tree(self, clip=None):
        if clip is None:
            clip = self.root
        yield clip
        for depth in sorted(clip.children):
            yield from self.tree(clip.children[depth])

    def advance(self):
        self.tick += 1
        self.budget = OP_BUDGET
        clips = [(clip, clip.frame) for clip in self.tree()]
        queued, self.pending_loads = self.pending_loads, {}
        for clip, movie in queued.items():
            if self.live(clip):
                self.unload(clip)
                clip.symbol = movie.root
                self.goto(clip, 1, True)
        for token in tuple(self.timers):
            timer = self.timers.get(token)
            if timer is None or self.ms < timer.due:
                continue
            if timer.repeat:
                # A repeating timer runs at most once per simulation tick.
                timer.due += ((self.ms - timer.due) // timer.period + 1) * timer.period
            else:
                del self.timers[token]
            fn = self.get(timer.owner, timer.function) if isinstance(timer.function, str) else timer.function
            self.call(fn, timer.owner, timer.args)
        for clip, frame in clips:
            if clip.frame == frame and self.live(clip) and clip.playing and len(clip.frames) > 1:
                self.goto(clip, frame % len(clip.frames) + 1, True)
        for clip, _ in clips:
            if self.live(clip):
                self.call(self.get(clip, "onEnterFrame"), clip, [])

    def setup(self):
        g = self.global_object.props
        bind = self.native

        def library(parent, name):
            obj = Object(self.object_proto)
            parent[name] = obj
            return obj.props

        math_props = library(g, "Math")
        math_props["PI"] = math.pi
        for name, fn in (
            ("sin", detmath.sin), ("cos", detmath.cos), ("tan", detmath.tan),
            ("asin", detmath.asin), ("sqrt", lambda x: math.sqrt(x) if x >= 0 else NAN),
            ("abs", abs), ("floor", math.floor), ("ceil", math.ceil),
            ("round", lambda x: math.floor(x + 0.5)),
        ):
            def unary(_, args, fn=fn):
                value = number(args[0]) if args else NAN
                try:
                    return float(fn(value))
                except (ValueError, OverflowError):
                    return value
            bind(math_props, name, unary)
        bind(math_props, "pow", lambda _, args: detmath.pow(*map(number, args[:2])) if len(args) >= 2 else NAN)
        bind(math_props, "random", self.rng_next)
        for name, fn, default in (("min", min, math.inf), ("max", max, -math.inf)):
            def extreme(_, args, fn=fn, default=default):
                values = list(map(number, args))
                return NAN if any(map(math.isnan, values)) else fn(values, default=default)
            bind(math_props, name, extreme)

        bind(g, "getTimer", lambda *_: float(self.ms))
        bind(g, "parseInt", lambda _, args: self.parse_int(args))
        bind(g, "parseFloat", lambda _, args: self.parse_float(args))
        bind(g, "Number", lambda _, args: number(args[0]) if args else 0.0)
        bind(g, "Boolean", lambda _, args: bool(args and truth(args[0])))
        bind(g, "isNaN", lambda _, args: not args or math.isnan(number(args[0])))
        bind(g, "ASSetPropFlags", lambda _, args: self.set_flags(args))
        bind(g, "trace", lambda *_: UNDEFINED)
        bind(g, "fscommand", lambda _, args: self.fscommand(args))
        for name, repeat in (("setInterval", True), ("setTimeout", False)):
            bind(g, name, lambda _, args, repeat=repeat: self.register_timer(args, repeat))
        for name in ("clearInterval", "clearTimeout"):
            bind(g, name, self.clear_timer)

        constructors = (
            ("Object", self.object_proto, lambda *_: Object(self.object_proto)),
            ("Array", self.array_proto, lambda _, args: self.construct_array(args)),
            ("Function", self.function_proto, lambda *_: UNDEFINED),
            ("MovieClip", self.clip_proto, lambda *_: UNDEFINED),
            ("String", self.string_proto, lambda _, args: as_string(args[0]) if args else ""),
            ("TextField", self.clip_proto, lambda *_: UNDEFINED),
            ("Button", self.clip_proto, lambda *_: UNDEFINED),
        )
        for name, proto, handler in constructors:
            bind(g, name, handler).props["prototype"] = proto
        for name in ("TextFormat", "Sound"):
            bind(g, name, lambda obj, _: obj)
        color = Object(self.object_proto)
        bind(color.props, "getTransform", lambda obj, _: obj.props["transform"])
        bind(color.props, "setTransform", self.set_color_transform)
        bind(g, "Color", self.new_color).props["prototype"] = color
        key = library(g, "Key")
        bind(key, "addListener", lambda _, args: self.listener(args, True))
        bind(key, "removeListener", lambda _, args: self.listener(args, False))
        bind(key, "getCode", lambda *_: self.key_code)
        bind(key, "isDown", lambda _, args: bool(args and integer(args[0]) in self.pressed))
        library(g, "Stage").update(width=self.movie.width, height=self.movie.height)
        library(g, "Selection")
        library(g, "Mouse")

        flash = library(g, "flash")
        external = library(flash, "external")
        bind(library(external, "ExternalInterface"), "call", lambda _, args: self.external(args))
        g["ExternalInterface"] = external["ExternalInterface"]
        for package, names in (
            ("filters", ("GlowFilter", "DropShadowFilter", "BlurFilter", "ColorMatrixFilter")),
            ("geom", ("ColorTransform", "Transform", "Point", "Matrix", "Rectangle")),
        ):
            table = library(flash, package)
            for name in names:
                bind(table, name, lambda _, args: Object(self.object_proto))
        self.setup_objects()
        for proto in (self.object_proto, self.array_proto, self.function_proto,
                      self.clip_proto, self.string_proto):
            proto.flags.update(dict.fromkeys(proto.props, 1))

    def setup_objects(self):
        bind = self.native
        obj = self.object_proto.props
        bind(obj, "hasOwnProperty", lambda value, args: bool(args and as_string(args[0]) in value.props))
        bind(obj, "toString", lambda value, _: as_string(value))
        fp = self.function_proto.props
        bind(fp, "call", lambda fn, args: self.call(fn, args[0] if args else UNDEFINED, args[1:]))
        bind(fp, "apply", lambda fn, args: self.call(
            fn, args[0] if args else UNDEFINED,
            args[1].items if len(args) > 1 and isinstance(args[1], Object) else []))
        array = self.array_proto.props
        bind(array, "push", lambda obj, args: (obj.items.extend(args), float(len(obj.items)))[1])
        bind(array, "pop", lambda obj, _: obj.items.pop() if obj.items else UNDEFINED)
        bind(array, "shift", lambda obj, _: obj.items.pop(0) if obj.items else UNDEFINED)
        bind(array, "unshift", self.unshift)
        bind(array, "splice", self.splice)
        bind(array, "slice", lambda obj, args: self.array(obj.items[
            integer(args[0]) if args else 0:integer(args[1]) if len(args) > 1 else None]))
        bind(array, "reverse", lambda obj, _: (obj.items.reverse(), obj)[1])
        bind(array, "join", lambda obj, args: (as_string(args[0]) if args else ",").join(
            "" if value is None or value is UNDEFINED else as_string(value) for value in obj.items))
        bind(array, "concat", lambda obj, args: self.array(obj.items + [
            value for arg in args for value in
            (arg.items if isinstance(arg, Object) and arg.kind == "array" else [arg])]))
        string = self.string_proto.props
        bind(string, "toUpperCase", lambda value, _: value.upper())
        bind(string, "toLowerCase", lambda value, _: value.lower())
        bind(string, "split", self.split)
        bind(string, "indexOf", lambda value, args: float(value.find(
            as_string(args[0]), max(0, integer(args[1])) if len(args) > 1 else 0)))
        bind(string, "lastIndexOf", lambda value, args: float(value.rfind(as_string(args[0]))))
        bind(string, "charAt", lambda value, args: value[integer(args[0]):integer(args[0]) + 1]
             if args and integer(args[0]) >= 0 else "")
        bind(string, "charCodeAt", lambda value, args: float(ord(value[integer(args[0])]))
             if args and 0 <= integer(args[0]) < len(value) else NAN)
        bind(string, "substr", self.substr)
        bind(string, "substring", self.substring)
        clip = self.clip_proto.props
        bind(clip, "attachMovie", lambda obj, args: self.attach(obj, as_string(args[0]),
             as_string(args[1]), integer(args[2]), args[3] if len(args) > 3 else None))
        bind(clip, "createEmptyMovieClip", lambda obj, args: self.create(
            obj, as_string(args[0]), integer(args[1])))
        bind(clip, "createTextField", self.create_text_field)
        for name in ("removeMovieClip", "removeTextField"):
            bind(clip, name, lambda obj, _: self.remove(obj))
        bind(clip, "getDepth", lambda obj, _: float(obj.depth))
        bind(clip, "getNextHighestDepth", lambda obj, _: float(max([0, *obj.children]) + 1))
        bind(clip, "swapDepths", lambda obj, args: self.swap(obj, args[0]))
        bind(clip, "gotoAndPlay", lambda obj, args: self.goto(obj, args[0], True))
        bind(clip, "gotoAndStop", lambda obj, args: self.goto(obj, args[0], False))
        bind(clip, "play", lambda obj, _: self.play(obj, True))
        bind(clip, "stop", lambda obj, _: self.play(obj, False))
        bind(clip, "nextFrame", lambda obj, _: self.goto(obj, obj.frame + 1, False))
        bind(clip, "prevFrame", lambda obj, _: self.goto(obj, obj.frame - 1, False))
        bind(clip, "duplicateMovieClip", lambda obj, args: self.create(
            obj.parent, as_string(args[0]), integer(args[1]), obj.symbol,
            args[2] if len(args) > 2 else None))
        bind(clip, "getBounds", self.bounds)
        bind(clip, "setText", lambda obj, args: self.put(obj, "text", args[0]) or UNDEFINED)
        bind(clip, "loadMovie", self.load)
        bind(clip, "unloadMovie", lambda obj, _: self.unload(obj))
        for name in ("setMask", "setTextFormat", "setNewTextFormat", "localToGlobal",
                     "globalToLocal", "setRGB", "setTransform"):
            bind(clip, name, lambda *_: UNDEFINED)

    def new_color(self, obj, args):
        obj.props["transform"] = self.from_json(
            dict(ra=100, ga=100, ba=100, aa=100, rb=0, gb=0, bb=0, ab=0))
        return obj

    @staticmethod
    def set_color_transform(obj, args):
        obj.props["transform"] = args[0]
        return UNDEFINED

    def load(self, clip, args):
        url = as_string(args[0])
        movie = self.imports.get(url)
        if movie is None:
            raise ValueError(f"missing configured loadMovie URL {url!r}")
        self.pending_loads[clip] = movie
        return UNDEFINED

    def unload(self, clip):
        self.pending_loads.pop(clip, None)
        self.listeners.pop(clip, None)
        for child in tuple(clip.children.values()):
            self.remove(child)
        clip.symbol, clip.frame = None, 0
        clip.authored.clear()
        clip.placements.clear()
        return UNDEFINED

    @staticmethod
    def parse_int(args):
        if not args:
            return NAN
        value = as_string(args[0]).lstrip()
        sign = -1 if value.startswith("-") else 1
        value = value.removeprefix("-").removeprefix("+")
        base = integer(args[1]) if len(args) > 1 else 0
        if base in (0, 16) and value.lower().startswith("0x"):
            value, base = value[2:], 16
        base = base or 10
        if not 2 <= base <= 36:
            return NAN
        digits = "0123456789abcdefghijklmnopqrstuvwxyz"[:base]
        count = 0
        for char in value.lower():
            if char not in digits:
                break
            count += 1
        return float(sign * int(value[:count], base)) if count else NAN

    @staticmethod
    def parse_float(args):
        if not args:
            return NAN
        match = re.match(r"[+-]?(?:Infinity|(?:[0-9]+\.?[0-9]*|\.[0-9]+)(?:[eE][+-]?[0-9]+)?)",
                         as_string(args[0]).lstrip())
        return float(match[0]) if match else NAN

    def set_flags(self, args):
        obj, keys, set_bits, *rest = args
        if not isinstance(obj, Object):
            return UNDEFINED
        clear = int32_flags(rest[0]) if rest else 0
        if keys is UNDEFINED or keys is None:
            names = tuple(obj.props)
        elif isinstance(keys, Object) and keys.kind == "array":
            names = map(as_string, keys.items)
        else:
            names = as_string(keys).split(",")
        for name in names:
            obj.flags[name] = (obj.flags.get(name, 0) & ~clear) | int32_flags(set_bits)
        return UNDEFINED

    def construct_array(self, args):
        if len(args) == 1 and isinstance(args[0], float):
            result = self.array()
            self.put(result, "length", args[0])
            return result
        return self.array(args)

    @staticmethod
    def unshift(obj, args):
        obj.items[:0] = args
        return float(len(obj.items))

    def splice(self, obj, args):
        start = integer(args[0])
        if start < 0:
            start = max(0, len(obj.items) + start)
        count = max(0, integer(args[1])) if len(args) > 1 else len(obj.items)
        removed = obj.items[start:start + count]
        obj.items[start:start + count] = args[2:]
        return self.array(removed)

    def split(self, value, args):
        if not args or args[0] is UNDEFINED:
            return self.array([value])
        delimiter = as_string(args[0])
        values = value.split(delimiter) if delimiter else list(value)
        return self.array(values[:max(0, integer(args[1]))] if len(args) > 1 else values)

    @staticmethod
    def substr(value, args):
        start = integer(args[0]) if args else 0
        if start < 0:
            start = max(0, start + len(value))
        return value[start:start + max(0, integer(args[1]))] if len(args) > 1 else value[start:]

    @staticmethod
    def substring(value, args):
        start = max(0, integer(args[0])) if args else 0
        end = max(0, integer(args[1])) if len(args) > 1 else len(value)
        return value[min(start, end):max(start, end)]

    def create_text_field(self, obj, args):
        name, depth, x, y, width, height = args
        return self.create(obj, as_string(name), integer(depth), props={
            "_x": x, "_y": y, "_width": width, "_height": height, "text": "", "htmlText": "",
        })

    def bounds(self, clip, _):
        result = Object(self.object_proto)
        result.props.update(xMin=0.0, yMin=0.0, xMax=self.get(clip, "_width"),
                            yMax=self.get(clip, "_height"))
        return result

    @staticmethod
    def play(clip, playing):
        clip.playing = playing
        return UNDEFINED


def int32_flags(value):
    return integer(value) & 0xFF
