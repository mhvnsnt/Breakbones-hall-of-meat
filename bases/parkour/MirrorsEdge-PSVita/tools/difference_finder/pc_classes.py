#!/usr/bin/env python3
"""List what the PC executable does by itself, class by class.

    python tools/difference_finder/pc_classes.py GAME.exe CLASSES.json [--out hidden.tsv]

CLASSES.json comes from UE3-RE: classes with their parent and virtual table. No script names these
functions, so a missing one never complains: the engine simply uses the version of the parent class.
One row per function that a class redefines: class, package, root (the engine class it comes from), slot, name,
use (play, edit, net, type), address, bytes of code, body (real, empty, parent), quoted (the
address stands in our source), named (the class stands in our source).
"""
import argparse
import csv
import json
import re
import struct
import sys
from pathlib import Path

import capstone
import pefile

ROOT = Path(__file__).resolve().parents[2]
FIELDS = "class package root slot name use address bytes body quoted named".split()
ROOTS = ("APawn", "AController", "ANavigationPoint", "AActor", "UActorComponent", "USequenceOp", "USequenceObject",
         "UAnimNode", "USkelControlBase", "UTdMove", "UObject")


def slot_names(path=Path(__file__).with_name("pc_slots.tsv")):
    out = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        if line.startswith("#") or not line.strip():
            continue
        owner, slots, name, how, use = line.split("\t")
        first, _, last = slots.partition("-")
        for slot in range(int(first, 16), int(last or first, 16) + 1):
            out[owner, slot] = (name, use, how)
    return out


class Game:
    def __init__(self, exe, classes):
        data = json.loads(Path(classes).read_text(encoding="utf-8"))
        self.classes, self.functions = data["classes"], data["functions"]
        pe = pefile.PE(str(exe), fast_load=True)
        self.base, self.image = pe.OPTIONAL_HEADER.ImageBase, pe.get_memory_mapped_image()
        text = next(s for s in pe.sections if s.Name.startswith(b".text"))
        self.code = range(self.base + text.VirtualAddress, self.base + text.VirtualAddress + text.Misc_VirtualSize)
        self.disasm = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
        self.tables = {}

    def table(self, name):
        """The virtual table without the text that follows it: two wide characters look like an address."""
        if name not in self.tables:
            c = self.classes[name]
            raw = struct.unpack_from(f"<{c['slots']}I", self.image, c["vtable"] - self.base)
            keep = []
            for value in raw:
                wide = all(0x20 <= half < 0x7f or not half for half in (value & 0xffff, value >> 16))
                if value not in self.code or (wide and f"{value:08x}" not in self.functions):
                    break
                keep.append(value)
            self.tables[name] = keep
        return self.tables[name]

    def chain(self, name):
        while name in self.classes:
            yield name
            name = self.classes[name]["super"]

    def body(self, address, limit=6000):
        out, far, at = [], address, address - self.base
        for i in self.disasm.disasm(self.image[at:at + 40000], address):
            out.append(i)
            if i.mnemonic.startswith("j") and i.op_str.startswith("0x"):
                target = int(i.op_str, 16)
                if address <= target < address + 40000:
                    far = max(far, target)
            if (i.mnemonic.startswith("ret") or i.mnemonic == "jmp") and i.address >= far or len(out) >= limit:
                break
        return out

    def redefined(self):
        """(class, slot, address, address in the parent) for every function that a class changes."""
        for name, c in self.classes.items():
            if c["super"] not in self.classes:
                continue
            parent, mine = self.table(c["super"]), self.table(name)
            for slot, address in enumerate(mine):
                before = parent[slot] if slot < len(parent) else 0
                if address != before:
                    yield name, slot, address, before


def introduced_by(game, name, slot):
    owner = name
    for c in game.chain(name):
        if slot < len(game.table(c)):
            owner = c
    return owner


def describe(game, address, before):
    code = game.body(address)
    size = code[-1].address + code[-1].size - address if code else 0
    calls = [int(i.op_str, 16) for i in code if i.mnemonic in ("call", "jmp") and i.op_str.startswith("0x")]
    if not any(i.mnemonic == "call" for i in code) and size <= 8 and (not calls or len(code) > 1):
        return size, "empty"
    outside = [c for c in calls if not address <= c < address + size]
    if len(code) <= 12 and len(outside) == 1 and outside[0] == before and not any(
            i.mnemonic in ("mov", "fstp") and i.op_str.startswith("dword ptr [e") and "esp" not in i.op_str.split(",")[0]
            for i in code):
        return size, "parent"
    return size, "real"


def our_source():
    text = []
    for part in ("src", "tools", "tests", "docs"):
        for path in sorted((ROOT / part).rglob("*")):
            if "difference_finder" in path.parts or path.suffix not in (".cpp", ".h", ".inl", ".py", ".md", ".cg"):
                continue
            text.append((part, path.read_text(encoding="utf-8", errors="replace")))
    runtime = "\n".join(t for part, t in text if part in ("src", "tools"))
    everything = "\n".join(t for _, t in text)
    addresses = {int(a, 16) for a in re.findall(r"(?<![0-9a-fA-F])(?:0x)?0*([0-9a-fA-F]{6,8})(?![0-9a-fA-F])", everything)}
    return addresses, set(re.findall(r"\w+", re.sub(r"//[^\n]*", "", runtime)))


def rows(game):
    names, (addresses, words) = slot_names(), our_source()
    for name, slot, address, before in game.redefined():
        owner = introduced_by(game, name, slot)
        known = next((names[c, slot] for c in game.chain(name) if (c, slot) in names), None)
        label = game.functions.get(f"{address:08x}", {}).get("name", "").split("::")[-1]
        if re.fullmatch(r"vf_\w+", label):
            label = ""
        title = known[0] if known else label or f"vf_{slot * 4:03X}"
        use = known[1] if known else "play"
        size, body = describe(game, address, before)
        root = next(r for r in ROOTS if r in game.chain(name)) if any(r in game.chain(name) for r in ROOTS) else owner
        yield dict(zip(FIELDS, (name[1:], game.classes[name]["package"], root[1:], f"0x{slot:02x}",
                                label if label and not known else title, use, f"{address:08x}", size, body,
                                int(address in addresses), int(name[1:] in words))))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("exe", type=Path)
    parser.add_argument("classes", type=Path)
    parser.add_argument("--out", type=Path)
    a = parser.parse_args()
    out = open(a.out, "w", encoding="utf-8", newline="\n") if a.out else sys.stdout
    table = csv.DictWriter(out, FIELDS, delimiter="\t", lineterminator="\n")
    table.writeheader()
    table.writerows(rows(Game(a.exe, a.classes)))


if __name__ == "__main__":
    main()
