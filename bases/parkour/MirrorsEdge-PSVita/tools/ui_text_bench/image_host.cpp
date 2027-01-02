// Our side of image.py: one case a line on the input, one answer a line on the output. Floats are their bits.
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "core/ui/widget_column.h"
#include "core/ui/widget_image.h"
#include "core/ui/widget_markup.h"
#include "core/ui/widget_style.h"
#include "core/ui/widget_values.h"

using namespace amr::ui;

namespace {
float number() {
    std::string word;
    std::cin >> word;
    const uint32_t bits = uint32_t(std::stoul(word, nullptr, 16));
    float v;
    std::memcpy(&v, &bits, 4);
    return v;
}
std::u16string text() {
    std::string word;
    std::cin >> word;
    std::u16string out;
    for (size_t i = 1; i + 4 <= word.size(); i += 4) out.push_back(char16_t(std::stoul(word.substr(i, 4), nullptr, 16)));
    return out;
}
void put(const std::u16string& s) {
    std::printf("x");
    for (char16_t c : s) std::printf("%04x", unsigned(c));
    std::printf(" ");
}
void put(float v) {
    uint32_t bits;
    std::memcpy(&bits, &v, 4);
    std::printf("%08x ", bits);
}
}  // namespace

int main() {
    std::string kind;
    while (std::cin >> kind) {
        int n[5];
        if (kind == "I") {
            for (int& v : n) std::cin >> v;
            int own;
            std::cin >> own;
            float size[2] = {number(), number()};
            ImageLook look;
            for (int i = 0; i < 2; ++i) look.adjust[i] = Adjust(n[i]), look.align[i] = uint8_t(n[2 + i]);
            for (float& v : look.padding) v = number();
            for (float& v : look.coordinates) v = number();
            ImageBox box;
            box.whole = n[4] != 0;
            for (float* v : {&box.x, &box.y, &box.w, &box.h, &box.extent[0], &box.extent[1]}) *v = number();
            for (float& v : box.coordinates) v = number();
            std::vector<Tile> out;
            image_tiles(size, own != 0, look, box, out);
            for (const Tile& t : out)
                for (float v : {t.x, t.y, t.w, t.h, t.u, t.v, t.ul, t.vl}) put(v);
        } else if (kind == "G" || kind == "V") {
            std::cin >> n[0] >> n[1];
            SliderPlace p;
            for (float& v : p.edges) v = number();
            for (float* v : {&p.bar, &p.marker_height, &p.marker_width}) *v = number();
            Range r;
            for (float* v : {&r.current, &r.low, &r.high, &r.nudge}) *v = number();
            std::cin >> n[2];
            r.whole = n[2] != 0;
            const float value = number();
            const auto box = [](const ImageBox& b) {
                for (float v : {b.x, b.y, b.w, b.h, b.extent[0], b.extent[1]}) put(v);
            };
            if (kind == "V") {
                put(slider_get(r, false));
                put(slider_get(r, true));
                const bool moved = n[0] ? slider_set(r, value, n[1] != 0) : slider_step(r, n[1] != 0);
                std::printf("%d ", moved);
                put(r.current);
            } else if (n[0] == 0) {
                p.vertical = n[1] != 0;
                ImageBox a, b, c;
                slider_boxes(p, r, a, b, c);
                for (const auto& v : {a, b, c}) box(v);
            } else if (n[0] == 1) {
                const OptionPlace o = option_place(p.edges, value);
                box(o.background);
                put(o.down);
                put(o.height);
            } else {
                box(widget_box(p.edges));
            }
        } else if (kind == "N") {
            for (int i = 0; i < 3; ++i) std::cin >> n[i];
            const bool wrap = n[2] != 0;
            std::printf("%d %d %d %d ", option_has_previous(n[0], n[1], wrap), option_has_next(n[0], n[1], wrap),
                        option_previous(n[0], n[1], wrap), option_next(n[0], n[1], wrap));
            int index, players, focused;
            std::cin >> index >> players >> focused;
            if (option_takes(index, n[1])) std::printf("%d %d %d ", n[0], only_player(uint8_t(players)), index);
            else std::printf("- - %d ", n[0]);
            for (const bool more : {option_has_previous(n[0], n[1], wrap), option_has_next(n[0], n[1], wrap)})
                std::printf("%d ", int(option_arrow(more, focused != 0)));
        } else if (kind == "A") {
            TextOverride own{};
            std::cin >> n[0] >> n[1];
            for (float& v : own.color) v = number();
            own.opacity = number();
            std::cin >> own.flags >> n[2] >> n[3] >> own.set;
            own.align[0] = uint8_t(n[2]), own.align[1] = uint8_t(n[3]);
            float color[4];
            for (float& v : color) v = number();
            std::cin >> n[2] >> n[3];
            const bool other = n[0] == 0 ? set_color(own, color) : n[0] == 1 ? set_opacity(own, color[0]) : set_alignment(own, n[2], uint8_t(n[3]));
            std::printf("%d ", other);
            for (float v : own.color) put(v);
            put(own.opacity);
            std::printf("%u %d %d %u ", own.flags, own.align[0], own.align[1], own.set);
        } else if (kind == "E") {
            const float a = number(), b = number(), t = number();
            put(cosine_blend(a, b, t));
        } else if (kind == "O") {
            std::cin >> n[0] >> n[1] >> n[2] >> n[3];
            const float now = number(), until = number(), height = number();
            const auto s = option_key(OptionKey(n[0]), uint8_t(n[1]), n[2] != 0, now, until, n[3] != 0);
            std::printf("%d %d %d ", s.focus, s.move, s.above);
            ArrowDock docks[2][4];
            option_arrows(height, docks[0], docks[1]);
            for (const auto& side : docks)
                for (const auto& d : side) std::printf("%d %d ", d.face, d.target), put(d.padding);
            int count, with_disabled;
            unsigned enabled;
            std::cin >> count >> with_disabled >> enabled >> n[0];
            std::vector<int32_t> rows;
            for (int i = 0; i < count; ++i) rows.push_back(10 + i);
            std::printf("%d ", option_value(rows, n[0]));
            option_rows(rows, with_disabled != 0, [&](int32_t row) { return enabled >> (row - 10) & 1; });
            for (int32_t row : rows) std::printf("%d ", row);
        } else if (kind == "C") {
            Column c;
            for (float* v : {&c.width, &c.movement_offset, &c.movement, &c.left, &c.right, &c.select_top, &c.select_bottom,
                             &c.select_opacity}) *v = number();
            for (float& v : c.select) v = number();
            for (float& v : c.stick) v = number();
            const ColumnFrame frame = column_frame(c, number());
            const float u = number(), v = number();
            const float timeline = number(), right = number(), shadow = number(), left = number();
            float at[4], pixel[4];
            column_masks(frame, column_move(frame, timeline), u, v, at, at + 2);
            column_pixel(frame, v, left, right, shadow, pixel);
            put(frame.timeline);
            for (float x : at) put(x);
            for (float x : pixel) put(x);
        } else if (kind == "K") {
            std::cin >> n[0];
            const auto s = text();
            std::printf("%d ", has_markup(s, n[0] != 0));
            for (const Chunk& c : chunks(s, n[0] != 0)) {
                put(c.source);
                if (!c.markup) continue;
                put(c.store);
                put(c.field);
                std::printf("%d ", c.usable());
            }
        } else if (kind == "T" || kind == "P") {
            StyleValue s;
            unsigned long long object;
            for (float& v : s.text_color) v = number();
            for (float& v : s.image_color) v = number();
            for (float* v : {&s.text_padding[0], &s.text_padding[1], &s.image_padding[0], &s.image_padding[1]}) *v = number();
            std::cin >> object;
            s.font = reinterpret_cast<amr::Object*>(object);
            for (float& v : s.coordinates) v = number();
            std::cin >> s.attributes;
            const auto bytes = [&](std::initializer_list<uint8_t*> to) {
                for (uint8_t* v : to) {
                    std::cin >> n[0];
                    *v = uint8_t(n[0]);
                }
            };
            bytes({&s.align[0], &s.align[1], &s.clip, &s.clip_align});
            for (int i = 0; i < 2; ++i) bytes({&s.image_adjust[i], &s.image_align[i]});
            s.auto_scale_minimum = number();
            bytes({&s.auto_scale});
            for (float* v : {&s.text_scale[0], &s.text_scale[1], &s.text_spacing[0], &s.text_spacing[1]}) *v = number();
            const auto common = [&](StyleOverride& o) {
                for (float& v : o.color) v = number();
                for (float* v : {&o.opacity, &o.padding[0], &o.padding[1]}) *v = number();
                std::cin >> o.flags;
            };
            if (kind == "T") {
                TextOverride o;
                common(o);
                std::cin >> object >> o.attributes;
                o.font = reinterpret_cast<amr::Object*>(object);
                bytes({&o.align[0], &o.align[1], &o.clip, &o.clip_align});
                o.auto_scale_minimum = number();
                bytes({&o.auto_scale});
                for (float* v : {&o.scale[0], &o.scale[1], &o.spacing[0], &o.spacing[1]}) *v = number();
                std::cin >> o.set;
                customize(o, s);
            } else {
                ImageOverride o;
                common(o);
                for (float& v : o.coordinates) v = number();
                for (auto& a : o.formatting) bytes({&a.type, &a.align});
                std::cin >> o.set;
                customize(o, s);
            }
            for (float v : s.text_color) put(v);
            for (float v : s.image_color) put(v);
            for (float v : {s.text_padding[0], s.text_padding[1], s.image_padding[0], s.image_padding[1]}) put(v);
            std::printf("%llu ", reinterpret_cast<unsigned long long>(s.font));
            for (float v : s.coordinates) put(v);
            std::printf("%u %d %d %d %d ", s.attributes, s.align[0], s.align[1], s.clip, s.clip_align);
            for (int i = 0; i < 2; ++i) std::printf("%d %d ", s.image_adjust[i], s.image_align[i]);
            put(s.auto_scale_minimum);
            std::printf("%d ", s.auto_scale);
            for (float v : {s.text_scale[0], s.text_scale[1], s.text_spacing[0], s.text_spacing[1]}) put(v);
        } else {
            std::cin >> n[0];
            Fade s;
            s.kind = Fade::Kind(n[0]);
            for (float* v : {&s.alpha, &s.target, &s.left, &s.last, &s.rate}) *v = number();
            const float clock = number(), dilation = number();
            float alpha = 0;
            bool done;
            const bool on = fade(s, clock, dilation, &alpha, &done);
            std::printf("%d %d %d ", on, s.kind, done);
            for (float v : {alpha, s.alpha, s.left, s.last}) put(v);
        }
        std::printf("\n");
    }
}
