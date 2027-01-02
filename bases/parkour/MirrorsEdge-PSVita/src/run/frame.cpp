#include "frame.h"

#include <algorithm>

namespace run {
namespace {

constexpr uint32_t red = 0xff3021f6, dark = 0xff2b1c10, white = 0xfff9fcff, ice = 0xffe6d7c1;

void tri(Triangles& out, Vec a, Vec b, Vec c, uint32_t color) {
    for (Vec p : {a, b, c}) out.push_back({p, 0, 0, color});
}

void quad(Triangles& out, Vec a, Vec b, Vec c, Vec d, uint32_t color) {
    tri(out, a, b, c, color);
    tri(out, c, d, a, color);
}

void box(Triangles& out, Vec lo, Vec hi, uint32_t color, uint32_t shade) {
    const Vec x{hi.x - lo.x, 0, 0}, y{0, hi.y - lo.y, 0}, z{0, 0, hi.z - lo.z};
    quad(out, lo, lo + x, lo + x + z, lo + z, color);
    quad(out, lo, lo + y, lo + y + z, lo + z, shade);
    quad(out, hi, hi - x, hi - x - z, hi - z, color);
    quad(out, hi, hi - y, hi - y - z, hi - z, shade);
    quad(out, hi, hi - x, lo + z, hi - y, color);
    quad(out, lo, lo + y, hi - z, lo + x, shade);
}

void rect(Triangles& out, float x, float y, float w, float h, uint32_t color) {
    quad(out, {x,y,0}, {x+w,y,0}, {x+w,y+h,0}, {x,y+h,0}, color);
}

void text(Triangles& out, float x, float y, float size, const char* s, uint32_t color) {
    // Five rows packed into each column. Solid runs keep the HUD in one draw.
    static constexpr const char* font[] = {
        "EHE", "IVG", "PLI", "HLA", "74V", "NL9", "EL9", "1T3", "ALA", "ILE",
        "U5U", "VLA", "EHH", "VHE", "VLH", "V51", "EHT", "V4V", "HVH",
        "8GF", "V4R", "VGG", "V2V", "V6V", "EHE", "V52", "EHU", "V5Q",
        "IL9", "1V1", "FGF", "7O7", "V8V", "R4R", "3S3", "PLJ"
    };
    for (; *s; ++s, x += size * 4) {
        if (*s == '.') rect(out, x, y + 4 * size, size, size, color);
        if (*s == '/') for (int j = 0; j < 3; ++j)
            rect(out, x + j * size, y + (3 - j) * size, size, size, color);
        int index = *s >= 'A' && *s <= 'Z' ? *s - 'A' + 10 : *s - '0';
        if (index < 0 || index >= 36) continue;
        for (int i = 0; i < 3; ++i) {
            char ch = font[index][i];
            int bits = ch >= 'A' ? ch - 'A' + 10 : ch - '0';
            for (int j = 0; j < 5;) {
                if (!(bits & (1 << j))) { ++j; continue; }
                int start = j;
                while (bits & (1 << j)) ++j;
                rect(out, x + size * i, y + size * start, size, size * (j - start), color);
            }
        }
    }
}

void scene(Triangles& out, const Player& p) {
    // A distant skyline fills the area beyond the limited 2D-lightmap cook.
    for (unsigned i = 0; i < 108; ++i) {
        float angle = i * (4 * halfPi / 108), r = 13400 + (i * 751 % 6500);
        Vec a{std::cos(angle) * r, -4200 + std::sin(angle) * r, -6000};
        float h = 10000 + (i * 2387 % 5700);
        box(out, a, a + Vec{1050, 1120, h}, 0xfff3e9d3, 0xffdfc7a9);
        if (i % 3 == 0) box(out, a + Vec{90, 90, h}, a + Vec{780, 910, h+320}, ice, 0xffd5b99a);
    }
    box(out, hurdleLo, hurdleHi, red, 0xff180dad);
    for (float x : {1960.f, 2590.f})
        box(out, {x,-2832,4991}, {x+70,-2758,5106}, white, ice);
    // Take-off stripes on the ramp and on the second roof.
    for (float y : {-4610.f, -4680.f}) {
        float z = 4771 + (y + 4620) * 0.61f;
        quad(out, {2060,y,z}, {2560,y,z}, {2560,y+33,z+21}, {2060,y+33,z+21}, red);
    }
    for (float x : {-240.f, -165.f})
        box(out, {x,-6670,4223}, {x+35,-6250,4228}, red, red);
    if (p.gate == finish) return;
    const Vec target = route[p.gate + 1].feet;
    const float yaw = route[p.gate].yaw;
    const Vec across{-std::sin(yaw), std::cos(yaw), 0};
    for (float side : {-1.f, 1.f}) {
        Vec foot = target + across * (225 * side);
        box(out, foot - Vec{8,8,16}, foot + Vec{8,8,235}, red, red);
        box(out, foot - Vec{9,9,-185}, foot + Vec{9,9,204}, white, white);
    }
    for (float z : {312.f, 359.f}) {
        Vec center = target + Vec{0,0,z + 10 * std::sin(p.ticks * 0.04f)};
        for (float sign : {-1.f,1.f}) {
            Vec end = center + across * (sign * 72) + Vec{0,0,41};
            quad(out, center, end, end + Vec{0,0,24}, center + Vec{0,0,24}, red);
        }
    }
}

}  // namespace

void Frame::build(const Player& p, bool vita) {
    props.clear();
    hud.clear();
    sky.clear();
    float cy = std::cos(p.yaw), sy = std::sin(p.yaw);
    float cp = std::cos(p.pitch), sp = std::sin(p.pitch);
    Vec eye = p.pos + Vec{0,0,161 - p.landing + 3 * std::sin(p.stride)};
    Vec forward{cy * cp, sy * cp, sp}, right{-sy, cy, 0}, up{-cy * sp, -sy * sp, cp};
    const float f = 1.53f - 0.00011f * p.speed();
    Vec x = (right * std::cos(p.roll) + up * std::sin(p.roll)) * (f * 544 / 960);
    Vec y = (up * std::cos(p.roll) - right * std::sin(p.roll)) * f;
    const float nearZ = 7, farZ = 48000;
    Vec z = forward * ((farZ + nearZ) / (farZ - nearZ));
    int i = 0;
    for (Vec v : {x, y, z, forward}) {
        camera[i] = v.x;
        camera[i + 4] = v.y;
        camera[i + 8] = v.z;
        camera[i + 12] = -eye.dot(v);
        ++i;
    }
    camera[14] -= 2 * farZ * nearZ / (farZ - nearZ);

    float horizon = std::clamp(305.f + p.pitch * 330, 40.f, 720.f);
    rect(sky, 0, 0, 960, horizon, 0xffffa34b);
    for (auto& v : sky) if (v.pos.y > 0) v.color = 0xfffff7eb;
    if (horizon < 544) rect(sky, 0, horizon, 960, 544 - horizon, 0xfffff7eb);
    scene(props, p);

    char buf[80];
    rect(hud, 22, 20, 182, 47, dark);
    rect(hud, 22, 20, 5, 47, red);
    text(hud, 38, 30, 2, "ROOF RUN", white);
    std::snprintf(buf, sizeof buf, "%d/%d", p.gate, finish);
    text(hud, 146, 30, 3, buf, white);
    for (int j = 0; j < finish; ++j)
        rect(hud, 38 + j * 26, 51, 23, 5, j < p.gate ? red : 0xff796349);
    rect(hud, 799, 20, 139, 47, dark);
    std::snprintf(buf, sizeof buf, "%06.2f", p.ticks / 120.0);
    text(hud, 811, 31, 5, buf, white);
    if (p.gate == finish) {
        rect(hud, 310, 210, 340, 124, dark);
        rect(hud, 310, 210, 340, 6, red);
        text(hud, 369, 236, 7, "FINISHED", white);
        text(hud, 371, 290, 3, vita ? "START / RUN AGAIN" : "R / RUN AGAIN", ice);
        return;
    }
    Vec delta = route[p.gate + 1].feet - p.pos;
    const float angle = std::remainder(std::atan2(delta.y, delta.x) - p.yaw, 4 * halfPi);
    const float dx = std::sin(angle), dy = -std::cos(angle);
    rect(hud, 432, 20, 96, 32, dark);
    tri(hud, {451 + dx*12,36 + dy*12,0}, {451 - dx*7 + dy*8,36 - dy*7 - dx*8,0},
        {451 - dx*7 - dy*8,36 - dy*7 + dx*8,0}, red);
    std::snprintf(buf, sizeof buf, "%02d M", int(delta.length() / 100 + 0.5f));
    text(hud, 471, 29, 3, buf, white);
    rect(hud, 477, 269, 6, 6, dark);
    rect(hud, 478, 270, 4, 4, white);
    const char* cues[] = {"JUMP THE RED RAIL", "JUMP ON THE STRIPES", "HOLD JUMP / FENCE",
                          "JUMP ON THE STRIPES", "VAULT THE DUCT", "HOLD JUMP / WALL"};
    const char* cue = p.wall ? "WALL RUN" : p.vaultTime > 0 ? "VAULT" : cues[p.gate];
    if (!p.started) cue = vita ? "STICKS / MOVE AND LOOK    X / JUMP    R / AIM" :
                                 "ZQSD OR WASD / MOVE    SPACE / JUMP    SHIFT / AIM";
    const bool takeoff = p.grounded && ((p.gate == 1 && p.pos.y < -4430 && p.pos.y > -4950) ||
                                         (p.gate == 3 && p.pos.x < -90 && p.pos.x > -430));
    if (takeoff) {
        rect(hud, 396, 345, 168, 37, red);
        text(hud, 419, 354, 4, "JUMP NOW", white);
    }
    rect(hud, 22, 483, 916, 40, dark);
    text(hud, 38, 496, 3, cue, white);
    std::snprintf(buf, sizeof buf, "%02d KM/H", int(p.speed() * 0.036f));
    text(hud, 814, 496, 3, buf, white);
    rect(hud, 22, 521, 916 * std::min(1.f, p.speed() / 1020), 3, red);
}

}  // namespace run
