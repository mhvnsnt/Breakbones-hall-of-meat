#pragma once

#include "me_navigation.h"
#include "particle_source.h"
#include "world.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>
#include <unordered_map>

namespace amr::path {

// The search writes navigation nodes. Bot settings and the route from the
// preceding search stay unchanged until it returns to script.
struct TravelInputs {
    std::vector<Object*> previous;
    float distance = 0.f, threshold = 0.f, populated = 0.f;
    bool avoid = false;

    TravelInputs(World& w, Object* bot, apt::Value old) {
        const int n = old.array().num;
        if (n > 0) previous.reserve(size_t(n));
        for (int i = 0; i < n; ++i)
            previous.push_back(old.element(i).object());
        distance = w.get_float(bot, "EnemyDistance");
        avoid = w.get_bool(bot, "bAvoidPopulatedPaths") && w.get_object(bot, "Enemy");
        if (avoid) {
            threshold = distance + (w.get_float(bot, "EnemyDistance2d") < 800.f ? 50.f : 400.f);
            populated = w.get_float(bot, "PopulatedPathsCost");
        }
    }

    bool contains(Object* spec) const {
        return std::find(previous.begin(), previous.end(), spec) != previous.end();
    }
};

// Bind without interning optional names. Missing fields take the same named
// access as the reference search, including the first use of a new name.
// The direct access skips the tests of the property. A row allows it once it
// has seen every field of the class with the expected kind.
struct Field {
    const Property* prop;
    const char* name;
    int32_t offset;
    uint32_t mask;

    Field(Class* cls, const char* key)
        : prop(apt::find_property(cls, key)), name(key), offset(prop ? prop->offset : 0),
          mask(prop ? prop->bool_mask : 0) {}

    bool holds(PropKind kind) const { return prop && prop->pk == kind; }
    template<class T>
    T at(const Object* o) const {
        T value;
        std::memcpy(&value, o->props + offset, sizeof value);
        return value;
    }

    template<class T>
    T read(Object* o, PropKind kind) const {
        T value{};
        if (o->props && prop->pk == kind) std::memcpy(&value, o->props + prop->offset, sizeof value);
        return value;
    }
    template<bool direct = false>
    Vec3 location(World& w, Object* o) const {
        if constexpr (direct) return at<Vec3>(o);
        return prop ? read<Vec3>(o, PropKind::Struct) : w.get_vec(o, name);
    }
    template<bool direct = false>
    Object* link(World& w, Object* o) const {
        if constexpr (direct) return at<Object*>(o);
        if (!prop) return w.get_object(o, name);
        return read<Object*>(o, prop->pk == PropKind::Component ? PropKind::Component : PropKind::Object);
    }
    template<bool direct = false>
    bool flag(World& w, Object* o) const {
        if constexpr (direct) return (at<uint32_t>(o) & mask) != 0;
        if (!prop) return w.get_bool(o, name);
        return o->props && prop->pk == PropKind::Bool && bool_get(prop, o->props + prop->offset);
    }
    template<bool direct = false>
    int32_t number(World& w, Object* o) const {
        if constexpr (direct) return at<int32_t>(o);
        const auto* p = prop ? prop : w.prop_of(o, name);
        int32_t n = 0;
        if (p && o->props && p->pk == PropKind::Int) std::memcpy(&n, o->props + p->offset, sizeof n);
        return n;
    }

