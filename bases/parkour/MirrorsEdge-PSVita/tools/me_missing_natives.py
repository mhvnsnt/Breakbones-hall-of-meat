#!/usr/bin/env python3
"""The natives that a script of the story can call and that do nothing here, or always answer the same.

    python tools/me_missing_natives.py CALLS ME_GAPS PC_EXE PC_CLASSES [--all OUT] > missing.tsv

CALLS is the output of `me_gaps DATA ALC3 classes.tsv calls`, ME_GAPS that same program (its symbols name our functions),
PC_EXE and PC_CLASSES as for tools/pc_function_bench. A native is listed when it is

  none    not registered: the script stops with an error
  empty   ours only takes the arguments
  fixed   ours takes the arguments and answers a constant
  note    ours says in the log that a part of it is missing

and the PC does more than that (a fixed answer is listed even when the PC has one too: compare the two). The body on the PC is what its exec function calls after the arguments; a method that is
called through the virtual table is looked up in the table of the class that declares the native. The list is static: a
line means that the call can be reached, not that it is. A caller counts as reached when a chain of calls leads to it from an
event, a state, or a name that a reached function holds (a timer, a delegate). `whose` sorts by the callers: menu, debug,
net and cheat stand for natives that nothing else asks for.
"""
import argparse
import bisect
import collections
import os
import re
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools" / "pc_function_bench"))


def our_functions(program):
    """Offset from main to the name of each function of the program."""
    raw = subprocess.run(["nm", "-n", program], check=True, stdout=subprocess.PIPE, text=True).stdout
    raw = [l.split(" ", 2) for l in raw.splitlines() if l[:1] != " "]
    names = subprocess.run(["c++filt"], input="\n".join(n for _, _, n in raw), check=True, stdout=subprocess.PIPE, text=True).stdout.splitlines()
    main = next(int(a, 16) for a, _, n in raw if n == "_main")
    out = collections.defaultdict(list)
    for (a, kind, _), n in zip(raw, names):
        if kind in "tT":
            out[int(a, 16) - main].append(n)
    return out


def bodies():
    """Name of a native function in our source to (file:line, body)."""
    out = collections.defaultdict(list)
    head = re.compile(r"^(?:template\s*<[^\n]*>\s*)?(?:static |inline |\[\[[^\]]*\]\] ?)*(?:void (\w+)\(Vm& ?\w*, Frame& ?\w*, ?Object\* ?(\w*)[^)]*\)|NATIVE\((\w+)\))\s*\{", re.M)
    for d in ("core", "host"):
        for p in sorted((ROOT / "src" / d).glob("*.cpp")) + sorted((ROOT / "src" / d).glob("*.h")):
            text = p.read_text(encoding="utf-8")
            for m in head.finditer(text):
                depth, i = 1, m.end()
                while depth:
                    depth += {"{": 1, "}": -1}.get(text[i], 0)
                    i += 1
                out[m[1] or m[3]].append((f"{p.relative_to(ROOT)}:{text.count(chr(10), 0, m.start()) + 1}", text[m.end():i - 1], m[2] or "self"))
    return out


def story_table():
    """The few natives that only the start of a chapter registers: full name to our function."""
    text = (ROOT / "src" / "core" / "me_sp01.cpp").read_text(encoding="utf-8")
    return dict(re.findall(r'register_native\("([\w.]+)", (\w+)\)', text))


def kind_of(body, me):
    """What a body can do: one that looks at neither its object nor the world answers from its arguments alone."""
    text = re.sub(r"//[^\n]*", "", body)
    if re.search(r"note_native_gap|note_once|log_once", text):
        return "note"
    text = re.sub(r"\(void\) ?\w+;", "", text)
    if "vm.log()" in text and not re.search(r"\bworld\b|\bW\(", text):
        return "note"
    if re.search(r"\b(?:world|W|K|state|self|linker|audio_instance|life_of|vm\.(?!get_|finish|fail|last_)\w+" + (f"|{me}" if me else "") + r")\b|\b\w+\(vm, f", text):
        return "real"
    return "fixed" if re.search(r"\b(?:r|result)\b", text) else "empty"


