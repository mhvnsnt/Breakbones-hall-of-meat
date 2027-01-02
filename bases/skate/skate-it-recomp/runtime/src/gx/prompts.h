#pragma once
// Controller button prompts: when an Xbox-style controller is in use, the
// game's Wii button icons are replaced (by texture content hash) with
// controller icons drawn here in the same style and resolution (see
// prompts.cpp). The game's menus take alpha from a separate mask
// texture, so each icon also provides a matching mask.
#include <cstdint>
#include <vector>

namespace prompts {

enum Icon { NONE, BTN_A, BTN_B, BTN_X, BTN_Y, BTN_LB, BTN_RB, BTN_START, BTN_BACK, BTN_GUIDE, HIDDEN, CONTROLLER, ICON_COUNT };

struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
};

bool enabled();                   // controller prompts are currently shown
Icon icon_for(uint64_t tex_hash); // game texture (content hash) -> replacement, or NONE
const Image& color(Icon icon);    // RGBA icon
const Image& mask(Icon icon);     // grayscale coverage in RGB and A
const char* name(Icon icon);

// Control-scheme screen pieces (Remote + Nunchuk option) by texture hash.
enum SchemePart { PART_NONE, PART_NUNCHUK, PART_CABLE, PART_REMOTE };
SchemePart scheme_part(uint64_t tex_hash);

// Badge textures of the profile icon screen (used to detect that screen).
bool is_profile_badge(uint64_t tex_hash);

}  // namespace prompts
