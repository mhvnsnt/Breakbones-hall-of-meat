// Labels, buttons and images: what each class gives to its components, the script functions of those components, and
// the walk over the scenes that makes the list of what to draw.
#include <algorithm>
#include <cmath>
#include <cstring>

#include "core/ui/data.h"
#include "core/ui/widget_objects.h"
#include "core/ui/widget_style.h"
#include "core/ui/widget_values.h"

namespace amr::ui {
namespace {

Runtime* running = nullptr;

Object* text_part(Runtime& r, Object* o) { return r.world.get_object(o, "StringRenderComponent"); }
Object* background_part(Runtime& r, Object* o) { return r.world.get_object(o, "BackgroundImageComponent"); }
const WidgetOps& plain(Runtime& r) { return r.impl().widget_tables.at("Engine.UIObject"); }

// ---- UILabel and UILabelButton ----
// 0x00c5b320, 0x00c5b770, 0x0126a7c0
void text_invalidate(Runtime& r, Object* o, Face face) {
    plain(r).invalidate_position(r, o, face);
    auto* text = text_part(r, o);
    if (!text || (face & 1)) return;  // 0x00c8d6a0: only a move of the left or of the right
    if (!drawn(r).strings[text].waiting) relayout_text(r, text);
}
// 0x00c56870, 0x00c56a20
void text_formatting(Runtime& r, Object* o) {
    if (auto* text = text_part(r, o)) relayout_text(r, text);
}
// 0x00c56820, 0x00c569d0
void text_resolve(Runtime& r, Object* o, Face face) {
    plain(r).resolve_face(r, o, face);
    if (auto* text = text_part(r, o)) resolve_text(r, text);
}
// 0x00c5fe20, 0x00c5ff60
bool text_docking_node(Runtime& r, Object* o, std::vector<DockingNode>& stack, Face face) {
    auto* text = text_part(r, o);
    if (!text) return plain(r).add_docking_node(r, o, stack, face);
    return text_docking(r, text, stack, face);
}
std::string source_text(Object* o, const char* name) {
    const auto markup = apt::property(o, name).field("MarkupString");
    return markup.data ? str_get(*reinterpret_cast<const ScriptArray*>(markup.data)) : std::string();
}
// 0x00c655a0
void label_show(Runtime& r, Object* o) {
    if (auto* text = text_part(r, o)) set_text(r, text, source_text(o, "DataSource"));
}
// 0x00c65bc0
void button_show(Runtime& r, Object* o) {
    if (auto* text = text_part(r, o)) set_text(r, text, source_text(o, "CaptionDataSource"));
}

// 0x00c5b350
void label_render(Runtime& r, Object* o, DrawList& out) {
    if (auto* back = r.world.get_object(o, "LabelBackground")) draw_image(r, back, widget_box(bounds_of(r, o)), out.alpha, out);
    if (auto* text = text_part(r, o)) draw_string(r, text, out.alpha, out);
}
// 0x00c5b630
void button_render(Runtime& r, Object* o, DrawList& out) {
    if (auto* back = background_part(r, o)) draw_image(r, back, widget_box(bounds_of(r, o)), out.alpha, out);
}
// 0x00c5b7a0
void label_button_render(Runtime& r, Object* o, DrawList& out) {
    button_render(r, o, out);
    if (auto* text = text_part(r, o)) draw_string(r, text, out.alpha, out);
}
// 0x00c5b4f0
void image_render(Runtime& r, Object* o, DrawList& out) {
    if (auto* image = r.world.get_object(o, "ImageComponent")) draw_image(r, image, widget_box(bounds_of(r, o)), out.alpha, out);
}
// 0x00e99050
void panel_render(Runtime& r, Object* o, DrawList& out) {
    if (auto* back = background_part(r, o)) draw_image(r, back, widget_box(bounds_of(r, o)), out.alpha, out);
}
// 0x00c65810: the picture that the store holds. Without one the picture stays.
void image_show(Runtime& r, Object* o) {
    auto* image = r.world.get_object(o, "ImageComponent");
    const auto source = source_text(o, "ImageDataSource");
    FieldValue value;
    if (image && !source.empty() && r.read(source, scene_of(r, o), value) && value.image) set_image(r, image, value.image);
}

// TdUIButtonBarButton, 0x01268600: its background has a style of its own.
void bar_button_initialize(Runtime& r, Object* o, Object* scene, Object* owner) {
    static const Name kBar = names().make("TdImageButtonBarBackground");
    if (auto* back = background_part(r, o))
        if (const auto tag = apt::property(back, "ImageStyle").field("DefaultStyleTag"); tag.data)
            std::memcpy(const_cast<uint8_t*>(tag.data), &kBar, sizeof kBar);
    plain(r).initialize(r, o, scene, owner);
}

void button_names(Runtime&, Object*, std::vector<Name>& out) { out.push_back(names().make("Clicked")); }  // 0x00c6cef0

// ---- the functions of the scripts ----
void changed(Object* component) {
    if (apt::is_a(component, "UIComp_DrawString")) restyle_text(*running, component);
}
StyleOverride* custom_of(Object* component) {
    const auto text = apt::property(component, "TextStyleCustomization");
    const auto own = text.data ? text : apt::property(component, "StyleCustomization");
    return reinterpret_cast<StyleOverride*>(const_cast<uint8_t*>(own.data));
}
// 0x00c92530, 0x00c8daf0
void SetOpacity(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const float value = vm.get_float(f);
    vm.finish(f);
    if (auto* own = custom_of(self); own && set_opacity(*own, value)) changed(self);
}
// 0x00c92500, 0x00c8dac0
void SetColor(Vm& vm, Frame& f, Object* self, uint8_t*) {
    float color[4] = {};
    vm.get_struct(f, color, sizeof color);
    vm.finish(f);
    if (auto* own = custom_of(self); own && set_color(*own, color)) changed(self);
}
// 0x00c8dc10
void align_text(Object* component, int down, uint8_t align) {
    if (auto* own = static_cast<TextOverride*>(custom_of(component)); own && set_alignment(*own, down, align)) changed(component);
}
// 0x00c8dc10
void SetAlignment(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const uint8_t down = vm.get_byte(f), align = vm.get_byte(f);
    vm.finish(f);
    align_text(self, down, align);
}
// 0x00ae0b50, 0x00ae39d0, 0x00c56a60, 0x00c568a0: 4 leaves a direction as it is
void SetTextAlignment(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const uint8_t align[2] = {vm.get_byte(f), vm.get_byte(f)};
    vm.finish(f);
    auto* text = text_part(*running, self);
    for (int i = 0; text && i < 2; ++i)
        if (align[i] != 4) align_text(text, i, align[i]);
}
// 0x00c569b0, 0x00c56920
void SetWidgetImage(Vm& vm, Frame& f, Object* self, uint8_t*) {
    auto* picture = vm.get_object(f);
    vm.finish(f);
    auto* image = background_part(*running, self);
    if (!image) image = running->world.get_object(self, "ImageComponent");
    if (image) set_image(*running, image, picture);
}
// 0x00c8f5d0
void SetImage(Vm& vm, Frame& f, Object* self, uint8_t*) {
    auto* picture = vm.get_object(f);
    vm.finish(f);
    set_image(*running, self, picture);
}
// 0x00ad4c30
void GetImage(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    auto* reference = running->world.get_object(self, "ImageRef");
    if (out) put_object(out, reference ? running->world.get_object(reference, "ImageTexture") : nullptr);
}
// 0x00c99b90
void SetValue(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const auto text = vm.get_str(f);
    vm.finish(f);
    set_text(*running, self, text);
}
// 0x00aff1f0, 0x00c93c80
void GetValue(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    bool processed = vm.get_bool(f);
    if (!vm.last_parm_given()) processed = true;
    vm.finish(f);
    if (out) put_str(out, text_of(*running, self, processed));
}
// 0x00c5ff80, and 0x00c5fe40 for the SetValue of a label: only another text is written
void SetCaption(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const auto text = vm.get_str(f);
    vm.finish(f);
    write_caption(*running, self, text);
}

// 0x011b3b80
void CosineInterp(Vm& vm, Frame& f, Object*, uint8_t* out) {
    const float from = vm.get_float(f), to = vm.get_float(f), part = vm.get_float(f);
    vm.finish(f);
    if (out) put_float(out, cosine_blend(from, to, part));
}

// ---- the walk ----
void push_away(Runtime& r, Object* o, float away, size_t first, DrawList& out) {
    float size[2];
    viewport_size(r, o, size);
    for (size_t i = first; i < out.quads.size(); ++i)
        for (int k = 0; k < 4; ++k) {
            auto& q = out.quads[i];
            q.x[k] = seen(q.x[k], size[0] * .5f, away, size[0]);
            q.y[k] = seen(q.y[k], size[1] * .5f, away, size[0]);
        }
}
// 0x00c77ed0
void render_widget(Runtime& r, Object* o, DrawList& out) {
    const float before = out.alpha, near = out.away;
    const float depth = r.world.get_float(o, "ZDepth");
    out.alpha = r.world.get_float(o, "Opacity") * before;
    out.away = near + depth;  // 0x00c745d0, 0x00c39220
    const auto& ops = r.ops(o);
    const size_t first = out.quads.size();
    if (ops.render) ops.render(r, o, out);
    if (depth != 0.f)  // its own only: a child has the order of its own ZDepth
        for (size_t i = first; i < out.quads.size(); ++i) out.quads[i].depth = int16_t(std::ceil(depth));
    if (out.away != 0.f) push_away(r, o, out.away, first, out);
    if (ops.render_children) ops.render_children(r, o, out);
    out.alpha = before, out.away = near;
}
// 0x00c79a70
void render_children(Runtime& r, Object* o, DrawList& out) {
    const auto& list = children_of(r, o);
    std::vector<Object*> children(static_cast<Object**>(list.data), static_cast<Object**>(list.data) + list.num);
    // The one with the focus goes over the others.
    const auto focus = apt::property(o, "FocusControls");
    for (int32_t i = 0; i < focus.array().num; ++i) {
        auto* one = focus.element(i).field("FocusedControl").object();
        const auto it = std::find(children.begin(), children.end(), one);
        if (one && it != children.end()) std::rotate(it, it + 1, children.end());
    }
    for (auto* child : children)
        if (child && !r.world.get_bool(child, "bHidden")) render_widget(r, child, out);
}

}  // namespace

void write_caption(Runtime& r, Object* o, const std::string& text) {
    auto* part = text_part(r, o);
    if (!part) return;
    // The PC cuts a text as soon as it is given, ours when it is drawn: before that there is nothing to compare with.
    if (!drawn(r).strings[part].parsed || !same_text(text_of(r, part, true), text)) set_text(r, part, text);
}

// 0x011e6eb0
void Runtime::draw(DrawList& out) {
    if (!client) return;
    const auto active = apt::property(client, "ActiveScenes").array();
    std::vector<Object*> scenes;  // 0x00c230c0
    bool below = true;
    for (int32_t i = active.num; i-- > 0;) {
        auto* scene = static_cast<Object**>(active.data)[i];
        if (!scene) continue;
        if (below || world.get_bool(scene, "bAlwaysRenderScene")) scenes.insert(scenes.begin(), scene);
        if (!world.get_bool(scene, "bRenderParentScenes")) below = false;
    }
    std::vector<float> shades(scenes.size(), 1.f);
    float shade = 1.f;
    for (size_t i = scenes.size(); i-- > 0;) {
        if (!world.get_bool(scenes[i], "bAlwaysRenderScene")) shades[i] = shade;
        // The scenes under one that shows its parents are dimmed, 0x00c55a80. No scene has the delegate of it.
        if (world.get_bool(scenes[i], "bRenderParentScenes")) shade *= world.get_float(client, "OverlaySceneAlphaModulation");
    }
    if (auto* disk = world.get_object(client, "DiskAccessScene")) scenes.push_back(disk), shades.push_back(1.f);
    for (size_t i = 0; i < scenes.size(); ++i) {
        auto* scene = scenes[i];
        if (world.get_bool(scene, "bHidden")) continue;
        const float before = out.alpha;
        out.alpha = world.get_float(scene, "Opacity") * (shades[i] * before);  // 0x00c5f770
        const auto first = out.quads.size();
        if (const auto& table = ops(scene); table.render_children) table.render_children(*this, scene, out);
        out.alpha = before;
        // The canvas is emptied after each scene, the deepest rectangles first: 0x00c3c830, 0x00c3bb90.
        const auto deeper = [](const Quad& a, const Quad& b) { return a.depth > b.depth; };
        const auto from = out.quads.begin() + std::ptrdiff_t(first);
        if (!std::is_sorted(from, out.quads.end(), deeper)) std::stable_sort(from, out.quads.end(), deeper);
    }
}

void add_widgets(Runtime& r) {
    running = &r;
    WidgetOps every;
    every.render_children = render_children;
    widget_class(r, "Engine.UIScreenObject", every);

    WidgetOps label;
    label.invalidate_position = text_invalidate;
    label.refresh_formatting = text_formatting;
    label.resolve_face = text_resolve;
    label.add_docking_node = text_docking_node;
    label.show_value = label_show;
    label.render = label_render;
    widget_class(r, "Engine.UILabel", label);

    WidgetOps button;
    button.render = button_render;
    button.action_names = button_names;
    widget_class(r, "Engine.UIButton", button);
    WidgetOps label_button = label;
    label_button.show_value = button_show;
    label_button.render = label_button_render;
    widget_class(r, "Engine.UILabelButton", label_button);

    WidgetOps bar_button;
    bar_button.initialize = bar_button_initialize;
    widget_class(r, "TdGame.TdUIButtonBarButton", bar_button);

    WidgetOps image;
    image.render = image_render;
    image.show_value = image_show;
    widget_class(r, "Engine.UIImage", image);

    WidgetOps panel;
    panel.render = panel_render;
    widget_class(r, "Engine.UIPanel", panel);

    add_choices(r);
    add_lists(r);
    add_scrollbars(r);
    add_tabs(r);
    add_race(r);
    add_credits(r);

    r.vm.register_native("Engine.UIComp_DrawImage.SetOpacity", SetOpacity);
    r.vm.register_native("Engine.UIComp_DrawString.SetOpacity", SetOpacity);
    r.vm.register_native("Engine.UIComp_DrawImage.SetColor", SetColor);
    r.vm.register_native("Engine.UIComp_DrawString.SetColor", SetColor);
    r.vm.register_native("Engine.UIComp_DrawString.SetAlignment", SetAlignment);
    r.vm.register_native("Engine.UILabel.SetTextAlignment", SetTextAlignment);
    r.vm.register_native("Engine.UILabelButton.SetTextAlignment", SetTextAlignment);
    r.vm.register_native("Engine.UIButton.SetImage", SetWidgetImage);
    r.vm.register_native("Engine.UIImage.SetValue", SetWidgetImage);
    r.vm.register_native("Engine.UIComp_DrawImage.SetImage", SetImage);
    r.vm.register_native("Engine.UIComp_DrawImage.GetImage", GetImage);
    r.vm.register_native("Engine.UIComp_DrawString.SetValue", SetValue);
    r.vm.register_native("Engine.UIComp_DrawString.GetValue", GetValue);
    r.vm.register_native("Engine.UILabelButton.SetCaption", SetCaption);
    r.vm.register_native("Engine.UILabel.SetValue", SetCaption);
    r.vm.register_native("TdGame.TdUtils.CosineInterp", CosineInterp);
}

}  // namespace amr::ui
