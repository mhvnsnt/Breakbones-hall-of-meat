#include "vita/scene_lod_stream.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace amr { namespace vita {
bool display_apart = std::getenv("ME_DISPLAY_APART") != nullptr;

namespace {

void grow(SceneBounds& b, const SceneBounds& other) {
    for (int k = 0; k < 3; ++k) {
        b.lo[k] = std::min(b.lo[k], other.lo[k]);
        b.hi[k] = std::max(b.hi[k], other.hi[k]);
    }
}

float bounds_diam2(const SceneBounds& b) {
    const float ex = b.hi[0] - b.lo[0], ey = b.hi[1] - b.lo[1], ez = b.hi[2] - b.lo[2];
    return ex * ex + ey * ey + ez * ez;
}

// If the full angular margin would exceed the guard-band cap, reselect
// on rotation instead of narrowing the projection or reusing a stale view.
float angular_epsilon(const Camera& cam, const SceneLodOptions& opt) {
    return cam.fov_y + 4.f * opt.camera_ang_epsilon <= 2.6f ? opt.camera_ang_epsilon : 0.f;
}

bool same_camera(const Camera& a, const Camera& b, const SceneLodOptions& opt) {
    if (a.fov_y != b.fov_y || a.zoom != b.zoom || a.znear != b.znear || a.zfar != b.zfar) return false;
    const float angle = angular_epsilon(a, opt);
    if (opt.camera_pos_epsilon <= 0.f && angle <= 0.f) {
        return a.x == b.x && a.y == b.y && a.z == b.z &&
               a.yaw == b.yaw && a.pitch == b.pitch && a.roll == b.roll;
    }
    const float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    if (dx * dx + dy * dy + dz * dz > opt.camera_pos_epsilon * opt.camera_pos_epsilon) return false;
    return std::fabs(a.yaw - b.yaw) <= angle &&
           std::fabs(a.pitch - b.pitch) <= angle &&
           std::fabs(a.roll - b.roll) <= angle;
}

} // namespace

struct SceneLodStream::View {
    static constexpr unsigned all_planes = (1u << 6) - 1;
    float planes[6][4], position[3], focal2, limit2, near2, cull_px2, cull_dist2;

    void sides(const float m[16]) {
        for (int k = 0; k < 3; ++k) for (int side = 0; side < 2; ++side)
            for (int j = 0; j < 4; ++j)
                planes[k * 2 + side][j] = m[j * 4 + 3] + (side ? -1.f : 1.f) * m[j * 4 + k];
    }
    void sizes(float focal, float bias, const SceneLodOptions& options) {
        const float limit = std::exp2(bias);
        focal2 = focal*focal;
        limit2 = limit*limit;
        cull_px2 = options.cull_pixels > 0.f ? options.cull_pixels * options.cull_pixels : 0.f;
        cull_dist2 = options.cull_min_distance > 0.f ? options.cull_min_distance * options.cull_min_distance : 0.f;
    }

    // Each node encloses all its leaves. Only planes crossing this box
    // can still reject descendants. Keep the corner dot products in the
    // original order so a box touching a plane stays visible.
    bool outside(const SceneBounds& b, unsigned mask, unsigned* children = nullptr) const {
        unsigned crossing = 0;
        // Descendants often inherit just one crossing plane. Visit set bits
        // in the original order without stepping through the gaps.
        for (; mask; mask &= mask - 1) {
            const unsigned i = __builtin_ctz(mask);
            const auto& p = planes[i];
            float high = p[3], low = p[3];
            for (int k = 0; k < 3; ++k) {
                // Both endpoints are ready without a sign-dependent load.
                // Equal products can only differ in the sign of zero.
                const float lo = p[k] * b.lo[k], hi = p[k] * b.hi[k];
                high += lo > hi ? lo : hi;
                if (children) low += lo > hi ? hi : lo;
            }
            if (high < 0.f) return true;
            if (children && low < 0.f) crossing |= 1u << i;
        }
        if (children) *children = crossing;
        return false;
    }
    float distance2(const SceneBounds& b) const {
        float d2 = 0.f;
        for (int k = 0; k < 3; ++k) {
            const float d = std::max({b.lo[k] - position[k], position[k] - b.hi[k], 0.f});
            d2 += d * d;
        }
        return d2;
    }
    bool node_too_small(const SceneBounds& b, float diam2) const {
        if (cull_px2 <= 0.f) return false;
        const float d2 = distance2(b);
        if (d2 < near2 || d2 <= cull_dist2) return false;
        return diam2 * focal2 < d2 * cull_px2;
    }
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((always_inline))
#endif
    int8_t choose_leaf(const Leaf& leaf, int8_t previous) const {
        const float d2 = distance2(leaf.bounds);
        if (d2 < near2) return 0;
        if (cull_px2 > 0.f && d2 > cull_dist2) {
            const float px2 = previous < 0 ? cull_px2 * 1.44f : cull_px2;
            if (leaf.diam2 * focal2 < d2 * px2) return -1;
        }
        int8_t choice = 0;
        const float t1 = previous >= 0 ? limit2 * (1 > previous ? .64f : 1.44f) : limit2;
        if (leaf.err1_sq * focal2 <= d2 * t1) choice = 1;
        const float t2 = previous >= 0 ? limit2 * (2 > previous ? .64f : 1.44f) : limit2;
        if (leaf.err2_sq * focal2 <= d2 * t2) choice = 2;
        return choice;
    }
};

