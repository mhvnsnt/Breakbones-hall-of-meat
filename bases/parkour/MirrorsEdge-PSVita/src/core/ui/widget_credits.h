// The names that go up the screen: TdUIScene_TdCredits. Knows neither the VM nor the drawing, so that a bench runs it.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/ui/widget_text.h"

namespace amr::ui {

struct Credits {
    struct Part {
        std::string header;
        std::vector<std::string> names;
    };
    struct Block {
        std::string header;
        std::vector<Part> parts;
    };
    enum Kind : uint8_t { Name, PartHeader, BlockHeader };  // Fonts of the scene, in this order

    // The fields of the scene.
    int32_t most = 0;           // MaxBlocksToRead
    int32_t count = 0;          // NumBlocks
    int32_t offset = 0;         // BlockWindowOffset
    float start = 0.f;          // StartTime
    float speed = 0.f;          // ScrollSpeed, seconds for the height of the panel
    float shift = 0.f;          // BlockYOffset
    bool last = false;          // bIsFinalCredits

    std::vector<Block> blocks;  // CreditBlocks

    std::function<std::string(const std::string& key)> text;
    std::function<Extent(Kind font, const std::string& line)> measure;
    std::function<void(Kind font, float x, float y, const std::string& line)> draw;

    void read();  // 0x012771c0: the first blocks, or one more in place of the first
    // 0x01277a30, `x`, `width`, `height` and `bottom` are the ones of the panel. True: the scene says that it is over.
    bool show(float now, float x, float bottom, float width, float height);
};

}  // namespace amr::ui
