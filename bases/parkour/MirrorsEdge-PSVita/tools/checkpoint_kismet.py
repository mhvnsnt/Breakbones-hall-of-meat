#!/usr/bin/env python3
"""Inspect this game's checkpoint Kismet archive using cooked reflection.

Run amr_world with --audio-activation-audit census.tsv first. Supply either an
already decompressed --kismet archive or the --save and a local LZO library.
Nothing is executed or written back to the game. Native archive evidence:
sub_82B43BF0 (references, excludes UInterpData), sub_8239C7E0 (FName),
sub_82B45470 / sub_82B46798 (checkpoint save/load). This is a format probe,
not a general UE save loader; unsupported layouts fail with a byte offset.
"""
import argparse
import ctypes
import ctypes.util
import json
import struct
from pathlib import Path


def decompress_save(data, library):
    lib = ctypes.CDLL(library or ctypes.util.find_library("lzo2") or "liblzo2.dylib")
    decode = lib.lzo1x_decompress_safe
    decode.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p,
                       ctypes.POINTER(ctypes.c_size_t), ctypes.c_void_p]
    decode.restype = ctypes.c_int
    chunks = []
    at = 0
    marker = bytes.fromhex("9e2a83c1")
    while (at := data.find(marker, at)) >= 0:
        start = at
        at += 4
        if start + 24 > len(data):
            continue
        _, block, packed, unpacked, block_packed, block_unpacked = struct.unpack_from(
            ">6I", data, start)
        # The measured checkpoint uses one LZO block per compressed array.
        if block != 131072 or packed != block_packed or not 0 < unpacked <= block_unpacked <= block:
            continue
        if start + 24 + packed > len(data):
            raise ValueError(f"truncated compressed chunk at {start:#x}")
        source = ctypes.create_string_buffer(data[start + 24:start + 24 + packed])
        dest = ctypes.create_string_buffer(block_unpacked)
        size = ctypes.c_size_t(block_unpacked)
        result = decode(source, packed, dest, ctypes.byref(size), None)
        if result or size.value != block_unpacked:
            raise ValueError(f"LZO error {result} at {start:#x}: {size.value} bytes")
        # Last block is padded to an eight-byte boundary by the container.
        chunks.append(dest.raw[:unpacked])
        at = start + 24 + packed
    if not chunks:
        raise ValueError("no checkpoint compressed arrays found")
    return b"".join(chunks)


class Archive:
    def __init__(self, data, schema):
        self.data, self.pos = data, 0
        self.types, self.objects, self.props, self.supers = {}, {}, {}, {}
        self.states = {}
        for line in schema.splitlines():
            row = line.split("\t")
            if row[0] == "S":
                self.supers[row[1]] = row[2]
                self.props[row[1]] = []
            elif row[0] == "P":
                self.props[row[1]].append((row[2], int(row[3]), int(row[4]), int(row[5]), row[6]))
            elif row[0] == "T":
                self.types[row[1]] = ("", int(row[2]), int(row[3]), int(row[4]), row[5])
            elif row[0] == "O":
                self.objects[row[1]] = row[2]

    def take(self, size):
        if size < 0 or self.pos + size > len(self.data):
            raise ValueError("truncated archive")
        result = self.data[self.pos:self.pos + size]
        self.pos += size
        return result

    def integer(self):
        return struct.unpack(">i", self.take(4))[0]

    def string(self):
        count = self.integer()
        if not -100000 < count < 100000:
            raise ValueError(f"invalid string length {count}")
        return self.take(abs(count) * (2 if count < 0 else 1)).decode(
            "utf-16-be" if count < 0 else "latin1").rstrip("\0")

    def is_a(self, cls, base):
        while cls != "None":
            if cls == base:
                return True
            cls = self.supers.get(cls, "None")
        return False

    def reference(self):
        valid = self.take(1)[0]
        if valid == 0:
            return {"actor_guid": self.take(16).hex()}
        if valid != 1:
            raise ValueError(f"invalid reference discriminator {valid}")
        name = self.string().replace(":", ".")
        if self.take(1)[0]:
            raise ValueError("dynamic-class reference is unsupported")
        cls = self.objects.get(name)
        if (cls and self.is_a(cls, "Engine.SequenceObject")
                and not self.is_a(cls, "Engine.InterpData") and name not in self.states):
            state = {"class": cls, "offset": self.pos, "net_index": self.integer()}
            self.states[name] = state
            state["props"] = self.structure(cls)
            if self.is_a(cls, "Engine.SeqAct_Interp"):
                # Native Serialize appends its group-instance array; no runtime
                # instances are serialized in this checkpoint.
                count = self.integer()
                if count:
                    raise ValueError(f"unsupported saved Matinee instance count {count}")
            state["end"] = self.pos
        return name

    def value(self, prop):
        _, kind, _, _, ref = prop
        if kind == 1:
            return [self.string(), self.integer()] if ref != "None" else self.take(1)[0]
        if kind == 2:
            return self.integer()
        if kind == 3:
            return self.take(1)[0]
        if kind == 4:
            return struct.unpack(">f", self.take(4))[0]
        if kind in (5, 6, 7, 14):
            return self.reference()
        if kind == 8:
            return [self.string(), self.integer()]
        if kind == 9:
            return self.string()
        if kind == 10:
            return self.structure(ref)
        if kind == 11:
            count = self.integer()
            if not 0 <= count < 100000:
                raise ValueError(f"invalid array count {count}")
            return [self.value(self.types[ref]) for _ in range(count)]
        if kind == 13:
            return [self.reference(), self.string(), self.integer()]
        raise ValueError(f"unsupported property kind {kind}")

    def structure(self, cls):
        result = {}
        for prop in self.props.get(cls, []):
            if prop[2] & (4096 | 8192 | 536870912):  # native, transient, deprecated
                continue
            result[prop[0]] = (self.value(prop) if prop[3] <= 1
                               else [self.value(prop) for _ in range(prop[3])])
        parent = self.supers.get(cls, "None")
        if parent != "None":
            result.update(self.structure(parent))
        return result

    def read(self):
        self.reference()
        if self.pos != len(self.data):
            raise ValueError(f"unexpected trailing {len(self.data) - self.pos} bytes")
        return self.states


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--schema", required=True, type=Path)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--save", type=Path)
    source.add_argument("--kismet", type=Path)
    parser.add_argument("--lzo-library")
    parser.add_argument("--out", required=True, type=Path)
    args = parser.parse_args()
    data = (decompress_save(args.save.read_bytes(), args.lzo_library) if args.save
            else args.kismet.read_bytes())
    archive = Archive(data, args.schema.read_text(encoding="utf-8"))
    try:
        states = archive.read()
    except (ValueError, KeyError) as error:
        parser.error(f"archive offset {archive.pos:#x}: {error}")
    args.out.write_text(json.dumps(states, indent=2) + "\n", encoding="utf-8")
    print(f"Decoded {len(states)} objects, {archive.pos} bytes; no trailing data")
    for name, state in states.items():
        for key in ("ActiveSequenceOps", "DelayedActivatedOps"):
            if state["props"].get(key):
                print(name, key, json.dumps(state["props"][key]))


if __name__ == "__main__":
    main()
