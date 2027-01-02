#include "core/ui/widget_values.h"

#include <algorithm>
#include <cmath>

// Kept in the order of the PC program: a step in `double` there is one here, the others are in `float`.
namespace amr::ui {
namespace {

enum { Left, Top, Right, Bottom };
constexpr double kNothing = 0.0001;  // 0x01a95ba0

// cvtss2si: a half goes to the even number, and there is no negative zero.
float to_whole(float v) { return float(int32_t(std::nearbyint(v))); }

}  // namespace

float range_value(const Range& r) { return r.whole ? to_whole(r.current) : r.current; }

double range_nudge(const Range& r) {
    return r.nudge != 0.f && !std::isnan(r.nudge) ? double(r.nudge) : (double(r.high) - double(r.low)) * 0.01;
}

bool range_set(Range& r, float value, bool clamp) {
    if (clamp && r.high > r.low) {
        const float v = value >= r.low ? value : r.low;
        value = r.high >= v ? v : r.high;
    }
    if (r.whole) value = to_whole(value);
    if (!(value >= r.low) || !(r.high >= value)) return false;
    r.current = value;
    return true;
}

bool slider_set(Range& r, float value, bool part) {
    const float before = range_value(r);
    if (part) {
        const float p = !(value >= 0.f) ? 0.f : 1.f >= value ? value : 1.f;
        value = (r.high - r.low) * p + r.low;
    }
    range_set(r, value, true);
    return std::fabs(double(before) - double(range_value(r))) > kNothing;
}

float slider_get(const Range& r, bool part) {
    const float value = range_value(r);
    return part && r.high > r.low ? (value - r.low) / (r.high - r.low) : value;
}

bool slider_step(Range& r, bool up) {
    const float before = range_value(r);
    const double nudge = range_nudge(r);
    range_set(r, float(up ? nudge + double(before) : double(before) - nudge), true);
    return std::fabs(double(before) - double(range_value(r))) > kNothing;
}

float slider_marker(const SliderPlace& p, const Range& r) {
    const float wide = p.edges[Right] - p.edges[Left];
    float part = range_value(r);
    if (r.high > r.low) part = (part - r.low) / (r.high - r.low);
    // A vertical slider starts at its bottom and takes the width, in the PC game too. No scene has one.
    return float((double(wide) - double(p.marker_width)) * double(part) + double(p.edges[p.vertical ? Bottom : Left]));
}

ImageBox widget_box(const float* edges) {
    ImageBox b;
    b.x = edges[Left];
    b.y = edges[Top];
    b.w = edges[Right] - edges[Left];
    b.h = edges[Bottom] - edges[Top];
    return b;
}

void slider_boxes(const SliderPlace& p, const Range& r, ImageBox& background, ImageBox& bar, ImageBox& marker) {
    background = bar = marker = widget_box(p.edges);
    bar.extent[p.vertical ? 0 : 1] = p.bar;
    const float at = slider_marker(p, r);
    if (p.vertical) {
        marker.y = float(double(at) + double(p.marker_height));
        marker.h = p.marker_height;
        marker.extent[0] = p.marker_width;
    } else {
        marker.x = at;
        marker.w = p.marker_width;
        marker.extent[1] = p.marker_height;
    }
}

OptionPlace option_place(const float* edges, float left_arrow) {
    OptionPlace out;
    out.background = widget_box(edges);
    out.background.w = float(double(left_arrow) - double(edges[Left]));
    const double tall = double(edges[Bottom]) - double(edges[Top]);
    out.down = float(std::floor(tall * double(0.15f) + .5));
    out.height = float(tall) - out.down * 2.f;
    return out;
}

bool option_has_previous(int index, int count, bool wrap) { return wrap ? count > 1 : index > 0; }
bool option_has_next(int index, int count, bool wrap) { return wrap ? count > 1 : index < count - 1; }
int option_previous(int index, int count, bool wrap) {
    if (index > 0) return index - 1;
    return count > 1 && wrap ? count - 1 : -1;
}
int option_next(int index, int count, bool wrap) {
    if (count - 1 > index) return index + 1;
    return count > 1 && wrap ? 0 : -1;
}

OptionStep option_key(OptionKey key, uint8_t event, bool focused, float now, float until, bool more) {
    enum { Pressed, Released, Repeat };
    OptionStep s;
    if (key == OptionKey::Left || key == OptionKey::Right) {
        s.focus = !focused;
        const bool now_or_again = event == Pressed || (event == Repeat && now >= until);
        s.move = now_or_again && more;
        s.above = !now_or_again;
        return s;
    }
    s.focus = key == OptionKey::Clicked && event == Released && !focused;
    s.above = true;
    return s;
}

void option_arrows(float height, ArrowDock (&left)[4], ArrowDock (&right)[4]) {
    const ArrowDock l[4] = {{Top, Top, 0.f}, {Bottom, Bottom, 0.f}, {Left, Left, -height}, {Right, Left, 0.f}};
    const ArrowDock r[4] = {{Top, Top, 0.f}, {Bottom, Bottom, 0.f}, {Left, Right, 0.f}, {Right, Right, height}};
    std::copy(l, l + 4, left);
    std::copy(r, r + 4, right);
}

// Its half turn is 3.14 (0x01CE8080), not pi: the ends are not quite reached.
float cosine_blend(float from, float to, float part) {
    const double weight = (std::cos((1. - double(part)) * double(3.14f)) + 1.) * .5;
    return float((double(to) - double(from)) * weight + double(from));
}

}  // namespace amr::ui