bool SceneLodStream::reset(const SceneLods& lods, const std::vector<SceneDraw>& source,
                           const std::vector<float>* centers, const SceneLodOptions& options,
                           void* index_buffer, size_t index_bytes) {
    return reset_view({{lods.groups.data(), lods.groups.size()},
                       {lods.clusters.data(), lods.clusters.size()},
                       {lods.indices.data(), lods.indices.size()},
                       {lods.exact_groups.data(), lods.exact_groups.size()},
                       {lods.relative.data(), lods.relative.size()}},
                      source, centers, options, index_buffer, index_bytes);
}

bool SceneLodStream::reset_view(LodView lods, const std::vector<SceneDraw>& source,
                           const std::vector<float>* centers, const SceneLodOptions& options,
                           void* index_buffer, size_t index_bytes, std::vector<uint32_t> logical) {
    *this = SceneLodStream{};
    if (!logical.empty()) {
        if (logical.size() != source.size() || !lods.relative.size() || logical.front()) return false;
        uint64_t next = 0;
        for (size_t i = 0; i < source.size(); ++i) {
            const auto& d = source[i];
            const uint64_t end = uint64_t(logical[i]) + d.vertex_count;
            if (next != d.first_vertex || !d.vertex_count || d.vertex_count > 65536 ||
                end > UINT32_MAX || (i+1 < source.size() && end > logical[i+1])) return false;
            next += d.vertex_count;
        }
        logical_ = std::move(logical);
    }
    lods_ = lods;
    if (lods.relative.size()) {
        bases_.reserve(source.size());
        for (const auto& d : source) bases_.push_back(d.first_vertex);
    }
    buffer_ = index_buffer;
    options_ = options;
    has_centers_ = centers != nullptr;
    const size_t stride = options.index16 ? 2 : 4;
    groups_.resize(lods.groups.size());
    ranges_.resize(lods.clusters.size());
    desired_.assign(lods.clusters.size(), 0);
    applied_.assign(lods.clusters.size(), 0);
    for (size_t g = 0; g < groups_.size(); ++g) {
        auto& group = groups_[g];
        group.draw = source[lods.groups[g]];
        group.exact = g < lods.exact_groups.size() && lods.exact_groups[g];
        if (centers) std::copy_n(centers->data() + size_t(lods.groups[g])*3, 3, group.center.data());
    }
    const auto fail = [this] {
        *this = SceneLodStream{};
        return false;
    };
    if (!display_apart) {
        members_.resize(lods.clusters.size());
        spatial_.reserve(lods.clusters.size());
        for (size_t i = 0; i < lods.clusters.size(); ++i) ++groups_[lods.clusters[i].group].members.count;
        auto* first = members_.data();
        for (auto& g : groups_) {
            g.members.first = first;
            first += g.members.count;
            g.members.count = 0;
        }
    }
    uint64_t total = 0;
    uint32_t biggest = 0;
    for (uint32_t i = 0; i < lods.clusters.size(); ++i) {
        const auto& c = lods.clusters[i];
        total += c.count[0];
        if (total > index_bytes / stride || total > UINT32_MAX) return fail();
        auto& group = groups_[c.group];
        if (display_apart) group.own.push_back(i);
        else group.members.first[group.members.count++] = i;
        group.capacity += c.count[0];
        if (!scene_draw_moves(source[c.draw])) spatial_.push_back(i);
        for (int l = 0; l < 3; ++l) {
            auto& r = ranges_[i][l];
            for (uint32_t j = 0; j < c.count[l]; j += 3) {
                const auto t = triangle(c, c.first[l] + j);
                const uint32_t lo = std::min({t[0], t[1], t[2]});
                const uint32_t hi = std::max({t[0], t[1], t[2]});
                if (options.index16 && hi - lo > 65535) return fail();
                r.lo = std::min(lo, r.lo);
                r.hi = std::max(hi, r.hi);
                r.min_high = std::min(hi, r.min_high);
            }
        }
    }
    if (total && !buffer_) return fail();
    if (display_apart) for (auto& g : groups_) g.members = {g.own.data(), g.own.size()};
    if (!spatial_.empty()) build_node(0, uint32_t(spatial_.size()));
    if (options.index16 && options.merge && options.merge_extent == 0) partition_groups();
    uint32_t start = 0;
    for (auto& g : groups_) {
        g.start = start;
        start += g.capacity;
        biggest = std::max(biggest, g.capacity);
    }
    capacity_bytes_ = total*stride;
    max_group_bytes_ = size_t(biggest)*stride;
    if (options.index16) stage16_.resize(biggest);
    else stage32_.resize(biggest);
    leaves_.resize(spatial_.size());
    leaf_desired_.assign(spatial_.size(), -2);
    // A material bucket may merge unrelated props or split one tower.
    // Recover the original static draw's envelope before discarding BVH ranks.
    if (options.cull_pixels > 0) {
        std::vector<SceneBounds> bounds(source.size(), {{INFINITY,INFINITY,INFINITY},
                                                        {-INFINITY,-INFINITY,-INFINITY}});
        for (auto i : spatial_) {
            const auto& c = lods.clusters[i];
            grow(bounds[c.draw], c.bounds);
        }
        for (size_t i = 0; i < bounds.size(); ++i) {
            const auto& b = bounds[i];
            const float height = b.hi[2] - b.lo[2];
            const float width = std::max(b.hi[0] - b.lo[0], b.hi[1] - b.lo[1]);
            // Slender static structures at least 100 m tall. Keep small
            // props and broad collections of disjoint geometry independent.
            if (height >= 10000.f && height >= 4.f * width) {
                if (towers_.empty()) tower_by_draw_.resize(source.size(), UINT32_MAX);
                tower_by_draw_[i] = uint32_t(towers_.size());
                towers_.push_back({b, height * height});
            }
        }
    }
    for (size_t j = 0; j < spatial_.size(); ++j) {
        const uint32_t i = spatial_[j];
        const auto& c = lods.clusters[i];
        leaves_[j] = {c.bounds, bounds_diam2(c.bounds),
                      c.error[1] * c.error[1], c.error[2] * c.error[2], i};
    }
    // The box gives a lower bound on distance. Pair it with the largest
    // leaf diameter, since the space between leaves is never drawn.
    // A node containing a tower must still reach the protected leaf test.
    if (options.cull_pixels > 0.f) for (auto it = nodes_.rbegin(); it != nodes_.rend(); ++it) {
        if (it->left) {
            const float a = nodes_[it->left].diam2, b = nodes_[it->right].diam2;
            it->diam2 = a > b ? a : b;
            it->tower_mask = nodes_[it->left].tower_mask | nodes_[it->right].tower_mask;
        } else {
            for (auto j = it->begin; j < it->end; ++j) {
                if (leaves_[j].diam2 > it->diam2) it->diam2 = leaves_[j].diam2;
                if (!towers_.empty() && tower_by_draw_[lods.clusters[spatial_[j]].draw] != UINT32_MAX)
                    it->tower_mask |= uint8_t(1u << (j - it->begin));
            }
        }
    }

    // Publish a complete, unculled LOD0 seed before the first frame; the
    // first camera pass is subject to exactly the same budget as later passes.
    for (auto& g : groups_) {
        g.wanted = g.capacity;
        rebuild(g);
    }
    // The LOD0 seed does not participate in camera hysteresis. Bound members
    // stay at LOD0 throughout and are not present in the spatial hierarchy.
    for (auto i : spatial_) desired_[i] = -2;
    spatial_.clear();
    spatial_.shrink_to_fit();
    if (!display_apart) {
        size_t draws = 0;
        for (const auto& g : groups_) draws += g.single + g.draws.size();
        draws_.reserve(draws);
        centers_.reserve(draws*3);
    }
    flatten();
    return true;
}

