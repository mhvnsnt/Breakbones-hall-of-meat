// Controller button prompt icons, drawn procedurally (no image assets).
//
// They match the game's own prompt icons: the same 32x32 resolution, a flat,
// slightly uneven painted disc with a thin dark outline, a bit darker along the
// lower right edge, and a bold black glyph a third of the icon high. Face
// buttons keep the usual A green / B red / X blue / Y yellow; shoulder
// buttons are wide plates, Start / Back discs with an arrow.
#include "prompts.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "../config.h"

namespace host_input {
bool gamepad_connected();
}

namespace prompts {
namespace {

struct V2 {
    float x, y;
};
using Stroke = std::vector<V2>;  // polyline, glyph space: x 0..width, y 0..1 (down)

struct Glyph {
    float width;
    std::vector<Stroke> strokes;
};

void arc(Stroke& s, float cx, float cy, float r, float a0, float a1, int n = 14) {
    for (int i = 0; i <= n; i++) {
        float a = a0 + (a1 - a0) * i / n;
        s.push_back({cx + r * std::cos(a), cy + r * std::sin(a)});
    }
}

const float kPi = 3.14159265f;

Glyph glyph(char c) {
    Glyph g{0.72f, {}};
    switch (c) {
    case 'A':
        g.width = 0.78f;
        g.strokes = {{{0.06f, 1}, {0.39f, 0}, {0.72f, 1}}, {{0.20f, 0.64f}, {0.58f, 0.64f}}};
        break;
    case 'B': {
        g.width = 0.70f;
        Stroke s{{0.08f, 1}, {0.08f, 0}, {0.38f, 0}};
        arc(s, 0.38f, 0.24f, 0.24f, -kPi / 2, kPi / 2);
        s.push_back({0.08f, 0.48f});
        Stroke t{{0.08f, 0.48f}, {0.40f, 0.48f}};
        arc(t, 0.40f, 0.74f, 0.26f, -kPi / 2, kPi / 2);
        t.push_back({0.08f, 1});
        g.strokes = {s, t};
        break;
    }
    case 'L':
        g.width = 0.58f;
        g.strokes = {{{0.08f, 0}, {0.08f, 1}, {0.52f, 1}}};
        break;
    case 'R': {
        g.width = 0.70f;
        Stroke s{{0.08f, 1}, {0.08f, 0}, {0.38f, 0}};
        arc(s, 0.38f, 0.25f, 0.25f, -kPi / 2, kPi / 2);
        s.push_back({0.08f, 0.50f});
        g.strokes = {s, {{0.34f, 0.50f}, {0.64f, 1}}};
        break;
    }
    case 'X':
        g.width = 0.74f;
        g.strokes = {{{0.06f, 0}, {0.68f, 1}}, {{0.68f, 0}, {0.06f, 1}}};
        break;
    case 'Y':
        g.width = 0.74f;
        g.strokes = {{{0.06f, 0}, {0.37f, 0.52f}, {0.68f, 0}}, {{0.37f, 0.52f}, {0.37f, 1}}};
        break;
    }
    return g;
}

float seg_dist(V2 p, V2 a, V2 b) {
    float vx = b.x - a.x, vy = b.y - a.y, wx = p.x - a.x, wy = p.y - a.y;
    float t = std::clamp((wx * vx + wy * vy) / std::max(1e-6f, vx * vx + vy * vy), 0.0f, 1.0f);
    float dx = wx - vx * t, dy = wy - vy * t;
    return std::sqrt(dx * dx + dy * dy);
}

// Pixel-space strokes of a text string centered at (cx, cy) with cap height h.
std::vector<Stroke> layout(const char* text, float cx, float cy, float h) {
    float gap = 0.16f, total = 0;
    std::vector<Glyph> gs;
    for (const char* t = text; *t; t++) gs.push_back(glyph(*t));
    for (size_t i = 0; i < gs.size(); i++) total += gs[i].width + (i ? gap : 0);
    float x = cx - total * h / 2, y0 = cy - h / 2;
    std::vector<Stroke> out;
    for (auto& g : gs) {
        for (auto& s : g.strokes) {
            Stroke o;
            for (auto& v : s) o.push_back({x + v.x * h, y0 + v.y * h});
            out.push_back(o);
        }
        x += (g.width + gap) * h;
    }
    return out;
}

float strokes_dist(const std::vector<Stroke>& ss, V2 p) {
    float d = 1e9f;
    for (auto& s : ss)
        for (size_t i = 0; i + 1 < s.size(); i++) d = std::min(d, seg_dist(p, s[i], s[i + 1]));
    return d;
}

struct Color {
    float r, g, b;
};

struct Style {
    enum Shape { DISC, PILL } shape = DISC;
    Color base{0.92f, 0.92f, 0.92f};  // the game's off-white
    const char* text = nullptr;
    int arrow = 0;  // +1 right (Start), -1 left (Back)
    bool ring = false;
};

constexpr int kSize = 32;  // as the game's icons

// Signed distance to the button body (negative inside), in pixels.
float body_dist(const Style& st, V2 p, float& radius) {
    float c = kSize / 2.0f;
    if (st.shape == Style::DISC) {
        radius = 11.0f;
        return std::hypot(p.x - c, p.y - c) - radius;
    }
    float hw = 13.0f, hh = 8.0f, r = 3.5f;
    radius = hh;
    float qx = std::fabs(p.x - c) - (hw - r), qy = std::fabs(p.y - c) - (hh - r);
    float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
}


// Smooth random brightness (-1..1) in patches of about 5 pixels, like the
// uneven paint of the game's icons.
float patches(float x, float y) {
    auto at = [](int ix, int iy) {
        uint32_t h = (uint32_t)ix * 374761393u + (uint32_t)iy * 668265263u;
        h = (h ^ (h >> 13)) * 1274126177u;
        return (float)((h ^ (h >> 16)) & 1023) / 511.5f - 1.0f;
    };
    x /= 5.0f;
    y /= 5.0f;
    int ix = (int)std::floor(x), iy = (int)std::floor(y);
    float fx = x - (float)ix, fy = y - (float)iy;
    float a = at(ix, iy) + (at(ix + 1, iy) - at(ix, iy)) * fx, b = at(ix, iy + 1) + (at(ix + 1, iy + 1) - at(ix, iy + 1)) * fx;
    return a + (b - a) * fy;
}

void render(const Style& st, Image& col, Image& msk) {
    col.w = col.h = msk.w = msk.h = kSize;
    col.rgba.assign(kSize * kSize * 4, 0);
    msk.rgba.assign(kSize * kSize * 4, 0);
    const float c = kSize / 2.0f, outline = 1.0f;
    float rad = 0;
    std::vector<Stroke> text;
    if (st.text) text = layout(st.text, c, c, st.shape == Style::DISC ? 10.0f : 8.5f);
    const float half_stroke = st.shape == Style::DISC ? 1.15f : 1.0f;
    auto arrow_dist = [&](V2 p) {  // filled triangle (Start / Back)
        float dir = (float)st.arrow;
        V2 a{c + dir * 5.0f, c}, b{c - dir * 3.5f, c - 5.0f}, d{c - dir * 3.5f, c + 5.0f};
        auto edge = [](V2 p0, V2 p1, V2 q) { return (p1.x - p0.x) * (q.y - p0.y) - (p1.y - p0.y) * (q.x - p0.x); };
        float e1 = edge(a, b, p), e2 = edge(b, d, p), e3 = edge(d, a, p);
        bool in = (e1 <= 0 && e2 <= 0 && e3 <= 0) || (e1 >= 0 && e2 >= 0 && e3 >= 0);
        return in ? -1.0f : 1.0f;
    };
    const int ss = 6;  // supersampling per axis
    for (int y = 0; y < kSize; y++) {
        for (int x = 0; x < kSize; x++) {
            float acc[3] = {}, cov = 0;
            for (int sy = 0; sy < ss; sy++) {
                for (int sx = 0; sx < ss; sx++) {
                    V2 p{x + (sx + 0.5f) / ss, y + (sy + 0.5f) / ss};
                    float d = body_dist(st, p, rad);
                    if (d > outline) continue;
                    cov += 1;
                    if (d > 0) continue;  // black outline
                    bool ink = (!text.empty() && strokes_dist(text, p) < half_stroke) || (st.arrow && arrow_dist(p) < 0);
                    if (st.ring) {
                        float rr = std::hypot(p.x - c, p.y - c);
                        ink |= std::fabs(rr - 5.5f) < 1.1f || rr < 1.8f;
                    }
                    float shade = 1.0f + 0.055f * patches(p.x, p.y);
                    float side = ((p.x - c) + (p.y - c)) / (1.414f * rad);  // -1 upper left .. 1 lower right
                    if (d > -1.2f && side > 0.2f) shade *= 0.80f;
                    const float base[3] = {st.base.r, st.base.g, st.base.b};
                    for (int k = 0; k < 3; k++) acc[k] += ink ? 0.05f : std::min(1.0f, base[k] * shade);
                }
            }
            const float n = (float)(ss * ss);
            uint8_t* cp = &col.rgba[(size_t)(y * kSize + x) * 4];
            uint8_t* mp = &msk.rgba[(size_t)(y * kSize + x) * 4];
            // (Outside is black, as in the game's icons; the mask cuts it off.)
            for (int k = 0; k < 3; k++) cp[k] = (uint8_t)std::lround(acc[k] / n * 255);
            cp[3] = mp[0] = mp[1] = mp[2] = mp[3] = (uint8_t)std::lround(cov / n * 255);
        }
    }
}

// Generic gamepad line art for the control-scheme screen, in the style of the
// game's Wii Remote drawings: white body, thin gray outlines.
float smin(float a, float b, float k) {
    float h = std::clamp(0.5f + 0.5f * (b - a) / k, 0.0f, 1.0f);
    return b + (a - b) * h - k * h * (1 - h);
}
float rbox(V2 p, float cx, float cy, float hx, float hy, float r) {
    float qx = std::fabs(p.x - cx) - (hx - r), qy = std::fabs(p.y - cy) - (hy - r);
    float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
}
float capsule(V2 p, V2 a, V2 b, float r) { return seg_dist(p, a, b) - r; }
float circle(V2 p, float cx, float cy, float r) { return std::hypot(p.x - cx, p.y - cy) - r; }

void render_controller(Image& col, Image& msk) {
    // Layout is authored on a 384x256 grid and rendered at 1.25x.
    const float k = 1.25f;
    const int W = (int)(384 * k), H = (int)(256 * k), ss = 3;
    col.w = msk.w = W;
    col.h = msk.h = H;
    col.rgba.assign(W * H * 4, 0);
    msk.rgba.assign(W * H * 4, 0);
    const float lw = 2.2f / k;  // main outline (grid units)
    const float lw2 = 1.5f / k; // inner detail lines
    const Color line{0.40f, 0.40f, 0.40f}, detail{0.62f, 0.62f, 0.62f};
    const Color face[4] = {{0.55f, 0.80f, 0.40f}, {0.90f, 0.42f, 0.38f}, {0.45f, 0.62f, 0.92f}, {0.96f, 0.84f, 0.38f}};
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            float ar = 0, ag = 0, ab = 0, aa = 0;
            for (int sy = 0; sy < ss; sy++) {
                for (int sx = 0; sx < ss; sx++) {
                    V2 p{(x + (sx + 0.5f) / ss) / k, (y + (sy + 0.5f) / ss) / k};
                    bool have = false;
                    Color c{0, 0, 0};
                    // Soft top-to-bottom shading of white plastic, like the game's Remote drawings.
                    float shade = 1.0f - 0.07f * std::clamp((p.y - 40.0f) / 200.0f, 0.0f, 1.0f);
                    Color white{0.98f * shade, 0.98f * shade, 0.98f * shade};
                    auto fill = [&](float d, Color f, Color edge, float w) {
                        if (d < 0) { c = f; have = true; }
                        if (std::fabs(d) < w / 2) { c = edge; have = true; }
                    };
                    auto stroke = [&](float d, Color e, float w) {
                        if (std::fabs(d) < w / 2) { c = e; have = true; }
                    };
                    // Shoulder bumpers, tucked behind the top edge and angled outward.
                    auto bumper = [&](float cx, float sgn) {
                        V2 q{p.x, p.y + sgn * (p.x - cx) * 0.10f};
                        return rbox(q, cx, 50, 50, 11, 10);
                    };
                    fill(bumper(116, 1), white, line, lw);
                    fill(bumper(268, -1), white, line, lw);
                    // Body: wide rounded top blended into two grips that splay outward.
                    float body = rbox(p, 192, 100, 128, 50, 44);
                    body = smin(body, capsule(p, {112, 118}, {84, 206}, 40), 30);
                    body = smin(body, capsule(p, {272, 118}, {300, 206}, 40), 30);
                    // Shallow notch between the grips.
                    body = std::max(body, -circle(p, 192, 236, 40));
                    fill(body, white, line, lw);
                    if (body < -lw / 2) {
                        // Seam line following the top edge.
                        stroke(rbox(p, 192, 96, 118, 40, 36), detail, lw2);
                        // Left stick (upper left): base ring, cap ring, cap dimple.
                        fill(circle(p, 120, 96, 23), {0.93f, 0.93f, 0.93f}, line, lw);
                        stroke(circle(p, 120, 96, 15), detail, lw2);
                        stroke(circle(p, 120, 96, 5), detail, lw2);
                        // Right stick (lower right).
                        fill(circle(p, 234, 150, 23), {0.93f, 0.93f, 0.93f}, line, lw);
                        stroke(circle(p, 234, 150, 15), detail, lw2);
                        stroke(circle(p, 234, 150, 5), detail, lw2);
                        // D-pad (lower left) in a round well.
                        stroke(circle(p, 150, 150, 24), detail, lw2);
                        float plus = std::min(rbox(p, 150, 150, 20, 7, 2), rbox(p, 150, 150, 7, 20, 2));
                        fill(plus, white, line, lw);
                        // Face buttons: A bottom, B right, X left, Y top.
                        const V2 fb[4] = {{268, 118}, {290, 96}, {246, 96}, {268, 74}};
                        for (int i = 0; i < 4; i++) fill(circle(p, fb[i].x, fb[i].y, 9.5f), face[i], line, lw);
                        // Center: guide ring, back and start.
                        fill(circle(p, 192, 76, 14), white, line, lw);
                        stroke(circle(p, 192, 76, 8), detail, lw2);
                        fill(rbox(p, 164, 100, 7, 4.5f, 4.5f), white, line, lw);
                        fill(rbox(p, 220, 100, 7, 4.5f, 4.5f), white, line, lw);
                    }
                    if (have) {
                        ar += c.r;
                        ag += c.g;
                        ab += c.b;
                        aa += 1;
                    }
                }
            }
            uint8_t* cp = &col.rgba[(y * W + x) * 4];
            uint8_t* mp = &msk.rgba[(y * W + x) * 4];
            if (aa > 0) {
                cp[0] = (uint8_t)std::lround(ar / aa * 255);
                cp[1] = (uint8_t)std::lround(ag / aa * 255);
                cp[2] = (uint8_t)std::lround(ab / aa * 255);
            }
            cp[3] = (uint8_t)std::lround(aa / (ss * ss) * 255);
            mp[0] = mp[1] = mp[2] = mp[3] = cp[3];
        }
    }
}

