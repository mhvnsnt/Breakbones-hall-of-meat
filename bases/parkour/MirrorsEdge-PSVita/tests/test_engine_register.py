import contextlib
import io
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import engine_register

ENTRY = """---
title: {title}
kind: {kind}
scope: {scope}            # a comment
status: {status}
commits: [{commits}]
files: [{files}]
games: [Mirror's Edge]
---
## Problem
Slow doors. They showed on the roof.
## Cause
A search.
## Change
A table.
## Why it is safe
It is cleared on unload.
## Proof
`make test`, pass.
{gain}## Limits and reuse
None.
"""
GAIN = "## Gain\n| Host | Vita |\n|---|---|\n| 2 ms | not measured |\n"


class EngineRegister(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.git("init", "-q")
        self.git("config", "user.name", "Test")
        self.git("config", "user.email", "test@example.invalid")
        self.git("config", "core.autocrlf", "false")
        self.base = self.commit("Start", {"src/core/door.cpp": "0"})

    def git(self, *args):
        return subprocess.run(["git", "-C", str(self.root), *args], check=True, capture_output=True,
                              text=True).stdout.strip()

    def write(self, files):
        for name, text in files.items():
            path = self.root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding="utf-8", newline="\n")

    def commit(self, message, files):
        self.write(files)
        self.git("add", "-A")
        self.git("commit", "-qm", message)
        return self.git("rev-parse", "HEAD")

    def entry(self, name="perf-doors.md", **change):
        values = {"title": "Door table", "kind": "perf", "scope": "engine", "status": "host-proven",
                  "commits": self.base[:8], "files": "src/core/door.cpp", "gain": GAIN, **change}
        self.write({"docs/engine/" + name: ENTRY.format(**values)})

    def run_tool(self, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = engine_register.main(list(args), self.root)
        return code, out.getvalue()

    def assert_red(self, expected, *args):
        code, text = self.run_tool(*args)
        self.assertEqual(code, 1, text)
        self.assertIn(expected, text)

    def assert_green(self, *args):
        code, text = self.run_tool(*args)
        self.assertEqual(code, 0, text)

    def test_index_groups_by_kind_and_puts_the_engine_first(self):
        self.entry()
        self.entry("perf-a-game-thing.md", title="A game thing", scope="game")
        self.entry("rule-doors.md", title="Doors open", kind="rule", gain="")
        self.assert_green()
        text = (self.root / "docs/engine/README.md").read_text(encoding="utf-8")
        self.assertIn("| [Door table](perf-doors.md) | engine | host-proven | Slow doors. |", text)
        self.assertLess(text.index("perf-doors.md"), text.index("perf-a-game-thing.md"))
        self.assertLess(text.index("perf-a-game-thing.md"), text.index("rule-doors.md"))

    def test_index_starts_with_what_to_read_first(self):
        self.entry()
        self.entry("rule-begin-play-per-level.md", title="Begin play", kind="rule", gain="")
        self.assert_green()
        text = (self.root / "docs/engine/README.md").read_text(encoding="utf-8")
        self.assertIn("another UE3 game\n\n1. [Begin play](rule-begin-play-per-level.md)\n\n##", text)

    def test_bad_entries_are_red(self):
        for expected, change in (
                ("scope is 'all'", {"scope": "all"}),
                ("status is 'done'", {"status": "done"}),
                ("does not go with status", {"status": "rejected"}),
                ("file name", {"kind": "rule"}),
                ("no such file: src/core/gone.cpp", {"files": "src/core/gone.cpp"}),
                ("no such commit: 1234567", {"commits": "1234567"}),
                ("commits is empty", {"commits": ""}),
                ("sections are not", {"gain": ""}),
                ("Host and Vita", {"gain": "## Gain\nFaster.\n"}),
                ("section is empty: Gain", {"gain": "## Gain\n"}),
                ("broken link: rule-gone.md", {"gain": GAIN + "[Old](rule-gone.md)\n"})):
            with self.subTest(expected):
                self.entry(**change)
                self.assert_red(expected)
        self.write({"docs/engine/perf-doors.md": "## Problem\nNo front matter.\n"})
        self.assert_red("no front matter")

    def test_old_index_is_red_until_it_is_generated(self):
        self.entry()
        self.assert_red("out of date", "--check", self.base)
        self.assert_green()
        self.assert_green("--check", self.base)
        self.entry(title="Another title")
        self.assert_red("out of date", "--check", self.base)

    def test_engine_commit_needs_an_entry_or_a_reason(self):
        self.entry()
        self.assert_green()
        start = self.commit("Register", {})
        self.commit("Game only", {"src/vita/me_main.cpp": "1", "docs/OTHER.md": "1"})
        self.assert_green("--check", start)
        for path in ("src/core/door.cpp", "src/vita/render.cpp"):
            with self.subTest(path):
                before = self.commit("Before", {"notes.txt": path})
                self.commit("Silent change", {path: "silent"})
                self.assert_red("Silent change: changes " + path, "--check", before)
                before = self.commit("Before", {"notes.txt": path + " again"})
                self.commit("Empty reason\n\nRegister: none,", {path: "empty"})
                self.assert_red("Empty reason", "--check", before)
                before = self.git("rev-parse", "HEAD")
                self.commit("Rename\n\nRegister: none, only a name changes", {path: "named"})
                self.assert_green("--check", before)

    def test_an_entry_can_name_an_earlier_commit(self):
        self.entry()
        self.assert_green()
        start = self.commit("Register", {})
        late = self.commit("Silent change", {"src/core/door.cpp": "2"})
        self.assert_red("Silent change", "--check", start)
        self.entry(commits=late[:8])
        self.assert_green()
        self.commit("Register: name it", {})
        self.assert_green("--check", start)

    def test_engine_commit_with_its_entry_is_green_and_the_index_alone_is_not(self):
        self.entry()
        self.assert_green()
        start = self.commit("Register", {})
        self.entry(title="Door table, twice as large")
        self.assert_green()
        self.commit("Larger table", {"src/core/door.cpp": "2"})
        self.assert_green("--check", start)
        self.commit("Index only", {"src/core/door.cpp": "3", "docs/engine/README.md": "x"})
        self.assert_red("Index only", "--check", start)

    def test_unknown_base_is_red(self):
        self.entry()
        self.assert_green()
        self.assert_red("cannot list the commits", "--check", "no-such-base")


if __name__ == "__main__":
    unittest.main()