void SceneLodStream::partition_groups() {
    // Keep each material's original arena interval. Split at U16 boundaries
    // first so spatial sorting doesn't multiply the number of vertex windows.
    // Within a window follow the existing BVH leaf order, cutting at 16 KiB
    // of LOD0 indices. An indivisible cluster may exceed that target.
    constexpr uint32_t limit = 16 * 1024 / sizeof(uint16_t);
    bucket_.resize(lods_.clusters.size());
    for (uint32_t j = 0; j < spatial_.size(); ++j) bucket_[spatial_[j]] = j;
    std::vector<Group> original;
    original.swap(groups_);
    groups_.reserve(original.size());
    for (auto& g : original) {
        if (g.exact || g.capacity <= limit || g.members.size() < 2) {
            groups_.push_back(std::move(g));
            continue;
        }
        std::sort(g.members.begin(), g.members.end(), [&](uint32_t a, uint32_t b) {
            return ranges_[a][0].lo < ranges_[b][0].lo;
        });
        auto it = g.members.begin();
        while (it != g.members.end()) {
            const uint32_t base = ranges_[*it][0].lo;
            auto end = it + 1;
            while (end != g.members.end() && ranges_[*end][0].hi - base <= 65535) ++end;
            std::sort(it, end, [&](uint32_t a, uint32_t b) { return bucket_[a] < bucket_[b]; });
            while (it != end) {
                groups_.emplace_back();
                auto& part = groups_.back();
                part.draw = g.draw;
                part.center = g.center;
                const auto from = it;
                do {
                    part.capacity += lods_.clusters[*it].count[0];
                    if (display_apart) part.own.push_back(*it);
                    ++it;
                } while (it != end && part.capacity + lods_.clusters[*it].count[0] <= limit);
                part.members = {display_apart ? part.own.data() : from, size_t(it - from)};
            }
        }
    }

    // Reuse the temporary BVH ranks as the permanent reverse map. Only
    // opaque draws with immutable centers can append in visibility order.
    // Leave tiny slices on the original packer to avoid extra bookkeeping.
    for (uint32_t j = 0; j < groups_.size(); ++j) {
        auto& g = groups_[j];
        for (auto i : g.members) bucket_[i] = j;
        // Include half-KiB slices to amortize the extra skyline indices
        // during turns. The resident-level array already covers all buckets.
        if (!has_centers_ || g.exact || g.capacity <= 512 / sizeof(uint16_t)) continue;
        uint32_t lo = UINT32_MAX, hi = 0;
        for (auto i : g.members) for (const auto& r : ranges_[i]) {
            lo = std::min(lo, r.lo);
            hi = std::max(hi, r.hi);
        }
        if (hi - lo <= 65535) g.fixed_base = physical_base(lo);
    }
    if (has_centers_) resident_.resize(lods_.clusters.size());
}

uint32_t SceneLodStream::build_node(uint32_t begin, uint32_t end) {
    const uint32_t index = uint32_t(nodes_.size());
    const auto& clusters = lods_.clusters;
    SceneBounds bounds = clusters[spatial_[begin]].bounds;
    for (uint32_t i = begin + 1; i < end; ++i) grow(bounds, clusters[spatial_[i]].bounds);
    nodes_.push_back({bounds, 0.f, begin, end});
    if (end - begin > std::numeric_limits<decltype(Node::tower_mask)>::digits) {
        int axis = 0;
        for (int k = 1; k < 3; ++k)
            if (bounds.hi[k] - bounds.lo[k] > bounds.hi[axis] - bounds.lo[axis]) axis = k;
        uint32_t mid = begin + (end - begin)/2;
        std::nth_element(spatial_.begin()+begin, spatial_.begin()+mid, spatial_.begin()+end,
                         [&](uint32_t a, uint32_t b) {
            const auto& x = clusters[a].bounds;
            const auto& y = clusters[b].bounds;
            return x.lo[axis]+x.hi[axis] < y.lo[axis]+y.hi[axis];
        });
        const auto left = build_node(begin, mid);
        const auto right = build_node(mid, end);
        nodes_[index].left = left;
        nodes_[index].right = right;
    }
    return index;
}

