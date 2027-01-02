#include "run.h"

namespace run {

Input courseInput(const Player& p) {
    Input in;
    in.aim = true;
    in.forward = 1;
    if (p.gate == 0) in.jump = p.pos.y < -2540;
    if (p.gate == 1) in.jump = p.pos.y < -4630;
    if (p.gate == 2) in.jump = p.pos.x < 1170;
    if (p.gate == 3) in.jump = p.pos.x < -210;
    if (p.gate == 4) in.jump = p.pos.x < -2400;
    if (p.gate == 5) in.jump = p.pos.y > -6290;
    return in;
}

namespace {

bool lap(const Terrain& t, Player& p) {
    int gate = 0;
    for (int i = 0; i < 30 * 120; ++i) {
        p.step(t, courseInput(p));
        if (p.falls || i % 60 == 0 || gate != p.gate) {
            std::printf("%4d gate=%d xyz=%.0f,%.0f,%.0f vz=%.0f grounded=%d jumps=%d vaults=%d\n",
                        i, p.gate, p.pos.x, p.pos.y, p.pos.z, p.velocity.z,
                        p.grounded, p.jumps, p.vaults);
        }
        gate = p.gate;
        if (p.falls) return false;
        if (p.gate == finish) return p.jumps >= 4 && p.vaults >= 1;
    }
    return false;
}

}  // namespace

bool testCourse(const Terrain& t) {
    Player p;
    for (auto g : route)
        if (std::abs(t.floor(g.feet) - g.feet.z) > 2) return false;
    // Approach parallel to the east fence; the same input in open space
    // must not engage the side-running assist.
    Input jump{1};
    jump.jump = true;
    for (float x : {832.f, 1350.f}) {
        Player side;
        side.gate = 2;
        side.pos = {x, -6290, 4224};
        side.velocity.y = -850;
        side.step(t, jump);
        if (side.wall != (x == 832)) return false;
        for (int i = 0; i < 80; ++i) side.step(t, Input{1});
        if (side.wall) return false;
    }
    for (int i = 0; i < 300; ++i) p.step(t, Input{1});
    if (p.pos.y < hurdleHi.y || p.gate || p.jumps) return false;
    for (int i = 0; i < 600 && !p.falls; ++i) p.step(t, i < 45 ? jump : Input{1});
    if (p.falls != 1 || p.gate != 1 || (p.pos - route[1].feet).length() > 1) return false;
    Input restart;
    restart.restart = true;
    p.step(t, restart);
    if (p.gate || p.falls || p.ticks || !lap(t, p)) return false;
    const int elapsed = p.ticks;
    p.step(t, Input{1});
    if (p.ticks != elapsed) return false;
    p.step(t, restart);
    if (!lap(t, p) || p.ticks != elapsed) return false;
    std::printf("PASS: block, fall, checkpoint, restart, two laps in %d ticks each\n", elapsed);
    return true;
}

}  // namespace run
