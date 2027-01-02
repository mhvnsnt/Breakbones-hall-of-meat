"""Check the modes of direct Vita file and directory creation, including the updater."""
from pathlib import Path
import re
import unittest

SRC = Path(__file__).resolve().parents[2] / "src"
MODE = "AMR_VITA_FILE_CREATE_MODE"


def vita_source(source):
    # Keep line numbers for diagnostics. Inspect both arms of unrelated feature switches.
    source = re.sub(r"""//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])+'""",
                    lambda m: " " + "\n" * m[0].count("\n"), source, flags=re.S)
    stack = []
    active = True
    for line in source.splitlines():
        directive = re.match(r"\s*#\s*(ifdef|ifndef|if|else|elif|endif)\b(.*)", line)
        if directive:
            op, expr = directive.groups()
            expr = re.sub(r"[()\s]", "", expr)
            if op == "endif":
                active, _ = stack.pop()
            else:
                parent, taken = stack.pop() if op in ("else", "elif") else (active, False)
                known_true = op == "else" or expr in ("1", "__vita__", "defined__vita__")
                known_false = expr in ("0", "!__vita__", "!defined__vita__")
                if op == "ifndef":
                    known_true, known_false = known_false, known_true
                active = parent and not taken and not known_false
                stack.append((parent, taken or known_true))
        yield line if active else ""


def violations(source):
    if "sceIoOpen" not in source and "sceIoMkdir" not in source:
        return
    text = "\n".join(vita_source(source))
    punctuation = re.compile(r"[(),]")
    for call in re.finditer(r"\bsceIo(Open|Mkdir)\s*\(", text):
        # Split only at top-level commas, e.g. path.c_str() can itself be a call.
        args, depth, start = [], 0, call.end()
        for token in punctuation.finditer(text, start):
            if depth == 0 and token[0] in ",)":
                args.append(text[start:token.start()].strip())
                if token[0] == ")":
                    break
                start = token.end()
            elif token[0] == "(":
                depth += 1
            elif token[0] == ")":
                depth -= 1
        if call[1] == "Open":
            if not re.search(r"\bSCE_O_CREAT\b", args[1]):
                continue
            allowed = (MODE,)
        else:
            allowed = ("0777", MODE)
        if args[-1] not in allowed:
            line = text.count("\n", 0, call.start()) + 1
            yield f"{line}: sceIo{call[1]} mode {args[-1]}"


class VitaFileModes(unittest.TestCase):
    def test_creation_modes(self):
        errors = []
        for path in sorted(SRC.rglob("*")):
            if path.suffix.lower() in {".c", ".cpp", ".cc", ".cxx", ".h", ".hpp", ".inl", ".inc"}:
                errors.extend(f"{path.relative_to(SRC.parent).as_posix()}:{issue}"
                              for issue in violations(path.read_text(encoding="utf-8")))
        if errors:
            self.fail("\n".join(errors))

    def test_constant(self):
        header = "\n".join(vita_source((SRC / "core/vita_paths.h").read_text(encoding="utf-8")))
        self.assertEqual(re.findall(rf"(?m)^#define\s+{MODE}\s+(.+)$", header), ["0777"])

    def test_host_branch_and_multiline_calls(self):
        source = """#ifdef __vita__
sceIoOpen(path(a, b), SCE_O_WRONLY |
          SCE_O_CREAT, 0777);
sceIoMkdir(dir, 0700);
sceIoOpen(path, SCE_O_RDONLY, 0);
#ifndef __vita__
sceIoMkdir(dir, 0700);
#endif
#else
sceIoOpen(path, SCE_O_CREAT, 0600);
sceIoMkdir(dir, 0700);
#endif"""
        self.assertEqual(list(violations(source)), ["2: sceIoOpen mode 0777", "4: sceIoMkdir mode 0700"])


if __name__ == "__main__":
    unittest.main()