void SceneLodStream::set_choice(uint32_t i, int8_t level) {
    const int old = desired_[i];
    if (old == level) return;
    const auto& c = lods_.clusters[i];
    auto& g = groups_[bucket_.empty() ? c.group : bucket_[i]];
    // Before the first selection, desired has no hysteresis but the pending
    // count and index totals are relative to the already resident LOD0.
    const int from = old == -2 ? 0 : old;
    const bool dirty = g.force || g.differences;
    if (from != applied_[i]) --g.differences;
    if (level != applied_[i]) ++g.differences;
    // Multiple selects may precede publication. A visible-to-visible LOD
    // change must retain priority, and turning back must cancel it.
    if (applied_[i] < 0) {
        if (from >= 0) --g.missing;
        if (level >= 0) ++g.missing;
    }
    if (from >= 0) g.wanted -= c.count[from];
    if (level >= 0) g.wanted += c.count[level];
    if (!dirty && g.differences) ++pending_;
    if (dirty && !g.force && !g.differences) --pending_;
    desired_[i] = level;
}

void SceneLodStream::visit(uint32_t index, const View& view, unsigned planes) {
    auto& node = nodes_[index];
    unsigned remaining = 0;
    // In the main view, internal boxes rarely fail the size test. Defer
    // it to terminal nodes, where it can still reject a whole leaf range.
    if (view.outside(node.bounds, planes, &remaining) ||
        (!node.left && !node.tower_mask && view.node_too_small(node.bounds, node.diam2))) {
        if (!node.was_outside) {
            for (uint32_t j = node.begin; j < node.end; ++j) {
                if (leaf_desired_[j] != -1) {
                    leaf_desired_[j] = -1;
                    set_choice(leaves_[j].cluster, -1);
                }
            }
            // Descendants may retain stale "outside" flags. Already culled
            // selections are still -1; a later visit re-tests their bounds.
            node.was_outside = true;
        }
        return;
    }
    node.was_outside = false;
    if (node.left) {
        visit(node.left, view, remaining);
        visit(node.right, view, remaining);
    } else {
        for (uint32_t j = node.begin; j < node.end; ++j) {
            const auto& leaf = leaves_[j];
            const int8_t prev = leaf_desired_[j];
            int8_t level = -1;
            if (!view.outside(leaf.bounds, remaining)) {
                level = view.choose_leaf(leaf, prev);
                if (!gone_.empty() && gone_[lods_.clusters[leaf.cluster].draw]) {
                    level = -1;
                } else if (node.tower_mask & (1u << (j - node.begin))) {
                    const auto& c = lods_.clusters[leaf.cluster];
                    if (level < 0 && towers_[tower_by_draw_[c.draw]].protect) level = 2;
                    while (level > 0 && !c.count[level]) --level;
                }
            }
            if (level != prev) {
                leaf_desired_[j] = level;
                set_choice(leaf.cluster, level);
            }
        }
    }
}

bool SceneLodStream::set_reaches(const DrawReaches::Level& level) {
    if (!DrawReaches::sorted(level.rows, level.draws)) return false;
    for (size_t i = 0; i < lods_.clusters.size(); ++i)
        if (lods_.clusters[i].draw >= level.draws) return false;
    reaches_ = level.rows;
    gone_.assign(reaches_.empty() ? 0 : level.draws, 0);
    has_view_ = false;
    return true;
}

void SceneLodStream::select(const Camera& cam, float width, float aspect, float bias,
                            bool force_rebuild) {
    if (!has_view_ || !same_camera(cam, camera_, options_) || width != width_ || aspect != aspect_ || bias != bias_) {
        View view{};
        Camera cull_cam = cam;
        cull_cam.fov_y += 4.f * std::max(0.f, angular_epsilon(cam, options_));
        float m[16];
        camera_view_projection(cull_cam, aspect, m);
        view.sides(m);
        if (options_.camera_pos_epsilon > 0.f) for (auto& p : view.planes) {
            const float len = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
            if (len > 1e-8f) p[3] += options_.camera_pos_epsilon * len;
        }
        view.sizes(width/(2*std::tan(cam.fov_y*.5f)*aspect), bias, options_);
        view.near2 = cam.znear*cam.znear;
        view.position[0] = cam.x;
        view.position[1] = cam.y;
        view.position[2] = cam.z;
        // One projected-height decision per original draw. Using a different
        // distance or visibility history for each panel would open new gaps.
        // At two cull diameters, even a cubic crown on a 4:1 shaft
        // projects below the leaf threshold. Keep the 20% re-entry margin.
        for (auto& tower : towers_) {
            const float limit2 = 4.f * view.cull_px2 * (tower.protect ? 1.f : 1.44f);
            tower.protect = tower.height2 * view.focal2 >= view.distance2(tower.bounds) * limit2;
        }
        for (size_t i = 0; i < reaches_.size();) {
            const uint32_t draw = reaches_[i].draw;
            bool gone = true;
            for (; i < reaches_.size() && reaches_[i].draw == draw; ++i)
                gone = gone && reaches_[i].gone(view.position, cam.zoom);
            gone_[draw] = gone;
        }
        if (!nodes_.empty()) visit(0, view, View::all_planes);
        camera_ = cam;
        width_ = width;
        aspect_ = aspect;
        bias_ = bias;
        has_view_ = true;
    }
    if (force_rebuild) for (auto& g : groups_) {
        if (!g.force && !g.differences) ++pending_;
        g.force = true;
    }
}