struct Set {
    std::array<Image, ICON_COUNT> col, msk;
    Set() {
        for (int i = 1; i < ICON_COUNT; i++) {
            Style st;
            switch ((Icon)i) {
            case BTN_A: st.base = {0.45f, 0.78f, 0.30f}; st.text = "A"; break;
            case BTN_B: st.base = {0.88f, 0.30f, 0.26f}; st.text = "B"; break;
            case BTN_X: st.base = {0.32f, 0.52f, 0.90f}; st.text = "X"; break;
            case BTN_Y: st.base = {0.96f, 0.80f, 0.22f}; st.text = "Y"; break;
            case BTN_LB: st.shape = Style::PILL; st.text = "LB"; break;
            case BTN_RB: st.shape = Style::PILL; st.text = "RB"; break;
            case BTN_START: st.arrow = 1; break;
            case BTN_BACK: st.arrow = -1; break;
            case BTN_GUIDE: st.ring = true; break;
            case HIDDEN:
                col[i].w = col[i].h = msk[i].w = msk[i].h = 4;
                col[i].rgba.assign(64, 0);
                msk[i].rgba.assign(64, 0);
                continue;
            case CONTROLLER:
                render_controller(col[i], msk[i]);
                continue;
            default: break;
            }
            render(st, col[i], msk[i]);
        }
    }
};

