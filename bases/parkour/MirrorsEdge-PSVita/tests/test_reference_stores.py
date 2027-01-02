import contextlib
import io
import os
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

TOOLS = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(TOOLS))
import reference_stores

OBJECTS = "namespace amr { struct Object { unsigned char* props; }; struct Actor : Object {}; }\n"
TYPED = """#include <cstring>
#include "objects.h"
namespace amr {
template <class T> void put(unsigned char* to, T value) { std::memcpy(to, &value, sizeof value); }
void number(Object* o) { put(o->props, 1.f); }
void store(Object* o, Actor* other) {
    put(o->props, other);
    REPORT
}
}
"""
CAST = """void store(Object* o, ScriptArray* list, Object* other) {
    static_cast<Object**>(list->data)[0] = other;
    REPORT
}
"""


class ReferenceStores(unittest.TestCase):
    def setUp(self):
        holder = tempfile.TemporaryDirectory()
        self.addCleanup(holder.cleanup)
        self.root = Path(holder.name).resolve()
        (self.root / "src/core").mkdir(parents=True)
        (self.root / "tools").mkdir()
        (self.root / "build").mkdir()
        shutil.copy(TOOLS / "reference_guard.h", self.root / "tools")

    def run_tool(self, *args):
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            code = reference_stores.main(list(args), self.root)
        return code, output.getvalue()

    def source(self, text, report=""):
        (self.root / "src/core/a.cpp").write_text(text.replace("REPORT", report), encoding="utf-8")

    def test_cast_store_needs_a_report_or_a_reason(self):
        self.source(CAST)
        code, output = self.run_tool()
        self.assertEqual(code, 1)
        self.assertIn("src/core/a.cpp:2", output)
        self.source(CAST, "note_reference(o, other);")
        self.assertEqual(self.run_tool()[0], 0)
        self.source(CAST)
        entry = "a.cpp | 1 | {} | static_cast<Object**>(list->data)[0] = other;\n"
        (self.root / reference_stores.LIST).write_text(entry.format("?"), encoding="utf-8")
        self.assertEqual(self.run_tool()[0], 1)
        (self.root / reference_stores.LIST).write_text(entry.format("same"), encoding="utf-8")
        self.assertEqual(self.run_tool()[0], 0)
        self.source(CAST + CAST)  # the reason covers one site only
        self.assertEqual(self.run_tool()[0], 1)

    @unittest.skipUnless(os.name == "posix" and shutil.which("ninja") and shutil.which("c++"), "needs ninja and a compiler")
    def test_compiler_sees_a_store_through_a_template(self):
        (self.root / "src/core/objects.h").write_text(OBJECTS, encoding="utf-8")
        (self.root / "build/build.ninja").write_text(
            "rule cxx\n  command = c++ -std=c++17 -MD -MT $out -MF $out.d -o $out -c $in\n"
            f"build a.o: cxx {self.root}/src/core/a.cpp\n", encoding="utf-8")
        self.source(TYPED)
        self.assertEqual(self.run_tool()[0], 0)  # the text alone cannot tell
        code, output = self.run_tool(str(self.root / "build"))
        self.assertEqual(code, 1)
        self.assertIn("src/core/a.cpp:4", output)  # the helper, not its use with a float


if __name__ == "__main__":
    unittest.main()