void SceneLodStream::look(const SecondView& second, float bias, SecondList& out) const {
    if (!options_.index16 || nodes_.empty()) return;
    View view{};
    view.sides(second.matrix);
    view.sizes(second.focal, bias, options_);
    view.near2 = 1.f;
    std::copy_n(second.eye, 3, view.position);
    const float reach2 = second.reach > 0.f ? second.reach * second.reach : INFINITY;
    const bool few = second.lines > 0;
    const FourLines lines(second);
    // The rows of a draw are together, in the order of the draws. Four lines meet few clusters: they ask when they do.
    const auto all_gone = [&](size_t& i) {
        const uint32_t draw = reaches_[i].draw;
        bool all = true;
        for (; i < reaches_.size() && reaches_[i].draw == draw; ++i)
            all = all && reaches_[i].gone(view.position, second.zoom);
        return all;
    };
    auto& gone = out.gone;
    gone.assign(few ? 0 : gone_.size(), 0);
    if (!few) for (size_t i = 0; i < reaches_.size();) {
        const uint32_t draw = reaches_[i].draw;
        gone[draw] = all_gone(i);
    }
    const auto too_far = [&](uint32_t draw) {
        if (!few) return !gone.empty() && gone[draw];
        size_t i = size_t(std::lower_bound(reaches_.begin(), reaches_.end(), draw,
                                           [](const auto& row, uint32_t d) { return row.draw < d; }) - reaches_.begin());
        return i < reaches_.size() && reaches_[i].draw == draw && all_gone(i);
    };

    using Seen = SecondList::Seen;
    auto& seen = out.seen;
    auto& steps = out.steps;
    seen.clear();
    steps.assign(1, {0, View::all_planes});
    while (!steps.empty()) {
        const auto step = steps.back();
        steps.pop_back();
        const auto& node = nodes_[step.node];
        unsigned remaining = 0;
        if ((few ? lines.miss(node.bounds) : view.outside(node.bounds, step.planes, &remaining) || view.distance2(node.bounds) > reach2) ||
            (!node.tower_mask && view.node_too_small(node.bounds, node.diam2))) continue;
        if (node.left) {
            steps.push_back({node.right, remaining});
            steps.push_back({node.left, remaining});
            continue;
        }
        for (uint32_t j = node.begin; j < node.end; ++j) {
            const auto& leaf = leaves_[j];
            const auto& c = lods_.clusters[leaf.cluster];
            if ((few ? lines.miss(leaf.bounds) : view.outside(leaf.bounds, remaining) || view.distance2(leaf.bounds) > reach2) ||
                too_far(c.draw)) continue;
            int level = view.choose_leaf(leaf, -2);
            if (node.tower_mask & (1u << (j - node.begin))) {
                const auto& tower = towers_[tower_by_draw_[c.draw]];
                if (level < 0 && tower.height2 * view.focal2 >= view.distance2(tower.bounds) * 4.f * view.cull_px2) level = 2;
                while (level > 0 && !c.count[level]) --level;
            }
            if (level >= 0 && c.count[level])
                seen.push_back({bucket_.empty() ? c.group : bucket_[leaf.cluster], leaf.cluster, level});
        }
    }
    std::sort(seen.begin(), seen.end(), [](const Seen& a, const Seen& b) {
        return a.group != b.group ? a.group < b.group : a.cluster < b.cluster;
    });

    uint32_t group = UINT32_MAX, base = 0;
    for (const auto& s : seen) {
        const auto& c = lods_.clusters[s.cluster];
        const auto& g = groups_[s.group];
        const uint32_t n = c.count[s.level];
        out.wanted += n;
        if (n > out.room - out.used) continue;
        // One draw for a group whose clusters all fit one window of 65536 vertices. Any other has one for each source draw.
        const uint32_t from = g.fixed_base != UINT32_MAX ? g.fixed_base :
                              lods_.relative.size() ? bases_[c.draw] : physical_base(ranges_[s.cluster][s.level].lo);
        if (s.group != group || from != base) {
            auto d = g.draw;
            d.first_index = uint32_t(out.used);
            d.index_count = 0;
            d.first_vertex = from;
            out.draws.push_back(d);
            for (int k = 0; k < 3; ++k)
                out.centers.push_back(has_centers_ ? g.center[k] : (c.bounds.lo[k] + c.bounds.hi[k]) * .5f);
            group = s.group;
            base = from;
        }
        auto* to = out.indices + out.used;
        if (lods_.relative.size()) {
            const auto* words = lods_.relative.data() + c.first[s.level];
            const uint32_t offset = bases_[c.draw] - base;
            if (!offset) std::memcpy(to, words, n*sizeof(uint16_t));
            else for (uint32_t j = 0; j < n; ++j) to[j] = uint16_t(offset + words[j]);
        } else {
            const auto* words = lods_.indices.data() + c.first[s.level];
            for (uint32_t j = 0; j < n; ++j) to[j] = uint16_t(words[j] - base);
        }
        out.used += n;
        out.draws.back().index_count += n;
    }
}

