#pragma once

#include "object_set.h"
#include "vm.h"

#include <atomic>
#include <cstdint>
#include <unordered_set>
#include <vector>

namespace amr {
struct Object;

// The navigation octree of the PC. A search takes the first point it meets,
// so the order of the visit decides the point: it follows 00EC40A0 (entry),
// 00EC3340 (visit) and 00EC1F10 (exit).
class NavOctree {
public:
    struct Box { Vec3 lo, hi; };
    // A point, or a path from it when `path` is set.
    struct Entry { Box box; Object* node; Object* path; };

    NavOctree() : cells_(1) { changed(); }
    bool holds(Object* node) const { return nodes_.count(node) != 0; }
    void note(Object* node) { nodes_.insert(node); ++entered_; }
    void insert(const Entry& entry) { insert(0, entry, {}, root); changed(); }
    void remove(const ObjectSet& nodes);
    size_t size() const;
    // Another number after each change, and never the number of another octree.
    uint64_t revision() const { return revision_; }
    void measured() { ++measured_; }
    // Test hooks: points entered, and boxes of points computed for it.
    uint64_t entered() const { return entered_; }
    uint64_t measures() const { return measured_; }

    // Every entry whose box touches this one, edges included.
    template<class Visit>
    void visit(const Box& box, Visit&& each) const { visit(0, box, {}, root, each); }

    // 00EAA8A0: every entry whose box comes within this distance, in the order of the octree.
    template<class Visit>
    void within(Vec3 at, float radius, Visit&& each) const {
        visit({{at.x - radius, at.y - radius, at.z - radius}, {at.x + radius, at.y + radius, at.z + radius}}, [&](const Entry& e) {
            if (inside(e.box, at, radius)) each(e);
        });
    }
    static bool touch(const Box& a, const Box& b) {
        return !(a.lo.x > b.hi.x || b.lo.x > a.hi.x || a.lo.y > b.hi.y || b.lo.y > a.hi.y || a.lo.z > b.hi.z || b.lo.z > a.hi.z);
    }
    static bool inside(const Box& box, Vec3 at, float radius) {
        const auto beyond = [](float low, float x, float high) { return low > x ? low - x : x > high ? x - high : 0.f; };
        const float x = beyond(box.lo.x, at.x, box.hi.x), y = beyond(box.lo.y, at.y, box.hi.y), z = beyond(box.lo.z, at.z, box.hi.z);
        return x * x + y * y + z * z <= radius * radius;
    }

private:
    void changed() { static std::atomic<uint64_t> next{0}; revision_ = ++next; }
    static constexpr float root = 262144.f;
    static constexpr size_t limit = 10;
    struct Cell {
        int32_t children = -1;  // the first of eight
        std::vector<Entry> entries;
    };
    static Vec3 centre(Vec3 c, float half, int child) {
        return {c.x + (child & 4 ? half : -half), c.y + (child & 2 ? half : -half), c.z + (child & 1 ? half : -half)};
    }
    void insert(size_t cell, const Entry& entry, Vec3 c, float extent);

    template<class Visit>
    void visit(size_t cell, const Box& q, Vec3 c, float extent, Visit& each) const {
        for (const auto& e : cells_[cell].entries)
            if (touch(e.box, q)) each(e);
        const int first = cells_[cell].children;
        if (first < 0) return;
        for (int child = 7; child >= 0; --child) {
            if (!(child & 4 ? q.hi.x > c.x : c.x >= q.lo.x) || !(child & 2 ? q.hi.y > c.y : c.y >= q.lo.y) ||
                !(child & 1 ? q.hi.z > c.z : c.z >= q.lo.z)) continue;
            visit(size_t(first + child), q, centre(c, extent * .5f, child), extent * .5f, each);
        }
    }

    std::vector<Cell> cells_;
    std::unordered_set<Object*> nodes_;
    uint64_t entered_ = 0, measured_ = 0, revision_ = 0;
};
}  // namespace amr
