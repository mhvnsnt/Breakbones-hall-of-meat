// Draws the list of an interface scene into a picture, on the host only.
#pragma once

#include <string>

#include "core/ui/ui.h"

namespace amr {
// Writes `file` (binary PPM) over a grey ground. `game` is the folder of the PC game, for the textures. A quad whose
// texture cannot be read is drawn in magenta, half through, and named on stderr.
bool write_ui_picture(const ui::DrawList& list, float fade, int width, int height, const std::string& game, const std::string& file,
                      const Linker* linker = nullptr);  // for a level that closed its files
// One line of JSON for each text of the open scenes: what decides it, and where our functions put it. For
// tools/ui_text_bench/scene.py.
bool write_ui_texts(ui::Runtime& runtime, const std::string& file);

}  // namespace amr
