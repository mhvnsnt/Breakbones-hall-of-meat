"""Check GXM drains and direct calls in the Release ARM submission code.

Set ME_RENDER_OBJECTS to the me_vita object directory ending in src/vita.
The host suite can run without the cross compiler or a console build.
"""
import os
from pathlib import Path
import re
import subprocess
import unittest


def calls(path, pattern=r"\bsceGxmFinish\b"):
    report = subprocess.check_output(["arm-vita-eabi-objdump", "-r", path], text=True)
    records = {}
    section = None
    for line in report.splitlines():
        if line.startswith("RELOCATION RECORDS"):
            section = None
            name = re.search(r"\[\.text\..*?Renderer\d+(\w+?)E", line)
            if name:
                section = records.setdefault(name[1], [])
        elif section is not None and re.search(pattern, line):
            section.append(line)
    return records


@unittest.skipUnless(os.getenv("ME_RENDER_OBJECTS"), "needs the me_vita ARM objects")
class PostWaits(unittest.TestCase):
    def test_draw_frame_has_no_direct_allocator_or_fopen_calls(self):
        # ARM EABI operator new/new[], including the nothrow overloads.
        # Vector growth and allocations inside callees need a runtime probe.
        pattern = (r"\bR_ARM_(?:THM_)?(?:CALL|JUMP24)\s+"
                   r"(?:_Zn[aw]\w*|malloc|calloc|realloc|aligned_alloc|memalign|fopen)\b")
        root = Path(os.environ["ME_RENDER_OBJECTS"])
        self.assertEqual(calls(root / "render.cpp.obj", pattern)["draw_frame"], [])

    def test_only_shared_resources_wait(self):
        root = Path(os.environ["ME_RENDER_OBJECTS"])
        render = calls(root / "render.cpp.obj")
        light = calls(root / "render_light.cpp.obj")
        self.assertEqual(len(render["wait_previous_frame"]), 1)
        for obj, method in [(render, "draw_frame"), (render, "upload_post_lut"), (light, "prepare_light")]:
            with self.subTest(method=method):
                self.assertEqual(obj[method], [])


if __name__ == "__main__":
    unittest.main()
