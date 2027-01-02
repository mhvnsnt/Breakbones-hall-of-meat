// Every way a script or the engine stores into a field of an object. A field
// the tick keeps an answer about (Property::watched) has to report each one:
// a form that is missing here is a form nobody has checked.
#pragma once

#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "core/actor_collision.h"
#include "core/linker.h"
#include "core/me_path_fields.h"
#include "core/script.h"
#include "core/vm.h"
#include "core/vm_decoded.h"
#include "core/world.h"
#include "test.h"

namespace amrtest {

struct StoreForms {
    amr::Vm& vm;
    amr::World& world;
    amr::Object* actor;
    amr::Function* model;  // any function of the actor's package, it gives the width of an operand
    int width = amr::script_ptr_size(model);

    std::vector<uint8_t> code;
    StoreForms& t(uint8_t token) { code.push_back(token); return *this; }
    StoreForms& bytes(const void* p, size_t n) {
        const auto* b = static_cast<const uint8_t*>(p);
        code.insert(code.end(), b, b + n);
        return *this;
    }
    StoreForms& object(const amr::Object* o) {
        const uint64_t id = o->id;
        return bytes(&id, size_t(width));
    }
    StoreForms& instance(const amr::Property* p) { return t(amr::EX_InstanceVariable).object(p); }
    StoreForms& number(float v) { return t(amr::EX_FloatConst).bytes(&v, 4); }
    // The field of Self through a context, as in Other.LifeSpan.
    StoreForms& through_self(const amr::Property* p) {
        t(amr::EX_Context).t(amr::EX_Self);
        const uint16_t skip = uint16_t(1 + width);
        bytes(&skip, 2);
        code.resize(code.size() + (width == 4 ? 2 : size_t(width) + 1));
        return instance(p);
    }

    std::unique_ptr<amr::Function> function() {
        auto fn = std::make_unique<amr::Function>(*model);
        fn->func_flags = amr::FUNC_Defined;
        fn->native_fn = nullptr;
        fn->own_props.clear();
        fn->all_props.clear();
        fn->children = nullptr;
        fn->return_prop = nullptr;
        fn->props_size = fn->parms_size = fn->num_parms = 0;
        fn->fast_body = 0;
        code.insert(code.end(), {amr::EX_Return, amr::EX_Nothing, amr::EX_EndOfScript});
        fn->script = std::move(code);
        code.clear();
        return fn;
    }

    // Runs what was written in both interpreters, often enough to have it decoded.
    // `stored` is the count of reports of one run.
    void run(const char* form, const amr::Property* p, int first = -1, size_t stored = 1) {
        auto fn = function();
        for (const auto mode : {amr::VmCode::Original, amr::VmCode::Decoded}) {
            vm.configure_code(mode);
            for (int i = 0; i < 20; ++i) heard(form, p, stored, [&] {
                uint8_t parms[64]{};
                vm.call(actor, fn.get(), parms);
            });
            const bool decoded = fn->decoded.script != nullptr;
            CHECK_EQ(decoded, mode == amr::VmCode::Decoded);
            if (decoded && first >= 0 && int(*fn->decoded.script->code()) != first) {
                std::printf("    %s: decoded as 0x%02x\n", form, *fn->decoded.script->code());
                CHECK(false);
            }
        }
        vm.configure_code(amr::VmCode::Original);
    }

    template <class F>
    void heard(const char* form, const amr::Property* p, size_t stored, F&& store) {
        // LifeSpan and bTickIsDisabled wake their actor. bStatic has the list read again, the
        // flag of an animation node has the trees visit all their nodes. The three others are
        // counted for the touch check.
        const std::string name = amr::names().str(p->name);
        const bool aims = name == "bBlockActors" || name == "bProjTarget";  // who can be a projectile target
        const bool collides = name == "bCollideActors" || name == "bWorldGeometry" || name == "CollisionComponent";
        const bool wakes = stored && !collides && !aims && name != "bStatic" && name != "bSkipTickWhenZeroWeight";
        const uint64_t collision = amr::actor_collision_stores();
        const uint32_t before = actor->lifetime;
        actor->lifetime |= amr::kAsleep;
        const size_t count = world.watched_stores();
        store();
        const uint64_t heard = amr::actor_collision_stores() - collision;
        const bool ok = world.watched_stores() - count == stored && !(actor->lifetime & amr::kAsleep) == wakes &&
                        (stored ? heard == (collides ? stored : 0) : heard <= 1);
        if (!ok) std::printf("    %s into %s: %zu reports, %d for the touch check, %s\n", form, name.c_str(),
                             world.watched_stores() - count, int(heard),
                             actor->lifetime & amr::kAsleep ? "asleep" : "awake");
        CHECK(ok);
        actor->lifetime = before;
    }

