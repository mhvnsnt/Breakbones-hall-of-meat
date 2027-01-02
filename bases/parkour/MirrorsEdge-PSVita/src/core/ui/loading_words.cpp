#include "core/ui/loading_words.h"

#include <algorithm>

#include "core/ui/data.h"
#include "core/ui/widget_objects.h"
#include "core/world.h"

namespace amr::ui {
namespace {

std::vector<Overlay> given;  // since the script began

void add(Vm& vm, Frame& f, bool wrapped) {
    Overlay one;
    one.font = vm.get_object(f);
    one.text = vm.get_str(f);
    one.x = vm.get_float(f), one.y = vm.get_float(f);
    one.scale[0] = vm.get_float(f), one.scale[1] = vm.get_float(f);
    if (wrapped) one.width = vm.get_float(f);
    else one.centered = vm.get_bool(f);
    float color[4] = {};
    vm.get_struct(f, color, sizeof color);
    if (vm.last_parm_given()) std::copy(color, color + 4, one.color);
    vm.finish(f);
    given.push_back(std::move(one));
}
void AddOverlay(Vm& vm, Frame& f, Object*, uint8_t*) { add(vm, f, false); }        // 0x00b09cd0
void AddOverlayWrapped(Vm& vm, Frame& f, Object*, uint8_t*) { add(vm, f, true); }  // 0x00b09f50
void RemoveAllOverlays(Vm& vm, Frame& f, Object*, uint8_t*) {                      // 0x00afd500
    vm.finish(f);
    given.clear();
}

}  // namespace

void add_overlays(Runtime& r) {
    r.vm.register_native("Engine.Engine.AddOverlay", AddOverlay);
    r.vm.register_native("Engine.Engine.AddOverlayWrapped", AddOverlayWrapped);
    r.vm.register_native("Engine.Engine.RemoveAllOverlays", RemoveAllOverlays);
}

void place_overlays(Runtime& r, const std::vector<Overlay>& overlays, LoadingWords& out) {
    DrawList list;
    const float wide = r.viewport()[0], tall = r.viewport()[1];
    for (const auto& one : overlays) {
        const float x = float(int(one.x * wide)), y = float(int(one.y * tall));
        if (one.centered) {  // no script of the game asks for it
            r.vm.log().push_back("interface: a text of a load in the middle is not drawn");
            continue;
        }
        if (one.width >= 0.f) draw_paragraph(r, one.font, one.text, x, y, float(int(wide * one.width)), one.color, list);
        else draw_line(r, one.font, one.text, x, y, true, one.color, 1.f, list, one.scale[0] / one.scale[1], tall * one.scale[1]);
    }
    for (const auto& q : list.quads) {
        const auto path = q.texture->path();
        auto page = std::find(out.pages.begin(), out.pages.end(), path);
        if (page == out.pages.end()) page = out.pages.insert(page, path);
        LoadingWords::Letter c;
        c.page = uint16_t(page - out.pages.begin());
        c.x = q.x[0], c.y = q.y[0], c.w = q.x[1] - q.x[0], c.h = q.y[2] - q.y[0];
        c.u0 = q.u0, c.v0 = q.v0, c.u1 = q.u1, c.v1 = q.v1;
        std::copy(q.color, q.color + 4, c.color);
        out.letters.push_back(c);
    }
}

LoadingWords loading_words(Runtime& r, const std::string& film, const std::string& map) {
    LoadingWords out;
    auto* type = r.world.linker().find_class("TdGame.TdGameEngine");
    if (!type) return out;
    if (r.impl().scene_wanted) r.impl().scene_wanted();  // the fonts may be away
    auto*& engine = r.impl().loading_engine;
    if (!engine) engine = r.vm.new_object(type, nullptr, names().make("LoadingEngine"));
    set_text(engine, "LoadMapMovie", film);
    set_text(engine, "TransitionDescription", map);
    given.clear();
    if (!r.world.event(engine, "OnLoadLevel")) r.vm.log().push_back("interface: OnLoadLevel did not run");
    place_overlays(r, given, out);
    given.clear();
    return out;
}

}  // namespace amr::ui
