#include "core/ui/widget_race.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "core/ui/data.h"
#include "core/ui/widget_objects.h"

namespace amr::ui {

std::vector<int32_t> race_numbers(const std::vector<float>& parts, float scale) {
    std::vector<int32_t> out;
    int32_t sum = 0;
    float whole = 0.f;
    for (size_t i = 0; i < parts.size(); ++i) {
        const float part = parts[i] * scale;
        int32_t n = int32_t(std::lrintf(part));
        sum += n;
        whole = part + whole;
        if (i + 1 == parts.size()) n += int32_t(std::lrintf(whole)) - sum;
        out.push_back(n);
    }
    return out;
}

namespace {
float floored(double v) { return float(std::floor(v)); }
}  // namespace

RacePlace race_place(const RaceBar& bar) {
    const float w = bar.edges[2] - bar.edges[0], h = bar.edges[3] - bar.edges[1];
    RacePlace p;
    p.left = floored(bar.edges[0] + .5f);
    p.top = floored(bar.edges[1] + .5f);
    p.length = h;
    if (!bar.lying) return p;
    const float down = floored((double(h) + 1.) * .5), side = floored(double(bar.across) * w + .5);
    p.turn[0] = p.left + side + (p.top + down);
    p.turn[1] = p.top + down - (p.left + side);
    p.top = floored(double(bar.edges[1]) + .5 - (double(w) - h) * .5);
    p.length = w;
    return p;
}
void race_point(const RaceBar& bar, const RacePlace& p, float& x, float& y) {
    if (!bar.lying) return;
    const float before = x;
    x = p.turn[0] - y;
    y = before + p.turn[1];
}

void race_tiles(const RaceBar& bar, const RacePlace& p, size_t i, float& end, RaceTile (&out)[3]) {
    const float w = bar.edges[2] - bar.edges[0], from = p.top + .5f;
    const float start = end - floored(double(bar.parts[i]) * p.length + .5);
    const float x = floored(double(w) * bar.across + p.left + .5);
    const float y = floored(double(from) + start), below = floored(double(from) + end);
    out[0] = {RaceTile::Top, x, y, 20.f, 8.f};
    out[1] = {RaceTile::Middle, x, y + 8.f, 20.f, float(std::floor(double(bar.parts[i]) * p.length + .5)) - 20.f};
    out[2] = {RaceTile::Bottom, x, below - 12.f, 20.f, 16.f};
    end = start;
}

void race_texts(const RaceBar& bar, const RacePlace& p, size_t i, int32_t w, int32_t h, float& end, RaceText& text,
                RaceText& shadow) {
    const float part = bar.parts[i] * p.length + .5f;
    float x = (bar.edges[2] - bar.edges[0]) * bar.across + p.left + .5f;
    float y = end - part * .5f + p.top;
    race_point(bar, p, x, y);
    const auto tall = float(h);
    if (bar.lying) {  // one over the bar, the next under it
        text.x = floored(double(x) - .5);
        text.y = floored(double(y) + (i % 2 ? 14.f : -tall - 2.f) + .5);
        text.whole = true;
    } else {
        text.x = floored(tall + x + .5f);
        text.y = floored(y - tall * .5f + .5f);
        text.whole = false;
    }
    shadow = {bar.shadow[0] * tall + text.x, bar.shadow[1] * tall + text.y, false};
    if (bar.lying) {  // 0x00c41120: the middle of the text is there
        text.x -= float(w / 2);
        shadow.x -= float(w / 2);
    }
    end -= part;
}

namespace {

constexpr float kYards = 1.0936133f;  // 0x01d18bb4
Runtime* running = nullptr;
enum BarType : uint8_t { Time, Length };

std::vector<float> numbers_of(const Object* o, const char* name) {
    const auto& list = apt::property(o, name).array();
    const auto* data = static_cast<const float*>(list.data);
    return {data, data + list.num};
}

// 0x01278e30
void initialize(Runtime& r, Object* o, Object* scene, Object* owner) {
    static const char* const kPieces[] = {"BOTTOM", "MIDDLE", "TOP"};
    static const char* const kFields[] = {"BottomBar", "MiddleBar", "TopBar"};
    static const char* const kColors[] = {"Green", "Red", "White"};
    for (int piece = 0; piece < 3; ++piece)
        for (int color = 0; color < 3; ++color) {
            const Property* p = nullptr;
            auto* at = slot(o, kFields[piece], &p);
            auto* picture = r.world.linker().find(std::string("TdUIResources_InGame_TimeTrial.CP_Bar_") + kPieces[piece] + "_" +
                                                  kColors[color]);
            std::memcpy(at + color * p->elem_size, &picture, sizeof picture);
        }
    const auto& tables = r.impl().widget_tables;
    for (const char* path : {"TdGame.TdUIObject", "Engine.UIObject", "Engine.UIScreenObject"})
        if (const auto it = tables.find(path); it != tables.end() && it->second.initialize)
            return it->second.initialize(r, o, scene, owner);
}

// The setting 255 of the player, 1 for yards. 0x01018350
bool yards(Runtime& r) {
    auto* store = r.stores ? find_store(r.stores, "OnlinePlayerData") : nullptr;
    auto* shown = store ? r.world.get_object(store, "ProfileProvider") : nullptr;
    auto* profile = shown ? r.world.get_object(shown, "Profile") : nullptr;
    int32_t unit = 0;
    return profile && setting_choice(profile, 255, unit) && unit == 1;
}

// 0x0127a450
void update(Runtime& r, Object* o) {
    const Property* p = nullptr;
    auto& texts = *reinterpret_cast<ScriptArray*>(slot(o, "SectionTexts", &p));
    auto& pictures = *reinterpret_cast<ScriptArray*>(slot(o, "SectionTextureId"));
    for (int32_t i = 0; i < texts.num; ++i) str_set(static_cast<ScriptArray*>(texts.data)[i], {});
    array_resize(texts, 0, sizeof(ScriptArray));
    array_resize(pictures, 0, sizeof(int32_t));
    const uint8_t type = *slot(o, "BarType");
    if (type > Length) return;
    const auto parts = numbers_of(o, "SectionData");
    const bool other = type == Length && yards(r);
    const auto numbers = race_numbers(parts, type == Time ? 100.f : other ? kYards : 1.f);
    const auto unit = type == Length ? r.localize("TdTimeTrial", other ? "DistanceUnitTextImperial" : "DistanceUnitTextMetric",
                                                  "TdGameUI")
                                     : std::string();
    array_resize(texts, int32_t(parts.size()), sizeof(ScriptArray));
    array_resize(pictures, int32_t(parts.size()), sizeof(int32_t));
    for (size_t i = 0; i < parts.size(); ++i) {
        const float time = float(numbers[i]) * .01f;
        static_cast<int32_t*>(pictures.data)[i] = type == Length ? 2 : time > 0.f;
        str_set(static_cast<ScriptArray*>(texts.data)[i],
                type == Length ? std::to_string(numbers[i]) + unit : (parts[i] < 0.f ? "-" : "+") + race_time(time));
    }
}

// 0x01279360
void render(Runtime& r, Object* o, DrawList& out) {
    const auto& texts = apt::property(o, "SectionTexts").array();
    const auto& pictures = apt::property(o, "SectionTextureId").array();
    const int32_t count = apt::property(o, "SectionData").array().num;
    if (texts.num != count || pictures.num != count) return update(r, o);
    RaceBar bar;
    std::copy_n(bounds_of(r, o), 4, bar.edges);
    bar.parts = numbers_of(o, "SectionPctLength");
    bar.parts.resize(size_t(count));
    bar.lying = r.world.get_bool(o, "bHorisontalBar");
    bar.shaded = r.world.get_bool(o, "bDrawDropShadow");
    bar.across = r.world.get_float(o, "BarPctPosition");
    bar.shadow[0] = r.world.get_float(o, "DropShadowHorisontalOffset");
    bar.shadow[1] = r.world.get_float(o, "DropShadowVerticalOffset");
    const auto place = race_place(bar);

    static const char* const kFields[] = {"TopBar", "MiddleBar", "BottomBar"};
    float end = place.length;
    for (int32_t i = 0; i < count; ++i) {
        RaceTile tiles[3];
        race_tiles(bar, place, size_t(i), end, tiles);
        for (const auto& tile : tiles) {
            const Property* p = nullptr;
            const auto* at = slot(o, kFields[tile.piece], &p);
            const int32_t color = static_cast<const int32_t*>(pictures.data)[i];
            if (color < 0 || color >= p->array_dim) continue;
            Quad q;
            std::memcpy(&q.texture, at + color * p->elem_size, sizeof q.texture);
            if (!q.texture) continue;
            for (int k = 0; k < 4; ++k) {
                q.x[k] = k == 1 || k == 2 ? tile.x + tile.w : tile.x;
                q.y[k] = k >= 2 ? tile.y + tile.h : tile.y;
                race_point(bar, place, q.x[k], q.y[k]);
            }
            q.u0 = q.v0 = 0.f;
            q.u1 = q.v1 = q.color[0] = q.color[1] = q.color[2] = 1.f;
            q.color[3] = out.alpha;
            q.blend = 2;  // BLEND_Translucent
            out.quads.push_back(q);
        }
    }

    StyleValue style;
    if (!r.style(o, "PrimaryStyle", style) || !style.font) return;
    end = place.length;
    for (int32_t i = 0; i < count; ++i) {
        const auto line = str_get(static_cast<const ScriptArray*>(texts.data)[i]);
        const auto size = line_size(r, style.font, line);
        RaceText text, shadow;
        race_texts(bar, place, size_t(i), int32_t(size.w), int32_t(size.h), end, text, shadow);
        draw_line(r, style.font, line, text.x, text.y, text.whole, style.text_color, out.alpha, out);
        const float black[4] = {0.f, 0.f, 0.f, .34f};  // 0x01d188ec
        if (bar.lying && bar.shaded) draw_line(r, style.font, line, shadow.x, shadow.y, shadow.whole, black, out.alpha, out);
    }
}

// 0x0127a450
void UpdateSectionData(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    update(*running, self);
}

}  // namespace

void add_race(Runtime& r) {
    running = &r;
    WidgetOps bar;
    bar.initialize = initialize;
    bar.render = render;
    widget_class(r, "TdGame.TdUIRaceProgressBar", bar);
    r.vm.register_native("TdGame.TdUIRaceProgressBar.UpdateSectionData", UpdateSectionData);
}

}  // namespace amr::ui