    void floats(const amr::Property* p) {
        using namespace amr;
        t(EX_Let).instance(p).number(2.f).run("assignment of a constant", p, EX_Let);
        t(EX_Let).instance(p).t(EX_DefaultVariable).object(p).run("assignment of a value", p, EX_Let);
        t(EX_Let).through_self(p).number(3.f).run("assignment through a context", p, EX_Let);
        for (const auto& [native, op] : {std::pair{182, Op::MultiplyEqualFloat}, std::pair{184, Op::AddEqualFloat},
                                         std::pair{185, Op::SubtractEqualFloat}})
            if (vm.linker().natives_by_index().count(native))
                t(uint8_t(native)).instance(p).number(2.f).t(EX_EndFunctionParms).run("compound assignment", p, op);
        // A native stores by name. The first access of a literal finds the field, the next has its place.
        const std::string buffer = names().str(p->name);
        heard("set_float of a buffer", p, 1, [&] { world.set_float(actor, buffer.c_str(), 5.f); });
    }

    void objects(const amr::Property* p) {
        using namespace amr;
        t(EX_Let).instance(p).t(EX_NoObject).run("assignment of None", p, EX_Let);
        t(EX_Let).instance(p).t(EX_DefaultVariable).object(p).run("assignment of an object", p, EX_Let);
        t(EX_Let).through_self(p).t(EX_NoObject).run("assignment of an object through a context", p, EX_Let);
        const std::string buffer = names().str(p->name);
        heard("set_object of a buffer", p, 1, [&] { world.set_object(actor, buffer.c_str(), nullptr); });
        const auto literal = [&] { world.set_object(actor, "CollisionComponent", nullptr); };
        heard("first set_object of a literal", p, 1, literal);
        heard("next set_object of a literal", p, 1, literal);
    }

    void bools(const amr::Property* p) {
        using namespace amr;
        t(EX_LetBool).t(EX_BoolVariable).instance(p).t(EX_True).run("assignment of True", p, EX_LetBool);
        t(EX_LetBool).t(EX_BoolVariable).instance(p).t(EX_BoolVariable).t(EX_DefaultVariable).object(p)
            .run("assignment of a flag", p, EX_LetBool);
        t(EX_LetBool).t(EX_BoolVariable).through_self(p).t(EX_False)
            .run("assignment of a flag through a context", p, EX_LetBool);
        const std::string buffer = names().str(p->name);
        // An equal value stores nothing.
        const auto clear = [&] { bool_set(p, actor->props + p->offset, false); };
        clear();
        heard("set_bool of a buffer", p, 1, [&] { world.set_bool(actor, buffer.c_str(), true); });
        const path::Field field(actor->cls, buffer.c_str());
        clear();
        heard("flag of a route", p, 1, [&] { field.set_flag(world, actor, true); });
        clear();
        heard("direct flag of a route", p, 1, [&] { field.set_flag<true>(world, actor, true); });
        clear();
    }

    // The other fields keep the short store, and nobody hears of it.
    void unwatched(const amr::Property* number_field, const amr::Property* flag) {
        using namespace amr;
        CHECK(!number_field->watched && !flag->watched);
        t(EX_Let).instance(number_field).number(2.f).run("plain field", number_field, Op::LetInstance4, 0);
        t(EX_LetBool).t(EX_BoolVariable).instance(flag).t(EX_False).run("plain flag", flag, Op::LetBoolInstance, 0);
    }

    // A flag that decides what a sweep meets is not watched, but each store counts in world_touches:
    // the walk test of a guard keeps its sweeps by that count. The short store would not count it.
    void stops_sweeps(const amr::Property* stopper, const amr::Property* plain) {
        using namespace amr;
        CHECK(!stopper->watched && !plain->watched);
        t(EX_LetBool).t(EX_BoolVariable).instance(stopper).t(EX_False).run("flag of a sweep", stopper, EX_LetBool, 0);
        for (const auto mode : {VmCode::Original, VmCode::Decoded}) {
            uint64_t touches[2]{};
            for (const bool stops : {false, true}) {
                t(EX_LetBool).t(EX_BoolVariable).instance(stops ? stopper : plain).t(EX_False);
                auto fn = function();
                vm.configure_code(mode);
                const uint64_t before = world_touches;
                for (int i = 0; i < 20; ++i) {
                    uint8_t parms[64]{};
                    vm.call(actor, fn.get(), parms);
                }
                touches[stops] = world_touches - before;
            }
            CHECK_EQ(touches[1] - touches[0], 20u);
        }
        vm.configure_code(VmCode::Original);
    }
};

// Only a scalar that a class declares can be watched. Then no store reaches
// it as a part of a struct, as an element of an array or in the copy of a struct.
inline size_t watched_fields_are_scalars(const amr::Linker& lk) {
    size_t watched = 0;
    for (uint32_t id = 1; const auto* o = lk.object(id); ++id) {
        if (o->kind != amr::ObjKind::Property || !static_cast<const amr::Property*>(o)->watched ||
            static_cast<const amr::Property*>(o)->poses) continue;
        const auto* p = static_cast<const amr::Property*>(o);
        ++watched;
        CHECK(p->outer && p->outer->kind == amr::ObjKind::Class && p->array_dim == 1);
        CHECK(p->pk == amr::PropKind::Float || p->pk == amr::PropKind::Bool ||
              ((p->pk == amr::PropKind::Object || p->pk == amr::PropKind::Component) &&
               amr::names().str(p->name) == "CollisionComponent"));
    }
    return watched;
}

}  // namespace amrtest
