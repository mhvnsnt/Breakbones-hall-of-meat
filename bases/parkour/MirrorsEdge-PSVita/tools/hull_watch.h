// Every box that a pawn sweeps through the world, judged against the hulls around it (tests/unit/hull_reference.h is
// the test of the PC). Two things may not happen:
//   sinks  a move ends deeper in a hull than it began, and deeper than the PC lets it
//   held   a box that began inside a hull is stopped by it, and the PC lets it out
// `held` is the one that catches a player who is stuck in a thing: a hull that never opens lets nobody sink.
#pragma once
#include <algorithm>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "../tests/unit/hull_reference.h"
#include "core/level_collision.h"
#include "core/objects.h"

namespace amr {
class HullWatch final : public CollisionWorld {
public:
    struct Count { long sweeps = 0, inside = 0, sinks = 0, held = 0; };

    // It takes the place of the world in every query until it is destroyed.
    explicit HullWatch(LevelCollisionWorld& world) : world_(world) { set_collision_world(this); }
    ~HullWatch() {
        if (collision_world() == this) set_collision_world(&world_);
    }
    const Count& count() const { return count_; }
    const std::vector<std::string>& faults() const { return faults_; }  // the first ones
    int frame = 0;

    bool sweep_cylinder(const Vec3& a, const Vec3& b, float r, float h, SweepHit* out, const Vec3* delta,
                        const LineTraceQuery* query) override {
        SweepHit hit;
        const bool blocked = world_.sweep_cylinder(a, b, r, h, &hit, delta, query);
        r = movement_sweep_radius(r, query);
        judge(a, delta ? *delta : Vec3{b.x - a.x, b.y - a.y, b.z - a.z}, {r, r, h}, hit, query);
        if (out) *out = hit;
        return blocked;
    }
    bool line_trace(const Vec3& a, const Vec3& b, const Vec3& extent, SweepHit* hit, const Object* only, float min_z,
                    bool cull, SweepContact contact, const LineTraceQuery* query) override {
        return world_.line_trace(a, b, extent, hit, only, min_z, cull, contact, query);
    }
    bool ray_blocked(const Vec3& a, const Vec3& b, const LineTraceQuery* query, const Object* caller, RayPurpose purpose,
                     const Object* target) override {
        return world_.ray_blocked(a, b, query, caller, purpose, target);
    }
    bool point_check(const Vec3& at, const Vec3& extent, SweepHit* hit, bool complex,
                     const CollisionActorFilter* filter) const override {
        return world_.point_check(at, extent, hit, complex, filter);
    }
    // What the base class answers with "no" by itself has to be passed on, or the watched run follows other rules than the game.
    bool component_sweeps() const override { return world_.component_sweeps(); }
    bool component_box(const Object* component, Vec3* low, Vec3* high) const override { return world_.component_box(component, low, high); }
    bool overlaps_component(const Object* component, const Vec3& at, const Vec3& extent) const override {
        return world_.overlaps_component(component, at, extent);
    }
    const CollisionStats& stats() const override { return world_.stats(); }
    bool contains(const Vec3& p, float margin) const override { return world_.contains(p, margin); }

private:
    static hull_reference::V v(const Vec3& p) { return {p.x, p.y, p.z}; }

    void judge(const Vec3& from, const Vec3& move, const Vec3& extent, const SweepHit& hit, const LineTraceQuery* query) {
        namespace hr = hull_reference;
        if (move.x * move.x + move.y * move.y + move.z * move.z < 1e-6f) return;
        ++count_.sweeps;
        const float time = hit.hit ? hit.time : 1.f;
        // Touching is no matter. The hulls that hold the box at the start or at the end by more than that.
        constexpr float skin = .1f;
        std::map<const Object*, std::vector<hr::Hull>> bodies;
        const auto collect = [&](const Vec3& at) {
            world_.each_hull({at.x - extent.x + skin, at.y - extent.y + skin, at.z - extent.z + skin},
                             {at.x + extent.x - skin, at.y + extent.y - skin, at.z + extent.z - skin}, query,
                             [&](const CollisionGeometry::WorldHull& found) { near_.push_back(found); });
        };
        near_.clear();
        collect(from);
        const size_t start = near_.size();
        collect({from.x + move.x * time, from.y + move.y * time, from.z + move.z * time});
        for (size_t i = 0; i < near_.size(); ++i) {
            const auto& body = near_[i];
            if (i >= start) {  // the second look finds most of the first again
                bool known = false;
                for (size_t k = 0; k < start && !known; ++k)
                    known = near_[k].component == body.component && near_[k].triangles.size() == body.triangles.size() &&
                            same(near_[k].triangles[0], body.triangles[0]);
                if (known) continue;
            }
            std::vector<std::array<hr::V, 3>> sides;
            for (const auto& t : body.triangles) sides.push_back({v(t[0]), v(t[1]), v(t[2])});
            hr::Hull hull = hr::hull_of(sides);
            if (!hr::bent(hull) && answers(body)) bodies[body.component].push_back(std::move(hull));
        }
        for (const auto& [component, hulls] : bodies) {
            const auto verdict = hr::judge(hulls, v(from), v(move), v(extent), time, hit.hit && hit.component == component);
            count_.inside += verdict.way_out;
            count_.sinks += verdict.sinks;
            count_.held += verdict.held;
            if ((!verdict.sinks && !verdict.held) || faults_.size() == 20) continue;
            char text[200];
            std::snprintf(text, sizeof text, " frame %d at %.2f %.2f %.2f move %.3f %.3f %.3f time %.4f", frame,
                          double(from.x), double(from.y), double(from.z), double(move.x), double(move.y), double(move.z),
                          double(time));
            faults_.push_back((verdict.sinks ? "sinks " : "held ") + component->path() + text);
        }
    }
    // A mesh that turns UseSimpleBoxCollision off answers with its triangles, and each_hull gives its body all the same.
    // A small box that goes down through the middle of a body tells which of the two it met.
    bool answers(const CollisionGeometry::WorldHull& body) const {
        Vec3 middle{0, 0, 0};
        float low = body.triangles[0][0].z, high = low;
        for (const auto& t : body.triangles)
            for (const Vec3& p : t) {
                middle = {middle.x + p.x, middle.y + p.y, middle.z + p.z};
                low = std::min(low, p.z);
                high = std::max(high, p.z);
            }
        const float share = 1.f / float(3 * body.triangles.size());
        std::vector<CollisionHit> met;
        LineTraceQuery all;
        all.hits = &met;
        world_.trace({middle.x * share, middle.y * share, high + 2}, {middle.x * share, middle.y * share, low - 2}, {.5f, .5f, .5f},
                     body.component, -2.f, false, SweepContact::Any, nullptr, &all);
        return std::any_of(met.begin(), met.end(), [](const CollisionHit& hit) { return hit.source != CollisionSource::StaticMesh; });
    }
    static bool same(const std::array<Vec3, 3>& a, const std::array<Vec3, 3>& b) {
        for (int k = 0; k < 3; ++k)
            if (a[k].x != b[k].x || a[k].y != b[k].y || a[k].z != b[k].z) return false;
        return true;
    }

    LevelCollisionWorld& world_;
    Count count_;
    std::vector<std::string> faults_;
    std::vector<CollisionGeometry::WorldHull> near_;
};
}  // namespace amr
