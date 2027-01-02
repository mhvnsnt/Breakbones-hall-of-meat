#include "core/ui/widget_style.h"

#include <algorithm>

namespace amr::ui {
namespace {

constexpr uint8_t kDefault = 3;  // UIALIGN_Default: leave the one of the style

template <size_t N>
void copy(bool on, const float (&from)[N], float (&to)[N]) {
    for (size_t i = 0; on && i < N; ++i) to[i] = from[i];
}
void customize(const StyleOverride& own, float (&color)[4], float (&padding)[2]) {
    copy((own.flags & 1) != 0, own.color, color);
    if (own.flags & 2) color[3] *= own.opacity;  // 0xC44510: a factor, over the colour above too
    copy((own.flags & 4) != 0, own.padding, padding);
}

}  // namespace

void customize(const TextOverride& own, StyleValue& s) {
    customize(own, s.text_color, s.text_padding);
    if ((own.set & 1) && own.font) s.font = own.font;
    if (own.set & 2) s.attributes = own.attributes;
    for (int i = 0; i < 2; ++i)
        if ((own.set & 4) && own.align[i] != kDefault) s.align[i] = own.align[i];
    if (own.set & 8) s.clip = own.clip;
    if ((own.set & 16) && own.clip_align != kDefault) s.clip_align = own.clip_align;
    if (own.set & 32) {
        s.auto_scale_minimum = own.auto_scale_minimum;
        s.auto_scale = own.auto_scale;
    }
    copy((own.set & 64) != 0, own.scale, s.text_scale);
    copy((own.set & 128) != 0, own.spacing, s.text_spacing);
}

void customize(const ImageOverride& own, StyleValue& s) {
    customize(own, s.image_color, s.image_padding);
    copy((own.set & 1) != 0, own.coordinates, s.coordinates);
    for (int i = 0; i < 2; ++i) {
        if (!(own.set & 2)) break;
        s.image_adjust[i] = own.formatting[i].type;
        s.image_align[i] = own.formatting[i].align;
    }
}

bool set_opacity(StyleOverride& own, float value) {
    if ((own.flags & 2) && own.opacity == value) return false;
    own.opacity = value;
    own.flags |= 2;
    return true;
}
bool set_color(StyleOverride& own, const float (&color)[4]) {
    if ((own.flags & 1) && std::equal(color, color + 4, own.color)) return false;
    std::copy(color, color + 4, own.color);
    own.flags |= 1;
    return true;
}
bool set_alignment(TextOverride& own, int down, uint8_t align) {
    if (down < 0 || down > 1 || align > 3) return false;  // 0x00c8dc10
    if ((own.set & 4) && own.align[down] == align) return false;
    own.align[down] = align;
    own.set |= 4;
    return true;
}

}  // namespace amr::ui
