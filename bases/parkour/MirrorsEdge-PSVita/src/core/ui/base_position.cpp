// Where each widget is. A widget keeps its four faces in Position, in one of several units, and may hang a face
// on the face of another widget. The scene sorts the faces so that each comes after the ones it hangs on, then
// resolves them in that order into RenderBounds. The addresses are those of the PC program.
#include "core/ui/base.h"

#include <cmath>
#include <cstring>

namespace amr::ui {
namespace {

constexpr float kSame = 1e-5f;                         // 0x01af7a48
constexpr float kNoViewport[2] = {1024.f, 768.f};      // 0x01a99708, 0x01aa6444
constexpr uint8_t kUndocked = 4;                       // UIFACE_MAX

bool percent(Scale scale) { return scale >= Scale::PercentViewport && scale <= Scale::PercentScene; }

// 0x00c1f790: null stands for the scene.
Object* dock_target(const DockingSet& dock, Face face) {
    return dock.target[face] == dock.owner ? nullptr : dock.target[face];
}

// 0x00c215e0: is the resolved value of this face still good, and the ones it hangs on? Without a widget only
// the mark of the face counts.
bool current(Runtime& r, Object* widget, const Bounds& position, Face face) {
    if (position.invalid[face]) return false;
    if (!widget) return true;
    const auto& dock = dock_of(r, widget);
    const auto on = Face(dock.target_face[face]);
    if (on >= kUndocked) return true;
    if (auto* target = dock_target(dock, face)) return current(r, target, position_of(r, target), on);
    auto* scene = scene_of(r, widget);
    return scene && current(r, nullptr, position_of(r, scene), on);
}

float raw_extent(Runtime& r, Object* o, bool vertical, Scale scale, bool no_padding);

// 0x00c238c0: pixels = value * unit + from.
void unit_of(Runtime& r, Object* o, Face face, Scale scale, float& unit, float& from, bool no_padding) {
    from = 0.f;
    unit = 1.f;
    Object* base = nullptr;
    switch (scale) {
    case Scale::PixelOwner: case Scale::PercentOwner:
        base = parent_of(r, o);
        if (base) break;
        [[fallthrough]];
    case Scale::PixelScene: case Scale::PercentScene:
        base = scene_of(r, o);
        if (!base) return;
        if (base != o) break;
        [[fallthrough]];
    case Scale::PercentViewport: {
        float size[2];
        unit = viewport_size(r, o, size) ? size[face & 1] : kNoViewport[face & 1];
        return;
    }
    default: return;
    }
    const bool pixels = scale == Scale::PixelScene || scale == Scale::PixelOwner;
    if (face == Left || face == Top) {
        from = get_position(r, base, face, Scale::PixelViewport, true, no_padding);
        if (!pixels) unit = get_position(r, base, opposite(face), Scale::PixelViewport, true, no_padding) - from;
        return;
    }
    // The right and the bottom count from the other face of the same widget.
    from = get_position(r, o, opposite(face), Scale::PixelViewport, true, no_padding);
    if (!pixels) unit = raw_extent(r, base, face != Right, Scale::PixelViewport, no_padding);
}

// 0x00c23de0 and 0x00c73db0 are the same work. Only the first one carries `no_padding` into the units.
float resolve(Runtime& r, Object* o, Face face, Scale scale, bool no_padding, bool units_no_padding) {
    const auto& position = position_of(r, o);
    if (scale == Scale::None) return position.value[face];
    float value, unit, from;
    Object* on = nullptr;
    const bool widget = is_widget(r, o);
    if (widget && current(r, o, position, face)) {
        value = bounds_of(r, o)[face];
    } else {
        if (widget && dock_of(r, o).target_face[face] < kUndocked) {
            on = dock_target(dock_of(r, o), face);
            if (!on) on = scene_of(r, o);
        }
        if (on) {
            value = get_position(r, on, Face(dock_of(r, o).target_face[face]), Scale::PixelViewport);
            if (!no_padding) value += get_padding(r, o, face);
        } else {
            unit_of(r, o, face, position.scale[face], unit, from, units_no_padding);
            value = position.value[face] * unit + from;
        }
    }
    if (scale == Scale::PixelViewport) return value;
    unit_of(r, o, face, scale, unit, from, units_no_padding);
    return (value - from) / unit;
}

float value_of(Runtime& r, Object* o, Face face, Scale scale, bool no_padding) {
    return resolve(r, o, face, scale, no_padding, no_padding);
}

}  // namespace

// 0x00c1f490: the pixels of one unit of an extent.
float extent_unit(Runtime& r, Object* o, bool vertical, Scale scale) {
    if (scale == Scale::PercentViewport) {
        float size[2];
        return viewport_size(r, o, size) ? size[vertical] : kNoViewport[vertical];
    }
    auto* base = scale == Scale::PixelViewport ? o : parent_of(r, o);
    if (!base || scale == Scale::PixelOwner) base = scene_of(r, o);
    return raw_extent(r, base, vertical, Scale::PixelViewport, false);
}

namespace {

// 0x00c21520. An extent has its own list of units (EUIExtentEvalType), here by their numbers.
float raw_extent(Runtime& r, Object* o, bool vertical, Scale scale, bool no_padding) {
    const float first = value_of(r, o, vertical ? Top : Left, Scale::PixelViewport, no_padding);
    const float last = value_of(r, o, vertical ? Bottom : Right, Scale::PixelViewport, no_padding);
    const float pixels = last - first;
    if (!percent(scale) || pixels == 0.f) return pixels;  // 0x00c1f560
    const auto unit = scale == Scale::PercentViewport ? Scale::PercentViewport
                    : scale == Scale::PercentOwner ? Scale::PixelScene : Scale::PixelOwner;
    return pixels / extent_unit(r, o, vertical, unit);
}

// 0x00c21660
float padding_unit(Runtime& r, Object* widget, Face face, PadScale scale) {
    Object* base = nullptr;
    switch (scale) {
    case PadScale::PercentTarget:
        base = dock_target(dock_of(r, widget), face);
        if (!base) base = scene_of(r, widget);
        break;
    case PadScale::PercentOwner: base = widget; break;
    case PadScale::PercentScene: base = scene_of(r, widget); break;
    default: break;
    }
    const bool vertical = face & 1;
    if (base) return raw_extent(r, base, vertical, Scale::PixelViewport, true);
    if (scale == PadScale::Pixels) return 1.f;
    float size[2];
    return viewport_size(r, widget, size) ? size[vertical] : kNoViewport[vertical];
}

// 0x00c1df00
void invalidate(Runtime& r, Object* o, Face face) {
    position_of(r, o).invalid[face] = 1;
    r.ops(o).invalidate_position(r, o, face);
}

// The faces of the children that move when one of ours does. `first` and `last` say which units follow it.
template<class First, class Last>
void invalidate_children(Runtime& r, Object* o, bool vertical, First first, Last last) {
    const Face faces[2] = {vertical ? Top : Left, vertical ? Bottom : Right};
    for (int32_t i = 0; i < children_of(r, o).num; ++i) {
        auto* child = child_of(r, o, i);
        if (!child) continue;
        const auto& position = position_of(r, child);
        if (!position.invalid[faces[0]] && first(position.scale[faces[0]])) invalidate(r, child, faces[0]);
        if (!position.invalid[faces[1]] && last(position.scale[faces[1]])) invalidate(r, child, faces[1]);
    }
}

bool owner_percent(Scale s) { return s == Scale::PercentOwner; }
bool owner_unit(Scale s) { return s == Scale::PercentOwner || s == Scale::PixelOwner; }
bool scene_percent(Scale s) { return s == Scale::PercentOwner || s == Scale::PercentScene; }
bool scene_unit(Scale s) { return s != Scale::None && s != Scale::PixelViewport && s != Scale::PercentViewport; }

// 0x00c5acb0
void widget_invalidate(Runtime& r, Object* o, Face face) {
    auto& position = position_of(r, o);
    const bool vertical = face & 1;
    const Face other = opposite(face);
    if (face == Left || face == Top) {
        if (!position.invalid[other] && owner_unit(position.scale[other])) position.invalid[other] = 1;
        invalidate_children(r, o, vertical, owner_unit, owner_percent);
        return;
    }
    if ((dock_of(r, o).locks & (vertical ? 2u : 1u)) && !position.invalid[other]) position.invalid[other] = 1;
    invalidate_children(r, o, vertical, owner_percent, owner_percent);
}

// 0x00c5a840. The left and the top differ in the units that the opposite face follows.
void scene_invalidate(Runtime& r, Object* scene, Face face) {
    auto& position = position_of(r, scene);
    const bool vertical = face & 1;
    if (face == Left || face == Top) {
        const Face other = opposite(face);
        const Scale scale = position.scale[other];
        const bool follows = face == Left ? scale == Scale::PixelOwner || scale == Scale::PercentScene ||
                                                scale == Scale::PixelScene
                                          : owner_unit(scale);
        if (!position.invalid[other] && follows) position.invalid[other] = 1;
        invalidate_children(r, scene, vertical, scene_unit, scene_percent);
        return;
    }
    invalidate_children(r, scene, vertical, scene_percent, scene_percent);
}

// 0x00c5fae0: put this face on the stack after the ones it needs.
bool widget_docking_node(Runtime& r, Object* widget, std::vector<DockingNode>& stack, Face face) {
    for (const auto& node : stack)
        if (node.widget == widget && node.face == face) return true;
    auto& dock = dock_of(r, widget);
    if (dock.linking[face]) return false;  // a circle
    dock.linking[face] = 1;
    bool ok = true;
    const auto& ops = r.ops(widget);
    const auto on = Face(dock.target_face[face]);
    if (auto* target = dock_target(dock, face); target && on >= kUndocked) {
        // Four labels of the option scenes keep a target with no face. The PC goes on to the target with that
        // number and reads past its table of marks; the face itself is not docked for all the other functions.
        ok = false;
    } else if (target) {
        ok = r.ops(target).add_docking_node(r, target, stack, on);
    } else if (on >= kUndocked) {
        const Face other = opposite(face);
        if (face == Right || face == Bottom || dock.target_face[other] < kUndocked)
            ok = ops.add_docking_node(r, widget, stack, other);
    }
    stack.push_back({widget, face});
    dock.linking[face] = 0;
    return ok;
}

// 0x00c5ac40
void add_docking_link(Runtime& r, Object* widget, std::vector<DockingNode>& stack) {
    const auto& ops = r.ops(widget);
    if (ops.before_docking) ops.before_docking(r, widget);
    for (int face = Left; face < FaceCount; ++face) {
        ops.add_docking_node(r, widget, stack, Face(face));
        dock_of(r, widget).resolved[face] = 0;
    }
    for (int32_t i = 0; i < children_of(r, widget).num; ++i)
        if (auto* child = child_of(r, widget, i)) add_docking_link(r, child, stack);
}

// 0x00c241a0
void widget_resolve_face(Runtime& r, Object* widget, Face face) {
    auto& dock = dock_of(r, widget);
    auto& position = position_of(r, widget);
    auto* bounds = bounds_of(r, widget);
    for (;;) {
        if (dock.resolved[face] && !position.invalid[face]) return;
        const Face other = opposite(face);
        const auto on = Face(dock.target_face[face]);
        const bool vertical = face & 1;
        const bool locked = dock.locks & (vertical ? 2u : 1u);
        bool moved_other = false;
        float value;
        if (on >= kUndocked) {
            value = get_position(r, widget, face, Scale::PixelViewport);
        } else {
            auto* target = dock_target(dock, face);
            if (!target) target = scene_of(r, widget);
            value = get_position(r, target, on, Scale::PixelViewport);
            if (vertical == bool(on & 1))
                value += dock.padding[face] * padding_unit(r, widget, face, dock.padding_scale[face]);
            // The origin of the viewport would leave `value` here for what goes into Position.
            if (dock.target_face[other] < kUndocked || !locked) {
                position.value[face] = value;
                position.scale[face] = Scale::PixelViewport;
            } else if (face == Left || face == Top) {
                // The other face keeps the width: it becomes a distance from this one.
                const float extent = value_of(r, widget, vertical ? Bottom : Right, Scale::PixelViewport, false) -
                                     value_of(r, widget, vertical ? Top : Left, Scale::PixelViewport, false);
                if (std::fabs(extent - value_of(r, widget, other, Scale::PixelViewport, false)) > kSame ||
                    position.scale[other] != Scale::PixelOwner) {
                    invalidate(r, widget, other);
                    moved_other = true;
                }
                position.value[other] = extent;
                position.scale[other] = Scale::PixelOwner;
            } else {
                const float before = value_of(r, widget, other, Scale::PixelViewport, false);
                const float extent = bounds[face] == 0.f && bounds[other] == 0.f ? value - before
                                                                                 : bounds[face] - bounds[other];
                const float moved = value - extent;
                if (std::fabs(moved - before) > kSame || position.scale[other] != Scale::PixelViewport) {
                    moved_other = true;
                    invalidate(r, widget, other);
                }
                position.value[other] = moved;
                position.scale[other] = Scale::PixelViewport;
            }
        }
        bounds[face] = value;
        dock.resolved[face] = 1;
        position.invalid[face] = 0;
        if (!moved_other || !faces_resolved(r, widget, other)) return;
        dock.resolved[other] = 0;
        face = other;
    }
}

// 0x00c560e0
int resolved_count(Runtime& r, Object* widget) {
    int count = 0;
    for (const uint8_t face : dock_of(r, widget).resolved) count += face != 0;
    return count;
}

// 0x00c54eb0
void position_changed(Runtime& r, Object* o) {
    const bool any = is_widget(r, o) ? resolved_count(r, o) != 0
                                     : !scene_flag(o, r.impl().fields.positions);  // 0x00c7c250
    if (any) r.request(o, Runtime::Positions);
    std::vector<uint8_t> sender(sizeof(Object*));
    std::memcpy(sender.data(), &o, sizeof o);
    r.delegate(o, "NotifyPositionChanged", sender);
}

// 0x00c23f80
void change_value(Runtime& r, Object* o, float value, Face face, Scale scale) {
    auto& position = position_of(r, o);
    float unit, from;
    if (scale != position.scale[face]) {
        if (scale != Scale::PixelViewport) {
            unit_of(r, o, face, scale, unit, from, false);
            value = value * unit + from;
        }
        if (position.scale[face] != Scale::PixelViewport) {
            unit_of(r, o, face, position.scale[face], unit, from, false);
            value = (value - from) / unit;
        }
    }
    if (std::fabs(position.value[face] - value) <= kSame) {
        position.value[face] = value;
        return;
    }
    r.request(o, Runtime::Positions);
    invalidate(r, o, face);
    position.value[face] = value;
    r.ops(o).position_changed(r, o);
}

std::vector<uint8_t> two_sizes(const float* before, const float* now) {
    std::vector<uint8_t> out(4 * sizeof(float));
    std::memcpy(out.data(), before, 2 * sizeof(float));
    std::memcpy(out.data() + 2 * sizeof(float), now, 2 * sizeof(float));
    return out;
}

void invalidate_percent(Runtime& r, Object* o) {
    for (int face = Left; face < FaceCount; ++face)
        if (percent(position_of(r, o).scale[face])) invalidate(r, o, Face(face));
}

void tell_children(Runtime& r, Object* o, const float* before, const float* now) {
    for (int32_t i = 0; i < children_of(r, o).num; ++i) {
        auto* child = child_of(r, o, i);
        if (!child) continue;
        r.ops(child).resolution_changed(r, child, before, now);
        r.delegate(child, "NotifyResolutionChanged", two_sizes(before, now));
    }
}

// 0x00c7d910
void widget_resolution_changed(Runtime& r, Object* o, const float* before, const float* now) {
    invalidate_percent(r, o);
    auto* scene = scene_of(r, o);
    auto* size = reinterpret_cast<float*>(scene->props + r.impl().fields.viewport);
    auto see = [&](const float* viewport) { std::memcpy(size, viewport, 2 * sizeof(float)); };
    const auto& dock = dock_of(r, o);
    const auto& position = position_of(r, o);
    for (const bool vertical : {false, true}) {
        const Face first = vertical ? Top : Left, last = vertical ? Bottom : Right;
        if (!(dock.locks & (vertical ? 2u : 1u)) || !percent(position.scale[first]) ||
            dock.target_face[last] >= kUndocked || dock.target_face[first] < kUndocked)
            continue;
        see(before);
        const float extent = raw_extent(r, o, vertical, Scale::PixelOwner, false);
        const float from = value_of(r, o, last, Scale::PixelViewport, false) - extent;
        see(now);
        change_value(r, o, from, first, Scale::PixelViewport);
    }
    // The width follows the height of the screen, or the height its width (EUIAspectRatioConstraint).
    if (position.aspect == 1 || position.aspect == 2) {
        const bool vertical = position.aspect == 2;
        const Face last = vertical ? Bottom : Right;
        if (percent(position.scale[last])) {
            see(before);
            const float extent = raw_extent(r, o, vertical, Scale::PixelOwner, false);
            const double ratio = double(before[!vertical]) / double(now[!vertical]);  // rounded once, at the end
            see(now);
            change_value(r, o, float(double(extent) / ratio), last, Scale::PixelOwner);
        }
    }
    r.ops(o).position_changed(r, o);  // 0x00c7d770, after the matrix of the rotation
    tell_children(r, o, before, now);
}

// 0x00c5a790
void scene_resolution_changed(Runtime& r, Object* o, const float* before, const float* now) {
    invalidate_percent(r, o);  // 0x00c59620
    tell_children(r, o, before, now);
    if (scene_flag(o, r.impl().fields.pre_rendered)) r.request(o, Runtime::Formatting);
    r.ops(o).position_changed(r, o);
}

// 0x00c59470
void screen_pre_render(Runtime& r, Object* o) {
    r.delegate(o, "OnPreRenderCallBack", {});
    for (int32_t i = 0; i < children_of(r, o).num; ++i)
        if (auto* child = child_of(r, o, i)) r.ops(child).pre_render(r, child);
}

// 0x00c5a7d0
void scene_pre_render(Runtime& r, Object* scene) {
    auto* size = reinterpret_cast<float*>(scene->props + r.impl().fields.viewport);
    const float before[2] = {size[0], size[1]};
    std::memcpy(size, r.viewport(), 2 * sizeof(float));
    const float now[2] = {size[0], size[1]};
    r.ops(scene).resolution_changed(r, scene, before, now);
    screen_pre_render(r, scene);
    set_scene_flag(scene, r.impl().fields.pre_rendered, true);
}

}  // namespace

// 0x00c95d10 and 0x00c95f30: every child of the panel goes to one side, or to the middle.
void align_children(Runtime& r, Object* panel, bool vertical, uint8_t where) {
    const Face first = vertical ? Top : Left, last = vertical ? Bottom : Right;
    const float from = get_position(r, panel, first, Scale::PixelViewport, true);
    const float to = get_position(r, panel, last, Scale::PixelViewport, true);
    if (!(to > from)) return;
    for (int32_t i = 0; i < children_of(r, panel).num; ++i) {
        auto* child = child_of(r, panel, i);
        if (!child) continue;
        auto& dock = dock_of(r, child);
        for (const Face face : {first, last})
            if (dock.target_face[face] < kUndocked) {
                dock.target[face] = nullptr;
                dock.target_face[face] = kUndocked;
            }
        const float start = get_position(r, child, first, Scale::PixelViewport, true);
        const float end = get_position(r, child, last, Scale::PixelViewport, true);
        if (!(end > start)) continue;
        float a = start, b = end;
        if (where == 0) {
            a = from;
            b = end - start + from;
        } else if (where == 1) {
            const float middle = (to - from) * 0.5f + from, half = (end - start) * 0.5f;
            a = middle - half;
            b = half + middle;
        } else if (where == 2) {
            a = to - (end - start);
            b = to;
        }
        set_position(r, child, a, first, Scale::PixelViewport, true);
        set_position(r, child, b, last, Scale::PixelViewport, true);
    }
}

namespace {

// UIContainer 0x00e98650, UIComp_AutoAlignment 0x00c98d20
void container_resolve_face(Runtime& r, Object* panel, Face face) {
    widget_resolve_face(r, panel, face);
    auto* align = r.world.get_object(panel, "AutoAlignment");
    if (!align) return;
    const uint8_t sides[2] = {r.world.get_byte(align, "HorzAlignment"), r.world.get_byte(align, "VertAlignment")};
    for (const bool vertical : {false, true})
        if (sides[vertical] != 3 && faces_resolved(r, panel, vertical ? Top : Left) &&
            faces_resolved(r, panel, vertical ? Bottom : Right))
            align_children(r, panel, vertical, sides[vertical]);
}

// UISafeRegionPanel 0x00e98770 and 0x00e996b0: the part of the screen that every television shows.
void safe_region_resolve_face(Runtime& r, Object* panel, Face face) {
    auto* scene = scene_of(r, panel);
    float size[2];
    if (!resolved_count(r, panel) && scene && viewport_size(r, scene, size)) {
        // 0x01c47194, 0x01c8a51c, 0x01c8a520, 0x01c1b728: close to 4:3 and 16:9, not equal
        constexpr float kNarrow = 1.333333f, kWide = 1.777778f, kLow = 0.7500002f, kFlat = 0.56249994f;
        const float ratio = size[1] != 0.f ? size[0] / size[1] : kNarrow;
        const bool narrow = r.world.get_bool(panel, "bForce4x3AspectRatio");
        const auto parts = apt::property(panel, "RegionPercentages");
        const bool full = r.world.get_bool(panel, "bUseFullRegionIn4x3") &&
                          (narrow || std::fabs(ratio - kNarrow) <= kSame);
        const float part =
            parts.element(full ? 0 : r.world.get_byte(panel, "RegionType")).as<float>(PropKind::Float);
        float width = part * size[0], height = part * size[1];
        if (narrow && std::fabs(ratio - kNarrow) > kSame) {
            if (ratio > kNarrow) width = height * kNarrow;
            else height = width * kLow;
        } else if (!narrow && r.world.get_bool(panel, "bForce16x9AspectRatio") && std::fabs(ratio - kWide) > kSame) {
            if (ratio > kWide) width = height * kWide;
            else height = width * kFlat;
        }
        const float left = size[0] * 0.5f - width * 0.5f, top = size[1] * 0.5f - height * 0.5f;
        const float edges[FaceCount] = {left, top, left + width, top + height};
        for (int i = Left; i < FaceCount; ++i)
            set_position(r, panel, edges[i], Face(i), Scale::PixelViewport);
    }
    container_resolve_face(r, panel, face);
}

}  // namespace

Object* scene_of(Runtime& r, Object* o) {
    if (!o) return nullptr;
    if (!is_widget(r, o)) return o->is_a(r.impl().scene_type) ? o : nullptr;
    Object* scene;
    std::memcpy(&scene, o->props + r.impl().fields.owner_scene, sizeof scene);
    return scene;
}

Object* parent_of(Runtime& r, Object* o) {
    if (!is_widget(r, o)) return nullptr;
    Object* owner;
    std::memcpy(&owner, o->props + r.impl().fields.owner, sizeof owner);
    return owner ? owner : scene_of(r, o);
}

// 0x00c54c10
bool viewport_size(Runtime& r, Object* o, float* size) {
    auto* scene = scene_of(r, o);
    if (!scene) return false;
    Object* client;
    std::memcpy(&client, scene->props + r.impl().fields.client, sizeof client);
    if (!client) return false;
    std::memcpy(size, scene->props + r.impl().fields.viewport, 2 * sizeof(float));
    return true;
}

float get_position(Runtime& r, Object* o, Face face, Scale scale, bool, bool no_padding) {
    return resolve(r, o, face, scale, no_padding, false);
}

float get_extent(Runtime& r, Object* o, bool vertical, Scale scale, bool no_padding) {
    return raw_extent(r, o, vertical, scale, no_padding);
}

void change_face(Runtime& r, Object* o, float value, Face face, Scale scale) { change_value(r, o, value, face, scale); }

// 0x00c21740
float get_padding(Runtime& r, Object* widget, Face face, PadScale scale) {
    const auto& dock = dock_of(r, widget);
    float value = dock.padding[face];
    const PadScale stored = dock.padding_scale[face];
    if (scale == stored) return value;
    value *= padding_unit(r, widget, face, stored);
    if (scale != PadScale::Pixels) value /= padding_unit(r, widget, face, scale);
    return value;
}

// 0x00c217c0: the value comes in this unit and is kept in the one of the face.
void set_padding(Runtime& r, Object* widget, Face face, float value, PadScale scale) {
    auto& dock = dock_of(r, widget);
    const PadScale stored = dock.padding_scale[face];
    if (scale != stored || !dock.owner) {
        value *= padding_unit(r, widget, face, scale);
        if (stored != PadScale::Pixels) value /= padding_unit(r, widget, face, stored);
    }
    if (dock.padding[face] == value) return;
    dock.padding[face] = value;
    r.request(widget, Runtime::Positions);
}

// 0x00c54f60
void set_position(Runtime& r, Object* o, float value, Face face, Scale scale, bool) {
    auto& position = position_of(r, o);
    float unit, from;
    if (scale != Scale::None && scale != position.scale[face]) {
        if (scale != Scale::PixelViewport) {
            unit_of(r, o, face, scale, unit, from, false);
            value = value * unit + from;
        }
        if (position.scale[face] != Scale::PixelViewport) {
            unit_of(r, o, face, position.scale[face], unit, from, false);
            value = (value - from) / unit;
        }
    }
    const bool changed = std::fabs(position.value[face] - value) > kSame;
    if (changed) invalidate(r, o, face);
    position.value[face] = value;
    if (changed) r.ops(o).position_changed(r, o);
}

bool faces_resolved(Runtime& r, Object* o, Face face) {
    return is_widget(r, o) ? dock_of(r, o).resolved[face] != 0 : !scene_flag(o, r.impl().fields.positions);
}

void rebuild_docking(Runtime& r, Object* scene) {
    auto& stack = r.impl().docking[scene];
    stack.clear();
    for (int32_t i = 0; i < children_of(r, scene).num; ++i)
        if (auto* child = child_of(r, scene, i)) add_docking_link(r, child, stack);
    set_scene_flag(scene, r.impl().fields.docking, false);
    r.request(scene, Runtime::Positions);
}

void resolve_positions(Runtime& r, Object* scene) {
    const auto& fields = r.impl().fields;
    set_scene_flag(scene, fields.positions, false);
    set_scene_flag(scene, fields.navigation, true);
    auto& stack = r.impl().docking[scene];
    for (const auto& node : stack) {
        dock_of(r, node.widget).resolved[node.face] = 0;
        position_of(r, node.widget).invalid[node.face] = 1;
    }
    std::memset(position_of(r, scene).invalid, 0, FaceCount);
    set_scene_flag(scene, fields.resolving, true);
    for (size_t i = 0; i < stack.size(); ++i) {
        const auto node = stack[i];
        r.ops(node.widget).resolve_face(r, node.widget, Face(node.face));
    }
    set_scene_flag(scene, fields.resolving, false);
}

void set_scene_flag(Object* scene, const Property* flag, bool on) { bool_set(flag, scene->props + flag->offset, on); }
bool scene_flag(const Object* scene, const Property* flag) { return bool_get(flag, scene->props + flag->offset); }

void add_positions(Runtime& r) {
    WidgetOps screen;
    screen.position_changed = position_changed;
    screen.pre_render = screen_pre_render;
    widget_class(r, "Engine.UIScreenObject", screen);
    WidgetOps widget;
    widget.invalidate_position = widget_invalidate;
    widget.resolution_changed = widget_resolution_changed;
    widget.add_docking_node = widget_docking_node;
    widget.resolve_face = widget_resolve_face;
    widget_class(r, "Engine.UIObject", widget);
    WidgetOps scene;
    scene.invalidate_position = scene_invalidate;
    scene.resolution_changed = scene_resolution_changed;
    scene.pre_render = scene_pre_render;
    widget_class(r, "Engine.UIScene", scene);
    WidgetOps container;
    container.resolve_face = container_resolve_face;
    widget_class(r, "Engine.UIContainer", container);
    WidgetOps safe;
    safe.resolve_face = safe_region_resolve_face;
    widget_class(r, "Engine.UISafeRegionPanel", safe);
}

}  // namespace amr::ui
