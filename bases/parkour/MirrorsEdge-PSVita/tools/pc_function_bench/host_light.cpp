// The haze toward the sun and the blur of speed.
#include "core/me_post.h"
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
void read(Bench& b, const char* key, float* out, int count, int at = 0) {
    for (int k = 0; k < count; ++k) out[k] = b.number(std::string(key) + "+" + std::to_string(at + 4 * k));
}
const pcbench::Register haze("haze", [](Bench& b) {
    return [&b] {
        MeHaze h;
        auto* numbers = reinterpret_cast<float*>(&h);  // in the order of the PC
        read(b, "view", numbers, 13, 0x8c);
        read(b, "view", h.sun, 3, 0xc4);
        h.on = b.loose("view+192") & 1;
        if (!(b.loose("ret") = h.shown())) return;
        for (int k = 0; k < 13; ++k) b.number("proxy+" + std::to_string(12 + 4 * k)) = numbers[k];
        for (int k = 0; k < 3; ++k) b.number("proxy+" + std::to_string(64 + 4 * k)) = h.sun[k];
    };
});
const char* const last[] = {"@02057390", "@02057394", "@02057398"};
const char* const heading[] = {"@02057384", "@02057388", "@0205738c"};
const char* const strength = "@02057380";
const pcbench::Register blur("speed_blur", [](Bench& b) {
    return [&b] {
        MeSpeedBlurSettings s;
        s.start_speed = b.number("proxy+16");
        s.forced = b.loose("proxy+28");
        read(b, "proxy", s.forced_way, 3, 32);
        MeSpeedBlur one;
        float eye[3], ahead[3];
        for (int k = 0; k < 3; ++k) {
            one.last[k] = b.number(last[k]);
            one.heading[k] = b.number(heading[k]);
        }
        one.strength = b.number(strength);
        read(b, "view", eye, 3, 0x1d0);
        read(b, "ahead", ahead, 3);
        one.step(s, eye, ahead, b.world.get_float(b.object("info"), "DeltaSeconds") * b.world.get_float(b.object("info"), "TdTimeDilation"));
        for (int k = 0; k < 3; ++k) {
            b.number(last[k]) = one.last[k];
            b.number(heading[k]) = one.heading[k];
        }
        b.number(strength) = one.strength;
    };
});
}  // namespace