const Set& set() {
    static Set s;
    return s;
}

// Game prompt textures (content hash of the decoded CMPR data, PAL RVSP69)
// -> replacement. Wii -> controller mapping follows the Skate 3 scheme:
// A -> A, B -> B, 1 -> LB, 2 -> RB, + -> Start, - -> Back, Home -> Guide.
const std::unordered_map<uint64_t, Icon>& table() {
    static const std::unordered_map<uint64_t, Icon> t = {
        {0xb760c8e590e35c5cull, BTN_A},
        {0x4877f68211fe234eull, BTN_B},
        {0x46540c0b82d90d43ull, BTN_LB},
        // In-game LB panel (teleport / new session marker): its own 1 and 2.
        {0x5c2ff9b8c6cc6f70ull, BTN_LB},
        {0xc6c85c8091db115bull, BTN_RB},
    };
    return t;
}

}  // namespace

bool enabled() {
    switch (config::s.button_prompts) {
    case config::PROMPTS_WII: return false;
    case config::PROMPTS_XBOX: return true;
    default: return host_input::gamepad_connected();
    }
}

Icon icon_for(uint64_t tex_hash) {
    auto& t = table();
    auto it = t.find(tex_hash);
    return it == t.end() ? NONE : it->second;
}

SchemePart scheme_part(uint64_t h) {
    switch (h) {
    case 0x00ba7e5d424addddull: case 0x2d9ceed2c4ef7e2aull: return PART_NUNCHUK;
    case 0xa835ef4f75178b49ull: case 0x11332658f2a1b18aull: return PART_CABLE;
    case 0x8fade675172a5662ull: return PART_REMOTE;
    default: return PART_NONE;
    }
}

