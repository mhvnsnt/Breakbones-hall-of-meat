#include "core/ui/draw_batches.h"

#include <algorithm>
#include <cmath>

#include "core/ui/ui.h"

namespace amr::ui {
namespace {
// The PC writes pow(linear texel x linear colour, 1/2.2): see 0x01047e30. The texel of the file is already close to its
// own share of that power, so the renderer has only to multiply it with this.
uint8_t stored(float linear) {
    return uint8_t(std::pow(std::clamp(linear, 0.f, 1.f), 1.f / 2.2f) * 255.f + .5f);
}
}  // namespace

void stored_color(const float* linear, uint8_t* out) {
    for (int i = 0; i < 3; ++i) out[i] = stored(linear[i]);
    out[3] = uint8_t(std::clamp(linear[3], 0.f, 1.f) * 255.f + .5f);
}

void UiBatches::build(const DrawList& list, float width, float height) {
    constexpr size_t kBack = 16;  // how many batches a rectangle looks back
    batches.clear(), vertices.clear(), boxes_.clear(), around_.clear(), kept_.clear();
    const auto over = [](const Box& a, const Box& b) {
        return a.left < b.right && b.left < a.right && a.top < b.bottom && b.top < a.bottom;
    };
    for (uint32_t i = 0; i < list.quads.size(); ++i) {
        const auto& q = list.quads[i];
        const auto [left, right] = std::minmax_element(q.x, q.x + 4);
        const auto [top, bottom] = std::minmax_element(q.y, q.y + 4);
        const Box box{*left, *top, *right, *bottom};
        if (!over(box, {0, 0, width, height}) || (q.column < 0 && !(q.color[3] > 0))) continue;
        size_t at = batches.size();
        for (size_t b = batches.size(), end = b > kBack ? b - kBack : 0; q.column < 0 && b-- > end;) {
            const auto& batch = batches[b];
            if (batch.texture == q.texture && batch.column < 0 && batch.blend == q.blend && batch.opacity == q.opacity) {
                at = b;
                break;
            }
            if (over(box, around_[b]) && std::any_of(kept_.begin(), kept_.end(), [&](const Entry& e) {
                    return e.batch == b && over(box, boxes_[size_t(&e - kept_.data())]);
                })) break;
        }
        if (at == batches.size()) {
            batches.push_back({q.texture, q.column, q.blend, q.opacity, 0, 0, nullptr});
            around_.push_back(box);
        }
        auto& all = around_[at];
        all = {std::min(all.left, box.left), std::min(all.top, box.top), std::max(all.right, box.right), std::max(all.bottom, box.bottom)};
        ++batches[at].quads;
        boxes_.push_back(box);
        kept_.push_back({i, uint32_t(at)});
    }
    next_.assign(batches.size(), 0);
    uint32_t first = 0;
    for (size_t b = 0; b < batches.size(); ++b) next_[b] = batches[b].first = first, first += batches[b].quads;
    vertices.resize(size_t(first) * 4);
    for (const auto& e : kept_) {
        const auto& q = list.quads[e.quad];
        UiVertex* v = vertices.data() + size_t(next_[e.batch]++) * 4;
        const float us[] = {q.u0, q.u1, q.u1, q.u0}, vs[] = {q.v0, q.v0, q.v1, q.v1};
        uint8_t color[4];
        stored_color(q.color, color);
        for (int i = 0; i < 4; ++i) {
            v[i] = {q.x[i], q.y[i], us[i], vs[i], {}};
            std::copy(color, color + 4, v[i].color);
        }
    }
}

}  // namespace amr::ui
