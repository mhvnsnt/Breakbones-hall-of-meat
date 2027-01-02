"""Decode the AVM1 and timeline records needed by the headless player."""

from __future__ import annotations

from dataclasses import dataclass, field
from pathlib import Path
import struct
import zlib


def u16(data, at=0):
    return struct.unpack_from("<H", data, at)[0]


def string(data, at=0):
    end = data.index(0, at)
    return data[at:end].decode("utf-8", errors="replace"), end + 1


class Bits:
    def __init__(self, data, at):
        self.data = data
        self.bit = at * 8

    def read(self, count, signed=False):
        result = 0
        for _ in range(count):
            byte, offset = divmod(self.bit, 8)
            result = (result << 1) | ((self.data[byte] >> (7 - offset)) & 1)
            self.bit += 1
        if signed and count and result >= (1 << (count - 1)):
            result -= 1 << count
        return result

    @property
    def end(self):
        return (self.bit + 7) // 8


def rect(data, at):
    bits = Bits(data, at)
    size = bits.read(5)
    return [bits.read(size, True) / 20 for _ in range(4)], bits.end


def matrix(data, at):
    bits = Bits(data, at)
    props = {"_xscale": 100.0, "_yscale": 100.0}
    if bits.read(1):
        size = bits.read(5)
        for key in ("_xscale", "_yscale"):
            props[key] = bits.read(size, True) * (100 / 65536)
    if bits.read(1):
        size = bits.read(5)
        bits.read(2 * size)
    size = bits.read(5)
    props["_x"] = bits.read(size, True) / 20
    props["_y"] = bits.read(size, True) / 20
    return props, bits.end


@dataclass
class Block:
    where: str
    instructions: dict = field(default_factory=dict)
    name: str = ""
    params: list = field(default_factory=list)
    flags: int = 0
    end: int = 0

    def opcodes(self):
        for op, _, arg in self.instructions.values():
            yield op
            if isinstance(arg, Block):
                yield from arg.opcodes()


def decode(data, where):
    def block(start, end):
        result = Block(where, end=end)
        at = start
        while at < end:
            offset = at
            op = data[at]
            at += 1
            body = b""
            if op >= 0x80:
                size = u16(data, at)
                at += 2
                body = data[at:at + size]
                at += size
            arg = body
            if op in (0x8E, 0x9B):
                name, cursor = string(body)
                count = u16(body, cursor)
                cursor += 2
                function2 = op == 0x8E
                flags = u16(body, cursor + 1) if function2 else 0
                cursor += 3 if function2 else 0
                params = []
                for _ in range(count):
                    reg = body[cursor] if function2 else 0
                    param, cursor = string(body, cursor + int(function2))
                    params.append((reg, param))
                end_function = at + u16(body, cursor)
                arg = block(at, end_function)
                arg.name, arg.params = name, params
                arg.flags = flags
                at = end_function
            elif op == 0x94:
                # The With body is also inline. Keep its PCs in the enclosing
                # block so branches can leave the scope.
                arg = at + u16(body)
            elif op in (0x99, 0x9D):
                arg = at + struct.unpack("<h", body)[0]
            if at > end:
                raise ValueError(f"{where}: action exceeds its block at {offset}")
            result.instructions[offset] = op, at, arg
        return result

    return block(0, len(data))


@dataclass
class Placement:
    depth: int
    character: int | None
    move: bool = False
    name: str | None = None
    props: dict = field(default_factory=dict)


def placement(code, body):
    if code == 4:
        props, _ = matrix(body, 4)
        return Placement(u16(body, 2), u16(body), props=props)
    flags = body[0]
    extra = body[1] if code == 70 else 0
    at = 2 if code == 70 else 1
    depth = u16(body, at)
    at += 2
    if extra & 8 or extra & 16 and flags & 2:
        _, at = string(body, at)
    character = u16(body, at) if flags & 2 else None
    at += 2 if character is not None else 0
    props = {}
    if flags & 4:
        props, at = matrix(body, at)
    if flags & 8:
        bits = Bits(body, at)
        additive, multiply, size = bits.read(1), bits.read(1), bits.read(4)
        if multiply:
            channels = [bits.read(size, True) for _ in range(4)]
            props["_alpha"] = channels[3] * (100 / 256)
        if additive:
            bits.read(4 * size)
        at = bits.end
    if flags & 16:
        at += 2
    name = string(body, at)[0] if flags & 32 else None
    return Placement(depth, character, bool(flags & 1), name, props)


@dataclass
class Frame:
    display: list = field(default_factory=list)
    scripts: list = field(default_factory=list)


