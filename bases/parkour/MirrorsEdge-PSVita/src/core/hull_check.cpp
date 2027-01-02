#include "hull_check.h"
#include "detmath.h"

#include <algorithm>
#include <cmath>

namespace amr {
namespace {

using Extended = double;  // where the PC keeps a term on the x87 stack, which it sets to 53 bits

Vec3 cross(const Vec3& a, const Vec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
Vec3 minus(const Vec3& v) { return {-v.x, -v.y, -v.z}; }
bool same(const Vec3& a, const Vec3& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

// FVector::SafeNormal in line.
Vec3 unit(const Vec3& v) {
    const float q = (v.z * v.z + v.y * v.y) + v.x * v.x;
    if (q == 1.f) return v;
    if (1.e-8f > q) return {0, 0, 0};
    const float by = detmath::refined_inverse_sqrt(q);
    return {v.x * by, v.y * by, v.z * by};
}

// A particle can supply an unordered endpoint. Each projection then has
// unordered speed, so no axis updates the clip interval, even when its
// coefficient on that coordinate is zero. Keep the original inside result
// and its normal. Returning a miss changes particle and sound events.

struct Clip {
    const HullView& hull;
    const Vec3 (&box)[3];
    const Vec3 &start, &end, &half;
    float enter = -3.4e38f, leave = 3.4e38f;
    Vec3 enter_normal{0, 0, 0}, exit_normal{0, 0, 0}, close_normal{0, 0, 0};
    bool close = false;

    // 0x00dd1ec0 and 0x00dd1bd0: the part of the move that is within the grown hull along n. False: none is left.
    bool axis(const Vec3& n) {
        if (1.e-4 > (Extended(n.x) * n.x + Extended(n.y) * n.y) + Extended(n.z) * n.z) return true;
        const auto along = [&](const Vec3& a) {
            return std::fabs((Extended(a.y) * n.y + Extended(a.z) * n.z) + Extended(a.x) * n.x);
        };
        const float reach = float((along(box[2]) * half.z + along(box[1]) * half.y) + along(box[0]) * half.x);
        const auto place = [&](const Vec3& p) { return (p.y * n.y + p.z * n.z) + p.x * n.x; };
        const float from = place(start), to = place(end);
        float low = 3.4e38f, high = -3.4e38f;
        for (uint32_t i = 0; i < hull.point_count; ++i) {
            const Vec3& p = hull.points[i];
            const float at = (p.y * n.y + p.x * n.x) + p.z * n.z;
            low = std::min(low, at);
            high = std::max(high, at);
        }
        low -= reach;
        high += reach;
        const Extended speed = Extended(to) - from;
        if (std::fabs(speed) < .01f) {
            if (low > from && from > low - .01f) {
                close = true;
                close_normal = minus(n);
            }
            if (from > high && high + .01f > from) {
                close = true;
                close_normal = n;
            }
            if (std::fabs(speed) < 1.e-8) return !(low > from) && !(from > high);
        }
        const float by = 1.f / float(speed);
        float in = (low - from) * by, out = (high - from) * by;
        Vec3 side = minus(n);
        if (!(speed > 0)) {
            std::swap(in, out);
            side = n;
        }
        if (in > enter) {
            enter = in;
            enter_normal = side;
        }
        if (leave > out) {
            leave = out;
            exit_normal = minus(side);
        }
        return !(enter > leave) && !(0.f > leave);
    }

    bool all() {
        if (!axis(cross(box[0], box[1])) || !axis(cross(box[1], box[2])) || !axis(cross(box[2], box[0]))) return false;
        for (uint32_t i = 0; i < hull.face_count; ++i)
            if (!axis(hull.faces[i])) return false;
        for (uint32_t i = 0; i < hull.edge_count; ++i)
            for (const Vec3& a : box)
                if (!axis(cross(a, hull.edges[i]))) return false;
        return true;
    }
};

struct FaceClip {
    const Vec3 (&corner)[3];
    const Vec3 (&box)[3];
    const Vec3 &start, &end, &half;
    float enter = -3.4e38f, leave = 3.4e38f;
    Vec3 enter_normal{0, 0, 0}, exit_normal{0, 0, 0}, close_normal{0, 0, 0};
    bool close = false;

    // 0x0102eb70 and 0x0102e8b0, along b x a. The first axis that is close stays the close one.
    bool axis(const Vec3& a, const Vec3& b) {
        const Vec3 n{b.y * a.z - b.z * a.y, a.x * b.z - b.x * a.z, b.x * a.y - a.x * b.y};
        const auto along = [&](const Vec3& p) { return (Extended(p.z) * n.z + Extended(p.y) * n.y) + Extended(p.x) * n.x; };
        if (1.e-8 > along(n)) return true;
        const float reach = float((std::fabs(along(box[1])) * half.y + std::fabs(along(box[2])) * half.z) + std::fabs(along(box[0])) * half.x);
        const float from = float(along(start)), to = float(along(end)), speed = to - from;
        const auto place = [&](const Vec3& p) { return (p.y * n.y + p.z * n.z) + p.x * n.x; };
        const float p0 = place(corner[0]), p1 = place(corner[1]), p2 = place(corner[2]);
        const float low = std::min(std::min(p1, p2), p0) - reach, high = std::max(std::max(p1, p2), p0) + reach;
        if (std::fabs(speed) < 1.e-4f) {
            if (!close) {
                if (low > from && from > low - 1.e-4f) {
                    close = true;
                    close_normal = minus(n);
                }
                if (from > high && high + 1.e-4f > from) {
                    close = true;
                    close_normal = n;
                }
            }
            if (1.e-8 > std::fabs(speed)) return !(low > from) && !(from > high);
        }
        const float by = 1.f / speed;
        float in = (low - from) * by, out = (high - from) * by;
        Vec3 side = minus(n);
        if (!(speed > 0.f)) {
            std::swap(in, out);
            side = n;
        }
        if (in > enter) {
            enter = in;
            enter_normal = side;
        }
        if (leave > out) {
            leave = out;
            exit_normal = minus(side);
        }
        return !(enter > leave) && !(0.f > leave);
    }

    bool all() {
        const auto side = [&](int i, int j) {
            return unit({corner[j].x - corner[i].x, corner[j].y - corner[i].y, corner[j].z - corner[i].z});
        };
        const Vec3 edge[3] = {side(0, 1), side(1, 2), side(2, 0)};
        if (!axis(box[0], box[1]) || !axis(box[1], box[2]) || !axis(box[2], box[0]) || !axis(edge[1], edge[0])) return false;
        for (const Vec3& a : box)
            for (const Vec3& e : edge)
                if (!axis(e, a)) return false;
        return true;
    }
};

}  // namespace

HullAnswer box_triangle_check(const Vec3 (&corner)[3], const Vec3 (&box_axes)[3], const Vec3& start, const Vec3& end, const Vec3& half) {
    FaceClip clip{corner, box_axes, start, end, half};
    if (!any_nan(start, end) && !clip.all()) return {};
    const Vec3 move{end.x - start.x, end.y - start.y, end.z - start.z};
    // 0x0102f4b2..0x0102f76c
    if (clip.close && (!(clip.enter > 1.f) || same(clip.close_normal, clip.enter_normal) ||
                       same(clip.close_normal, minus(clip.enter_normal)))) {
        const Vec3 way = unit(move), &n = clip.close_normal;
        return {HullAnswer::Close, 0.f, unit({n.x - way.x * .05f, n.y - way.y * .05f, n.z - way.z * .05f})};
    }
    if (clip.enter > 1.f) return {};
    if (clip.enter >= 0.f) return {HullAnswer::Entry, clip.enter, clip.enter_normal};
    // 0x0102f7b4..0x0102f93e
    const Vec3 way = unit(move), &out = clip.exit_normal;
    if (-clip.enter > clip.leave && (way.x * out.x + way.z * out.z) + way.y * out.y > 0.f) return {};
    return {HullAnswer::Inside, 0.f, minus(way)};
}

HullAnswer box_hull_check(const HullView& hull, const Vec3 (&box_axes)[3], const Vec3& start, const Vec3& end,
                           const Vec3& half, float limit) {
    HullAnswer out;
    out.time = limit;
    Clip clip{hull, box_axes, start, end, half};
    if (!hull.point_count || (!any_nan(start, end) && !clip.all())) return out;
    const Vec3 move{end.x - start.x, end.y - start.y, end.z - start.z};
    // 0x00dd2910..0x00dd2c30
    if (clip.close && (!(clip.enter > limit) || same(clip.close_normal, clip.enter_normal) ||
                       same(clip.close_normal, minus(clip.enter_normal)))) {
        const Vec3 way = unit(move), &n = clip.close_normal;
        return {HullAnswer::Close, 0.f, unit({n.x - way.x * .05f, n.y - way.y * .05f, n.z - way.z * .05f})};
    }
    if (clip.enter > limit) return out;
    if (clip.enter >= 0.f) return {HullAnswer::Entry, clip.enter, clip.enter_normal};
    // 0x00dd2c84..0x00dd2f3c: inside. The way out is open when the hull ends sooner in front than it began behind.
    const Vec3 way = unit(move);
    if (-clip.enter > clip.leave) {
        const Vec3 exit = unit(clip.exit_normal);
        if ((exit.z * way.z + exit.y * way.y) + exit.x * way.x > .9f) {
            out.time = 1.f;
            return out;
        }
    }
    return {HullAnswer::Inside, 0.f, minus(way)};
}

HullAnswer ray_hull_check(const HullView& hull, const Vec3& start, const Vec3& end) {
    const Vec3 move{end.x - start.x, end.y - start.y, end.z - start.z};
    float enter = -3.4e38f, leave = 3.4e38f;
    Vec3 normal{0, 0, 0};
    if (!hull.point_count) return {};
    const uint32_t faces = any_nan(move) ? 0 : hull.face_count;
    for (uint32_t i = 0; i < faces; ++i) {
        const Vec3& f = hull.faces[i];
        float low = 3.4e38f, high = -3.4e38f;
        for (uint32_t k = 0; k < hull.point_count; ++k) {
            const Vec3& p = hull.points[k];
            const float at = (p.x * f.x + p.y * f.y) + p.z * f.z;
            low = std::min(low, at);
            high = std::max(high, at);
        }
        for (const bool other : {false, true}) {
            const Vec3 n = other ? minus(f) : f;
            const float distance = ((n.z * start.z + n.y * start.y) + n.x * start.x) - (other ? -low : high);
            const Extended speed = (Extended(n.x) * move.x + Extended(n.z) * move.z) + Extended(n.y) * move.y;
            if (1.e-8 > std::fabs(speed)) {
                if (distance > 0.f) return {};
                continue;
            }
            const float at = -(distance / float(speed));
            if (float(speed) > 0.f) leave = std::min(leave, at);
            else if (at > enter) {
                enter = at;
                normal = n;
            }
            if (enter > leave || 0.f > leave) return {};
        }
    }
    if (enter > 1.f) return {};
    if (enter >= 0.f) return {HullAnswer::Entry, enter, normal};
    const Vec3 back = minus(unit(move));  // 0x00dd2218: a start inside
    const bool still = 1.e-8 > (Extended(back.x) * back.x + Extended(back.y) * back.y) + Extended(back.z) * back.z;
    return {HullAnswer::Inside, 0.f, still ? Vec3{0, 0, 1} : back};
}

bool box_hull_point(const HullView& hull, const Vec3 (&box)[3], const Vec3& at, const Vec3& half, float* depth, Vec3* normal) {
    *depth = 3.4e38f;
    // 0x00dd3270 and 0x00dd2f50
    const auto overlaps = [&](const Vec3& n) {
        if (1.e-4 > (Extended(n.x) * n.x + Extended(n.y) * n.y) + Extended(n.z) * n.z) return true;
        const auto along = [&](const Vec3& a) {
            return std::fabs((Extended(a.y) * n.y + Extended(a.z) * n.z) + Extended(a.x) * n.x);
        };
        const float reach = float((along(box[2]) * half.z + along(box[1]) * half.y) + along(box[0]) * half.x);
        const float place = (at.y * n.y + at.z * n.z) + at.x * n.x;
        float low = 3.4e38f, high = -3.4e38f;
        const uint32_t fours = hull.point_count & ~3u;
        for (uint32_t i = 0; i < hull.point_count; ++i) {
            const Vec3& p = hull.points[i];
            const float v = i < fours && i % 4 < 2 ? (p.x * n.x + p.z * n.z) + p.y * n.y : (p.y * n.y + p.z * n.z) + p.x * n.x;
            low = std::min(low, v);
            high = std::max(high, v);
        }
        low -= reach;
        high += reach;
        if (!(place >= low) || !(high >= place)) return false;
        const float q = (n.y * n.y + n.z * n.z) + n.x * n.x, by = detmath::refined_inverse_sqrt(q);
        const float best = *depth / by, below = place - low, above = high - place;
        if (best > below) {
            *depth = by * below;
            *normal = {-n.x * by, -n.y * by, -n.z * by};
        }
        if (best > above) {
            *depth = by * above;
            *normal = {n.x * by, n.y * by, n.z * by};
        }
        return true;
    };
    if (!overlaps(cross(box[0], box[1])) || !overlaps(cross(box[1], box[2])) || !overlaps(cross(box[2], box[0]))) return false;
    for (uint32_t i = 0; i < hull.face_count; ++i)
        if (!overlaps(hull.faces[i])) return false;
    for (uint32_t i = 0; i < hull.edge_count; ++i)
        for (const Vec3& a : box)
            if (!overlaps(cross(hull.edges[i], a))) return false;
    return true;
}

namespace {

Vec3 across(const BoxElement& e, const Vec3& from) {  // into the space of the element
    const Vec3 d{from.x - e.turn[3].x, from.y - e.turn[3].y, from.z - e.turn[3].z};
    const auto along = [&](const Vec3& a) { return (a.y * d.y + a.z * d.z) + a.x * d.x; };
    return {along(e.turn[0]), along(e.turn[1]), along(e.turn[2])};
}
// FVector::Normalize 0x004250e0.
Vec3 normalized(const Vec3& v) {
    const float q = (v.x * v.x + v.y * v.y) + v.z * v.z;
    if (!(q > 1.e-8f)) return v;
    const float by = detmath::refined_inverse_sqrt(q);
    return {v.x * by, v.y * by, v.z * by};
}

}  // namespace

HullAnswer box_element_check(const BoxElement& e, const Vec3& start, const Vec3& end, const Vec3& half) {
    const auto& t = e.turn;
    const Vec3 d{start.x - t[3].x, start.y - t[3].y, start.z - t[3].z};
    const auto first = [&](const Vec3& a) { return (a.x * d.x + a.y * d.y) + a.z * d.z; };
    const Vec3 from{first(t[0]), first(t[1]), first(t[2])}, to = across(e, end);
    const Vec3 box[3] = {{t[0].x, t[1].x, t[2].x}, {t[0].y, t[1].y, t[2].y}, {t[0].z, t[1].z, t[2].z}};  // the world, seen from it
    const Vec3 own[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    float enter = -3.4e38f, leave = 3.4e38f;
    Vec3 enter_normal{0, 0, 0}, exit_normal{0, 0, 0}, close_normal{0, 0, 0};
    bool close = false;
    // 0x00dcf280
    const auto axis = [&](const Vec3& n) {
        const auto along = [&](const Vec3& a) {
            return std::fabs((Extended(a.y) * n.y + Extended(a.z) * n.z) + Extended(a.x) * n.x);
        };
        const float reach = float((along(box[2]) * half.z + along(box[0]) * half.x) + along(box[1]) * half.y);
        const float size = (std::fabs(n.x * e.half.x) + std::fabs(n.y * e.half.y)) + std::fabs(n.z * e.half.z);
        const float low = -size - reach, high = size + reach;
        const auto place = [&](const Vec3& p) { return (p.y * n.y + p.z * n.z) + p.x * n.x; };
        const float s = place(from), speed = place(to) - s;
        if (.01f > std::fabs(speed)) {
            if (low > s && s > low - .01f) {
                close = true;
                close_normal = minus(n);
            }
            if (s > high && high + .01f > s) {
                close = true;
                close_normal = n;
            }
            if (1.e-8 > std::fabs(Extended(speed))) return !(low > s) && !(s > high);
        }
        const float by = 1.f / speed;
        float in = (low - s) * by, out = (high - s) * by;
        Vec3 side = minus(n);
        if (!(speed > 0.f)) {
            std::swap(in, out);
            side = n;
        }
        if (in > enter) {
            enter = in;
            enter_normal = side;
        }
        if (leave > out) {
            leave = out;
            exit_normal = minus(side);
        }
        return !(enter > leave) && !(0.f > leave);
    };
    for (const Vec3& n : box) if (!axis(n)) return {};
    for (const Vec3& n : own) if (!axis(n)) return {};
    for (const Vec3& a : box)
        for (const Vec3& b : own) {
            const Vec3 n = cross(a, b);
            if (!(1.e-5f > (n.x * n.x + n.z * n.z) + n.y * n.y) && !axis(n)) return {};
        }
    const Vec3 way = unit({to.x - from.x, to.y - from.y, to.z - from.z});
    if (close && (!(enter > 1.f) || same(close_normal, enter_normal) || same(close_normal, minus(enter_normal)))) {
        const Vec3& n = close_normal;
        return {HullAnswer::Close, 0.f, unit({n.x - way.x * .05f, n.y - way.y * .05f, n.z - way.z * .05f})};
    }
    if (enter > 1.f) return {};
    if (enter >= 0.f) {
        const Vec3& n = enter_normal;
        return {HullAnswer::Entry, enter,
                normalized({((n.z * t[2].x + n.y * t[1].x) + n.x * t[0].x) + 0.f, ((n.z * t[2].y + n.x * t[0].y) + n.y * t[1].y) + 0.f,
                            ((n.z * t[2].z + n.x * t[0].z) + n.y * t[1].z) + 0.f})};
    }
    if (-enter > leave) {
        const Vec3 exit = unit(exit_normal);
        if ((exit.z * way.z + exit.y * way.y) + exit.x * way.x > .9f) return {};
    }
    const Vec3 n = minus(way);
    return {HullAnswer::Inside, 0.f,
            normalized({((n.x * t[0].x + n.z * t[2].x) + n.y * t[1].x) + 0.f, ((n.z * t[2].y + n.x * t[0].y) + n.y * t[1].y) + 0.f,
                        ((n.z * t[2].z + n.x * t[0].z) + n.y * t[1].z) + 0.f})};
}

HullAnswer ray_element_check(const BoxElement& e, const Vec3& start, const Vec3& end) {
    const auto& t = e.turn;
    const Vec3 d{start.x - t[3].x, start.y - t[3].y, start.z - t[3].z};
    const auto first = [&](const Vec3& a) { return (a.x * d.x + a.y * d.y) + a.z * d.z; };
    const Vec3 to = across(e, end);
    const float from[3] = {first(t[0]), first(t[1]), first(t[2])}, size[3] = {e.half.x, e.half.y, e.half.z};
    const float way[3] = {to.x - from[0], to.y - from[1], to.z - from[2]};
    float at[3] = {0, 0, 0}, side[3] = {1, 1, 1};
    bool inside = true;
    for (int a = 0; a < 3; ++a) {
        if (-size[a] > from[a]) {
            if (0.f >= way[a]) return {};
            side[a] = -1.f;
            at[a] = (-size[a] - from[a]) / way[a];
        } else if (from[a] > size[a]) {
            if (way[a] >= 0.f) return {};
            at[a] = (size[a] - from[a]) / way[a];
        } else continue;
        inside = false;
    }
    int axis = 2;
    if (!inside) {
        axis = at[1] > at[2] ? 1 : 2;
        if (at[0] > at[axis]) axis = 0;
        if (!(at[axis] >= 0.f && 1.f >= at[axis])) return {};
        for (int a = 0; a < 3; ++a) {
            const float met = from[a] + at[axis] * way[a];
            if (!(met > -size[a] - .1f && size[a] + .1f > met)) return {};
        }
    }
    const Vec3 n{axis == 0 ? side[0] : 0.f, axis == 1 ? side[1] : 0.f, axis == 2 ? side[2] : 0.f};
    return {inside ? HullAnswer::Inside : HullAnswer::Entry, at[axis],
            {((n.z * t[2].x + n.y * t[1].x) + n.x * t[0].x) + 0.f, ((n.z * t[2].y + n.x * t[0].y) + n.y * t[1].y) + 0.f,
             ((n.z * t[2].z + n.x * t[0].z) + n.y * t[1].z) + 0.f}};
}

bool box_element_point(const BoxElement& e, const Vec3& at, const Vec3& half, float* depth, Vec3* normal) {
    float best = 3.4e38f;
    Vec3 out{0, 0, 0};
    // 0x00dd0a50, in the world
    const auto overlaps = [&](const Vec3& n) {
        if (1.e-4 > (Extended(n.z) * n.z + Extended(n.y) * n.y) + Extended(n.x * n.x)) return true;
        const auto along = [&](const Vec3& a) {
            return std::fabs((Extended(a.y) * n.y + Extended(a.z) * n.z) + Extended(a.x) * n.x);
        };
        const float middle = (e.turn[3].y * n.y + e.turn[3].z * n.z) + e.turn[3].x * n.x;
        const Extended size = (along(e.turn[1]) * e.half.y + along(e.turn[2]) * e.half.z) + along(e.turn[0]) * e.half.x;
        const Extended reach = (std::fabs(Extended(n.z)) * half.z + std::fabs(Extended(n.y)) * half.y) + std::fabs(Extended(n.x)) * half.x;
        const float low = (middle - float(size)) - float(reach), high = float((size + middle) + reach);
        const float place = (at.y * n.y + at.z * n.z) + at.x * n.x;
        if (!(place >= low) || !(high >= place)) return false;
        const float q = (n.y * n.y + n.z * n.z) + n.x * n.x, by = detmath::refined_inverse_sqrt(q);
        const float now = best / by, below = place - low, above = high - place;
        if (now > below) {
            best = by * below;
            out = {-n.x * by, -n.y * by, -n.z * by};
        }
        if (now > above) {
            best = by * above;
            out = {n.x * by, n.y * by, n.z * by};
        }
        return true;
    };
    const Vec3 world[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (int i = 0; i < 3; ++i) if (!overlaps(e.turn[i])) return false;
    for (const Vec3& n : world) if (!overlaps(n)) return false;
    for (const Vec3& w : world)
        for (int i = 0; i < 3; ++i) if (!overlaps(cross(e.turn[i], w))) return false;
    *depth = best;
    *normal = out;
    return true;
}

}  // namespace amr