class Pc:
    def __init__(self, exe, classes):
        os.environ["PC_BENCH_EXE"], os.environ["PC_BENCH_CLASSES"] = exe, classes
        import capstone
        import pcfn
        self.layout, self.image = pcfn.Layout(), pcfn.Image()
        self.starts = sorted(int(k, 16) for k in self.layout.functions)
        self.md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
        self.exec = {f["name"][1:]: int(a, 16) for a, f in self.layout.functions.items() if "::exec" in f["name"]}

    def code(self, a):
        end = self.starts[min(bisect.bisect_right(self.starts, a), len(self.starts) - 1)]
        out = []
        for i in self.md.disasm(self.image.read(a, min(max(end - a, 1), 0x3000)), a):
            if i.mnemonic == "int3":
                break
            out.append(i)
        return out

    def body(self, cls, name):
        """(address of exec, address of the method, size in instructions, what it is)"""
        at, owner = self.exec.get(f"{cls}::exec{name}"), cls
        # A native that is declared again runs the exec function of the class above; the method comes from its own table.
        try:
            _, owner = self.layout.of(cls)
            while not at and owner in self.layout.classes:
                owner = self.layout.classes[owner]["super"]
                at = self.exec.get(f"{owner[1:]}::exec{name}") if owner else None
        except Exception:
            pass
        if not at:
            return None, None, 0, "no exec"
        code, slot, call = self.code(at), {}, None
        for i in code:
            m = re.fullmatch(r"(e\w\w), dword ptr \[e\w\w(?: \+ (0x[0-9a-f]+|\d+))?\]", i.op_str) if i.mnemonic == "mov" else None
            if m:
                slot[m[1]] = int(m[2] or "0", 0)
            if i.mnemonic != "call":
                continue
            if i.op_str.startswith("0x"):
                target = int(i.op_str, 16)
                if not self.helper(target):
                    call = target
            elif re.fullmatch(r"e\w\w", i.op_str) and slot.get(i.op_str, 0) > 0x100:
                call = self.slot(cls, slot[i.op_str])
        if not call:
            return at, None, len(code), "in exec"
        size = self.code(call)
        plain = [i for i in size if i.mnemonic not in ("push", "pop", "nop")]
        if plain and plain[0].mnemonic == "ret":
            return at, call, 1, "empty"
        if len(plain) == 2 and plain[1].mnemonic == "ret":
            return at, call, 2, "constant " + plain[0].op_str
        return at, call, len(size), ""

    COMMON = None

    def helper(self, target):
        """A function that a tenth of all exec functions call only helps to take arguments."""
        if Pc.COMMON is None:
            count = collections.Counter()
            for a in self.exec.values():
                count.update({int(i.op_str, 16) for i in self.code(a) if i.mnemonic == "call" and i.op_str.startswith("0x")})
            Pc.COMMON = {t for t, n in count.items() if n > 40}
        return target in Pc.COMMON

    def slot(self, cls, offset):
        try:
            c, _ = self.layout.of(cls)
            return struct.unpack("<I", self.image.read(c["vtable"] + offset, 4))[0]
        except Exception:
            return None


GROUPS = (("mp", re.compile(r"^(TdMP|TdPursuitHUD|TdTeam|TdPursuitG|Admin\b|AccessControl|TdBag)|^GameMessage")),
          ("menu", re.compile(r"^(UI|TdUI|GameUI|TdMenu|TdOnline|TdOfflineGhost|TdGhostStorage|OnlineP|TdMainMenu|TdTimeTrial\w*Stats)|TabPage")),
          ("cheat", re.compile(r"Cheat|DebugCamera|^TdDebug")),
          ("net", re.compile(r"\.(Server|Client(?!Play|Fade|Stop|Set|Ignore)|Replicat|GameInfo\.\w*(Travel|Login|Server))|^OnlineGame|^GameInfo\.\w*(Travel|Login|Server)|NetId")),
          ("debug", re.compile(r"Debug|DrawLOI|^HUD\.Draw|DrawPath|AddSpecialOutput")))


def whose(callers):
    kinds = {next((k for k, r in GROUPS if r.search(c.split(".", 1)[-1])), "play") for c in callers}
    return "play" if "play" in kinds or not kinds else "+".join(sorted(kinds))


