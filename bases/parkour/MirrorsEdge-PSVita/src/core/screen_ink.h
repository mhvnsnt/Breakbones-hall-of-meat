// Words that lie over a picture that the processor draws, the film of a load or the still page: a few blocks of 4x4
// pixels, ready to be mixed. docs/engine/rule-films-while-loading.md
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace amr {

namespace ui {
class PicturePack;
}

// The letters of a load, as rectangles of the pages of their fonts. It names nothing of the level that made it.
struct LoadingWords {
    struct Letter {
        uint16_t page = 0;
        float x = 0, y = 0, w = 0, h = 0;      // in pixels of the screen
        float u0 = 0, v0 = 0, u1 = 0, v1 = 0;
        float color[4] = {};                    // linear, alpha included
    };
    std::vector<std::string> pages;  // paths of the textures
    std::vector<Letter> letters;     // drawn in this order
    explicit operator bool() const { return !letters.empty(); }
};

class ScreenInk {
public:
    // Reads the letters from the pack. False: nothing to draw, `why` says what is missing if there were letters.
    bool make(const LoadingWords& words, const ui::PicturePack& pack, int width, int height, std::string* why = nullptr);
    // Over the picture at `pixels`, A8B8G8R8. `stride` counts pixels.
    void draw(uint32_t* pixels, size_t stride) const;
    // Of one block, 16 pixels in rows. The blocks of the screen are asked for in rising order from `at`, which starts at 0.
    void mix(size_t block, uint32_t* pixels, size_t* at) const;
    explicit operator bool() const { return !blocks_.empty(); }
    size_t memory() const { return blocks_.capacity() * 4 + texels_.capacity(); }

private:
    int across_ = 0;                 // blocks in a row of the screen
    std::vector<uint32_t> blocks_;   // rising
    std::vector<uint8_t> texels_;    // 16 for each: r g b times its opacity, and what is left of the picture below
};

}  // namespace amr
