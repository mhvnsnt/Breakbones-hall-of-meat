// The bar of a time trial: one part for each stretch of the race, and a text beside each. No object here, so that a
// bench can run it. The PC functions are 0x0127a450 (what each part says) and 0x01279360 (where it goes).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace amr::ui {

// The number of each part as the player reads it: the rounded parts add up to the rounded whole, and the last one
// takes the difference. `scale` is 100 for hundredths of a second, 1.0936133 for yards.
std::vector<int32_t> race_numbers(const std::vector<float>& parts, float scale);

struct RaceBar {
    float edges[4] = {};              // left, top, right, bottom
    std::vector<float> parts;         // SectionPctLength
    bool lying = false;               // bHorisontalBar
    float across = 0.f;               // BarPctPosition
    float shadow[2] = {};             // DropShadowHorisontalOffset, DropShadowVerticalOffset
    bool shaded = false;              // bDrawDropShadow. The PC gives no width to the shadow of an upright bar: nothing to see
};

// The whole bar is laid out upright. A lying one is turned a quarter around its own middle after that.
struct RacePlace {
    float left = 0.f, top = 0.f, length = 0.f;
    float turn[2] = {};               // of a lying bar: a point x, y goes to turn[0] - y, turn[1] + x
};
RacePlace race_place(const RaceBar& bar);
void race_point(const RaceBar& bar, const RacePlace& place, float& x, float& y);

struct RaceTile {
    enum Piece : uint8_t { Top, Middle, Bottom } piece;
    float x, y, w, h;                 // before the turn
};
// The three tiles of the part `i`. `end` is where it ends, and then where the next one does.
void race_tiles(const RaceBar& bar, const RacePlace& place, size_t i, float& end, RaceTile (&out)[3]);

struct RaceText {
    float x = 0.f, y = 0.f;
    bool whole = false;               // on whole pixels
};
// Where the text of the part `i` goes, and its shadow, which is drawn over it. `w` and `h` are whole pixels.
void race_texts(const RaceBar& bar, const RacePlace& place, size_t i, int32_t w, int32_t h, float& end, RaceText& text,
                RaceText& shadow);

}  // namespace amr::ui
