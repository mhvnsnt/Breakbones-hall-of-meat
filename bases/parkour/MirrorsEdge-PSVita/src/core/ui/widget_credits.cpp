#include "core/ui/widget_credits.h"

#include <cmath>
#include <cstdlib>
#include <memory>

#include "core/ui/base.h"
#include "core/ui/widget_objects.h"

namespace amr::ui {

void Credits::read() {
    int32_t more = count > most ? most : count, kept = 0;
    if (!blocks.empty()) {
        more = 1;
        kept = int32_t(blocks.size()) - 1;
        blocks.erase(blocks.begin());
    }
    if (offset + more + kept - 1 >= count) return;
    const auto number = [&](const std::string& key) { return std::atoi(text(key).c_str()); };
    for (int32_t i = kept; i < kept + more; ++i) {
        const std::string name = "Block" + std::to_string(offset + i);
        Block block;
        block.header = text(name + "Header");
        const int32_t parts = number(name + "SubBlocks");
        for (int32_t j = 0; j < parts; ++j) {
            const std::string of = name + "SubBlock" + std::to_string(j);
            Part part;
            const auto header = text(of + "Header");
            // A part can be for one machine only. The PC program shows its own ones.
            const char mine[] = "<PC>";
            const auto at = header.find(mine);
            if (at != std::string::npos || header.find('<') == std::string::npos) {
                part.header = at == std::string::npos ? header : header.substr(at + sizeof mine - 1);
                const int32_t names = number(of + "Names");
                for (int32_t k = 0; k < names; ++k) part.names.push_back(text(of + "Name" + std::to_string(k)));
            }
            block.parts.push_back(std::move(part));
        }
        blocks.push_back(std::move(block));
    }
}

bool Credits::show(float now, float x, float bottom, float width, float height) {
    const float passed = now - start;
    const float top = bottom - passed / speed * height;
    float y = shift + top;
    const float left = width * 0.47f + x, right = width * 0.53f + x;  // 0x01d181f8, 0x01d181f4
    bool gone = false;
    for (const auto& block : blocks) {
        const auto title = measure(BlockHeader, block.header);
        draw(BlockHeader, left - title.w, y, block.header);
        y += title.h;
        for (const auto& part : block.parts) {
            const auto size = measure(PartHeader, part.header);
            draw(PartHeader, left - size.w, y, part.header);
            for (const auto& name : part.names) {
                draw(Name, right, y, name);
                y += measure(Name, name.empty() ? "M" : name).h;
            }
            y += size.h;
        }
        y += title.h;
        if (!gone && y < 0.f) {
            gone = true;
            shift = std::fabs(top);
        }
        if (y > bottom) break;
    }
    if (gone) {
        ++offset;
        read();
    }
    if (!blocks.empty()) return false;
    if (last) return true;
    start = now;
    offset = 0;
    shift = 0.f;
    read();
    return false;
}

namespace {

Credits& credits(Runtime& r, Object* scene) {
    auto& w = r.world;
    auto& one = r.impl().credits;
    if (!one) one = std::make_shared<Credits>();
    one->most = apt::property(scene, "MaxBlocksToRead").as<int32_t>(PropKind::Int);
    one->count = apt::property(scene, "NumBlocks").as<int32_t>(PropKind::Int);
    one->offset = apt::property(scene, "BlockWindowOffset").as<int32_t>(PropKind::Int);
    one->start = w.get_float(scene, "StartTime");
    one->speed = w.get_float(scene, "ScrollSpeed");
    one->shift = w.get_float(scene, "BlockYOffset");
    one->last = w.get_bool(scene, "bIsFinalCredits");
    one->text = [&r](const std::string& key) { return r.localize("TdCreditsData", key, "TdGameCredits"); };
    return *one;
}
void keep(Runtime& r, Object* scene) {
    const auto& one = *r.impl().credits;
    set_number(scene, "BlockWindowOffset", one.offset);
    r.world.set_float(scene, "StartTime", one.start);
    r.world.set_float(scene, "BlockYOffset", one.shift);
}
float now(Runtime& r) {
    auto* info = r.world.world_info();
    return info ? r.world.get_float(info, "RealTimeSeconds") : 0.f;
}

// 0x01278250
void credits_pre_render(Runtime& r, Object* scene) {
    r.impl().widget_tables["Engine.UIScene"].pre_render(r, scene);
    r.impl().credits.reset();
    credits(r, scene).read();
    r.impl().credits->start = now(r);
    keep(r, scene);
}

void credits_render(Runtime& r, Object* scene, DrawList& out) {
    r.impl().widget_tables["Engine.UIScreenObject"].render_children(r, scene, out);
    auto* panel = r.world.get_object(scene, "CreditsPanel");
    if (!panel || !r.impl().credits) return;
    auto& one = credits(r, scene);
    const auto fonts = apt::property(scene, "Fonts");
    const float* color = reinterpret_cast<const float*>(apt::property(scene, "CurrentCreditsTextColor").data);
    const auto font = [&](Credits::Kind kind) { return reinterpret_cast<Object* const*>(fonts.data)[kind]; };
    one.measure = [&](Credits::Kind kind, const std::string& line) { return line_size(r, font(kind), line); };
    one.draw = [&](Credits::Kind kind, float x, float y, const std::string& line) {
        draw_line(r, font(kind), line, x, y, true, color, out.alpha, out);
    };
    const auto edge = [&](Face face) { return get_position(r, panel, face, Scale::PixelViewport); };
    const bool over = one.show(now(r), edge(Left), edge(Bottom), get_extent(r, panel, false, Scale::PixelViewport),
                               get_extent(r, panel, true, Scale::PixelViewport));
    keep(r, scene);
    if (over) delegate_call(r, scene, "OnCloseCredits", {});
}

}  // namespace

void add_credits(Runtime& r) {
    WidgetOps ops;
    ops.pre_render = credits_pre_render;
    ops.render_children = credits_render;
    widget_class(r, "TdGame.TdUIScene_TdCredits", ops);
}

}  // namespace amr::ui