void SceneLodStream::copy_range(const SceneLodCluster& c, uint32_t first, uint32_t n, uint32_t* dst) const {
    if (!lods_.relative.size()) {
        std::memcpy(dst, lods_.indices.data()+first, n*sizeof(uint32_t));
        return;
    }
    const auto* src = lods_.relative.data()+first;
    const auto base = bases_[c.draw];
    for (uint32_t j = 0; j < n; ++j) dst[j] = base + src[j];
}

std::array<uint32_t,3> SceneLodStream::triangle(const SceneLodCluster& c, uint32_t first) const {
    std::array<uint32_t,3> t;
    if (logical_.empty()) copy_range(c, first, 3, t.data());
    else for (unsigned j = 0; j < 3; ++j) t[j] = logical_[c.draw] + lods_.relative[first+j];
    return t;
}

// U16 windows are chosen in the original draw intervals. Translate their
// lower bound once per window. Removing the gaps can only shorten the span.
uint32_t SceneLodStream::physical_base(uint32_t low) const {
    if (logical_.empty()) return low;
    const auto i = std::upper_bound(logical_.begin(), logical_.end(), low) - logical_.begin() - 1;
    return bases_[i] + (low - logical_[i]);
}

void SceneLodStream::pack_range(const SceneLodCluster& c, uint32_t first, uint32_t n, uint32_t at, uint32_t base) {
    if (!lods_.relative.size()) return pack(lods_.indices.data()+first, n, at, base);
    if (!options_.index16) return copy_range(c, first, n, stage32_.data()+at);
    auto* dst = stage16_.data()+at;
    const auto* src = lods_.relative.data()+first;
    const auto offset = bases_[c.draw] - base;
    for (uint32_t j = 0; j < n; ++j) dst[j] = uint16_t(offset + src[j]);
}

void SceneLodStream::pack(const uint32_t* src, uint32_t count, uint32_t at, uint32_t base) {
    if (options_.index16) {
        auto* dst = stage16_.data() + at;
        for (uint32_t j = 0; j < count; ++j) dst[j] = uint16_t(src[j] - base);
    } else {
        std::memcpy(stage32_.data() + at, src, count*sizeof(uint32_t));
    }
}

void SceneLodStream::emit(Group& g, SceneDraw d, Range vertices, const float* sum, size_t n) {
    d.first_vertex = options_.index16 ? vertices.lo : 0;
    d.first_index += g.start;
    std::array<float, 3> center;
    for (int k = 0; k < 3; ++k) center[k] = has_centers_ ? g.center[k] : sum[k]/float(n);
    if (!g.single && !display_apart) {
        g.single = true;
        g.only = d;
        g.only_center = center;
        return;
    }
    g.draws.push_back(d);
    g.centers.insert(g.centers.end(), center.begin(), center.end());
}

// Legacy greedy windows preserve triangle order inside each window. After a
// window ends, the next start is the minimum low of triangles whose high
// exceeded the previous end. Ends strictly increase, so each triangle goes
// to the first window ending at or above its high. Cached cluster ranges make
// the common whole-cluster case a single range check and contiguous pack.
void SceneLodStream::windowed(Group& g) {
    windows_.clear();
    uint64_t previous_end = 0;
    uint32_t highest = 0;
    for (;;) {
        uint32_t low = UINT32_MAX;
        for (auto i : g.members) {
            const int l = desired_[i];
            if (l < 0) continue;
            const auto& c = lods_.clusters[i];
            const auto r = ranges_[i][l];
            if (!c.count[l] || (!windows_.empty() && r.hi <= previous_end)) continue;
            highest = std::max(highest, r.hi);
            if (windows_.empty() || r.min_high > previous_end) low = std::min(low, r.lo);
            else for (uint32_t j = 0; j < c.count[l]; j += 3) {
                const auto t = triangle(c, c.first[l] + j);
                if (std::max({t[0],t[1],t[2]}) > previous_end)
                    low = std::min(low, std::min({t[0],t[1],t[2]}));
            }
        }
        if (low == UINT32_MAX) break;
        previous_end = std::min(uint64_t(low)+65535, uint64_t(UINT32_MAX));
        windows_.push_back({physical_base(low), uint32_t(previous_end)});
        if (previous_end >= highest) break;
    }
    // Most materials fit one U16 window. With renderer-supplied centers
    // the total count and base are already final, so pack in source order
    // without a second counting pass or per-cluster window searches.
    if (windows_.size() == 1 && has_centers_) {
        const uint32_t base = windows_.front().base;
        uint32_t at = 0;
        for (auto i : g.members) {
            const int l = desired_[i];
            if (l < 0) continue;
            const auto& c = lods_.clusters[i];
            pack_range(c, c.first[l], c.count[l], at, base);
            at += c.count[l];
        }
        assert(at == g.wanted);
        auto d = g.draw;
        d.first_index = 0;
        d.index_count = at;
        emit(g, d, {base, highest}, g.center.data(), at/3);
        return;
    }
    auto window = [&](uint32_t hi) {
        return std::lower_bound(windows_.begin(), windows_.end(), hi,
                               [](const Window& w, uint32_t v) { return w.end < v; });
    };
    auto distribute = [&](bool write) {
        for (auto i : g.members) {
            const int l = desired_[i];
            if (l < 0) continue;
            const auto& c = lods_.clusters[i];
            if (!c.count[l]) continue;
            auto run = [&](Window& w, uint32_t first, uint32_t n) {
                if (write) {
                    pack_range(c, first, n, w.next, w.base);
                    w.next += n;
                    if (!has_centers_) for (uint32_t j = 0; j < n; j += 3)
                        for (int k = 0; k < 3; ++k) w.center[k] += (c.bounds.lo[k]+c.bounds.hi[k])*.5f;
                } else w.count += n;
            };
            const auto r = ranges_[i][l];
            const auto w = window(r.hi);
            if (w == windows_.begin() || (w-1)->end < r.min_high) run(*w, c.first[l], c.count[l]);
            else for (uint32_t j = 0; j < c.count[l]; j += 3) {
                const auto t = triangle(c, c.first[l] + j);
                run(*window(std::max({t[0],t[1],t[2]})), c.first[l]+j, 3);
            }
        }
    };
    distribute(false);
    uint32_t start = 0;
    for (auto& w : windows_) {
        w.start = w.next = start;
        start += w.count;
    }
    assert(start == g.wanted);
    distribute(true);
    for (auto& w : windows_) {
        auto d = g.draw;
        d.first_index = w.start;
        d.index_count = w.count;
        emit(g, d, {w.base, w.end}, w.center, w.count/3);
    }
}