def reached(nodes, edges):
    """The functions that a chain of calls can start, for one chapter."""
    seen = {n for n, k in nodes.items() if k in "SE"}
    todo = list(seen)
    while todo:
        for target in edges.get(todo.pop(), ()):
            if target in nodes and target not in seen:
                seen.add(target)
                todo.append(target)
    return seen


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for name in ("calls", "program", "exe", "classes"):
        p.add_argument(name)
    p.add_argument("--all", type=Path, help="write every native with its kind here")
    a = p.parse_args()
    ours, source, pc, story = our_functions(a.program), bodies(), Pc(a.exe, a.classes), story_table()
    nodes, edges, calls = (collections.defaultdict(dict) for _ in range(3))
    for line in open(a.calls, encoding="utf-8"):
        c = line.rstrip("\n").split("\t")
        if c[0] == "node":
            nodes[c[1]][c[2]] = c[3]
        elif c[0] == "name":
            edges[c[1]].setdefault(c[2], set()).add(c[3])
        elif c[0] == "call" and c[6] == "script":
            edges[c[1]].setdefault(c[2], set()).add(c[3])
        elif c[0] == "call":
            calls[c[3]].setdefault(c[6], []).append((c[1], c[2], int(c[4]), c[5]))
    live = {ch: reached(nodes[ch], edges[ch]) for ch in nodes}
    head = ("native\tours is\twhose\tPC exec\tPC function\tPC instructions\tchapters\tcall places\tof them reached\treceiver unknown\t"
            "callers (reached first)\tour function\tthe PC body")
    rows = []
    for path, by in calls.items():
        (offset, list_), = by.items()
        _, cls, name = (path.split(".") + ["", ""])[:3]
        where, kind = "", "none"
        if path in story and source.get(story[path]):
            where, kind = source[story[path]][0][0], kind_of(*source[story[path]][0][1:])
        elif offset != "none":
            symbols = ours.get(int(offset), [])
            found = [b for s in symbols for m in [re.search(r"(\w+)(?:<.*>)?\((?:amr::)?Vm&", s)] if m for b in source.get(m[1], [])]
            where = found[0][0] if found else (symbols[0] if symbols else "?")
            kind = kind_of(*found[0][1:]) if found else "unknown"
            # Arithmetic and text need nothing but their arguments.
            if path.startswith("Core.") and kind in ("empty", "fixed", "unknown"):
                kind = "real"
        count, chapters = {}, set()  # caller to places, whether something reaches it, whether the receiver is known
        for ch, caller, n, how in list_:
            on = caller in live[ch]
            old = count.get(caller, (0, False, False))
            count[caller] = (n, old[1] or on, old[2] or how != "any")
            if on and how != "any":
                chapters.add(ch)
        sure = {c: v for c, v in count.items() if v[1] and v[2]}
        order = sorted(count.items(), key=lambda x: (not (x[1][1] and x[1][2]), -x[1][0], x[0]))
        cell = "; ".join(f"{c.split('.', 1)[-1]} x{v[0]}{'' if v[1] else ' (not reached)'}{'' if v[2] else ' (?)'}" for c, v in order[:8])
        exec_at, method, size, what = pc.body(cls, name)
        rows.append((path, kind, whose(sure or {c: 0 for c, v in count.items() if v[2]} or count), f"0x{exec_at:08x}" if exec_at else "", f"0x{method:08x}" if method else "", size,
                     " ".join(c[2:].lstrip("0") or "0" for c in sorted(chapters)), sum(v[0] for v in count.values() if v[2]), sum(v[0] for v in sure.values()),
                     sum(v[0] for v in count.values() if not v[2]), cell + (f"; and {len(order) - 8} more" if len(order) > 8 else ""), where, what))
    rows.sort(key=lambda r: (["none", "empty", "fixed", "note", "unknown", "real"].index(r[1]), not r[8], ["play"].count(r[2]) == 0, r[2], -len(r[6].split()), r[0]))
    if a.all:
        a.all.write_text(head + "\n" + "".join("\t".join(map(str, r)) + "\n" for r in rows), encoding="utf-8")
    print(head)
    for r in rows:
        if r[1] == "real" or (r[1] == "empty" and r[12] == "empty"):
            continue
        print("\t".join(map(str, r)))
    print(collections.Counter(r[1] for r in rows), file=sys.stderr)


if __name__ == "__main__":
    main()
