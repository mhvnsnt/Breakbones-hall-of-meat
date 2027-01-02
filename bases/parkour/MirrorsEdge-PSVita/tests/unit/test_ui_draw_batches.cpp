#include <cmath>
#include <random>
#include <vector>

#include "core/ui/draw_batches.h"
#include "core/ui/ui.h"
#include "test.h"

using namespace amr;
using namespace amr::ui;

namespace {
Quad quad(int texture, float x, float y, float w, float h, float red) {
    Quad q;
    q.texture = reinterpret_cast<Object*>(uintptr_t(texture) * 64);  // only compared
    const float xs[] = {x, x + w, x + w, x}, ys[] = {y, y, y + h, y + h};
    std::copy(xs, xs + 4, q.x), std::copy(ys, ys + 4, q.y);
    q.u0 = q.v0 = 0, q.u1 = q.v1 = 1;
    q.color[0] = red, q.color[1] = q.color[2] = 0, q.color[3] = 1;
    return q;
}
}  // namespace

// A texture that is an opacity has another format on the console: it never shares a draw with the same one as a picture.
TEST(ui_batches_keep_an_opacity_apart) {
    DrawList list;
    for (const bool opacity : {false, true, true}) list.quads.push_back(quad(1, 1, 1, 4, 4, 1)), list.quads.back().opacity = opacity;
    UiBatches out;
    out.build(list, 24, 24);
    CHECK(out.batches.size() == 2 && !out.batches[0].opacity && out.batches[1].opacity && out.batches[1].quads == 2);
}

// Each point of the screen gets the same rectangles in the same order, whatever was put together.
TEST(ui_batches_keep_the_order_of_what_overlaps) {
    std::mt19937 random(7);
    const auto pick = [&](int n) { return int(random() % unsigned(n)); };
    size_t quads = 0, draws = 0;
    for (int round = 0; round < 200; ++round) {
        DrawList list;
        const int count = 1 + pick(60);
        for (int i = 0; i < count; ++i)
            list.quads.push_back(quad(1 + pick(4), float(pick(28) - 2), float(pick(28) - 2), float(1 + pick(9)), float(1 + pick(9)),
                                      std::pow(float(i + 1) / 255.f, 2.2f)));  // its number, once stored
        if (pick(3) == 0) list.columns.resize(1), list.quads[size_t(pick(count))].column = 0;
        UiBatches out;
        out.build(list, 24, 24);
        quads += list.quads.size(), draws += out.batches.size();
        for (int y = 0; y < 24; ++y)
            for (int x = 0; x < 24; ++x) {
                std::vector<int> before, after;
                const auto in = [&](float l, float t, float r, float b) { return x + .5f > l && x + .5f < r && y + .5f > t && y + .5f < b; };
                for (int i = 0; i < count; ++i)
                    if (const auto& q = list.quads[size_t(i)]; in(q.x[0], q.y[0], q.x[2], q.y[2])) before.push_back(i + 1);
                for (const auto& b : out.batches)
                    for (uint32_t i = b.first; i < b.first + b.quads; ++i) {
                        const UiVertex* v = &out.vertices[size_t(i) * 4];
                        if (!in(v[0].x, v[0].y, v[2].x, v[2].y)) continue;
                        after.push_back(v[0].color[0]);
                        CHECK(list.quads[size_t(v[0].color[0] - 1)].texture == b.texture);
                    }
                CHECK(before == after);
            }
    }
    CHECK(draws * 2 < quads);
}

TEST(ui_batches_leave_out_what_nobody_sees) {
    DrawList list;
    list.quads = {quad(1, -20, 0, 10, 10, 1), quad(1, 0, 0, 10, 10, 1), quad(1, 5, 5, 10, 10, 1), quad(1, 0, 544, 9, 9, 1)};
    list.quads[2].color[3] = 0;
    UiBatches out;
    out.build(list, 960, 544);
    CHECK(out.batches.size() == 1 && out.batches[0].quads == 1 && out.vertices.size() == 4);
    CHECK(out.vertices[2].x == 10 && out.vertices[2].u == 1 && out.vertices[2].color[0] == 255 && out.vertices[2].color[3] == 255);
    list.clear();
    out.build(list, 960, 544);
    CHECK(out.batches.empty() && out.vertices.empty());
}
