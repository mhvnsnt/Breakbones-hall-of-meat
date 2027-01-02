#pragma once
// What the scenes of the PC say, for a player that is a program: a lesson of the training is one of them when the real
// menus are in use, and our own HUD stays empty.
#include <string>
#include <vector>

#include "core/me_hud.h"
#include "core/me_menus.h"
#include "core/ui/widget_objects.h"

namespace amr::scene_eyes {

inline std::vector<Object*> scenes(MeMenus& menus) {
    const auto list = apt::property(menus.runtime().client, "ActiveScenes").array();
    auto** first = static_cast<Object**>(list.data);
    return {first, first + list.num};
}

// The open scene of this class nearest to the top.
inline Object* find(MeMenus& menus, const char* type) {
    Object* found = nullptr;
    for (auto* scene : scenes(menus))
        if (scene && apt::is_a(scene, type)) found = scene;
    return found;
}

// The markup of a text with the marks that a route knows, "[L]" for <StringAliasBindings:GBA_Jump>. A text has a mark for
// each key of a gesture, and our HUD shows the same button once: so do these.
inline std::string marks(const std::string& text, MeHudLanguage language) {
    std::string out, last;
    for (size_t i = 0; i < text.size();) {
        if (text.compare(i, 12, "<StringAlias") == 0) {
            const auto from = text.find(':', i), end = text.find('>', i);
            if (from < end && end != std::string::npos) {
                const auto mark = MeHud::button(text.substr(from + 1, end - from - 1), language);
                if (mark != last) out += mark;
                last = mark;
                i = end + 1;
                continue;
            }
        }
        if (text[i] != ' ') last.clear();
        if (text[i] != ' ' || out.empty() || out.back() != ' ') out += text[i];
        ++i;
    }
    return out;
}

// The lesson on the screen, empty when there is none.
inline std::string lesson(MeMenus& menus, MeHudLanguage language) {
    auto* scene = find(menus, "TdUIScene_TutorialHUDMessage");
    auto* label = scene ? apt::property(scene, "MessageText").object() : nullptr;
    auto* words = label ? apt::property(label, "StringRenderComponent").object() : nullptr;
    return words ? marks(ui::text_of(menus.runtime(), words, false), language) : std::string();
}

}  // namespace amr::scene_eyes