    // Only search scratch. Collision and base links need other notifications.
    template<bool direct = false>
    void set_link(World& w, Object* o, Object* value) const {
        if constexpr (direct) return store_reference(o, offset, value);
        if (!prop) return w.set_object(o, name, value);
        if (o->props && (prop->pk == PropKind::Object || prop->pk == PropKind::Component))
            store_reference(o, prop->offset, value);
    }
    template<bool direct = false>
    void set_flag(World& w, Object* o, bool value) const {
        if constexpr (direct) {
            const auto old = at<uint32_t>(o), now = value ? old | mask : old & ~mask;
            if (now == old) return;
            std::memcpy(o->props + offset, &now, sizeof now);
            return w.stored(o, prop);
        }
        if (!prop) return w.set_bool(o, name, value);
        if (!o->props || prop->pk != PropKind::Bool) return;
        auto* addr = o->props + prop->offset;
        if (bool_get(prop, addr) == value) return;
        bool_set(prop, addr, value);
        w.stored(o, prop);
    }
    template<bool direct = false>
    void store(World& w, Object* o, int32_t n) const {
        if constexpr (direct) {
            std::memcpy(o->props + offset, &n, sizeof n);
            return;
        }
        const auto* p = prop ? prop : w.prop_of(o, name);
        if (p && o->props && p->pk == PropKind::Int) std::memcpy(o->props + p->offset, &n, sizeof n);
    }
};

struct Nearby {
    explicit Nearby(Object* o) : type(o ? o->cls : nullptr) {}
    Class* type;
    Field next{type, "nextNavigationPoint"};
    Field position{type, "Location"};
    Field blocked{type, "bBlocked"};
    Field destination_only{type, "bDestinationOnly"};
};

// References must survive insertion while expanding a node of another class.
// A null row type selects the original name lookups for the whole call.
template<class Layout>
class Rows {
    bool slow_;
    std::unordered_map<Class*, Layout> rows_;
    const Layout* recent_ = nullptr;

public:
    explicit Rows(bool slow) : slow_(slow) {}
    const Layout& operator()(Object* o) {
        Class* type = slow_ || !o ? nullptr : o->cls;
        if (!recent_ || recent_->type != type)
            recent_ = &rows_.try_emplace(type, type ? o : nullptr).first->second;
        return *recent_;
    }
};

inline Object* endpoint(Object* spec) {
    return apt::property(spec, "End").field("Nav").object();
}
inline Object* reach_spec(Object* from, Object* to) {
    if (!from || !to) return nullptr;
    auto links = apt::property(from, "PathList");
    const int count = links.array().num;
    // The links of a node share a few classes: find their field once.
    Class* type = nullptr;
    int32_t offset = -1;
    for (int i = 0; i < count; ++i) {
        auto* spec = links.element(i).object();
        if (!search_slow && !me_path_slow && spec && spec->props && spec->cls) {
            if (spec->cls != type) {
                type = spec->cls;
                const auto* end = apt::find_property(type, "End");
                const auto* nav = end ? apt::find_property(prop_struct_type(end), "Nav") : nullptr;
                offset = nav && nav->pk == PropKind::Object ? end->offset + nav->offset : -1;
            }
            if (offset >= 0) {
                Object* held;
                std::memcpy(&held, spec->props + offset, sizeof held);
                if (held == to) return spec;
                continue;
            }
        }
        if (endpoint(spec) == to) return spec;
    }
    return nullptr;
}

struct SpecFields {
    explicit SpecFields(Object* o)
        : type(o ? o->cls : nullptr), proscribed(o && apt::is_a(o, "ProscribedReachSpec")),
          move(o && apt::is_a(o, "TdMoveReachSpec")), forced(o && apt::is_a(o, "ForcedReachSpec")) {}

    Class* type;
    bool proscribed, move, forced;
    Field radius{type, "CollisionRadius"};
    Field height{type, "CollisionHeight"};
    Field landing{type, "MaxLandingVelocity"};
    Field flags{type, "reachFlags"};
    Field distance{type, "Distance"};
    Field turn{type, "CostFor90DegTurn"};
    Field height_diff{type, "CostForHeightDiff"};
    Field jump{type, "CostForJumpSpecs"};
    Field octree{type, "bAddToNavigationOctree"};
    Field direction_switch{type, "CostForDirectionSwitch"};
    const Property* end = apt::find_property(type, "End");
    const Property* nav = end ? apt::find_property(prop_struct_type(end), "Nav") : nullptr;
    bool direct = !search_slow && nav && radius.holds(PropKind::Int) && height.holds(PropKind::Int) &&
                  landing.holds(PropKind::Int) && flags.holds(PropKind::Int) && distance.holds(PropKind::Int) &&
                  turn.holds(PropKind::Int) && height_diff.holds(PropKind::Int) && jump.holds(PropKind::Int);

    Object* target(Object* spec) const {
        if (!type) return endpoint(spec);
        if (!nav || !spec->props) return nullptr;
        return apt::Value{nav, spec->props + end->offset + nav->offset}.object();
    }
};

// 01232680 folds the TdBotPawn takedown bit into R_JUMP and R_SPECIAL
// together. bCanJump alone does not grant those specs.
inline int capabilities(World& w, Object* pawn) {
    return (w.get_bool(pawn, "bCanWalk") ? 1 : 0) | (w.get_bool(pawn, "bCanFly") ? 2 : 0) |
           (w.get_bool(pawn, "bCanSwim") ? 4 : 0) | (w.get_bool(pawn, "bCanDoTakedownMoves") ? 40 : 0);
}
inline int fall_speed(World& w, Object* pawn) {
    return int(w.get_float(pawn, "MaxFallSpeed") * w.get_float(pawn, "AIMaxFallSpeedFactor"));
}

}  // namespace amr::path

namespace amr {

// The rays of one search from one place. No script runs and nothing moves
// between them, so they share the list of near movers, and a way that was
// looked at once keeps its answer.
struct RouteRays {
    struct Way {
        Vec3 to;
        bool clear;
    };
    Vec3 from;
    uint64_t batch = 0;
    std::array<Way, 4> ways{};
    size_t count = 0;

    explicit RouteRays(Vec3 at);
};

}  // namespace amr
