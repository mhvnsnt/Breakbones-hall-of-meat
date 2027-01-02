// The words over the film of a load. The script TdGameEngine.OnLoadLevel of the player's files says which ones, where, in
// which font and colour; here is what the PC does with its calls. docs/engine/rule-films-while-loading.md
#pragma once

#include <string>
#include <vector>

#include "core/screen_ink.h"

namespace amr {
struct Object;
}
namespace amr::ui {

class Runtime;

// A call of Engine.AddOverlay or AddOverlayWrapped, 0x00ac8ab0.
struct Overlay {
    Object* font = nullptr;
    std::string text;
    float x = 0, y = 0;            // parts of the screen
    float scale[2] = {1, 1};
    bool centered = false;
    float width = -1;               // the part of the width for a text over several lines, less than 0: one line
    float color[4] = {0, 0, 0, 1};  // black unless the script gives one, 0x01f734c0
};

void add_overlays(Runtime& r);  // the natives
// Runs the script for this film and this map, both named as in the settings of the game.
LoadingWords loading_words(Runtime& r, const std::string& film, const std::string& map);
// Where the letters go, 0x00ac6370: the film covers the whole screen.
void place_overlays(Runtime& r, const std::vector<Overlay>& overlays, LoadingWords& out);

}  // namespace amr::ui
