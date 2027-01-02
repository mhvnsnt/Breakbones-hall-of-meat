"""What our own source says about itself: native functions and how much each one does.

A native that only reads its parameters is the usual silent replacement: script calls it, gets a
plausible answer, and nothing happens. The classes here are found by reading the C++ bodies, so a
new empty native appears in the list without anybody writing it down.
"""
import re
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PATH = r"\w+\.\w+\.\w+"
ENTRY = re.compile(rf'(?:\{{|NATIVE_CASE\(|register_native\()\s*"({PATH})"\s*,\s*([\w:]+)')
# Calls that read the parameters or end the call. A body with nothing else has no effect.
READS = re.compile(
    r"\b(?:vm\s*\.\s*(?:get_\w+|last_parm_given|skip_parms|finish_parms|end_parms|world|log|linker)|W|log_once|note_once|"
    r"std::\w+|ret_\w+|set_result|return_\w+|static_cast|reinterpret_cast|sizeof|memcpy|memset|assert)\s*(?:<[^<>;]*>)?\s*\(")
CALL = re.compile(r"\b([A-Za-z_][\w:]*)\s*(?:<[^<>;(){}]*>)?\s*\(")
WORDS = {"if", "for", "while", "switch", "return", "sizeof", "catch", "defined", "alignof", "decltype", "void", "bool",
         "int", "float", "double", "char", "uint8_t", "int32_t", "size_t"}
LOG = re.compile(r'\b(?:log_once|note_once|stop)\s*\(([^;]*);', re.S)
TEXT = re.compile(r'"((?:[^"\\]|\\.)*)"')


@dataclass
class Native:
    path: str
    body: str        # name of the C++ function
    file: str
    line: int
    state: str       # empty, constant, logged, works
    note: str        # what the source logs or says about it


def files(*parts):
    for part in parts:
        for path in sorted((ROOT / part).rglob("*")):
            if path.suffix in (".cpp", ".h", ".inl", ".py", ".cg"):
                yield path


def block(text, start):
    """The text of a brace block that opens at or after start, comments and strings respected."""
    depth, at, begin = 0, text.find("{", start), None
    begin = at
    while 0 <= at < len(text):
        c = text[at]
        if text.startswith("//", at):
            at = text.find("\n", at)
            if at < 0:
                break
        elif text.startswith("/*", at):
            at = text.find("*/", at) + 1
        elif c == '"':
            at += 1
            while text[at] != '"':
                at += 2 if text[at] == "\\" else 1
        elif c == "'" and not text[at - 1].isalnum():
            at += 1
            while text[at] != "'":
                at += 2 if text[at] == "\\" else 1
        elif c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
            if not depth:
                return text[begin:at + 1]
        at += 1
    return ""


def classify(body):
    """empty: no effect at all. constant: answers without looking at the world. logged: says that it is short."""
    code = re.sub(r"//[^\n]*|/\*.*?\*/", "", body, flags=re.S)
    notes = " ".join("".join(TEXT.findall(call)) for call in LOG.findall(code))
    bare = LOG.sub(";", code)
    calls = {name for name in CALL.findall(READS.sub("", bare)) if name.split("::")[-1] not in WORDS}
    helpers = {c for c in calls if not re.match(r"(vm|ret|result|out|std|names|Name|Vec3|Rotator|FVector)", c)}
    writes = re.search(r"\b(?:set_|write|->\s*\w+\s*=|\]\s*=|push_back|insert|erase|emplace)", bare)
    uses_self = re.search(r"\b(?:self|obj|o|w|world)\s*(?:->|\.|,|\))", bare)
    if not helpers and not writes and not uses_self:
        answers = re.search(r"(?:ret\w*|result|out)\b[^;]*=|ret_\w+\(", bare)
        return ("constant" if answers else "empty"), notes
    return ("logged" if notes else "works"), notes


def natives():
    """Every native that the runtime registers, later registrations last."""
    out = {}
    for path in files("src/core", "src/vita"):
        text = path.read_text(encoding="utf-8", errors="replace")
        entries = list(ENTRY.finditer(text))
        if not entries:
            continue
        bodies = {}
        for entry in entries:
            name = entry.group(2).split("::")[-1]
            if name not in bodies:
                found = None
                for m in re.finditer(rf"\b{re.escape(name)}\s*\(\s*Vm\s*&", text):
                    tail = text[m.end():m.end() + 300]
                    if ";" in tail.split("{", 1)[0]:
                        continue
                    found = block(text, m.end())
                    break
                bodies[name] = found
            body = bodies[name]
            state, note = classify(body) if body else ("elsewhere", "")
            line = text.count("\n", 0, entry.start()) + 1
            out[entry.group(1)] = Native(entry.group(1), name, path.relative_to(ROOT).as_posix(), line, state, note)
    return out


if __name__ == "__main__":
    from collections import Counter
    found = natives()
    print(Counter(n.state for n in found.values()))
    for n in found.values():
        if n.state in ("empty", "constant", "elsewhere") and not n.path.startswith(("AliceGame", "GFxUI", "Kynapse")):
            print(n.state, n.path, n.body, f"{n.file}:{n.line}", n.note[:120], sep="\t")
