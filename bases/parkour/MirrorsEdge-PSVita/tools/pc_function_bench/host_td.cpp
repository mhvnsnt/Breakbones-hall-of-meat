// The Td* natives of the pawns, the controllers, the volumes and the path nodes that need something set up first.
#include "core/collision_instanced.h"
#include "core/me_ai.h"
#include "core/me_navigation.h"
#include "core/me_parkour.h"
#include "core/me_sp01.h"
#include "core/natives_engine.h"
#include "core/linker.h"
#include "core/script.h"
#include "core/vm.h"
#include "core/world.h"
#include "host.h"

#include <cstring>

using namespace amr;
using pcbench::Bench;
using pcbench::Maker;

namespace {
Function* script(Bench& b, Object* self, const char* name) {
    auto* fn = b.world.linker().find_function(self->cls, names().make(name));
    if (!fn) throw std::runtime_error(std::string("no script function ") + name);
    return fn;
}

const pcbench::Register closest("spline_closest", [](Bench& b) {
    auto* self = b.object("self");
    auto* fn = script(b, self, "FindClosestPointOnDSpline");
    return [&b, self, fn] {
        std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
        std::vector<const Property*> p;
        for (const Property* q : fn->own_props) if (q->prop_flags & CPF_Parm) p.push_back(q);
        if (p.size() != 4) throw std::runtime_error("another FindClosestPointOnDSpline");
        for (int k = 0; k < 3; ++k) std::memcpy(parms.data() + p[0]->offset + 4 * k, &b.loose("at+" + std::to_string(4 * k)), 4);
        std::memcpy(parms.data() + p[3]->offset, &b.loose("hint"), 4);
        b.vm.call(self, fn, parms.data(), true);
        for (int k = 0; k < 3; ++k) std::memcpy(&b.loose("point+" + std::to_string(4 * k)), parms.data() + p[1]->offset + 4 * k, 4);
        std::memcpy(&b.loose("param"), parms.data() + p[2]->offset, 4);
    };
});

// Gives the answer of the case and keeps the box that was asked.
struct BoxWorld final : CollisionWorld {
    Bench& b;
    CollisionStats none{};
    explicit BoxWorld(Bench& bench) : b(bench) {}
    void keep(const std::string& key, const Vec3& v) const {
        b.number(key + "+0") = v.x;
        b.number(key + "+4") = v.y;
        b.number(key + "+8") = v.z;
    }
    bool sweep_cylinder(const Vec3&, const Vec3&, float, float, SweepHit*, const Vec3*, const LineTraceQuery*) override {
        throw std::runtime_error("a sweep in the place of a box");
    }
    bool line_trace(const Vec3&, const Vec3&, const Vec3&, SweepHit*, const Object*, float, bool, SweepContact, const LineTraceQuery*) override {
        throw std::runtime_error("a line in the place of a box");
    }
    bool point_check(const Vec3& at, const Vec3& extent, SweepHit*, bool, const CollisionActorFilter*) const override {
        keep("trace.start", at);
        keep("trace.extent", extent);
        return b.loose("hit");
    }
    const CollisionStats& stats() const override { return none; }
};
const pcbench::Register drop("can_drop_weapon", [](Bench& b) {
    auto* self = b.object("self");
    auto* fn = script(b, self, "CanDropWeapon");
    auto world = std::make_shared<BoxWorld>(b);
    set_collision_world(world.get());
    return [&b, self, fn, world] {
        std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
        b.vm.call(self, fn, parms.data(), true);
        b.loose("ret") = bool_get(fn->return_prop, parms.data() + fn->return_prop->offset);
    };
});
const pcbench::Register tick("pawn_tick", [](Bench& b) {
    auto* self = b.object("self");
    return [&b, self] { me_tick_pawn_special(b.world, self, b.number("dt")); };
});
const pcbench::Register fires("sniper_fires_at_area", [](Bench& b) {
    auto* self = b.object("self");
    return [&b, self] { me_check_bot_fire(b.world, self); };
});

// The case writes the names 1 to 3; ours need the names of the clips.
const pcbench::Register melee("busy_melee", [](Bench& b) {
    auto* self = b.object("self");
    auto* fn = script(b, self, "IsBusyMelee");
    return [&b, self, fn] {
        for (const char* clip : {"clip1", "clip3"}) {
            auto* object = b.object(clip);
            auto* at = object->props + b.world.prop_of(object, "AnimSeqName")->offset;
            int32_t which;
            std::memcpy(&which, at, 4);
            const Name name = names().make(which == 1 ? "StandToMeleeStand" : which == 2 ? "StandMeleeToStand" : "StandToCrouch");
            std::memcpy(at, &name, sizeof name);
        }
        std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
        b.vm.call(self, fn, parms.data(), true);
        b.loose("ret") = bool_get(fn->return_prop, parms.data() + fn->return_prop->offset);
    };
});
// A member leaves, so the list of the case is filled again for each row.
Maker leaves(const char* gone) {
    return [gone](Bench& b) -> std::function<void()> {
        auto* self = b.object("self");
        auto* fn = script(b, self, "RemoveMember");
        return [&b, self, fn, gone] {
            const Property* p = b.world.prop_of(self, "Members");
            auto& list = *reinterpret_cast<ScriptArray*>(self->props + p->offset);
            array_resize(list, 3, sizeof(Object*));
            Object* crew[]{b.object("one"), b.object("two"), b.object("three")};
            std::memcpy(list.data, crew, sizeof crew);
            std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
            auto* who = b.object(gone);
            for (const Property* q : fn->own_props)
                if (q->prop_flags & CPF_Parm) std::memcpy(parms.data() + q->offset, &who, sizeof who);
            b.vm.call(self, fn, parms.data(), true);
            b.loose("count") = uint32_t(list.num);
            for (int i = 0; i < 2; ++i) {
                auto& out = b.loose("member" + std::to_string(i));
                out = 9;
                for (uint32_t k = 0; i < list.num && k < 3; ++k)
                    if (static_cast<Object**>(list.data)[i] == crew[k]) out = k;
            }
        };
    };
}
const pcbench::Register leaves_one("team_remove_one", leaves("one")), leaves_two("team_remove_two", leaves("two")),
    leaves_three("team_remove_three", leaves("three"));
const pcbench::Register cone("sight_cone", [](Bench& b) {
    return [&b, him = b.object("self"), her = b.object("her")] { b.loose("ret") = me_bot_may_see(b.world, him, her); };
});
const pcbench::Register rider("heli_sniper", [](Bench& b) {
    return [&b, him = b.object("self")] { sp01::tick_bot_focus(b.world, him, true); };
});
const pcbench::Register no_physics("no_physics", [](Bench& b) {
    return [&b, him = b.object("self")] { actor_set_physics(b.world, him, uint8_t(b.loose("to"))); };
});
const pcbench::Register surface("trace_material", [](Bench& b) {
    return [&b] {
        struct { alc3::MeshMaterials head; int32_t none[3]; } list{{b.object("mesh")->export_index, 0, b.loose("lod+216")}, {}};
        CollisionHit hit;
        hit.hit = true;
        hit.source = CollisionSource::StaticMesh;
        hit.materials = &list.head;
        hit.actor = b.object(b.loose("still") ? "actor" : "other");
        if (b.loose("hit+48")) hit.component = b.object("comp");
        if (b.loose("hit+44")) hit.producer_phys_material = b.object("touch");
        if (b.loose("hit+40")) hit.material_interface = b.object("worn");
        auto* found = me_trace_physical_material(b.world, hit);
        uint32_t n = 0;
        b.loose("info+4") = 0;
        for (const auto& [label, object] : b.objects) if (++n; found && object == found) b.loose("info+4") = n;
    };
});
const pcbench::Register runner("runner_velocity", [](Bench& b) {
    return [&b, pawn = b.object("self")] {
        const auto v = me_runner_velocity(b.world, pawn, b.world.get_vec(pawn, "Velocity"), b.number("now"), b.number("gravity"));
        b.world.set_vec(pawn, "Velocity", v);
    };
});
}  // namespace
