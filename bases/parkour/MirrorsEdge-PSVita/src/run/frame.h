#pragma once

#include "run.h"

namespace run {

using Triangles = std::vector<Vertex>;

struct Frame {
    float camera[16]{};
    static constexpr float screen[16] = {
        1.f / 480, 0, 0, 0, 0, -1.f / 272, 0, 0,
        0, 0, 1, 0, -1, 1, 0, 1
    };
    Triangles sky, props, hud;
    void build(const Player& p, bool vita);
};

}  // namespace run
