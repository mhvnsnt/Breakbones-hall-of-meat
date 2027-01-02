#include "me_nav_octree.h"

#include <algorithm>
#include <utility>

namespace amr {

// 00EC40A0. The eleventh entry of a cell divides it, and all enter again in
// their order. An entry across a middle plane stays in the parent.
void NavOctree::insert(size_t cell, const Entry& entry, Vec3 c, float extent) {
    if (cells_[cell].children < 0) {
        if (cells_[cell].entries.size() < limit || extent < 1.f) {
            cells_[cell].entries.push_back(entry);
            return;
        }
        auto all = std::exchange(cells_[cell].entries, {});
        all.push_back(entry);
        cells_[cell].children = int32_t(cells_.size());
        cells_.resize(cells_.size() + 8);
        for (const auto& e : all) insert(cell, e, c, extent);
        return;
    }
    int child = 0;
    auto side = [&](float lo, float hi, float middle, int bit) {
        if (lo > middle) child |= bit;
        return lo > middle || !(hi > middle);
    };
    if (side(entry.box.lo.x, entry.box.hi.x, c.x, 4) && side(entry.box.lo.y, entry.box.hi.y, c.y, 2) &&
        side(entry.box.lo.z, entry.box.hi.z, c.z, 1))
        insert(size_t(cells_[cell].children + child), entry, centre(c, extent * .5f, child), extent * .5f);
    else
        cells_[cell].entries.push_back(entry);
}

void NavOctree::remove(const ObjectSet& nodes) {
    bool any = false;
    // The table is much shorter than a level.
    if (unload_slow) for (auto* node : nodes) any |= nodes_.erase(node) != 0;
    else for (auto it = nodes_.begin(); it != nodes_.end();) {
        if (!nodes.count(*it)) { ++it; continue; }
        it = nodes_.erase(it);
        any = true;
    }
    if (!any) return;
    for (auto& cell : cells_) {
        auto& list = cell.entries;
        list.erase(std::remove_if(list.begin(), list.end(), [&](const Entry& e) { return nodes.count(e.node); }),
                   list.end());
    }
    changed();
}

size_t NavOctree::size() const {
    size_t n = 0;
    for (const auto& cell : cells_) n += cell.entries.size();
    return n;
}
}  // namespace amr
