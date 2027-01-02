// What a component of a widget changes in the style that it draws with.
#pragma once

#include "core/ui/ui.h"

namespace amr::ui {

// The layouts of the script structs UIStyleOverride, UITextStyleOverride and UIImageStyleOverride.
struct StyleOverride {
    float color[4];
    float opacity;
    float padding[2];
    uint32_t flags;  // which of them count: 1 color, 2 opacity, 4 padding
};
struct TextOverride : StyleOverride {
    Object* font;
    uint32_t attributes;
    uint8_t align[2];
    uint8_t clip, clip_align;
    float auto_scale_minimum;
    uint8_t auto_scale;
    float scale[2], spacing[2];
    uint32_t set;  // 1 font, 2 attributes, 4 align, 8 clip, 16 clip_align, 32 auto_scale, 64 scale, 128 spacing
};
struct ImageOverride : StyleOverride {
    float coordinates[4];
    struct Formatting {
        float region[2];
        uint8_t region_scale[2];
        alignas(4) uint8_t type;
        uint8_t align;
    } formatting[2];
    uint32_t set;  // 1 coordinates, 2 formatting
};

void customize(const TextOverride& own, StyleValue& style);   // 0xC8D870
void customize(const ImageOverride& own, StyleValue& style);  // 0xC8D5C0

// 0x00c42ba0, 0x00c42b10, 0x00c42df0. True when the component has another look then.
bool set_opacity(StyleOverride& own, float value);
bool set_color(StyleOverride& own, const float (&color)[4]);
bool set_alignment(TextOverride& own, int down, uint8_t align);

}  // namespace amr::ui
