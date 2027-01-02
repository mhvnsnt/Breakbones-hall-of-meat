// The page of the pad. The game draws the pad of the PlayStation 3 and writes the action beside each of its
// buttons (TdUIScene_ControlsSettings.SetControllerButtonLabel). This console has another pad: the drawing is
// hidden, and the same labels make a list, "button: action", with the buttons that really do the actions.
#include "core/ui/base.h"
#include "core/ui/data.h"
#include "core/ui/widget_style.h"

namespace amr::ui {
namespace {

// The rows, from the top. The scene has twelve labels and thirteen actions: no label of the game shows the
// weapon zoom, so it is a second line under the time button, its neighbour on the arrows.
const std::string kLabel = "ControllerLabel_";
struct Row { const char* command; int line, lines = 1; };
const Row kRows[] = {{"GBA_Move_Gamepad", 0}, {"GBA_Look_Gamepad", 1}, {"GBA_Strafe_Gamepad", 0},
                     {"GBA_Turn_Gamepad", 1}, {"GBA_Jump", 2}, {"GBA_Crouch", 3}, {"GBA_Use", 4}, {"GBA_Fire", 5}, {"GBA_SwitchWeapon", 6},
                     {"GBA_LookAt", 7}, {"GBA_LookBehind", 8}, {"GBA_ReactionTime", 9, 2}, {"GBA_InGameMenu", 11},
                     {"GBA_Pause", 12}};
constexpr int kLines = 13;
constexpr float kTop = .04f;  // of the panel: the description of the option is above

std::string friendly(const apt::Value& keys, const char* command) {
    for (int32_t i = 0; i < keys.array().num; ++i)
        if (auto* key = keys.element(i).object(); key && same_text(get_text(key, "Command"), command))
            return get_text(key, "FriendlyName");
    return {};
}

void place(Runtime& rt, Object* label, const Row& row) {
    const float step = (1.f - kTop) / kLines;
    // Left and top from the corner of the panel, then the width and the height.
    const float at[FaceCount] = {.02f, kTop + float(row.line) * step, .98f, float(row.lines) * step};
    for (const Face face : {Face::Left, Face::Top, Face::Right, Face::Bottom}) {
        set_dock_parameters(rt, label, face, nullptr, FaceCount, 0.f);  // the drawing held them
        position_of(rt, label).scale[face] = Scale::PercentOwner;
        set_position(rt, label, at[face], face, Scale::PercentOwner);
    }
    const auto style = apt::property(apt::property(label, "StringRenderComponent").object(), "TextStyleCustomization");
    if (!style.data) return;
    auto& own = *reinterpret_cast<TextOverride*>(const_cast<uint8_t*>(style.data));
    own.align[0] = own.align[1] = 0;  // left and top
    own.set |= 4;
}

// The row of a label that shows this text, or -1. In Japanese an action of a stick and one of a button have the
// same word, so the label counts too.
int row_of(const apt::Value& keys, const std::string& label, const std::string& shown) {
    const bool stick = label == kLabel + "LeftY" || label == kLabel + "RightY";
    for (int i = 0; i < int(sizeof kRows / sizeof *kRows); ++i) {
        if ((kRows[i].line < 2) != stick) continue;
        const std::string action = friendly(keys, kRows[i].command);
        const size_t at = action.empty() ? std::string::npos : shown.find(": " + action);
        const size_t end = at + 2 + action.size();
        if (at != std::string::npos && (end == shown.size() || shown[end] == '\n')) return i;
    }
    return -1;
}

}  // namespace

void pad_page_shown(Runtime& rt, Object* widget) {
    const auto keys = apt::property(scene_of(rt, widget), "KeyData");
    if (!keys.data) return;
    if (names().str(widget->name) == "ControllerImage") rt.world.set_bool(widget, "bHidden", true);
    if (names().str(widget->name).compare(0, kLabel.size(), kLabel) == 0) {
        const auto markup = apt::property(widget, "DataSource").field("MarkupString");
        const int row = row_of(keys, names().str(widget->name), str_get(markup.as<ScriptArray>(PropKind::Str)));
        if (row >= 0) place(rt, widget, kRows[row]);
    }
    for (int32_t i = 0; i < children_of(rt, widget).num; ++i)
        if (auto* child = child_of(rt, widget, i)) pad_page_shown(rt, child);
}

std::string pad_label(Runtime& rt, Object* label, const std::string& text) {
    const std::string name = names().str(label->name);
    if (name.compare(0, kLabel.size(), kLabel) != 0 || text.empty() || text.front() == '<') return text;
    const auto keys = apt::property(scene_of(rt, label), "KeyData");
    if (!keys.data) return text;
    const std::string key = name.substr(kLabel.size());
    const int at = row_of(keys, name, ": " + text);
    if (at < 0) return text;
    const Row& row = kRows[at];
    // The types that move the jump to the right shoulder of the game's pad swap L and R here.
    const bool swapped = key.compare(0, 5, "Right") == 0;
    const std::string button = button_text(rt, "XboxTypeS_" + key, row.command, swapped);
    if (button.empty()) return text;
    std::string shown = button + ": " + text;
    if (row.lines == 2)
        shown += "\n" + button_text(rt, {}, "GBA_ZoomWeapon", swapped) + ": " + friendly(keys, "GBA_ZoomWeapon");
    place(rt, label, row);  // another type; the first time the scene has no size yet, and pad_page_shown does it
    return shown;
}

}  // namespace amr::ui