void SceneLodStream::sequential(Group& g) {
    // The minimum base can decrease until a draw closes. Retain the source
    // spans first, then pack that draw once against its final base.
    auto d = g.draw;
    d.index_count = 0;
    SceneBounds bounds{};
    Range vertices{};
    float sum[3]{};
    uint32_t cursor = 0;
    // Stage absolute U32 only for the sequential U16 fallback. The greedy
    // renderer path writes directly into the native U16 staging buffer.
    if (options_.index16 && stage32_.size() < g.wanted) stage32_.resize(g.wanted);
    auto flush = [&] {
        if (!d.index_count) return;
        auto physical = vertices;
        if (options_.index16) {
            physical.lo = physical_base(vertices.lo);
            pack(stage32_.data()+d.first_index, d.index_count, d.first_index, physical.lo);
        }
        emit(g, d, physical, sum, d.index_count/3);
        d.index_count = 0;
        std::fill_n(sum, 3, 0.f);
    };
    for (auto i : g.members) {
        const int l = desired_[i];
        if (l < 0) continue;
        const auto& c = lods_.clusters[i];
        if (!options_.merge && !g.exact) flush();
        if (d.index_count && !g.exact && options_.merge_extent > 0) {
            auto merged = bounds;
            grow(merged, c.bounds);
            for (int k = 0; k < 3; ++k)
                if (merged.hi[k]-merged.lo[k] > options_.merge_extent) { flush(); break; }
        }
        auto append = [&](uint32_t j, uint32_t n, Range r) {
            if (!d.index_count) {
                vertices = r;
                bounds = c.bounds;
                d.first_index = cursor;
            } else {
                vertices.lo = std::min(vertices.lo, r.lo);
                vertices.hi = std::max(vertices.hi, r.hi);
            }
            copy_range(c, c.first[l]+j, n, stage32_.data()+cursor);
            d.index_count += n;
            cursor += n;
            if (!has_centers_) for (uint32_t t = 0; t < n; t += 3)
                for (int k = 0; k < 3; ++k) sum[k] += (c.bounds.lo[k]+c.bounds.hi[k])*.5f;
        };
        const auto r = ranges_[i][l];
        auto fits = [&](Range candidate) {
            return !options_.index16 || (d.index_count ?
                std::max(candidate.hi, vertices.hi)-std::min(candidate.lo, vertices.lo) :
                candidate.hi-candidate.lo) <= 65535;
        };
        if (c.count[l] && fits(r)) append(0, c.count[l], r);
        else for (uint32_t j = 0; j < c.count[l]; j += 3) {
            const auto t = triangle(c, c.first[l] + j);
            Range tri{std::min({t[0],t[1],t[2]}), std::max({t[0],t[1],t[2]})};
            if (!fits(tri)) flush();
            append(j, 3, tri);
        }
        if (d.index_count) grow(bounds, c.bounds);
    }
    flush();
    assert(cursor == g.wanted);
}

void SceneLodStream::Writes::begin(std::function<void()> retire, Clock clock) {
    clock_ = clock;
    copy_us_ = 0;
    assert(!retire_ && retire);
    overflow_ = false;
    retire_ = std::move(retire);
    bytes_.clear();
    ranges_.clear();
}

void SceneLodStream::Writes::copy(void* to, const void* from, size_t bytes) {
    constexpr size_t max_ranges = 1024;
    if (retire_ && (bytes > kFrameBytes - bytes_.size() || ranges_.size() == max_ranges)) {
        overflow_ = true;
        finish();
    }
    if (!retire_) {
        const auto start = clock_ ? clock_() : 0;
        std::memcpy(to, from, bytes);
        if (clock_) copy_us_ += clock_() - start;
        return;
    }
    if (bytes_.capacity() < kFrameBytes) bytes_.reserve(kFrameBytes);
    if (ranges_.capacity() < max_ranges) ranges_.reserve(max_ranges);
    ranges_.push_back({to, bytes_.size(), bytes});
    const auto* src = static_cast<const uint8_t*>(from);
    bytes_.insert(bytes_.end(), src, src + bytes);
}

void SceneLodStream::Writes::finish() {
    if (!retire_) return;
    retire_();
    retire_ = {};
    const auto start = clock_ ? clock_() : 0;
    for (const auto& range : ranges_)
        std::memcpy(range.to, bytes_.data() + range.offset, range.size);
    if (clock_) copy_us_ += clock_() - start;
}

