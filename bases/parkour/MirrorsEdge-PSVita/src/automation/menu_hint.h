#pragma once
// A route does not know the windows that a level opens. Its player reads them for a while and closes them with the button
// that they show, on the console and on the host.
#include <cstdint>

#include "core/me_menus.h"
#include "core/ui/ui.h"

namespace amr {
class HintReader {
public:
    static constexpr int kFrames = 30;
    // The button of this frame, for MeMenus::keys.
    uint32_t button(MeMenus& menus) {
        const auto scenes = apt::property(menus.runtime().client, "ActiveScenes").array();
        auto* top = scenes.num ? static_cast<Object**>(scenes.data)[scenes.num - 1] : nullptr;
        // The credits outlast the route. Leave them like a player and let
        // their script issue the map order that completes the last step.
        uint32_t key = 0;
        if (top && apt::is_a(top, "TdUIScene_TdCredits")) key = MeMenuPad::Circle;
        else if (top && menus.hint_open()) key = MeMenuPad::Cross;
        if (key != key_) frames_ = 0;
        key_ = key;
        if (!key || ++frames_ < kFrames) return 0;
        frames_ = 0;
        return key;
    }

private:
    uint32_t key_ = 0;
    int frames_ = 0;
};
}  // namespace amr
