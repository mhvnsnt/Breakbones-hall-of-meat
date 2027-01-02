#include "core/ui/widget_image.h"

#include <cmath>

// Kept in the order of the PC program: a step in `double` there is one here, the others are in `float`.
namespace amr::ui {
namespace {

constexpr double kNothing = 0.0001;  // 0x01a95ba0
enum { Center = 1, Right = 2 };      // EUIAlignment

void shift(float& at, uint8_t align, float room) {
    if (align == Center) at += room * .5f;
    else if (align == Right) at += room;
}
float apart(float a, float b) { return float(std::fabs(double(a) - double(b))); }

// 0xC1FA70. Fits the picture into the box along one axis.
void fit(int axis, const float* size, const Adjust* adjust, const uint8_t* align, const ImageBox& box, ImageBox& to) {
    float* at[2] = {&to.x, &to.y};
    float* room[2] = {&to.w, &to.h};
    const float full[2] = {box.w, box.h};
    const auto extent = [&](int i) { return box.extent[i] > 0.f ? box.extent[i] : size[i]; };
    const float wide = extent(axis);
    float& part = to.coordinates[2 + axis];
    if (part == 0.f || std::isnan(part)) part = wide;
    switch (adjust[axis]) {
    case Adjust::None: {
        const float rest = apart(wide, full[axis]);
        if (wide > full[axis]) {
            part *= full[axis] / wide;
            shift(to.coordinates[axis], align[axis], rest);
        } else {
            *room[axis] = wide;
            shift(*at[axis], align[axis], rest);
        }
        break;
    }
    case Adjust::Justified: {
        if (axis != 0) break;
        const float picture = extent(1) / wide, place = to.h / to.w;
        if (picture > place) {
            to.w = to.w / picture * place;
            shift(to.x, align[0], apart(to.w, box.w));
        } else if (place > picture) {
            to.h = to.h / place * picture;
            shift(to.y, align[1], apart(to.h, box.h));
        }
        break;
    }
    case Adjust::Bound:
        *room[axis] = wide;
        shift(*at[axis], align[axis], full[axis] - wide);
        break;
    default: break;
    }
}

// 0xC24510
void tile(const float* size, double x, double y, double w, double h, double u, double v, double ul, double vl, std::vector<Tile>& out) {
    const float a = 1.f / size[0], b = 1.f / size[1];
    out.push_back({float(x), float(y), float(w), float(h), a * float(u), b * float(v), a * float(ul), b * float(vl)});
}

// 0xC24A90. The corners keep their size, and one texel of the middle fills the rest.
void stretch(const float* size, const Adjust* adjust, const ImageBox& b, std::vector<Tile>& out) {
    const float x = b.x, y = b.y, w = b.w, h = b.h;
    const float u = b.coordinates[0], v = b.coordinates[1], ul = b.coordinates[2], vl = b.coordinates[3];
    const float aw = std::fabs(w), ah = std::fabs(h), hu = ul * .5f, hv = vl * .5f;
    const float rw = ul > 0.f ? aw - ul : aw + ul;
    const float rh = vl > 0.f ? ah - vl : aw + vl;  // the width, in the PC game too
    const bool across = aw > ul && adjust[0] == Adjust::Stretch, down = ah > vl && adjust[1] == Adjust::Stretch;
    const float cw = float(std::copysign(double(across ? hu : aw * .5f), double(w)));
    const float ch = float(std::copysign(double(down ? hv : ah * .5f), double(h)));
    if (across) {
        const double x1 = double(cw) + x, u1 = double(hu) + u;
        tile(size, x1, y, rw, ch, u1, v, 1, hv, out);
        tile(size, x1, h + y - ch, rw, ch, u1, vl + v - hv, 1, hv, out);
    }
    if (down) {
        const double y1 = double(ch) + y, v1 = double(hv) + v;
        tile(size, x, y1, cw, rh, u, v1, hu, 1, out);
        tile(size, w + x - cw, y1, cw, rh, ul + u - hu, v1, hu, 1, out);
    }
    if (across && down) tile(size, cw + x, ch + y, rw, rh, hu + u, hv + v, 1, 1, out);
    const double x2 = double(w) + x - cw, u2 = double(ul) + u - hu, y2 = double(h) + y - ch, v2 = double(vl) + v - hv;
    tile(size, x, y, cw, ch, u, v, hu, hv, out);
    tile(size, x2, y, cw, ch, u2, v, hu, hv, out);
    tile(size, x, y2, cw, ch, u, v2, hu, hv, out);
    tile(size, x2, y2, cw, ch, u2, v2, hu, hv, out);
}

}  // namespace

void image_tiles(const float* size, bool own, const ImageLook& look, const ImageBox& box, std::vector<Tile>& out) {
    ImageBox to = box;
    bool none = true;  // 0xC209E0
    for (float c : box.coordinates) none = none && std::fabs(double(c)) < kNothing;
    if (none && !own)
        for (int i = 0; i < 4; ++i) to.coordinates[i] = look.coordinates[i];
    Adjust adjust[2] = {look.adjust[0], look.adjust[1]};
    if (adjust[1] == Adjust::Justified) adjust[0] = Adjust::Justified;
    if (adjust[0] == Adjust::Justified) adjust[1] = Adjust::Normal;
    fit(0, size, adjust, look.align, box, to);
    fit(1, size, adjust, look.align, box, to);
    to.x = look.padding[0] + to.x;
    to.y = look.padding[1] + to.y;
    to.w -= look.padding[0] * 2.f;
    to.h -= look.padding[1] * 2.f;
    if (adjust[0] == Adjust::Stretch || adjust[1] == Adjust::Stretch) {
        stretch(size, adjust, to, out);
        return;
    }
    const auto place = [&](float at) { return box.whole ? std::floor(double(at) + .5) : double(at); };
    const float* c = to.coordinates;
    tile(size, place(to.x), place(to.y), to.w, to.h, c[0], c[1], c[2], c[3], out);
}

bool fade(Fade& s, float clock, float dilation, float* alpha, bool* done) {
    *done = false;
    if (s.kind == Fade::Off) return false;
    const float dt = dilation * (clock - s.last);
    s.last = clock;
    float v = 0.f;
    if (s.kind == Fade::Once) {
        if (s.left > 0.f) {
            s.alpha = (s.target - s.alpha) * (dt / s.left) + s.alpha;
            s.left -= dt;
        }
        if (!(0.f < s.left)) {
            s.alpha = s.target;
            s.kind = Fade::Off;
            s.left = 0.f;
            *done = true;
        }
        v = s.alpha;
    } else {
        s.left = s.rate * dt + s.left;
        v = float(std::fabs(std::sin(double(s.left))) * (double(s.alpha) - double(s.target)) + double(s.target));
    }
    *alpha = v < 0.f ? 0.f : 1.f >= v ? v : 1.f;
    return true;
}

}  // namespace amr::ui
