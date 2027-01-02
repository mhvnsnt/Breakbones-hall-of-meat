// A box swept against one convex hull, as FKConvexElem::LineCheck of the PC executable (41238, 00DD2000, box
// branch 00DD23B5..00DD2F3C, one axis 00DD1BD0) computes it. Written from the disassembly, for tests only.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace hull_reference {
struct V { float x, y, z; };
inline V operator-(V a, V b) { return {a.x-b.x, a.y-b.y, a.z-b.z}; }
inline V operator+(V a, V b) { return {a.x+b.x, a.y+b.y, a.z+b.z}; }
inline V operator*(V a, float k) { return {a.x*k, a.y*k, a.z*k}; }
inline float dot(V a, V b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
inline V cross(V a, V b) { return {a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x}; }
inline V unit(V a) { const float q = dot(a, a); return q < 1e-8f ? V{0,0,0} : a * (1.f/std::sqrt(q)); }

struct Hull {
    std::vector<V> points, faces, edges;  // normals and directions of length 1, each once
};
struct Hit {
    enum Kind { Miss, Entry, Close, Inside } kind = Miss;
    float time = 1.f;
    V normal{0,0,0};
    float enter = -3.4e38f, leave = 3.4e38f;
};

inline Hit line_check(const Hull& hull, V start, V end, V extent) {
    Hit out;
    float enter = -3.4e38f, leave = 3.4e38f;
    V enter_normal{0,0,0}, exit_normal{0,0,0}, close_normal{0,0,0};
    bool close = false;
    // 00DD1EC0 and 00DD1BD0: clip the sweep to the slab of the grown hull along n. False: they never meet.
    const auto axis = [&](V n) {
        if (dot(n, n) < 1e-4f) return true;
        const float reach = std::fabs(n.x)*extent.x + std::fabs(n.y)*extent.y + std::fabs(n.z)*extent.z;
        float low = 3.4e38f, high = -3.4e38f;
        for (const V& p : hull.points) { const float d = dot(p, n); low = std::min(low, d); high = std::max(high, d); }
        low -= reach;
        high += reach;
        const float from = dot(start, n), speed = dot(end, n) - from;
        // 00DD1C8D..00DD1D85: less than .01 outside, and a move of less than .01 along this axis (00DD1CED)
        if (std::fabs(speed) < .01f) {
            if (low > from && from > low - .01f) { close = true; close_normal = n * -1.f; }
            if (from > high && high + .01f > from) { close = true; close_normal = n; }
        }
        if (std::fabs(speed) < 1e-8f) return !(low > from) && !(from > high);
        float in = (low - from) / speed, away = (high - from) / speed;
        V side = n * -1.f;
        if (!(speed > 0.f)) { std::swap(in, away); side = n; }
        if (in > enter) { enter = in; enter_normal = side; }
        if (leave > away) { leave = away; exit_normal = side * -1.f; }
        return !(enter > leave) && !(0.f > leave);
    };
    const V x{1,0,0}, y{0,1,0}, z{0,0,1};
    if (!axis(z) || !axis(x) || !axis(y)) return out;
    for (const V& n : hull.faces) if (!axis(n)) return out;
    for (const V& e : hull.edges)
        if (!axis(cross(x, e)) || !axis(cross(y, e)) || !axis(cross(z, e))) return out;
    out.enter = enter;
    out.leave = leave;
    const V dir = unit(end - start);
    const auto same = [](V a, V b) { return a.x == b.x && a.y == b.y && a.z == b.z; };
    // 00DD2910..00DD2C30: a start that close counts as contact at once, the normal leans back by .05
    if (close && (enter <= 1.f || same(close_normal, enter_normal) || same(close_normal, enter_normal * -1.f))) {
        out.kind = Hit::Close;
        out.time = 0.f;
        out.normal = unit(close_normal - dir * .05f);
        return out;
    }
    if (enter > 1.f) return out;
    if (enter >= 0.f) {
        out.kind = Hit::Entry;
        out.time = enter;
        out.normal = unit(enter_normal);
        return out;
    }
    // 00DD2C84..00DD2F3C: inside. A sweep that leaves by the nearer side passes.
    if (-enter > leave && dot(dir, unit(exit_normal)) > .9f) return out;
    out.kind = Hit::Inside;
    out.time = 0.f;
    out.normal = dir * -1.f;
    return out;
}

// The hull of these triangles with the lists of the package: FaceNormalDirections and EdgeDirections hold each direction
// once, in the order of the triangles, without the seams inside a flat side. Compared with the 1,850 hulls of Flight of up
// to 8 corners: the same edges in all, the same faces in all but two.
inline Hull hull_of(const std::vector<std::array<V, 3>>& triangles) {
    Hull hull;
    constexpr float same = .9997f;
    const auto once = [&](std::vector<V>& list, V d) {
        if (dot(d, d) < .5f) return;
        for (const V& o : list) if (std::fabs(dot(o, d)) > same) return;
        list.push_back(d);
    };
    const auto normal = [](const std::array<V, 3>& t) { return unit(cross(t[1] - t[0], t[2] - t[0])); };
    const auto holds = [](const std::array<V, 3>& t, V p) {
        for (const V& c : t) if (c.x == p.x && c.y == p.y && c.z == p.z) return true;
        return false;
    };
    for (const auto& t : triangles) {
        hull.points.insert(hull.points.end(), t.begin(), t.end());
        once(hull.faces, normal(t));
    }
    for (const auto& t : triangles)
        for (int k = 0; k < 3; ++k) {
            const V a = t[k], b = t[(k + 1) % 3];
            bool seam = false;
            for (const auto& o : triangles)
                seam |= &o != &t && holds(o, a) && holds(o, b) && dot(normal(o), normal(t)) > same;
            if (!seam) once(hull.edges, unit(b - a));
        }
    return hull;
}
// A bent brush is no hull. The PC cuts it into pieces that a cooked level does not hold.
inline bool bent(const Hull& hull) {
    for (size_t i = 0; i + 2 < hull.points.size(); i += 3) {
        const V n = unit(cross(hull.points[i + 1] - hull.points[i], hull.points[i + 2] - hull.points[i]));
        float below = 0, above = 0;
        for (const V& p : hull.points) { const float d = dot(n, p - hull.points[i]); below = std::max(below, -d); above = std::max(above, d); }
        if (std::min(below, above) > .25f) return true;
    }
    return false;
}
// How deep the box sits in the hull: the shortest way out over all axes, 0 when they are apart.
inline float depth(const Hull& hull, V at, V half) {
    float least = 1e30f;
    const auto axis = [&](V n) {
        const float size = dot(n, n);
        if (size < 1e-4f) return;
        const float reach = std::fabs(n.x) * half.x + std::fabs(n.y) * half.y + std::fabs(n.z) * half.z;
        float low = 1e30f, high = -1e30f;
        for (const V& p : hull.points) { const float d = dot(p - at, n); low = std::min(low, d); high = std::max(high, d); }
        least = std::min(least, std::min(reach - low, high + reach) / std::sqrt(size));
    };
    const V axes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (const V& a : axes) axis(a);
    for (const V& n : hull.faces) axis(n);
    for (const V& e : hull.edges) for (const V& a : axes) axis(cross(a, e));
    return std::max(least, 0.f);
}

// One answered sweep of a pawn against the hulls of one component. `time` is the part of the move that it was given.
struct Verdict {
    bool sinks = false;  // it ends deeper in a hull than it began, and deeper than the PC would let it
    bool way_out = false;  // it began inside and the PC lets it go
    bool held = false;     // the same, and something of this component stopped it
};
inline Verdict judge(const std::vector<Hull>& hulls, V from, V along, V half, float time, bool hit) {
    Verdict out;
    float pc_time = 1.f;
    bool inside = false;
    for (const Hull& hull : hulls) {
        const auto pc = line_check(hull, from, from + along, half);
        if (pc.kind != Hit::Miss) pc_time = std::min(pc_time, pc.time);
        inside |= pc.kind == Hit::Miss && pc.enter < 0.f && pc.leave > 0.f && pc.enter > -1e30f && depth(hull, from, half) > .2f;
    }
    for (const Hull& hull : hulls) {
        const float after = depth(hull, from + along * time, half);
        if (after < .1f) continue;
        out.sinks |= after > depth(hull, from, half) + .02f && after > depth(hull, from + along * pc_time, half) + .02f;
    }
    out.way_out = inside && pc_time == 1.f;
    out.held = out.way_out && hit;
    return out;
}
}  // namespace hull_reference