@dataclass
class Symbol:
    movie: "Movie"
    id: int
    frames: list = field(default_factory=list)
    labels: dict = field(default_factory=dict)
    props: dict = field(default_factory=dict)
    imported: tuple | None = None


class Movie:
    def __init__(self, path):
        self.path = Path(path)
        data = self.path.read_bytes()
        magic = data[:3]
        if magic in (b"CFX", b"CWS"):
            data = data[:8] + zlib.decompress(data[8:])
        elif magic not in (b"GFX", b"FWS"):
            raise ValueError(f"{path}: expected cooked GFx or SWF RawData")
        if struct.unpack_from("<I", data, 4)[0] != len(data):
            raise ValueError(f"{path}: RawData length mismatch")
        bounds, at = rect(data, 8)
        self.width = bounds[1] - bounds[0]
        self.height = bounds[3] - bounds[2]
        self.fps = u16(data, at) / 256
        if self.fps != 30:
            raise ValueError(f"{path}: expected a 30 fps movie, got {self.fps}")
        self.root = Symbol(self, 0)
        self.symbols = {0: self.root}
        self.exports = {}
        self.inits = {}
        self.parse(self.root, data[at + 4:])

    def parse(self, symbol, data):
        frame = Frame()
        at = 0
        while at < len(data):
            header = u16(data, at)
            at += 2
            code, size = header >> 6, header & 63
            if size == 63:
                size = struct.unpack_from("<I", data, at)[0]
                at += 4
            if at + size > len(data):
                raise ValueError(f"{self.path}: truncated tag {code}")
            body = data[at:at + size]
            at += size
            if code == 0:
                break
            if code == 1:
                symbol.frames.append(frame)
                frame = Frame()
            elif code == 12:
                where = f"{self.path.name} sprite {symbol.id} frame {len(symbol.frames) + 1}"
                frame.scripts.append(decode(body, where))
            elif code == 59:
                ident = u16(body)
                where = f"{self.path.name} init {ident}"
                self.inits.setdefault(ident, []).append(decode(body[2:], where))
            elif code == 39:
                child = Symbol(self, u16(body))
                self.symbols[child.id] = child
                self.parse(child, body[4:])
            elif code in (4, 26, 70):
                if code != 4 and body[0] & 0x80:
                    raise ValueError(f"{self.path}: placement clip actions are outside the oracle subset")
                frame.display.append(placement(code, body))
            elif code in (5, 28):
                frame.display.append(u16(body, 2 if code == 5 else 0))
            elif code == 43:
                symbol.labels[string(body)[0]] = len(symbol.frames) + 1
            elif code in (56, 57, 71):
                self.links(code, body)
            elif code == 34 and u16(body, 3):
                raise ValueError(f"{self.path}: embedded button actions are outside the oracle subset")
            elif code == 82:
                raise ValueError(f"{self.path}: AVM2 bytecode is outside the oracle subset")
            elif code == 37:
                self.text(body)
            elif code in (2, 22, 32, 83, 11, 33):
                bounds, _ = rect(body, 2)
                self.symbols[u16(body)] = Symbol(self, u16(body), props={
                    "_width": bounds[1] - bounds[0], "_height": bounds[3] - bounds[2],
                })

    def links(self, code, body):
        url, at = string(body) if code != 56 else ("", 0)
        if code == 71:
            at += 2
        count = u16(body, at)
        at += 2
        for _ in range(count):
            ident = u16(body, at)
            name, at = string(body, at + 2)
            if code == 56:
                self.exports[name] = ident
            else:
                self.symbols[ident] = Symbol(self, ident, imported=(url, name))
                self.exports[name] = ident

    def text(self, body):
        ident = u16(body)
        bounds, at = rect(body, 2)
        flags = struct.unpack_from(">H", body, at)[0]
        at += 2
        if flags & 0x100:
            at += 2
        if flags & 0x80:
            _, at = string(body, at)
        for flag, size in ((0x100, 2), (0x400, 4), (0x200, 2), (0x20, 9)):
            if flags & flag:
                at += size
        variable, at = string(body, at)
        initial = string(body, at)[0] if flags & 0x8000 else ""
        self.symbols[ident] = Symbol(self, ident, props={
            "text": initial, "htmlText": initial, "_text_variable": variable,
            "_width": bounds[1] - bounds[0], "_height": bounds[3] - bounds[2],
        })

    def opcodes(self):
        for symbol in self.symbols.values():
            for frame in symbol.frames:
                for script in frame.scripts:
                    yield from script.opcodes()
        for scripts in self.inits.values():
            for script in scripts:
                yield from script.opcodes()
