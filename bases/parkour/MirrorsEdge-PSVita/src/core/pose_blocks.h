#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

namespace amr {
extern bool pose_slow;

// Each cached placement is bound to the current pair of classes. Never
// retain property pointers. Native or script code may replace either buffer.
struct MoverPoseBlocks {
    int32_t origin = -1, scale = -1, local = -1;
    uint32_t flags = 0, mask = 0, saved_flags = 0;
    bool ready = false;
    std::array<uint8_t, 24 + 28 + 40> bytes{};

    void bind(int32_t location, int32_t rotation, int32_t draw_scale, int32_t axes, int32_t pivot,
              int32_t translation, int32_t component_rotation, int32_t uniform, int32_t component_scale,
              uint32_t absolute_translation, uint32_t absolute_rotation, uint32_t absolute_scale) {
        ready = false;
        origin = -1;
        if (location < 0 || rotation != int64_t(location)+12 || draw_scale < 0 ||
            axes != int64_t(draw_scale)+4 || pivot != int64_t(draw_scale)+16) return;
        // A component may arrange the fields differently, provided they
        // cover exactly ten words with no gaps or overlaps.
        std::array<std::pair<int32_t,int>,4> fields{{
            {translation,12}, {component_rotation,12}, {uniform,4}, {component_scale,12}}};
        std::sort(fields.begin(), fields.end());
        if (fields[0].first < 0) return;
        for (std::size_t i = 1; i < fields.size(); ++i)
            if (fields[i].first != int64_t(fields[i-1].first)+fields[i-1].second) return;
        flags = absolute_translation >> 5;
        mask = 0;
        for (uint32_t flag : {absolute_translation,absolute_rotation,absolute_scale}) {
            if (flag == UINT32_MAX || (flag >> 5) != flags) return;
            mask |= 1u << (flag & 31);
        }
        local = fields.front().first;
        scale = draw_scale;
        origin = location;
    }

    uint32_t bits(const uint8_t* component) const {
        uint32_t word;
        std::memcpy(&word, component + flags, sizeof word);
        return word & mask;
    }
    void capture(const uint8_t* actor, const uint8_t* component) {
        ready = origin >= 0 && actor && component;
        if (!ready) return;
        std::memcpy(bytes.data(), actor + origin, 24);
        std::memcpy(bytes.data()+24, actor + scale, 28);
        std::memcpy(bytes.data()+52, component + local, 40);
        saved_flags = bits(component);
    }
    // Every query asks this of every mover. Vita GCC calls memcmp, so gather
    // the differences of whole words instead: no call and one branch per block.
    template <int Size>
    static uint32_t differ(const uint8_t* a, const uint8_t* b) {
        uint32_t bits = 0;
        for (int i = 0; i < Size; i += 4) {
            uint32_t x, y;
            std::memcpy(&x, a + i, 4);
            std::memcpy(&y, b + i, 4);
            bits |= x ^ y;
        }
        return bits;
    }
    bool matches(const uint8_t* actor, const uint8_t* component) const {
        return ready && actor && component && !differ<24>(bytes.data(), actor + origin) &&
               !differ<28>(bytes.data() + 24, actor + scale) &&
               !(differ<40>(bytes.data() + 52, component + local) | (bits(component) ^ saved_flags));
    }
};
}  // namespace amr