// Profile icon screen ("Select your profile icon"): the badge textures of
// every page. Several of them drawn in one frame identify the screen.
bool is_profile_badge(uint64_t h) {
    static const std::unordered_set<uint64_t> badges = {
    0x0015780f5b805b02ull,
    0x07b5d4469164a0e9ull,
    0x07d91f83d73b8dfeull,
    0x0873c2b569886ca7ull,
    0x114ff004ae6360edull,
    0x11bb520f676d49ffull,
    0x12e2baf31b90f2dfull,
    0x1703d1c5e807b4dbull,
    0x1791f55f9551e0daull,
    0x1aa9793a92752660ull,
    0x1baa771639fa53a4ull,
    0x1d80f99c7c76d5e8ull,
    0x1e9bbd6c53970ffbull,
    0x20495f4eed3c0096ull,
    0x24abe677e0295091ull,
    0x25b2e497fbcee4abull,
    0x31c6dc7829bb8eb6ull,
    0x325fae538b1a9a59ull,
    0x3d02b7e5bde86ad1ull,
    0x3de9beaa472d7ff6ull,
    0x3fca84d6a3030f0aull,
    0x43f0abeea5966309ull,
    0x471ac2f743d67aa4ull,
    0x4821fcf47c48d81full,
    0x516c1950e7cf916bull,
    0x55e3918c80fdea80ull,
    0x57198f95607be81dull,
    0x587eb66e0c901ad3ull,
    0x589c0a2365e1b527ull,
    0x5957d4388566c748ull,
    0x5995cc1e329b16e2ull,
    0x5b91b7d5d4d7f4a9ull,
    0x5c289284d8fc42a7ull,
    0x653f18a69480de38ull,
    0x658b54215ab73e76ull,
    0x67e369ae95594805ull,
    0x680507a13fa92dccull,
    0x77cb92b5806a87e7ull,
    0x78f7a1e845a9e745ull,
    0x81fbdad20a5768ffull,
    0x8204bfa17477f5deull,
    0x82d4bf22bcc2765cull,
    0x886957553441fa9dull,
    0x8ef4b534b0b98d8dull,
    0x8f7b3b3ca0a1f738ull,
    0x95ea24ff2c68d116ull,
    0x96c2fae516223df0ull,
    0x9bf7f1fefb36a0dbull,
    0xa1678805a9efa780ull,
    0xa33aa5456671bb5eull,
    0xa5389bdbe8ba83e4ull,
    0xb4baca479c41c23aull,
    0xb56c2b1edbafba89ull,
    0xb5d8a10067b35e7bull,
    0xbd814968890e9ffeull,
    0xc06985e8cd744c3full,
    0xc2d7dab428ff2a3cull,
    0xc7af11d21f7fe9a9ull,
    0xccb51abb7493ac93ull,
    0xcdfcb823c4f21035ull,
    0xced6f586efb7bb20ull,
    0xd3c0b4c41db52366ull,
    0xd4038021455769b3ull,
    0xd5d7d254cf79d4efull,
    0xd75f9af6a677612aull,
    0xd8aa21f5dc0cb079ull,
    0xda2697aab3ebbe3dull,
    0xe19d23ef5fbb64dcull,
    0xe8f0d2999dac8f3aull,
    0xee43e53c2bb89888ull,
    0xf04e482b26b56c27ull,
    0xf18e1a6cebb32435ull,
    0xf2b50a5630642bcdull,
    0xf76c6ee9e2e52515ull,
    0xfff416350a7cf5dbull
    };
    return badges.count(h) != 0;
}

const Image& color(Icon icon) { return set().col[icon]; }
const Image& mask(Icon icon) { return set().msk[icon]; }

const char* name(Icon icon) {
    static const char* n[] = {"none", "a", "b", "x", "y", "lb", "rb", "start", "back", "guide", "hidden", "controller"};
    return n[icon];
}

}  // namespace prompts
