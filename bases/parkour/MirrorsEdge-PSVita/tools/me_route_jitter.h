// ME_ROUTE_JITTER=N: a route from another start and with a less exact hand. The start is up to 20 units off, and each key
// comes 0 to 2 ticks late. Everything is drawn from N alone, so two builds get the same disturbance.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>

#include "core/movement.h"
#include "core/world.h"

namespace amr {
class RouteJitter {
public:
    RouteJitter() {
        if (const char* seed = std::getenv("ME_ROUTE_JITTER")) {
            enabled_ = true;
            draw_.seed(uint32_t(std::strtoul(seed, nullptr, 0)));
        }
    }
    // She is swept to her new place, so a wall stops her as it does in the game.
    void start(World& w, Object* pawn) {
        if (!enabled_ || !pawn) return;
        const float turn = unit() * 6.2831853f, far = 20.f * std::sqrt(unit());
        const auto before = w.get_vec(pawn, "Location");
        me_move_pawn(w, pawn, {far * std::cos(turn), far * std::sin(turn), 0.f});
        const auto after = w.get_vec(pawn, "Location");
        std::fprintf(stderr, "jitter start %.2f %.2f, she stands %.2f %.2f off\n", double(far * std::cos(turn)),
                     double(far * std::sin(turn)), double(after.x - before.x), double(after.y - before.y));
    }
    // One call for each tick. A key keeps its delay until it is let go, so a press lasts as long as it did.
    uint32_t keys(uint32_t now) {
        if (!enabled_) return now;
        past_[2] = past_[1];
        past_[1] = past_[0];
        past_[0] = now;
        uint32_t out = 0;
        for (unsigned bit = 0; bit < 32; ++bit) {
            const uint32_t key = 1u << bit;
            if ((now & key) && !((past_[1] | past_[2]) & key)) late_[bit] = uint8_t(draw_() % 3);
            out |= past_[late_[bit]] & key;
        }
        return out;
    }

private:
    float unit() { return float(draw_() >> 8) / float(1u << 24); }
    bool enabled_ = false;
    std::mt19937 draw_;
    std::array<uint32_t, 3> past_{};
    std::array<uint8_t, 32> late_{};
};
}  // namespace amr
