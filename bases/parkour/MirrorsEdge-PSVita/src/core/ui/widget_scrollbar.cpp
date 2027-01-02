// The scroll bar of a list: UIScrollbar with its three buttons. The console has no mouse, so nothing drags it.
#include "core/ui/widget_list.h"
#include "core/ui/widget_objects.h"
#include "core/ui/widget_values.h"

namespace amr::ui {
namespace {

Runtime* running = nullptr;

float& real(Object* o, const char* name) {
    return *reinterpret_cast<float*>(const_cast<uint8_t*>(apt::property(o, name).data));
}
Object* part(Runtime& r, Object* bar, const char* name) { return r.world.get_object(bar, name); }
float place(Runtime& r, Object* o, Face face) { return get_position(r, o, face, Scale::PixelViewport); }
float pixels(Runtime& r, Object* bar, const char* name) { return extent_pixels(r, bar, apt::property(bar, name)); }

// The room between the two buttons, 0x00c75af0.
struct Zone {
    float start = 0.f, end = 0.f;
};
Zone zone_of(Runtime& r, Object* bar) {
    auto *less = part(r, bar, "DecrementButton"), *more = part(r, bar, "IncrementButton");
    return less && more ? Zone{place(r, less, Bottom), place(r, more, Top)} : Zone{};
}

// 0x00c76180
void size_marker(Runtime& r, Object* bar) {
    auto* marker = part(r, bar, "MarkerButton");
    if (!marker || active_state(marker, r.impl().types.pressed, 0)) return;
    const auto zone = zone_of(r, bar);
    const float length = marker_length(zone.start, zone.end, real(bar, "MarkerSizePercent"), pixels(r, bar, "MinimumMarkerSize"));
    if (get_position(r, marker, Bottom, Scale::PixelOwner) != length) change_face(r, marker, length, Bottom, Scale::PixelOwner);
}
// 0x00c760c0
void place_marker(Runtime& r, Object* bar) {
    auto* marker = part(r, bar, "MarkerButton");
    if (!marker) return;
    const auto zone = zone_of(r, bar);
    const float length = get_position(r, marker, Bottom, Scale::PixelOwner);
    change_face(r, marker, marker_place(zone.start, zone.end, length, real(bar, "MarkerPosPercent"), place(r, bar, Top)), Top,
                Scale::PixelOwner);
}
// 0x00c76310
void set_nudge(Runtime& r, Object* bar) {
    const auto zone = zone_of(r, bar);
    if (const float nudge = marker_nudge(zone.start, zone.end, real(bar, "NudgePercent")); nudge != 0.f) real(bar, "NudgeValue") = nudge;
}
// 0x00c5bfe0: the marker is placed with the next pass over the positions.
void later(Runtime& r, Object* bar) {
    r.world.set_bool(bar, "bInitializeMarker", true);
    r.request(bar, Runtime::Positions);
}

// 0x00c76510. The bar stands at the right side of its list, its buttons at its two ends.
void dock_parts(Runtime& r, Object* bar) {
    auto *list = parent_of(r, bar), *less = part(r, bar, "DecrementButton"), *more = part(r, bar, "IncrementButton");
    if (!list || !less || !more) return;
    const float wide = pixels(r, bar, "BarWidth"), tall = pixels(r, bar, "ButtonsExtent");
    const struct {
        Object *what, *to;
        Face face, target;
        float padding;
    } docks[] = {{bar, list, Left, Right, -wide},
                 {bar, list, Top, Top, 0.f},
                 {bar, list, Right, Right, 0.f},
                 {bar, list, Bottom, Bottom, r.world.get_bool(bar, "bAddCornerPadding") ? -wide : -0.f},
                 {less, bar, Left, Left, 0.f},
                 {less, bar, Top, Top, 0.f},
                 {less, bar, Right, Right, 0.f},
                 {less, bar, Bottom, Top, tall},
                 {more, bar, Left, Left, 0.f},
                 {more, bar, Top, Bottom, -tall},
                 {more, bar, Right, Right, 0.f},
                 {more, bar, Bottom, Bottom, 0.f}};
    for (const auto& d : docks) {
        const auto& now = dock_of(r, d.what);
        if (now.target_face[d.face] == d.target && now.target[d.face] == d.to && now.padding[d.face] == d.padding) continue;
        set_dock_parameters(r, d.what, d.face, d.to, d.target, d.padding);
    }
}

template <class F>
F above(Runtime& r, F WidgetOps::*step) {
    const auto& tables = r.impl().widget_tables;
    for (const char* path : {"Engine.UIObject", "Engine.UIScreenObject"})
        if (const auto it = tables.find(path); it != tables.end() && it->second.*step) return it->second.*step;
    return nullptr;
}

// 0x00c846d0. The parts are in every scene that has a bar. Their pictures come from the styles of the bar (0x00c82330).
void initialize(Runtime& r, Object* o, Object* scene, Object* owner) {
    const char* const parts[][2] = {{"IncrementButton", "IncrementStyle"}, {"DecrementButton", "DecrementStyle"},
                                    {"MarkerButton", "MarkerStyle"}};
    for (const auto& [name, style] : parts) {
        auto* button = part(r, o, name);
        auto* image = button ? part(r, button, "BackgroundImageComponent") : nullptr;
        const auto from = apt::property(o, style), to = image ? apt::property(image, "ImageStyle") : apt::Value{};
        if (from.data && to.data) std::memcpy(const_cast<uint8_t*>(to.data), from.data, size_t(from.property->elem_size));
    }
    if (const auto up = above(r, &WidgetOps::initialize)) up(r, o, scene, owner);
}
// 0x00c789a0
void pre_render(Runtime& r, Object* o) {
    dock_parts(r, o);
    if (const auto up = above(r, &WidgetOps::pre_render)) up(r, o);
}
// 0x00c76480
void resolve(Runtime& r, Object* o, Face face) {
    if (const auto up = above(r, &WidgetOps::resolve_face)) up(r, o, face);
    const auto* resolved = dock_of(r, o).resolved;
    if (!r.world.get_bool(o, "bInitializeMarker") || !resolved[Left] || !resolved[Top] || !resolved[Right] || !resolved[Bottom]) return;
    size_marker(r, o);
    place_marker(r, o);
    set_nudge(r, o);
    r.world.set_bool(o, "bInitializeMarker", false);
}
// 0x00c5bed0
void render(Runtime& r, Object* o, DrawList& out) {
    if (auto* back = part(r, o, "BackgroundImageComponent")) draw_image(r, back, widget_box(bounds_of(r, o)), out.alpha, out);
}

// 0x00c76080
void GetMarkerButtonPosition(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    auto* marker = part(*running, self, "MarkerButton");
    if (out) put_float(out, marker ? place(*running, marker, Top) : 0.f);
}

}  // namespace

bool scrollbar_shown(Runtime& r, Object* bar) { return bar && !r.world.get_bool(bar, "bHidden"); }
float scrollbar_width(Runtime& r, Object* bar) { return pixels(r, bar, "BarWidth"); }  // 0x00c56e00

// 0x00c868e0
void scrollbar_marker(Runtime& r, Object* bar, int32_t count, int32_t visible, int32_t top) {
    const int32_t over = count - visible;
    if (bar && scroll_part(real(bar, "MarkerPosPercent"), over < 1 || visible < 1 ? 0.f : float(top) / float(over))) later(r, bar);
}
// 0x00c88120
void scrollbar_fit(Runtime& r, Object* bar, Object* list, bool wanted, int32_t count, int32_t visible, int32_t top) {
    if (!bar) return;
    const bool more = wanted && count - visible >= 1;
    set_dock_parameters(r, bar, Top, list, Top, dock_of(r, bar).padding[Top]);
    if (scroll_part(real(bar, "MarkerSizePercent"), more ? float(visible) / float(count) : 1.f)) later(r, bar);
    if (!more && scroll_part(real(bar, "NudgePercent"), 0.f)) later(r, bar);
    event_call(r, bar, "SetVisibility", {more});
    if (more) {
        if (scroll_part(real(bar, "NudgePercent"), 1.f / float(count))) later(r, bar);
        r.world.set_bool(bar, "bAddCornerPadding", false);
    }
    scrollbar_marker(r, bar, count, visible, top);
}

void add_scrollbars(Runtime& r) {
    running = &r;
    WidgetOps bar;
    bar.initialize = initialize;
    bar.pre_render = pre_render;
    bar.resolve_face = resolve;
    bar.render = render;
    widget_class(r, "Engine.UIScrollbar", bar);
    r.vm.register_native("Engine.UIScrollbar.GetMarkerButtonPosition", GetMarkerButtonPosition);
}

}  // namespace amr::ui