size_t SceneLodStream::update_fixed_window(Group& g, Writes* writes) {
    // Eviction removed the draw, not the bytes. A pure visibility expansion
    // can reuse that prefix, even after a turn away and back. A changed LOD
    // or a removed member requires a compact repack against the same base.
    bool append = g.resident_count && !g.force && g.missing;
    if (append) for (auto i : g.members) {
        if (resident_[i] >= 0 && resident_[i] != desired_[i]) {
            append = false;
            break;
        }
    }
    // When a shaft or another member changes, the unchanged leading
    // clusters of a compact, member-ordered slice are still valid. After
    // any append the physical order is unknown until the next full repack.
    uint32_t prefix = append ? g.resident_count : 0;
    auto first = g.members.begin();
    if (!append && g.resident_count && !g.appended) {
        while (first != g.members.end() && resident_[*first] == desired_[*first]) {
            const int l = desired_[*first];
            if (l >= 0) prefix += lods_.clusters[*first].count[l];
            ++first;
        }
    }
    uint32_t count = 0;
    for (; first != g.members.end(); ++first) {
        const auto i = *first;
        const int l = desired_[i];
        if (append && resident_[i] == l) continue;
        resident_[i] = desired_[i];
        if (l < 0) continue;
        const auto& c = lods_.clusters[i];
        pack_range(c, c.first[l], c.count[l], count, g.fixed_base);
        count += c.count[l];
    }
    // Restoring a hidden slice without copying bytes preserves its order.
    g.appended = append && (g.appended || count != 0);
    assert(prefix + count == g.wanted);
    const size_t bytes = size_t(count) * sizeof(uint16_t);
    if (bytes) {
        auto* to = static_cast<uint16_t*>(buffer_) + g.start + prefix;
        if (writes) writes->copy(to, stage16_.data(), bytes);
        else std::memcpy(to, stage16_.data(), bytes);
    }
    g.resident_count = g.wanted;
    auto d = g.draw;
    d.first_index = 0;
    d.index_count = g.wanted;
    emit(g, d, {g.fixed_base}, g.center.data(), g.wanted / 3);
    return bytes;
}

size_t SceneLodStream::rebuild(Group& g, Writes* writes) {
    assert(g.wanted <= g.capacity);
    g.single = false;
    g.draws.clear();
    g.centers.clear();
    if (g.force) g.resident_count = 0;
    if (!g.wanted) return 0;
    if (g.fixed_base != UINT32_MAX) return update_fixed_window(g, writes);
    if (options_.index16 && options_.merge && !g.exact && options_.merge_extent == 0) windowed(g);
    else sequential(g);
    const size_t stride = options_.index16 ? 2 : 4;
    const void* staging = options_.index16 ? static_cast<const void*>(stage16_.data()) : stage32_.data();
    auto* to = static_cast<uint8_t*>(buffer_) + size_t(g.start)*stride;
    if (writes) writes->copy(to, staging, size_t(g.wanted)*stride);
    else std::memcpy(to, staging, size_t(g.wanted)*stride);
    return size_t(g.wanted)*stride;
}

void SceneLodStream::flatten() {
    draws_.clear();
    centers_.clear();
    draw_groups_.clear();
    for (const auto& g : groups_) {
        draw_groups_.insert(draw_groups_.end(), g.draws.size() + g.single, uint32_t(&g - groups_.data()));
        if (g.single) {
            draws_.push_back(g.only);
            centers_.insert(centers_.end(), g.only_center.begin(), g.only_center.end());
        }
        draws_.insert(draws_.end(), g.draws.begin(), g.draws.end());
        centers_.insert(centers_.end(), g.centers.begin(), g.centers.end());
    }
}

const SceneBounds& SceneLodStream::group_box(size_t draw) {
    if (group_boxes_.empty()) {
        group_boxes_.assign(groups_.size(), {{INFINITY, INFINITY, INFINITY}, {-INFINITY, -INFINITY, -INFINITY}});
        for (size_t g = 0; g < groups_.size(); ++g)
            for (const auto i : groups_[g].members) grow(group_boxes_[g], lods_.clusters[i].bounds);
    }
    return group_boxes_[draw_groups_[draw]];
}

SceneLodStream::Update SceneLodStream::upload(size_t byte_budget, Writes* writes) {
    Update update;
    if (!has_view_ || !pending_) return update;
    const size_t stride = options_.index16 ? 2 : 4;
    auto publish = [&](Group& g) {
        update.bytes += rebuild(g, writes);
        for (auto cluster : g.members) applied_[cluster] = desired_[cluster];
        g.differences = g.missing = 0;
        g.force = false;
        --pending_;
        ++update.groups;
    };
    // A group can still have draws while individual clusters are missing.
    // Publish those groups before spending anything on optional changes.
    for (auto& g : groups_) if (g.missing) publish(g);
    const size_t entry_bytes = update.bytes;
    size_t deferred = groups_.size();
    for (size_t n = 0; n < groups_.size() && pending_; ++n) {
        const size_t i = cursor_;
        if (++cursor_ == groups_.size()) cursor_ = 0;
        auto& g = groups_[i];
        if (!g.force && !g.differences) continue;
        const size_t bytes = size_t(g.wanted)*stride;
        const size_t spent = update.bytes - entry_bytes;
        if (spent && bytes && (spent >= byte_budget || bytes > byte_budget - spent)) {
            // Reserve first place next frame. Fit smaller groups (and
            // zero-byte removals) behind this one without starving it.
            if (deferred == groups_.size()) deferred = i;
            continue;
        }
        publish(g);
    }
    if (deferred != groups_.size()) cursor_ = deferred;
    if (update.groups) flatten();
    return update;
}

}} // namespace amr::vita
