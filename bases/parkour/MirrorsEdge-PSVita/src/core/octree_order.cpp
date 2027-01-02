#include "octree_order.h"

#include <algorithm>
#include <cmath>

namespace amr {
namespace {

struct Walk {
    const std::vector<OctreeThing>& things;
    const Vec3 start, end, extent;
    const std::function<size_t(const Vec3&, const Vec3&, size_t)>& count;
    Vec3 lo, hi;  // of the whole move with its box

    static float at(const Vec3& v, int axis) { return axis == 0 ? v.x : axis == 1 ? v.y : v.z; }
    // 0x00ec1470: 4 is the side of +x, 2 of +y, 1 of +z.
    static bool touches(int child, const Vec3& middle, const Vec3& lo, const Vec3& hi) {
        for (int a = 0; a < 3; ++a)
            if (child & (4 >> a) ? !(at(hi, a) > at(middle, a)) : !(at(lo, a) <= at(middle, a))) return false;
        return true;
    }
    // 0x0102a760: the line against the cell, grown by the box.
    bool crosses(const Vec3& middle, float half) const {
        float near = 0.f, far = 1.f;
        for (int a = 0; a < 3; ++a) {
            const float low = at(middle, a) - half - at(extent, a), high = at(middle, a) + half + at(extent, a);
            const float from = at(start, a), way = at(end, a) - from;
            if (std::fabs(way) < 1e-8f) {
                if (from < low || from > high) return false;
                continue;
            }
            float t = (low - from) / way, u = (high - from) / way;
            if (t > u) std::swap(t, u);
            near = std::max(near, t);
            far = std::min(far, u);
        }
        return near <= far;
    }
    size_t oldest(const std::vector<size_t>& of) const {
        return *std::min_element(of.begin(), of.end(), [&](size_t a, size_t b) { return things[a].order < things[b].order; });
    }
    size_t first(const std::vector<size_t>& here, const Vec3& middle, float half) const {
        if (here.size() == 1) return here[0];
        // 0x0102e360: ten things fit in a cell. The eleventh divides it, unless its eighths would be too small.
        const Vec3 low{middle.x - half, middle.y - half, middle.z - half}, high{middle.x + half, middle.y + half, middle.z + half};
        const float quarter = half * .5f;
        if (!(quarter > 100.f) || count(low, high, 11) < 11) return oldest(here);
        std::vector<size_t> held, below;
        for (const size_t i : here) {
            const auto& t = things[i];
            bool stays = t.lo.x <= low.x && t.lo.y <= low.y && t.lo.z <= low.z && t.hi.x >= high.x && t.hi.y >= high.y && t.hi.z >= high.z;
            if (t.moves)
                for (int a = 0; a < 3; ++a) stays |= !(at(t.lo, a) > at(middle, a)) && at(t.hi, a) > at(middle, a);
            (stays ? held : below).push_back(i);
        }
        if (!held.empty()) return oldest(held);
        for (int child = 7; child >= 0; --child) {
            if (!touches(child, middle, lo, hi)) continue;
            const Vec3 center{middle.x + (child & 4 ? quarter : -quarter), middle.y + (child & 2 ? quarter : -quarter),
                              middle.z + (child & 1 ? quarter : -quarter)};
            if (!crosses(center, quarter)) continue;
            std::vector<size_t> inside;
            for (const size_t i : below)
                if (touches(child, middle, things[i].lo, things[i].hi)) inside.push_back(i);
            if (!inside.empty()) return first(inside, center, quarter);
        }
        return oldest(here);
    }
};

}  // namespace

size_t first_in_octree(const std::vector<OctreeThing>& things, const Vec3& start, const Vec3& end, const Vec3& extent,
                       const std::function<size_t(const Vec3& lo, const Vec3& hi, size_t enough)>& count) {
    std::vector<size_t> all(things.size());
    for (size_t i = 0; i < all.size(); ++i) all[i] = i;
    const Walk walk{things, start, end, extent, count,
                    {std::min(start.x, end.x) - extent.x, std::min(start.y, end.y) - extent.y, std::min(start.z, end.z) - extent.z},
                    {std::max(start.x, end.x) + extent.x, std::max(start.y, end.y) + extent.y, std::max(start.z, end.z) + extent.z}};
    return walk.first(all, {0, 0, 0}, 262144.f);
}

}  // namespace amr
