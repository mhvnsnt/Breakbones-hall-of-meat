// Matinee unit tests: curve point modes, a movement track that moves an actor,
// float property tracks, event tracks, completion/reverse/loop/stop, plus one
// real-level case over the cooked Cin_114 camera Matinee.
//
// AMR_PACKAGE_DIR selects a complete unpacked package set. Event boundary
// cases also run without game data, using a minimal reflected Engine package.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "../../tools/me_cast_rows.h"
#include "core/actor_collision.h"
#include "core/animtree.h"
#include "core/me_campaign.h"
#include "core/checkpoint_store.h"
#include "core/instance.h"
#include "core/collision.h"
#include "core/kismet.h"
#include "core/linker.h"
#include "core/live_camera.h"
#include "core/matinee.h"
#include "core/me_matinee.h"
#include "core/me_world.h"
#include "core/me_menus.h"
#include "core/particle_source.h"
#ifndef __vita__
#include "temp_dir.h"
#include "vita/me_sp01_vita.h"
#include "vita/scene_file.h"
#endif
#include "core/mover_push.h"
#include "pose_cost.h"
#include "core/movement.h"
#include "core/natives_engine.h"
#include "core/package.h"
#include "core/props.h"
#include "core/ue_math.h"
#include "core/vm.h"
#include "core/world.h"
#include "synthetic_package.h"
#include "watched_fields.h"
#include "test.h"

#ifndef AMR_SOURCE_DIR
#define AMR_SOURCE_DIR "."
#endif

using namespace amr;

namespace {

const char* configured_dir(const char* key) {
    const char* dir = std::getenv(key);
    return dir && *dir ? dir : nullptr;
}

const char* package_dir() {
    if (const char* dir = configured_dir("AMR_PACKAGE_DIR")) return dir;
    return AMR_SOURCE_DIR "/../amr-data/packages";
}

bool has_package(const std::string& name) {
    std::FILE* f = std::fopen((std::string(package_dir()) + "/" + name + ".upk").c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

bool data_available() {
    // An explicitly configured but missing or incomplete dataset must fail.
    return configured_dir("AMR_PACKAGE_DIR") || has_package("Core") || has_package("Engine");
}

bool skip_if_no_data() {
    if (data_available()) return false;
    amrtest::skip("set AMR_PACKAGE_DIR to unpacked game data (default %s)", package_dir());
    return true;
}

bool load_and_link(const std::vector<std::string>& names, Linker* lk, InstanceStats* inst,
                   std::unique_ptr<Package> extra = {}) {
    for (const std::string& n : names) {
        std::string err;
        const auto path = std::string(package_dir()) + "/" + n + ".upk";
        auto p = Package::load_file(path, &err);
        if (!p) {
            std::printf("    Matinee: %s: %s\n", path.c_str(), err.c_str());
            CHECK(p);
            return false;
        }
        lk->add_package(std::move(p));
    }
    if (extra) lk->add_package(std::move(extra));
    lk->link();
    instantiate_all(*lk, inst);
    return true;
}

struct Builder {
    Linker& lk;
    Vm& vm;
    Object* make(const char* cls, Object* outer, const char* name) {
        Class* c = lk.find_class(cls);
        return c ? vm.new_object(c, outer, names().make(name)) : nullptr;
    }
    static Property* prop(Object* o, const char* n) {
        return o && o->cls ? o->cls->find_prop(names().make(n)) : nullptr;
    }
    static void set_float(Object* o, const char* n, float v) {
        Property* p = prop(o, n);
        if (p && p->pk == PropKind::Float) std::memcpy(o->props + p->offset, &v, 4);
    }
    static void set_byte(Object* o, const char* n, uint8_t v) {
        Property* p = prop(o, n);
        if (p && p->pk == PropKind::Byte) o->props[p->offset] = v;
    }
    static void set_bool(Object* o, const char* n, bool v) {
        Property* p = prop(o, n);
        if (p && p->pk == PropKind::Bool) bool_set(p, o->props + p->offset, v);
    }
    static void set_name(Object* o, const char* n, const char* v) {
        Property* p = prop(o, n);
        if (p && p->pk == PropKind::Name) {
            Name name = names().make(v);
            std::memcpy(o->props + p->offset, &name, sizeof name);
        }
    }
    static void add_object(Object* o, const char* n, Object* v) {
        Property* p = prop(o, n);
        if (!p || p->pk != PropKind::Array) return;
        Property* inner = prop_inner(p);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        auto* a = reinterpret_cast<ScriptArray*>(o->props + p->offset);
        const int32_t at = a->num;
        array_resize(*a, at + 1, es);
        std::memcpy(static_cast<uint8_t*>(a->data) + size_t(at) * size_t(es), &v, sizeof v);
    }
    static void output(Object* op, int index, const char* desc, Object* target,
                       bool disabled = false) {
        Property* p = prop(op, "OutputLinks");
        if (!p) return;
        Property* inner = prop_inner(p);
        Struct* s = prop_struct_type(inner);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
        if (index >= arr->num) array_resize(*arr, index + 1, es);
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(index) * size_t(es);
        Property* dp = s ? s->find_prop(names().make("LinkDesc")) : nullptr;
        if (dp) str_set(*reinterpret_cast<ScriptArray*>(e + dp->offset), desc);
        Property* dis = s ? s->find_prop(names().make("bDisabled")) : nullptr;
        if (dis) bool_set(dis, e + dis->offset, disabled);
        Property* lp = s ? s->find_prop(names().make("Links")) : nullptr;
        if (!lp || !target) return;
        Property* li = prop_inner(lp);
        Struct* ls = prop_struct_type(li);
        const int32_t les = li ? prop_element_stride(li) : 0;
        auto* links = reinterpret_cast<ScriptArray*>(e + lp->offset);
        array_resize(*links, 1, les);
        uint8_t* le = static_cast<uint8_t*>(links->data);
        Property* op_p = ls ? ls->find_prop(names().make("LinkedOp")) : nullptr;
        Property* idx_p = ls ? ls->find_prop(names().make("InputLinkIdx")) : nullptr;
        if (op_p) std::memcpy(le + op_p->offset, &target, sizeof(Object*));
        if (idx_p) {
            int32_t zero = 0;
            std::memcpy(le + idx_p->offset, &zero, 4);
        }
    }
    static void input(Object* op, int index, const char* desc) {
        Property* p = prop(op, "InputLinks");
        if (!p) return;
        Property* inner = prop_inner(p);
        Struct* s = prop_struct_type(inner);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
        if (index >= arr->num) array_resize(*arr, index + 1, es);
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(index) * size_t(es);
        Property* dp = s ? s->find_prop(names().make("LinkDesc")) : nullptr;
        if (dp) str_set(*reinterpret_cast<ScriptArray*>(e + dp->offset), desc);
    }
    static void variable(Object* op, int index, const char* desc, Object* var) {
        Property* p = prop(op, "VariableLinks");
        if (!p) return;
        Property* inner = prop_inner(p);
        Struct* s = prop_struct_type(inner);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
        if (index >= arr->num) array_resize(*arr, index + 1, es);
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(index) * size_t(es);
        Property* dp = s ? s->find_prop(names().make("LinkDesc")) : nullptr;
        if (dp) str_set(*reinterpret_cast<ScriptArray*>(e + dp->offset), desc);
        Property* lp = s ? s->find_prop(names().make("LinkedVariables")) : nullptr;
        if (!lp) return;
        Property* li = prop_inner(lp);
        const int32_t les = li ? prop_element_stride(li) : 0;
        auto* links = reinterpret_cast<ScriptArray*>(e + lp->offset);
        array_resize(*links, 1, les);
        std::memcpy(static_cast<uint8_t*>(links->data), &var, sizeof var);
    }

    struct Point {
        float t = 0.f;
        float v[3] = {0, 0, 0};
        float arrive[3] = {0, 0, 0};
        float leave[3] = {0, 0, 0};
        uint8_t mode = 0;
    };
    static void vector_curve(Object* owner, const char* prop_name,
                             const std::vector<Point>& points) {
        Property* sp = prop(owner, prop_name);
        if (!sp || sp->pk != PropKind::Struct) return;
        Struct* cs = prop_struct_type(sp);
        uint8_t* base = owner->props + sp->offset;
        Property* ap = cs ? cs->find_prop(names().make("Points")) : nullptr;
        Property* inner = ap ? prop_inner(ap) : nullptr;
        Struct* ps = inner ? prop_struct_type(inner) : nullptr;
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        if (!ap || !ps || es <= 0) return;
        auto* arr = reinterpret_cast<ScriptArray*>(base + ap->offset);
        array_resize(*arr, int32_t(points.size()), es);
        Property* in = ps->find_prop(names().make("InVal"));
        Property* out = ps->find_prop(names().make("OutVal"));
        Property* arrive = ps->find_prop(names().make("ArriveTangent"));
        Property* leave = ps->find_prop(names().make("LeaveTangent"));
        Property* mode = ps->find_prop(names().make("InterpMode"));
        Struct* os = out ? prop_struct_type(out) : nullptr;
        Property* ox = os ? os->find_prop(names().make("X")) : nullptr;
        Property* oy = os ? os->find_prop(names().make("Y")) : nullptr;
        Property* oz = os ? os->find_prop(names().make("Z")) : nullptr;
        for (size_t i = 0; i < points.size(); ++i) {
            uint8_t* e = static_cast<uint8_t*>(arr->data) + i * size_t(es);
            if (in) std::memcpy(e + in->offset, &points[i].t, 4);
            if (out && ox) std::memcpy(e + out->offset + ox->offset, &points[i].v[0], 4);
            if (out && oy) std::memcpy(e + out->offset + oy->offset, &points[i].v[1], 4);
            if (out && oz) std::memcpy(e + out->offset + oz->offset, &points[i].v[2], 4);
            if (arrive && ox) std::memcpy(e + arrive->offset + ox->offset, &points[i].arrive[0], 4);
            if (arrive && oy) std::memcpy(e + arrive->offset + oy->offset, &points[i].arrive[1], 4);
            if (arrive && oz) std::memcpy(e + arrive->offset + oz->offset, &points[i].arrive[2], 4);
            if (leave && ox) std::memcpy(e + leave->offset + ox->offset, &points[i].leave[0], 4);
            if (leave && oy) std::memcpy(e + leave->offset + oy->offset, &points[i].leave[1], 4);
            if (leave && oz) std::memcpy(e + leave->offset + oz->offset, &points[i].leave[2], 4);
            if (mode) e[mode->offset] = points[i].mode;
        }
    }
    static void float_curve(Object* owner, const char* prop_name,
                            const std::vector<std::pair<float, float>>& keys,
                            uint8_t point_mode = 0) {
        Property* sp = prop(owner, prop_name);
        if (!sp || sp->pk != PropKind::Struct) return;
        Struct* cs = prop_struct_type(sp);
        uint8_t* base = owner->props + sp->offset;
        Property* ap = cs ? cs->find_prop(names().make("Points")) : nullptr;
        Property* inner = ap ? prop_inner(ap) : nullptr;
        Struct* ps = inner ? prop_struct_type(inner) : nullptr;
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        if (!ap || !ps || es <= 0) return;
        auto* arr = reinterpret_cast<ScriptArray*>(base + ap->offset);
        array_resize(*arr, int32_t(keys.size()), es);
        Property* in = ps->find_prop(names().make("InVal"));
        Property* out = ps->find_prop(names().make("OutVal"));
        Property* mode = ps->find_prop(names().make("InterpMode"));
        for (size_t i = 0; i < keys.size(); ++i) {
            uint8_t* e = static_cast<uint8_t*>(arr->data) + i * size_t(es);
            if (in) std::memcpy(e + in->offset, &keys[i].first, 4);
            if (out) std::memcpy(e + out->offset, &keys[i].second, 4);
            if (mode) e[mode->offset] = point_mode;
        }
    }
    static void event_key(Object* track, float time, const char* name) {
        named_key(track, "EventTrack", "EventName", time, name);
    }
    static void named_key(Object* track, const char* array, const char* field,
                          float time, const char* name) {
        Property* p = prop(track, array);
        if (!p) return;
        Property* inner = prop_inner(p);
        Struct* s = prop_struct_type(inner);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        auto* arr = reinterpret_cast<ScriptArray*>(track->props + p->offset);
        const int32_t at = arr->num;
        array_resize(*arr, at + 1, es);
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(at) * size_t(es);
        Property* tp = s->find_prop(names().make("Time"));
        Property* np = s->find_prop(names().make(field));
        if (tp) std::memcpy(e + tp->offset, &time, 4);
        if (np) {
            Name n = names().make(name);
            std::memcpy(e + np->offset, &n, sizeof n);
        }
    }
};

struct Fixture {
    Linker lk;
    InstanceStats inst;
    std::unique_ptr<Vm> vm;
    std::unique_ptr<World> world;
    std::unique_ptr<Kismet> kismet;
    bool ok = false;

    bool load(const std::vector<std::string>& packages, std::unique_ptr<Package> extra = {}) {
        if (!load_and_link(packages, &lk, &inst, std::move(extra))) return false;
        vm = std::make_unique<Vm>(lk);
        vm->register_core_natives();
        world = std::make_unique<World>(lk, *vm);
        world->register_natives();
        kismet = std::make_unique<Kismet>(lk, *vm, *world);
        kismet->register_natives();
        ok = true;
        return true;
    }
    Builder builder() { return Builder{lk, *vm}; }
    Matinee* matinee() { return kismet ? kismet->matinee() : nullptr; }
};

const std::vector<std::string> kEnginePackages = {"Core", "Engine"};

// A sequence with one SeqAct_Interp and one SetBool reached by an output.
struct Rig {
    Object* seq = nullptr;
    Object* interp = nullptr;
    Object* data = nullptr;
    Object* group = nullptr;
    Object* track = nullptr;
    Object* value = nullptr;
    Object* after_completed = nullptr;
    Object* after_reversed = nullptr;
};

Rig make_rig(Fixture& f, const char* group_name, bool looping = false) {
    Builder b = f.builder();
    Rig r;
    r.seq = b.make("Engine.Sequence", nullptr, "MatineeSequence");
    r.interp = b.make("Engine.SeqAct_Interp", r.seq, "Interp");
    r.data = b.make("Engine.InterpData", r.seq, "Data");
    r.group = b.make("Engine.InterpGroup", r.data, "Group");
    r.track = b.make("Engine.InterpTrackMove", r.group, "Move");
    r.value = b.make("Engine.SeqVar_Bool", r.seq, "BoolVar");
    r.after_completed = b.make("Engine.SeqAct_SetBool", r.seq, "AfterCompleted");
    r.after_reversed = b.make("Engine.SeqAct_SetBool", r.seq, "AfterReversed");
    if (!r.seq || !r.interp || !r.data || !r.group || !r.track || !r.value ||
        !r.after_completed || !r.after_reversed)
        return r;
    Builder::add_object(r.seq, "SequenceObjects", r.interp);
    Builder::add_object(r.seq, "SequenceObjects", r.value);
    Builder::add_object(r.seq, "SequenceObjects", r.after_completed);
    Builder::add_object(r.seq, "SequenceObjects", r.after_reversed);
    Builder::add_object(r.data, "InterpGroups", r.group);
    Builder::add_object(r.group, "InterpTracks", r.track);
    Builder::set_name(r.group, "GroupName", group_name);
    Builder::set_float(r.data, "InterpLength", 1.f);
    Builder::set_bool(r.interp, "bLooping", looping);
    Builder::set_float(r.interp, "PlayRate", 1.f);
    Builder::output(r.interp, 0, "Completed", r.after_completed);
    Builder::output(r.interp, 1, "Reversed", r.after_reversed);
    Builder::set_bool(r.after_completed, "DefaultValue", true);
    Builder::set_bool(r.after_reversed, "DefaultValue", true);
    Builder::variable(r.after_completed, 0, "Target", r.value);
    Builder::variable(r.after_reversed, 1, "Target", r.value);
    Builder::variable(r.interp, 0, "Data", r.data);
    return r;
}

void bind_actor(Fixture& f, Rig& r, Object* actor) {
    Builder::variable(r.interp, 1, "Actor", actor);
}

bool near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }

struct RetailMovement {
    bool previous = retail_extent_enabled();
    RetailMovement() { set_retail_extent(true); }
    ~RetailMovement() { set_retail_extent(previous); }
};

// Core and Engine of the PC game, without a level.
bool load_retail(Fixture& f) {
    const auto* root = configured_dir("ME_CAMPAIGN_PLAIN");
    if (!root) { amrtest::skip("set ME_CAMPAIGN_PLAIN to unpacked game data"); return false; }
    std::string err;
    for (auto name : {"Core", "Engine"}) {
        auto package = Package::load_file(std::string(root) + "/" + name + ".upk", &err);
        if (!package) throw std::runtime_error(err);
        f.lk.add_package(std::move(package));
    }
    const bool ready = f.load({});
    CHECK(ready);
    return ready;
}
int32_t get_int(Object* o, const char* n) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(n)) : nullptr;
    int32_t v = 0;
    if (p && p->pk == PropKind::Int) std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

uint8_t get_byte(Object* o, const char* n) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(n)) : nullptr;
    return p && p->pk == PropKind::Byte ? o->props[p->offset] : 0;
}

float get_float(Object* o, const char* n) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(n)) : nullptr;
    float v = 0;
    if (p && p->pk == PropKind::Float) std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

bool get_bool(Object* o, const char* n) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(n)) : nullptr;
    return p && p->pk == PropKind::Bool && bool_get(p, o->props + p->offset);
}

}  // namespace

// ---------------------------------------------------------------------------
// Curve point modes
// ---------------------------------------------------------------------------
TEST(matinee_curve_linear_constant_and_range) {
    if (skip_if_no_data()) return;
    Fixture f;
    if (!f.load(kEnginePackages)) return;
    Builder b = f.builder();
    Object* track = b.make("Engine.InterpTrackMove", nullptr, "CurveTrack");
    CHECK(track != nullptr);
    if (!track) return;
    std::vector<Builder::Point> pts(3);
    pts[0].t = 0.f; pts[0].v[0] = 0; pts[0].v[1] = 0; pts[0].v[2] = 0; pts[0].mode = 0;
    pts[1].t = 1.f; pts[1].v[0] = 10; pts[1].v[1] = 20; pts[1].v[2] = 30; pts[1].mode = 0;
    pts[2].t = 2.f; pts[2].v[0] = 10; pts[2].v[1] = 20; pts[2].v[2] = 30; pts[2].mode = 2;
    Builder::vector_curve(track, "PosTrack", pts);
    Matinee* m = f.matinee();
    CHECK(m != nullptr);
    if (!m) return;
    Vec3 v = m->eval_vector_curve(track, "PosTrack", 0.5f);
    CHECK(near(v.x, 5.f) && near(v.y, 10.f) && near(v.z, 15.f));
    v = m->eval_vector_curve(track, "PosTrack", 1.5f);
    CHECK(near(v.x, 10.f) && near(v.y, 20.f) && near(v.z, 30.f));
    v = m->eval_vector_curve(track, "PosTrack", -1.f);
    CHECK(near(v.x, 0.f) && near(v.y, 0.f) && near(v.z, 0.f));
    v = m->eval_vector_curve(track, "PosTrack", 3.f);
    CHECK(near(v.x, 10.f) && near(v.y, 20.f) && near(v.z, 30.f));
}

TEST(matinee_curve_cubic_uses_stored_tangents) {
    if (skip_if_no_data()) return;
    Fixture f;
    if (!f.load(kEnginePackages)) return;
    Builder b = f.builder();
    Object* track = b.make("Engine.InterpTrackMove", nullptr, "CubicTrack");
    CHECK(track != nullptr);
    if (!track) return;
    std::vector<Builder::Point> pts(2);
    pts[0].t = 0.f; pts[0].v[0] = 0.f; pts[0].leave[0] = 1.f; pts[0].mode = 3;
    pts[1].t = 1.f; pts[1].v[0] = 1.f; pts[1].arrive[0] = 0.f; pts[1].mode = 3;
    Builder::vector_curve(track, "PosTrack", pts);
    Matinee* m = f.matinee();
    CHECK(m != nullptr);
    if (!m) return;
    // Hermite: .5*P0 + .125*T0 + .5*P1 - .125*T1 = .625.
    CHECK(near(m->eval_vector_curve(track, "PosTrack", 0.5f).x, 0.625f));
    // Clamped auto mode uses the cooked (zero) tangents: smoothstep at .5.
    pts[0].mode = 5;
    pts[1].mode = 5;
    pts[0].leave[0] = 0.f;
    pts[1].arrive[0] = 0.f;
    Builder::vector_curve(track, "PosTrack", pts);
    CHECK(near(m->eval_vector_curve(track, "PosTrack", 0.5f).x, 0.5f));
    CHECK(near(m->eval_vector_curve(track, "PosTrack", 0.25f).x, 0.15625f));
}

// ---------------------------------------------------------------------------
// Movement track, completion and restore
// ---------------------------------------------------------------------------
TEST(matinee_move_track_moves_actor_and_completes) {
    if (skip_if_no_data()) return;
    Fixture f;
    if (!f.load(kEnginePackages)) return;
    Builder b = f.builder();
    Rig r = make_rig(f, "Actor");
    CHECK(r.interp && r.track && r.after_completed);
    if (!r.interp || !r.track || !r.after_completed) return;
    Object* actor = b.make("Engine.InterpActor", nullptr, "MovedActor");
    CHECK(actor != nullptr);
    if (!actor) return;
    f.world->set_vec(actor, "Location", Vec3{100.f, 0.f, 0.f});
    f.world->set_byte(actor, "Physics", 2);
    bind_actor(f, r, actor);
    std::vector<Builder::Point> pos(2);
    pos[0].t = 0.f; pos[0].v[0] = 100.f; pos[0].mode = 0;
    pos[1].t = 1.f; pos[1].v[0] = 110.f; pos[1].mode = 0;
    Builder::vector_curve(r.track, "PosTrack", pos);
    std::vector<Builder::Point> rot(2);
    rot[0].t = 0.f; rot[0].v[2] = 0.f; rot[0].mode = 0;
    rot[1].t = 1.f; rot[1].v[2] = 90.f; rot[1].mode = 0;  // yaw in degrees
    Builder::vector_curve(r.track, "EulerTrack", rot);

    std::string err;
    CHECK(f.kismet->adopt_sequence(r.seq, &err));
    CHECK(f.kismet->activate_input(r.interp, 0));
    for (int i = 0; i < 5; ++i) f.kismet->tick(0.1f);
    Vec3 loc = f.world->get_vec(actor, "Location");
    CHECK(near(loc.x, 105.f, 0.05f));
    CHECK(near(loc.y, 0.f));
    CHECK(near(loc.z, 0.f));
    Rot3 rot3 = f.world->get_rot(actor, "Rotation");
    CHECK(std::abs(rot3.yaw - 8192) <= 200);  // 45 degrees
    for (int i = 0; i < 6; ++i) f.kismet->tick(0.1f);
    CHECK(get_int(r.value, "bValue") != 0);  // Completed reaches SetBool
    CHECK(near(f.world->get_vec(actor, "Location").x, 110.f, 0.05f));
    CHECK(get_byte(actor, "Physics") == 2);  // saved physics restored
    CHECK(get_float(r.interp, "Position") >= 0.99f);
}

TEST(matinee_move_track_carries_dollhouse_brush_into_live_sweeps) {
    if (skip_if_no_data()) return;
    const std::string level = "Chapter1_W1_VoT_06_S";
    const char* dir = configured_dir("AMR_W1_FIGHT_PACKAGES");
    if (!dir && !configured_dir("AMR_PACKAGE_DIR") && !has_package(level)) {
        amrtest::skip("set AMR_W1_FIGHT_PACKAGES to the W1 packages");
        return;
    }
    if (!dir) dir = package_dir();
    Fixture f;
    std::string err;
    auto package = Package::load_file(std::string(dir) + "/" + level + ".upk", &err);
    CHECK(package);
    if (!package) return;
    RetailMovement retail;
    Package* cooked = package.get();
    CHECK(f.load(kEnginePackages, std::move(package)));
    if (!f.ok) return;
    auto* volume = f.lk.resolve(cooked, 67);
    auto* component = f.lk.resolve(cooked, 18);
    auto* door = f.lk.resolve(cooked, 98);
    CHECK(volume && component && door);
    if (!volume || !component || !door) return;
    auto& w = *f.world;
    CHECK(w.get_object(volume, "Base") == door);
    CHECK(w.get_bool(volume, "bHardAttach"));
    CHECK_EQ(w.get_byte(volume, "Physics"), 7);
    w.adopt_streamed_level(nullptr, {door, volume});
    CollisionGeometry collision;
    collision.bind_moving_brushes(f.lk, level);

    // The closed-door sweep recorded with Alice shrunk. No component is
    // whitelisted, so an unmoved or duplicate stale brush would still hit.
    const Vec3 from{-148857.8125f, -101992.5f, -131342.984375f};
    const Vec3 to{from.x + .049f, from.y - 10.f, from.z};
    const Vec3 extent{17.f, 17.f, 39.5f};
    auto sweep = [&](Vec3 a, Vec3 b) { return collision.line_trace(a, b, extent); };
    const auto closed = sweep(from, to);
    CHECK(closed.actor == volume && closed.component == component);

    Rig r = make_rig(f, "Actor");
    bind_actor(f, r, door);
    const Vec3 opened{-148919.59375f, -102003.578125f, -131345.40625f};
    Builder::vector_curve(r.track, "PosTrack", {{1.f, {opened.x, opened.y, opened.z}}});
    Builder::vector_curve(r.track, "EulerTrack", {{1.f, {0, 0, 178.2861328125f}}});
    CHECK(f.kismet->adopt_sequence(r.seq, &err));
    CHECK(f.kismet->activate_input(r.interp, 0));
    f.kismet->tick(1.f);
    const auto moved = w.get_vec(volume, "Location");
    CHECK(near(moved.x, -148916.265625f, .04f));
    CHECK(near(moved.y, -102003.046875f, .04f));
    CHECK(near(moved.z, -131374.f));
    CHECK(std::abs(std::abs(w.get_rot(volume, "Rotation").yaw) - 32768) <= 4);
    CHECK(!sweep(from, to).hit);

    // The opened placement is a half-turn from its original orientation.
    // The same shrunk sweep in brush-local coordinates must still block.
    const auto carried = [&](Vec3 p) -> Vec3 {
        return {moved.x - (p.x + 148928.f), moved.y - (p.y + 102040.f), p.z};
    };
    const auto opened_hit = sweep(carried(from), carried(to));
    CHECK(opened_hit.actor == volume && opened_hit.component == component);
    CHECK(closed.normal.y > .9f);
    CHECK(opened_hit.normal.y < -.9f);
}

TEST(matinee_move_track_follows_unlisted_bases_and_skips_dead_or_skeletal_children) {
    if (skip_if_no_data()) return;
    Fixture f;
    if (!f.load(kEnginePackages)) return;
    RetailMovement retail;
    auto b = f.builder();
    auto& w = *f.world;
    auto* parent = b.make("Engine.InterpActor", nullptr, "MovingBase");
    auto* child = b.make("Engine.Actor", nullptr, "UnlistedBase");
    auto* leaf = b.make("Engine.Actor", nullptr, "Leaf");
    auto* dead = b.make("Engine.Actor", nullptr, "Dead");
    auto* skel = b.make("Engine.Actor", nullptr, "SkeletalChild");
    auto* mesh = b.make("Engine.SkeletalMeshComponent", parent, "SkeletalBase");
    CHECK(parent && child && leaf && dead && skel && mesh);
    if (!parent || !child || !leaf || !dead || !skel || !mesh) return;
    w.adopt_streamed_level(nullptr, {parent, child, leaf, dead, skel});
    for (auto* a : {child, leaf, dead, skel}) {
        w.set_object(a, "Base", a == leaf ? child : parent);
        w.set_bool(a, "bHardAttach", true);
        w.set_bool(a, "bBlockActors", false);
        w.set_vec(a, "RelativeLocation", {10, 0, 0});
    }
    Builder::add_object(child, "Attached", leaf);
    w.set_object(parent, "Base", leaf);
    Builder::add_object(leaf, "Attached", parent);  // cyclic data
    w.set_bool(parent, "bHardAttach", true);
    w.set_bool(parent, "bBlockActors", false);
    const auto* skel_base = Builder::prop(skel, "BaseSkelComponent");
    CHECK(skel_base);
    if (!skel_base) return;
    std::memcpy(skel->props + skel_base->offset, &mesh, sizeof mesh);
    w.set_bool(dead, "bDeleteMe", true);
    w.set_bool(leaf, "bIgnoreBaseRotation", true);
    w.set_rot(leaf, "Rotation", {0, 1024, 0});
    auto r = make_rig(f, "Actor");
    bind_actor(f, r, parent);
    Builder::vector_curve(r.track, "PosTrack", {{1.f, {100, 0, 0}}});
    Builder::vector_curve(r.track, "EulerTrack", {{1.f, {0, 0, 90}}});
    std::string err;
    CHECK(f.kismet->adopt_sequence(r.seq, &err));
    CHECK(f.kismet->activate_input(r.interp, 0));
    f.kismet->tick(1.f);
    CHECK(near(w.get_vec(parent, "Location").y, 0.f));
    CHECK(near(w.get_vec(child, "Location").x, 100.f));
    CHECK(near(w.get_vec(child, "Location").y, 10.f));
    CHECK(near(w.get_vec(leaf, "Location").y, 20.f));
    CHECK_EQ(w.get_rot(child, "Rotation").yaw, 16384);
    // ME combines rigid attachment matrices before testing the loose child flag
    // (00C127B3..00C127D6). Alice keeps the original yaw when the flag is set.
    CHECK_EQ(w.get_rot(leaf, "Rotation").yaw, f.lk.profile() == GameProfile::MirrorsEdge ? 16384 : 1024);
    CHECK(near(w.get_vec(dead, "Location").x, 0.f));
    CHECK(near(w.get_vec(skel, "Location").x, 0.f));
}

// Boat_PDeck_Spt exports 3039, 9654 and archetype 3024. The hard child
// inherits bIgnoreBaseRotation. The unbased child exercises the stationary case.
TEST(matinee_me_rigid_child_turns_even_with_ignore_base_rotation) {
    Fixture f;
    if (!load_retail(f)) return;
    RetailMovement retail;
    auto b = f.builder();
    auto& w = *f.world;
    auto* base = b.make("Engine.InterpActor", nullptr, "Door");
    auto* wheel = b.make("Engine.SkeletalMeshActor", nullptr, "Wheel");
    auto* fixed = b.make("Engine.SkeletalMeshActor", nullptr, "Fixed");
    CHECK(base && wheel && fixed);
    if (!base || !wheel || !fixed) return;
    w.adopt_streamed_level(nullptr, {base, wheel, fixed});
    w.set_vec(base, "Location", {-5449, 26724, 512});
    w.set_rot(base, "Rotation", {0, 16384, 0});
    w.set_object(wheel, "Base", base);
    Builder::add_object(base, "Attached", wheel);
    for (auto* a : {wheel, fixed}) {
        w.set_bool(a, "bHardAttach", true);
        w.set_bool(a, "bBlockActors", false);
        w.set_bool(a, "bIgnoreBaseRotation", true);
        w.set_byte(a, "Physics", 0);
        w.set_vec(a, "Location", {-5473, 26784, 640});
        w.set_rot(a, "Rotation", {0, 32768, 0});
        w.set_vec(a, "RelativeLocation", {60, 24, 128});
        w.set_rot(a, "RelativeRotation", {0, 16384, 0});
    }
    auto r = make_rig(f, "Actor");
    bind_actor(f, r, base);
    Builder::vector_curve(r.track, "PosTrack", {{0.f, {-5449, 26724, 512}}});
    Builder::vector_curve(r.track, "EulerTrack", {{0.f, {0, 0, 90}}, {1.f, {0, 0, 169.98046875f}}});
    std::string err;
    CHECK(f.kismet->adopt_sequence(r.seq, &err));
    CHECK(f.kismet->activate_input(r.interp, 0));
    for (int tick = 0; tick < 64; ++tick) {
        f.kismet->tick(1.f / 64);
        const auto p = w.get_vec(wheel, "Location");
        CHECK(std::abs(std::hypot(p.x + 5449, p.y - 26724) - std::hypot(60.f, 24.f)) < .003f);
        CHECK_EQ(p.z, 640.f);
        CHECK_EQ(uint16_t(w.get_rot(wheel, "Rotation").yaw), uint16_t((w.get_rot(base, "Rotation").yaw & ~3) + 16384));
        CHECK_EQ(w.get_rot(fixed, "Rotation").yaw, 32768);
        CHECK_EQ(w.get_vec(fixed, "Location").x, -5473.f);
    }
    CHECK(w.event_errors().empty());
    CHECK(w.script_errors().empty());
    CHECK_EQ(w.get_rot(wheel, "Rotation").yaw, -18208);
    CHECK(std::abs(w.get_vec(wheel, "Location").x + 5512.26f) < .01f);
    CHECK(std::abs(w.get_vec(wheel, "Location").y - 26710.80f) < .01f);
}

TEST(me_placed_actor_turn_uses_live_component_copy) {
    const auto* root = configured_dir("ME_CAMPAIGN_PLAIN");
    if (!root) { amrtest::skip("set ME_CAMPAIGN_PLAIN to unpacked game data"); return; }
    Fixture f;
    std::string err;
    for (const auto& name : campaign::startup_packages()) {
        auto pkg = Package::load_file(std::string(root) + "/" + name + ".upk", &err);
        if (!pkg) throw std::runtime_error(err);
        f.lk.add_package(std::move(pkg));
    }
    CHECK(f.load({}));
    if (!f.ok) return;
    auto& w = *f.world;
    register_anim_natives(*f.vm, w);
    auto b = f.builder();
    auto* a = b.make("TdGame.TdValveSkeletalMeshActor", nullptr, "FirstWheel");
    auto* other = b.make("TdGame.TdValveSkeletalMeshActor", nullptr, "SecondWheel");
    CHECK(a && other);
    if (!a || !other) return;
    for (auto* actor : {a, other}) w.instance_template_children(actor, actor->cls->cdo);
    w.adopt_streamed_level(nullptr, {a, other});
    auto* first = w.get_object(a, "SkeletalMeshComponent");
    auto* second = w.get_object(other, "SkeletalMeshComponent");
    CHECK(first && second && first != second);
    if (!first || !second || first == second) return;
    auto roll = [&](Object* actor, int32_t delta) {
        CHECK(w.event_parms(actor, "AddValveRoll", [&](Function* fn, uint8_t* p) {
            auto* field = fn->find_prop(names().make("RollValue"));
            CHECK(field);
            if (field) std::memcpy(p + field->offset, &delta, sizeof delta);
        }));
        CHECK(w.event_errors().empty());
        CHECK(w.script_errors().empty());
    };
    roll(a, 8192);
    roll(other, 0);
    const auto* tree = w.find_animtree_runtime(first);
    const auto* fixed = w.find_animtree_runtime(second);
    CHECK(tree && fixed && tree != fixed);
    if (!tree || !fixed) return;
    CHECK(tree->placed_turn_bone(0) && *tree->placed_turn_bone(0) == "Valve");
    CHECK(!tree->placed_turn_bone(1));
    if (!tree->placed_turn_bone(0) || !fixed->placed_turn_bone(0)) return;
    BoneXform local, still;
    local.pos = {5, 6, 7};
    tree->apply_placed_turn(0, {}, {}, local);
    fixed->apply_placed_turn(0, {}, {}, still);
    CHECK_NEAR(local.rot.x, -std::sin(3.141592653589793 / 8), 1.e-6);
    CHECK_EQ(local.pos.x, 5.f);
    CHECK_EQ(local.pos.y, 6.f);
    CHECK_EQ(local.pos.z, 7.f);
    CHECK_EQ(still.rot.x, 0.f);
    roll(a, -8192);
    BoneXform back;
    tree->apply_placed_turn(0, {}, {}, back);
    CHECK_EQ(back.rot.x, 0.f);
    CHECK_EQ(back.rot.w, 1.f);

    // Mirror the placed archetype's eligibility and the saved profile flag.
    // The game script owns the material instance and activation timer.
    register_engine_actor_natives(*f.vm, w);
    register_me_pc_startup_natives(*f.vm);
    register_me_player_natives(*f.vm);
    MeNativeState state;
    auto* pc = w.spawn(f.lk.find_class("TdGame.TdPlayerController"), nullptr, {}, {}, {}, nullptr, &err);
    CHECK(pc);
    if (!pc) return;
    f.vm->me_state = &state;
    w.set_bool(pc, "bCanSeeLOI", true);
    for (auto* actor : {a, other}) w.set_bool(actor, "bLOIObject", true);
    const bool menus = me_real_menus;
    me_real_menus = true;
    auto& vision = state.runner_vision;
    vision.start(w, pc);
    me_real_menus = menus;
    auto* add = w.get_object(a, "TdLOIAddOn");
    CHECK(add && w.event(add, "ActivateLOI"));
    for (int step = 0; step < 3; ++step) {
        if (step) vision.update(w, .5f);
        CHECK_EQ(vision.strength_of(a), step * .5f);
        CHECK_EQ(vision.strength_of(other), 0.f);
        CHECK(w.event_errors().empty());
        CHECK(w.script_errors().empty());
    }
    f.vm->me_state = nullptr;
}

// A panel shakes on a lift that goes up.
TEST(matinee_me_relative_move_follows_a_translating_hard_base) {
    Fixture f;
    if (!load_retail(f)) return;
    RetailMovement retail;
    auto b = f.builder();
    auto& w = *f.world;
    auto* base = b.make("Engine.InterpActor", nullptr, "Lift");
    auto* child = b.make("Engine.InterpActor", nullptr, "Panel");
    CHECK(base && child);
    if (!base || !child) return;
    w.adopt_streamed_level(nullptr, {base, child});
    w.set_vec(base, "Location", {100, 0, 10});
    w.set_vec(child, "Location", {118, 0, 60});
    w.set_vec(child, "RelativeLocation", {18, 0, 50});
    w.set_object(child, "Base", base);
    Builder::add_object(base, "Attached", child);
    w.set_bool(child, "bHardAttach", true);
    w.set_bool(child, "bBlockActors", true);
    w.set_bool(child, "bIgnoreBaseRotation", true);
    w.set_byte(child, "Physics", 0);
    auto lift = make_rig(f, "Actor");
    auto shake = make_rig(f, "Actor", true);
    bind_actor(f, lift, base);
    bind_actor(f, shake, child);
    Builder::vector_curve(lift.track, "PosTrack", {{0.f,{100,0,10}}, {1.f,{100,0,410}}});
    Builder::set_byte(shake.track, "MoveFrame", 1);
    Builder::vector_curve(shake.track, "PosTrack", {{0.f,{0,0,0}}, {1.f,{0,4,0}}});
    std::string err;
    CHECK(f.kismet->adopt_sequence(lift.seq, &err));
    CHECK(f.kismet->adopt_sequence(shake.seq, &err));
    CHECK(f.kismet->activate_input(lift.interp, 0));
    CHECK(f.kismet->activate_input(shake.interp, 0));
    f.kismet->tick(.25f);
    f.kismet->tick(.25f);
    const auto mid = w.get_vec(child, "Location");
    CHECK(near(w.get_vec(base, "Location").z, 210.f));
    CHECK(near(mid.y, 2.f));
    CHECK(near(mid.z, 260.f));
    // A Stop leaves the panel where it is on the lift (0x00e5232a), and the lift takes it along.
    CHECK(f.kismet->activate_input(shake.interp, 2));
    f.kismet->tick(.25f);
    CHECK(near(w.get_vec(base, "Location").z, 310.f));
    const auto stopped = w.get_vec(child, "Location");
    CHECK(near(stopped.y, 2.f));
    CHECK(near(stopped.z, 360.f));
    f.kismet->tick(.5f);
    const auto end = w.get_vec(child, "Location");
    CHECK(near(end.y, 2.f));
    CHECK(near(end.z, 460.f));
}

TEST(matinee_me_carries_walking_pawns_with_a_rotating_and_descending_base) {
    Fixture f;
    std::string err;
    if (!load_retail(f)) return;
    CHECK(f.lk.profile() == GameProfile::MirrorsEdge);
    RetailMovement retail;
    auto b = f.builder();
    auto& w = *f.world;
    auto* base = b.make("Engine.InterpActor", nullptr, "Platform");
    auto* rider = b.make("Engine.Pawn", nullptr, "Rider");
    auto* fixed = b.make("Engine.Pawn", nullptr, "IgnoreRotation");
    auto* loose = b.make("Engine.Pawn", nullptr, "Detached");
    auto* hard = b.make("Engine.Pawn", nullptr, "HardAttached");  // blocks actors, so 00C127C7 moves it as any other
    CHECK(base && rider && fixed && loose && hard);
    if (!base || !rider || !fixed || !loose || !hard) return;
    w.adopt_streamed_level(nullptr, {base, rider, fixed, loose, hard});
    w.set_vec(base, "Location", {50, 0, 0});
    w.set_rot(base, "Rotation", {0, 16384, 0});
    for (auto* p : {rider, fixed, loose, hard}) {
        w.set_byte(p, "Physics", 1);
        w.set_bool(p, "bHardAttach", p == hard);
        w.set_bool(p, "bBlockActors", true);
        w.set_bool(p, "bCollideActors", false);
        w.set_bool(p, "bIgnoreBaseRotation", p == fixed);
        w.set_vec(p, "Location", {60, 0, 92});
        w.set_vec(p, "RelativeLocation", {10, 0, 92});
        w.set_object(p, "Base", p == loose ? nullptr : base);
    }
    Builder::add_object(base, "Attached", rider);
    auto r = make_rig(f, "Actor");
    bind_actor(f, r, base);
    Builder::vector_curve(r.track, "PosTrack", {{1.f, {100, 25, -44}}});
    Builder::vector_curve(r.track, "EulerTrack", {{1.f, {0, 0, 180}}});
    CHECK(f.kismet->adopt_sequence(r.seq, &err));
    CHECK(f.kismet->activate_input(r.interp, 0));
    f.kismet->tick(1.f);
    CHECK(near(w.get_vec(base, "Location").z, -44.f));
    const auto a = w.get_vec(rider, "Location"), c = w.get_vec(fixed, "Location");
    CHECK(near(a.x, 100.f) && near(a.y, 35.f) && near(a.z, 48.f));
    CHECK(near(c.x, 110.f) && near(c.y, 25.f) && near(c.z, 48.f));
    CHECK(near(w.get_vec(rider, "RelativeLocation").y, 10.f));
    CHECK(near(w.get_vec(loose, "Location").z, 92.f));
    const auto h = w.get_vec(hard, "Location");
    CHECK(near(h.x, a.x) && near(h.y, a.y) && near(h.z, a.z));
    CHECK(near(w.get_vec(hard, "RelativeLocation").y, 0.f));  // 00C12C08 does not refresh it
}

namespace {
// Boxes that go where their actors are.
class BoxWorld final : public CollisionWorld {
public:
    struct Box { Object* actor; Object* component; Vec3 half; };
    explicit BoxWorld(World& world) : w(world), before(collision_world()) { set_collision_world(this); }
    ~BoxWorld() override { set_collision_world(before); }
    World& w;
    std::vector<Box> boxes;

    bool line_trace(const Vec3& a, const Vec3& b, const Vec3& extent, SweepHit* hit, const Object* only, float, bool,
                    SweepContact, const LineTraceQuery* query) override {
        *hit = SweepHit{};
        hit->time = 1;
        for (const auto& box : boxes) {
            if (only ? only != box.component : query && !query->accepts(box.actor, box.component, CollisionSource::StaticMesh)) continue;
            const Vec3 at = w.get_vec(box.actor, "Location");
            const float s[3]{a.x - at.x, a.y - at.y, a.z - at.z}, d[3]{b.x - a.x, b.y - a.y, b.z - a.z};
            const float half[3]{box.half.x + extent.x, box.half.y + extent.y, box.half.z + extent.z};
            float in = -1e30f, out = 1;
            int axis = 0;
            for (int i = 0; i < 3; ++i) {
                if (d[i] == 0) {
                    if (std::fabs(s[i]) >= half[i]) in = 2;
                    continue;
                }
                const float side = d[i] > 0 ? 1.f : -1.f;
                const float t0 = (-side * half[i] - s[i]) / d[i], t1 = (side * half[i] - s[i]) / d[i];
                if (t0 > in) in = t0, axis = i;
                out = std::min(out, t1);
            }
            if (in < 0 || in >= out || in >= hit->time) continue;
            float n[3]{};
            n[axis] = d[axis] > 0 ? -1.f : 1.f;
            hit->hit = true;
            hit->time = in;
            hit->normal = {n[0], n[1], n[2]};
            hit->location = {a.x + d[0] * in, a.y + d[1] * in, a.z + d[2] * in};
            hit->actor = box.actor;
            hit->component = box.component;
            hit->source = CollisionSource::StaticMesh;
        }
        return hit->hit;
    }
    bool sweep_cylinder(const Vec3& a, const Vec3& b, float radius, float height, SweepHit* hit, const Vec3*,
                        const LineTraceQuery* query) override {
        return line_trace(a, b, {radius, radius, height}, hit, nullptr, -2.f, false, SweepContact::Any, query);
    }
    const CollisionStats& stats() const override { return none; }
    mutable int box_reads = 0;
    bool component_box(const Object* component, Vec3* low, Vec3* high) const override {
        ++box_reads;
        for (const auto& box : boxes) {
            if (box.component != component) continue;
            const Vec3 at = w.get_vec(box.actor, "Location");
            *low = {at.x - box.half.x, at.y - box.half.y, at.z - box.half.z};
            *high = {at.x + box.half.x, at.y + box.half.y, at.z + box.half.z};
            return true;
        }
        return false;
    }
    bool overlaps_component(const Object* component, const Vec3& at, const Vec3& half) const override {
        Vec3 low, high;
        return component_box(component, &low, &high) && at.x + half.x > low.x && at.x - half.x < high.x &&
               at.y + half.y > low.y && at.y - half.y < high.y && at.z + half.z > low.z && at.z - half.z < high.z;
    }

private:
    CollisionWorld* before;
    CollisionStats none;
};

// A mover of 40 x 200 x 200 units, a wall and a pawn 40 wide and 180 high.
struct PushRoom {
    Fixture f;
    RetailMovement retail;
    std::unique_ptr<BoxWorld> geometry;
    MeNativeState session;
    Object *mover = nullptr, *wall = nullptr, *pawn = nullptr;
    Rig ride;

    ~PushRoom() { if (f.vm) f.vm->me_state = nullptr; }
    Object* solid(Builder& b, const char* name, Vec3 at, Vec3 half) {
        auto& w = *f.world;
        auto* actor = b.make("Engine.InterpActor", nullptr, name);
        auto* part = b.make("Engine.StaticMeshComponent", actor, "Part");
        if (!actor || !part) return nullptr;
        for (const char* flag : {"bCollideActors", "bBlockActors"}) w.set_bool(actor, flag, true);
        for (const char* flag : {"CollideActors", "BlockActors", "BlockZeroExtent", "BlockNonZeroExtent"}) w.set_bool(part, flag, true);
        w.set_object(actor, "CollisionComponent", part);
        w.set_byte(actor, "Physics", 0);
        w.set_vec(actor, "Location", at);
        geometry->boxes.push_back({actor, part, half});
        return actor;
    }
    bool open(Vec3 mover_at, Vec3 mover_half, Vec3 wall_at, Vec3 wall_half, Vec3 pawn_at) {
        const auto* root = configured_dir("ME_CAMPAIGN_PLAIN");
        if (!root) { amrtest::skip("set ME_CAMPAIGN_PLAIN to unpacked game data"); return false; }
        std::string err;
        for (auto name : {"Core", "Engine"}) {
            auto package = Package::load_file(std::string(root) + "/" + name + ".upk", &err);
            if (!package) throw std::runtime_error(err);
            f.lk.add_package(std::move(package));
        }
        if (!f.load({})) { CHECK(false); return false; }
        register_engine_actor_natives(*f.vm, *f.world);
        register_kismet_natives(*f.vm, *f.world);
        f.vm->me_state = &session;
        auto& w = *f.world;
        geometry = std::make_unique<BoxWorld>(w);
        auto b = f.builder();
        mover = solid(b, "Door", mover_at, mover_half);
        wall = solid(b, "Wall", wall_at, wall_half);
        pawn = b.make("Engine.Pawn", nullptr, "Walker");
        auto* body = b.make("Engine.CylinderComponent", pawn, "Body");
        CHECK(mover && wall && pawn && body);
        if (!mover || !wall || !pawn || !body) return false;
        for (const char* flag : {"CollideActors", "BlockActors", "BlockZeroExtent", "BlockNonZeroExtent"}) w.set_bool(body, flag, true);
        w.set_float(body, "CollisionRadius", 20.f);
        w.set_float(body, "CollisionHeight", 90.f);
        w.set_object(pawn, "CollisionComponent", body);
        w.set_object(pawn, "CylinderComponent", body);
        for (const char* flag : {"bCollideActors", "bBlockActors", "bCollideWorld", "bPushedByEncroachers"}) w.set_bool(pawn, flag, true);
        w.set_vec(pawn, "Location", pawn_at);
        w.adopt_streamed_level(nullptr, {mover, wall, pawn});
        ride = make_rig(f, "Actor");
        bind_actor(f, ride, mover);
        return true;
    }
    void play(Vec3 to) {
        std::string err;
        const Vec3 from = at(mover);
        Builder::vector_curve(ride.track, "PosTrack", {{0.f, {from.x, from.y, from.z}}, {1.f, {to.x, to.y, to.z}}});
        CHECK(f.world->kismet()->adopt_sequence(ride.seq, &err));
        CHECK(f.world->kismet()->activate_input(ride.interp, 0));
    }
    void tick(int count, float dt = 1.f / 32) {
        while (count--) f.world->kismet()->tick(dt);
    }
    Vec3 at(Object* actor) { return f.world->get_vec(actor, "Location"); }
};
}  // namespace

TEST(matinee_me_distant_mover_checks_the_box_once) {
    PushRoom r;
    if (!r.open({}, {20, 100, 100}, {1000, 0, 0}, {10, 100, 100}, {3000, 0, 0})) return;
    auto& w = *r.f.world;
    w.set_byte(r.mover, "Physics", 7);
    w.set_bool(r.mover, "bNoEncroachCheck", false);
    bool met = false;
    r.geometry->box_reads = 0;
    CHECK(!mover_check_encroachment(w, r.mover, {}, {}, &met));
    CHECK(!met);
    CHECK_EQ(r.geometry->box_reads, mover_moves_slow ? 2 : 1);
    amrtest::pose_cost("distant mover", 100000, [&](int) { mover_check_encroachment(w, r.mover, {}, {}); });
    // The rejection is valid for just that call. A non-blocking pawn can walk into the same box.
    w.set_bool(r.pawn, "bCollideWorld", false);
    w.set_vec(r.pawn, "Location", {});
    CHECK(!mover_check_encroachment(w, r.mover, {}, {}, &met));
    CHECK(met);
}

// 0x00c12f50: the mover takes its place first, then moves the pawn out of it, up to the contact.
TEST(matinee_me_a_mover_pushes_the_pawn_that_stands_in_its_way) {
    PushRoom r;
    if (!r.open({0, 0, 0}, {20, 100, 100}, {1000, 0, 0}, {10, 100, 100}, {63, 0, 0})) return;
    auto& w = *r.f.world;
    r.play({320, 0, 0});
    r.tick(1);
    CHECK(near(r.at(r.mover).x, 10.f));
    CHECK(near(r.at(r.pawn).x, 63.f));  // not reached yet
    CHECK(near(w.get_vec(r.mover, "Velocity").x, 320.f));
    r.tick(9);
    CHECK(near(r.at(r.mover).x, 100.f));
    const float gap = r.at(r.pawn).x - (100.f + 40.f);
    CHECK(gap >= 0.f && gap < 1.5f);
    CHECK(near(r.at(r.pawn).y, 0.f) && near(r.at(r.pawn).z, 0.f));
    CHECK(w.get_bool(r.mover, "bBlockActors"));
    CHECK(w.get_bool(r.pawn, "bForceFloorCheck"));
    CHECK(r.f.world->kismet()->activate_input(r.ride.interp, 3));  // Pause
    r.tick(2);
    CHECK(near(r.at(r.mover).x, 100.f));
    CHECK(near(w.get_vec(r.mover, "Velocity").x, 0.f));
    CHECK(w.event_errors().empty());
}

// Scripts that jump off a mover add its speed. A seek gives none, and the track goes on at its own.
TEST(matinee_me_a_seek_of_the_track_gives_the_mover_no_speed) {
    PushRoom r;
    if (!r.open({0, 0, 0}, {20, 100, 100}, {0, 5000, 0}, {10, 100, 100}, {0, 3000, 0})) return;
    auto& w = *r.f.world;
    auto& matinee = *w.kismet()->matinee();
    const auto speed = [&] { return w.get_vec(r.mover, "Velocity").x; };
    r.play({320, 0, 0});
    r.tick(2);
    CHECK(near(speed(), 320.f));
    for (const float at : {.75f, .25f}) {
        matinee.set_position(r.ride.interp, at, true);
        CHECK(near(r.at(r.mover).x, at * 320.f));
        CHECK(near(speed(), 320.f));
        // Between two ticks, then by an action of the same tick.
        if (at > .5f) r.tick(1);
        else matinee.update(r.ride.interp, 1.f / 32);
        CHECK(near(r.at(r.mover).x, at * 320.f + 10.f));
        CHECK(near(speed(), 320.f));
    }
    r.tick(40);
    CHECK(near(r.at(r.mover).x, 320.f) && speed() == 0.f);
    CHECK(w.event_errors().empty());
}

// Between the mover and a wall: InterpActor.EncroachingOn answers with bStopOnEncroach.
TEST(matinee_me_a_mover_that_squeezes_a_pawn_asks_its_script) {
    for (const bool stops : {true, false}) {
        PushRoom r;
        if (!r.open({0, 0, 0}, {20, 100, 100}, {130, 0, 0}, {10, 100, 100}, {70, 0, 0})) return;
        auto& w = *r.f.world;
        w.set_bool(r.mover, "bStopOnEncroach", stops);
        r.play({320, 0, 0});
        // The script lets it pass again when the track is beyond the middle of the pawn.
        r.tick(8);
        CHECK(r.at(r.pawn).x <= 100.f && r.at(r.pawn).x > 97.f);
        CHECK(near(r.at(r.mover).x, stops ? 60.f : 80.f));
        CHECK(near(w.get_vec(r.mover, "Velocity").x, stops ? 0.f : 320.f));
        CHECK(w.event_errors().empty());
    }
}

// The short way for a mover that meets nobody and carries nobody gives what the long way gives, from each of the six
// sides, with room behind the pawn and against a wall, with a script that stops the mover and one that lets it go on.
TEST(matinee_me_a_mover_pushes_the_same_from_each_side) {
    struct Switch { ~Switch() { mover_moves_slow = false; } } back;
    int pushed = 0;
    for (int side = 0; side < 6; ++side) for (const bool squeezed : {false, true}) for (const bool stops : {false, true}) {
        std::vector<float> seen[2];
        for (const bool slow : {true, false}) {
            mover_moves_slow = slow;
            const float to = side & 1 ? -1.f : 1.f, reach = side / 2 == 2 ? 90.f : 20.f;
            const auto along = [&](float way) {
                return Vec3{side / 2 == 0 ? to * way : 0.f, side / 2 == 1 ? to * way : 0.f, side / 2 == 2 ? to * way : 0.f};
            };
            const auto flat = [&](float thick) {
                return Vec3{side / 2 == 0 ? thick : 100.f, side / 2 == 1 ? thick : 100.f, side / 2 == 2 ? thick : 100.f};
            };
            PushRoom r;
            const Vec3 pawn_at = along(23.f + reach);
            if (!r.open({0, 0, 0}, flat(20.f), along(squeezed ? 63.f + 2 * reach : 2000.f), flat(10.f), pawn_at)) return;
            auto& w = *r.f.world;
            w.set_bool(r.mover, "bStopOnEncroach", stops);
            w.set_byte(r.pawn, "Physics", PHYS_Walking);
            r.play(along(320.f));
            for (int i = 0; i < 24; ++i) {
                r.tick(1);
                const Vec3 speed = w.get_vec(r.mover, "Velocity");
                for (const Vec3& v : {r.at(r.mover), r.at(r.pawn), speed}) seen[slow].insert(seen[slow].end(), {v.x, v.y, v.z});
                seen[slow].push_back(w.get_object(r.pawn, "Base") == r.mover);
                seen[slow].push_back(w.get_bool(r.pawn, "bForceFloorCheck"));
            }
            const Vec3 end = r.at(r.pawn);
            pushed += !slow && (end.x != pawn_at.x || end.y != pawn_at.y || end.z != pawn_at.z);
            CHECK(w.event_errors().empty());
        }
        if (seen[0] != seen[1]) std::printf("    side %d squeezed %d stops %d: not the same\n", side, squeezed, stops);
        CHECK(seen[0] == seen[1]);
    }
    CHECK_EQ(pushed, 24);
}

// The flags of a mover are kept for its class until a class is freed. A later game can get the memory of that class for its
// own one, with its properties elsewhere. The allocator decides when that happens, so here the class itself changes: the
// name bNoEncroachCheck leads to another property, one that is set. Nobody may ask the old one after a class was freed.
TEST(matinee_me_a_mover_reads_its_flags_again_when_a_class_was_freed) {
    PushRoom r;
    if (!r.open({0, 0, 0}, {20, 100, 100}, {2000, 0, 0}, {10, 100, 100}, {43, 0, 0})) return;
    r.play({320, 0, 0});
    r.tick(12);
    const float pushed = r.at(r.pawn).x;
    CHECK(pushed > 50.f);  // the flags have been read
    auto* cls = r.mover->cls;
    auto* set = cls->find_prop(names().make("bBlockActors"));
    const auto key = name_key(names().make("bNoEncroachCheck"));
    const auto slot = std::find_if(cls->prop_index.begin(), cls->prop_index.end(), [&](const auto& e) { return e.prop && e.key == key; });
    CHECK(set && slot != cls->prop_index.end());
    if (!set || slot == cls->prop_index.end()) return;
    slot->prop = set;
    r.tick(1);
    CHECK(r.at(r.pawn).x > pushed);  // no class was freed: what was kept still holds
    const float before = r.at(r.pawn).x;
    ++g_class_generation;
    r.tick(11);
    CHECK_EQ(r.at(r.pawn).x, before);
}

// A lamp of a lift that is only in its Attached list, without a Base, goes along both ways.
TEST(matinee_me_a_mover_carries_who_is_only_in_its_attached_list) {
    struct Switch { ~Switch() { mover_moves_slow = false; } } back;
    for (const bool slow : {true, false}) {
        mover_moves_slow = slow;
        PushRoom r;
        if (!r.open({0, 0, 0}, {100, 100, 10}, {0, 0, 3000}, {100, 100, 10}, {0, 3000, 0})) return;
        auto& w = *r.f.world;
        auto b = r.f.builder();
        auto* lamp = b.make("Engine.InterpActor", nullptr, "Lamp");
        CHECK(lamp);
        if (!lamp) return;
        w.adopt_streamed_level(nullptr, {lamp});
        w.set_bool(lamp, "bHardAttach", true);
        w.set_bool(lamp, "bBlockActors", false);
        w.set_vec(lamp, "RelativeLocation", {0, 0, 50});
        Builder::add_object(r.mover, "Attached", lamp);
        r.play({0, 0, 320});
        r.tick(10);
        CHECK(near(r.at(r.mover).z, 100.f) && near(r.at(lamp).z, 150.f));
        CHECK(!w.get_object(lamp, "Base"));
        CHECK(w.event_errors().empty());
    }
}

// 0x00c12b8e: a lift that carries a pawn up to a ceiling stops there, and the pawn stays on it.
TEST(matinee_me_a_lift_stops_when_the_ceiling_holds_its_pawn) {
    PushRoom r;
    if (!r.open({0, 0, 0}, {100, 100, 10}, {0, 0, 300}, {100, 100, 10}, {0, 0, 101})) return;
    auto& w = *r.f.world;
    w.set_byte(r.pawn, "Physics", PHYS_Walking);
    w.set_object(r.pawn, "Base", r.mover);
    w.set_bool(r.mover, "bStopOnEncroach", true);
    r.play({0, 0, 320});
    r.tick(5);
    CHECK(near(r.at(r.mover).z, 50.f) && near(r.at(r.pawn).z, 151.f));
    r.tick(15);  // the head meets the ceiling at 200
    CHECK(r.at(r.pawn).z <= 200.f && r.at(r.pawn).z > 180.f);
    CHECK(r.at(r.mover).z <= 100.f && r.at(r.mover).z > 80.f);
    CHECK(near(w.get_vec(r.mover, "Velocity").z, 0.f));
    CHECK(w.event_errors().empty());
}

// World reports what joins, leaves or changes its Base, and the index of attached
// actors moves that one actor. A mover must carry the same actors as with a full pass.
// Stormdrain and Cranes: a scaffold falls when she steps on it. AActor::SetBase tells the mover, its script tells Kismet.
TEST(matinee_me_a_pawn_on_a_mover_starts_its_kismet_event) {
    const auto* root = configured_dir("ME_CAMPAIGN_PLAIN");
    if (!root) { amrtest::skip("set ME_CAMPAIGN_PLAIN to unpacked game data"); return; }
    Fixture f;
    std::string err;
    for (auto name : {"Core", "Engine"}) {
        auto package = Package::load_file(std::string(root) + "/" + name + ".upk", &err);
        if (!package) throw std::runtime_error(err);
        f.lk.add_package(std::move(package));
    }
    if (!f.load({})) { CHECK(false); return; }
    RetailMovement retail;
    register_engine_actor_natives(*f.vm, *f.world);
    register_kismet_natives(*f.vm, *f.world);
    auto b = f.builder();
    auto& w = *f.world;
    auto* plank = b.make("Engine.InterpActor", nullptr, "Plank");
    auto* crate = b.make("Engine.InterpActor", nullptr, "Crate");
    auto ride = make_rig(f, "Actor");
    auto* event = b.make("Engine.SeqEvent_Mover", ride.seq, "OnPlank");
    CHECK(plank && crate && event);
    if (!plank || !crate || !event) return;
    MeNativeState session;
    f.vm->me_state = &session;
    struct Leave { Vm& vm; ~Leave() { vm.me_state = nullptr; } } leave{*f.vm};
    w.adopt_streamed_level(nullptr, {plank, crate});
    w.set_object(event, "Originator", plank);
    w.set_bool(event, "bPlayerOnly", false);
    w.set_float(event, "ReTriggerDelay", 0.f);
    const int32_t any = 0;
    std::memcpy(event->props + Builder::prop(event, "MaxTriggerCount")->offset, &any, sizeof any);
    Builder::add_object(ride.seq, "SequenceObjects", event);
    CHECK(f.world->kismet()->adopt_sequence(ride.seq, &err));
    w.begin_play();
    auto* pawn = b.make("Engine.Pawn", nullptr, "Walker");  // without a game, the script of a pawn that begins removes it
    CHECK(pawn);
    if (!pawn) return;
    const auto times = [&] {
        int32_t n = 0;
        std::memcpy(&n, event->props + Builder::prop(event, "TriggerCount")->offset, sizeof n);
        return n;
    };
    const auto stand = [&](Object* on) { pawn_set_slide_base(w, pawn, on, {0, 0, 1}); };
    CHECK_EQ(times(), 0);
    stand(plank);
    CHECK_EQ(times(), 1);
    stand(plank);  // the same base again says nothing
    CHECK_EQ(times(), 1);
    update_actor_base(w, crate, plank);  // a crate is no pawn
    CHECK_EQ(times(), 1);
    stand(nullptr);
    CHECK_EQ(times(), 2);  // the last pawn left: the other output of the same event
    stand(plank);
    CHECK_EQ(times(), 3);
    w.set_vec(plank, "Velocity", {0, 0, 5});
    stand(nullptr);
    stand(plank);  // a plank that already moves does not start again
    CHECK_EQ(times(), 4);
    CHECK(w.event_errors().empty());
}

TEST(matinee_me_mover_carries_what_joined_and_leaves_what_left) {
    const auto* root = configured_dir("ME_CAMPAIGN_PLAIN");
    if (!root) { amrtest::skip("set ME_CAMPAIGN_PLAIN to unpacked game data"); return; }
    for (const bool slow : {true, false}) {
        base_list_slow = slow;
        Fixture f;
        std::string err;
        for (auto name : {"Core", "Engine"}) {
            auto package = Package::load_file(std::string(root) + "/" + name + ".upk", &err);
            if (!package) throw std::runtime_error(err);
            f.lk.add_package(std::move(package));
        }
        if (!f.load({})) { CHECK(false); return; }
        RetailMovement retail;
        register_kismet_natives(*f.vm, *f.world);  // the instance that World reports to
        auto b = f.builder();
        auto& w = *f.world;
        auto* lift = b.make("Engine.InterpActor", nullptr, "Lift");
        auto* off = b.make("Engine.InterpActor", nullptr, "Off");
        auto* on = b.make("Engine.InterpActor", nullptr, "On");
        CHECK(lift && off && on);
        MeNativeState session;
        f.vm->me_state = &session;
        struct Leave { Vm& vm; ~Leave() { vm.me_state = nullptr; } } leave{*f.vm};
        if (!lift || !off || !on) return;
        w.adopt_streamed_level(nullptr, {lift, off, on});
        const auto attach = [&](Object* a, Object* base) {
            w.set_bool(a, "bHardAttach", true);
            w.set_bool(a, "bBlockActors", false);
            w.set_object(a, "Base", base);
        };
        attach(off, lift);
        attach(on, nullptr);
        auto ride = make_rig(f, "Actor");
        bind_actor(f, ride, lift);
        Builder::vector_curve(ride.track, "PosTrack", {{0.f, {0, 0, 0}}, {1.f, {0, 0, 100}}});
        CHECK(f.world->kismet()->adopt_sequence(ride.seq, &err));
        CHECK(f.world->kismet()->activate_input(ride.interp, 0));
        f.world->kismet()->tick(.25f);
        CHECK(near(w.get_vec(off, "Location").z, 25.f) && near(w.get_vec(on, "Location").z, 0.f));
        w.set_object(off, "Base", nullptr);
        w.set_object(on, "Base", lift);
        auto* gone = w.spawn(on->cls, nullptr, Name{}, {}, {}, nullptr, &err);
        auto* late = w.spawn(on->cls, nullptr, Name{}, {}, {}, nullptr, &err);
        CHECK(gone && late);
        if (!gone || !late) return;
        attach(gone, lift);
        attach(late, lift);
        w.set_bool(gone, "bNoDelete", false);
        CHECK(w.destroy(gone));
        f.world->kismet()->tick(.25f);
        CHECK(near(w.get_vec(off, "Location").z, 25.f));
        CHECK(near(w.get_vec(on, "Location").z, 50.f) && near(w.get_vec(late, "Location").z, 50.f));
        w.set_object(on, "Base", off);  // away and back within one tick
        w.set_object(on, "Base", lift);
        w.set_object(late, "Base", off);
        f.world->kismet()->tick(.25f);
        CHECK(near(w.get_vec(on, "Location").z, 75.f) && near(w.get_vec(late, "Location").z, 50.f));
        CHECK(near(w.get_vec(off, "Location").z, 25.f));
    }
    base_list_slow = false;
}

namespace {
void script_life(Vm& vm, Object* actor, float value) {
    const auto* prop = actor->cls->find_prop(names().make("LifeSpan"));
    CHECK(prop && prop->pk == PropKind::Float);
    if (!prop || prop->pk != PropKind::Float) return;
    uint8_t code[7 + Linker::kScriptPtrSize] = {EX_Let, EX_InstanceVariable};
    std::memcpy(code + 2, &prop->id, sizeof prop->id);
    code[2 + Linker::kScriptPtrSize] = EX_FloatConst;
    std::memcpy(code + 3 + Linker::kScriptPtrSize, &value, sizeof value);
    Frame frame;
    frame.object = actor;
    frame.code = code;
    frame.code_size = sizeof code;
    vm.step(frame, actor, nullptr);
    CHECK_EQ(frame.ip, frame.code_size);
    CHECK_EQ(vm.world->get_float(actor, "LifeSpan"), value);
}
}

// An idle actor leaves the actor loop. Each store that gives it work must bring
// it back at its place, in the tick where the full loop would have seen it.
TEST(world_sleeping_actor_wakes_with_every_store) {
    const auto* root = configured_dir("ME_CAMPAIGN_PLAIN");
    if (!root) { amrtest::skip("set ME_CAMPAIGN_PLAIN to unpacked game data"); return; }
    std::vector<float> seen[2];
    for (const bool slow : {true, false}) {
        awake_slow = slow;
        struct Restore { ~Restore() { awake_slow = false; } } restore;
        auto& log = seen[slow];
        Fixture f;
        std::string err;
        for (auto name : {"Core", "Engine"}) {
            auto package = Package::load_file(std::string(root) + "/" + name + ".upk", &err);
            if (!package) throw std::runtime_error(err);
            f.lk.add_package(std::move(package));
        }
        if (!f.load({})) { CHECK(false); return; }
        auto& world = *f.world;
        world.filter_static_ticks(true);
        auto* cls = f.lk.find_class("Engine.InterpActor");
        static Object *early, *late;
        static std::vector<Object*> doomed;
        std::vector<Object*> cast;
        for (int i = 0; i < 5; ++i) cast.push_back(world.spawn(cls, nullptr, {}, {}, {}, nullptr, nullptr));
        for (auto* a : cast) {
            CHECK(a);
            if (!a) return;
            world.set_bool(a, "bNoDelete", false);
        }
        early = cast[0], late = cast[4];
        const auto tick = [&] {
            world.tick(.125f);
            for (auto* a : cast) log.push_back(world.is_live(a) ? world.get_float(a, "LifeSpan") : -1.f);
        };
        const auto asleep = [&](Object* a) { return (a->lifetime & kAsleep) != 0; };
        tick();
        for (auto* a : cast) CHECK_EQ(asleep(a), !slow);
        world.set_float(cast[1], "LifeSpan", .25f);
        script_life(*f.vm, cast[2], .5f);
        CHECK(!asleep(cast[1]) && !asleep(cast[2]));
        tick();
        tick();  // the first one has left
        CHECK(!world.is_live(cast[1]) && world.is_live(cast[2]));
        // The script event of a timer gives an actor that is still to come a LifeSpan, and one that has passed.
        CHECK(f.vm->register_native("Engine.Actor.ForceUpdateComponents", [](Vm& vm, Frame& frame, Object*, uint8_t*) {
            vm.get_bool(frame);
            vm.get_bool(frame);
            vm.finish(frame);
            if (doomed.empty()) for (auto* a : {early, late}) script_life(vm, a, 4.f);
            for (auto* a : doomed) CHECK(vm.world->destroy(a));
            doomed.clear();
        }));
        const auto timer = names().make("ForceUpdateComponents");
        world.set_timer(cast[3], .2f, true, timer, cast[3]);
        CHECK(!asleep(cast[3]));
        tick();
        log.push_back(world.timer_count(cast[3], timer, cast[3]));
        CHECK(log.back() == .125f);
        tick();
        CHECK(world.get_float(early, "LifeSpan") == 4.f && world.get_float(late, "LifeSpan") == 3.875f);
        world.clear_timer(cast[3], timer, cast[3]);
        tick();  // removes the row
        tick();
        CHECK_EQ(asleep(cast[3]), !slow);
        f.vm->state_of(cast[3]);  // who asks for the frame may give it code to run
        CHECK(!asleep(cast[3]));
        // The same event takes away one sleeping and one waking actor whose turn is still to come.
        Object* last[3];
        for (auto*& a : last) {
            a = world.spawn(cls, nullptr, {}, {}, {}, nullptr, nullptr);
            CHECK(a);
            if (!a) return;
            world.set_bool(a, "bNoDelete", false);
            cast.push_back(a);
        }
        tick();
        CHECK_EQ(asleep(last[0]), !slow);
        world.set_float(last[1], "LifeSpan", 4.f);
        world.set_float(last[2], "LifeSpan", 4.f);
        doomed = {last[0], last[1]};
        world.set_timer(cast[3], .1f, false, timer, cast[3]);
        tick();
        CHECK(doomed.empty() && !world.is_live(last[0]) && !world.is_live(last[1]));
        CHECK(world.get_float(last[2], "LifeSpan") == 3.875f);
        world.set_float(late, "LifeSpan", 1.f);
        CHECK(world.destroy(early));
        auto* more = world.spawn(cls, nullptr, {}, {}, {}, nullptr, nullptr);
        CHECK(more);
        if (!more) return;
        cast.push_back(more);
        world.set_float(more, "LifeSpan", .25f);
        for (int i = 0; i < 4; ++i) tick();
    }
    CHECK(seen[0] == seen[1]);
    CHECK(!seen[0].empty());
}

// The same forms with the packages of the game, where an operand has four bytes and the operators exist.
TEST(watched_fields_of_the_game_hear_every_store) {
    const auto* root = configured_dir("ME_CAMPAIGN_PLAIN");
    if (!root) { amrtest::skip("set ME_CAMPAIGN_PLAIN to unpacked game data"); return; }
    Fixture f;
    std::string err;
    for (auto name : {"Core", "Engine"}) {
        auto package = Package::load_file(std::string(root) + "/" + name + ".upk", &err);
        if (!package) throw std::runtime_error(err);
        f.lk.add_package(std::move(package));
    }
    if (!f.load({})) { CHECK(false); return; }
    auto& world = *f.world;
    world.filter_static_ticks(true);
    auto* actor = world.spawn(f.lk.find_class("Engine.InterpActor"), nullptr, {}, {}, {}, nullptr, nullptr);
    CHECK(actor);
    if (!actor) return;
    const auto at = [&](const char* name) { return actor->cls->find_prop(names().make(name)); };
    CHECK_EQ(amrtest::watched_fields_are_scalars(f.lk), 8u);
    CHECK(f.lk.natives_by_index().count(184));
    amrtest::StoreForms forms{*f.vm, world, actor, f.lk.find_function(actor->cls, names().make("PostBeginPlay"))};
    CHECK_EQ(forms.width, 4);
    forms.floats(at("LifeSpan"));
    forms.bools(at("bStatic"));
    forms.bools(at("bCollideActors"));
    forms.bools(at("bWorldGeometry"));
    forms.bools(at("bBlockActors"));
    forms.bools(at("bProjTarget"));
    forms.objects(at("CollisionComponent"));
    forms.unwatched(at("NetPriority"), at("bRouteBeginPlayEvenIfStatic"));
    forms.stops_sweeps(at("bCollideWorld"), at("bRouteBeginPlayEvenIfStatic"));
}

// The touch check looks at the flags of the actors again only after a store into
// one of them. Touch checks of every kind of store, against a scan of all actors.
TEST(touch_check_of_the_game_hears_every_store) {
    const auto* root = configured_dir("ME_CAMPAIGN_PLAIN");
    if (!root) { amrtest::skip("set ME_CAMPAIGN_PLAIN to unpacked game data"); return; }
    Fixture f;
    std::string err;
    for (auto name : {"Core", "Engine"}) {
        auto package = Package::load_file(std::string(root) + "/" + name + ".upk", &err);
        if (!package) throw std::runtime_error(err);
        f.lk.add_package(std::move(package));
    }
    if (!f.load({})) { CHECK(false); return; }
    auto& w = *f.world;
    actor_collision_reset();
    actor_collision_bind(f.lk);
    w.configure_touch_broadphase(TouchBroadphaseMode::On);
    auto* pawn = w.spawn(f.lk.find_class("Engine.Scout"), nullptr, {}, {}, {}, nullptr, nullptr);
    auto* other = w.spawn(f.lk.find_class("Engine.Trigger"), nullptr, {}, {}, {}, nullptr, nullptr);
    CHECK(pawn && other);
    if (!pawn || !other) return;
    auto* cylinder = w.get_object(other, "CollisionComponent");
    CHECK(cylinder);
    w.set_bool(pawn, "bCollideActors", true);
    w.set_bool(other, "bCollideActors", false);
    w.set_bool(other, "bWorldGeometry", false);
    const auto touches = [&] {
        tick_actor_collision(w, pawn);
        const auto now = actor_contacts(w, pawn).touching;
        return std::find(now.begin(), now.end(), other) != now.end();
    };
    CHECK(!touches());
    CHECK(!touches());
    const auto at = [&](const char* name) { return other->cls->find_prop(names().make(name)); };
    amrtest::StoreForms forms{*f.vm, w, other, f.lk.find_function(other->cls, names().make("PostBeginPlay"))};
    const auto let = [&](const char* name, bool on) {
        forms.t(EX_LetBool).t(EX_BoolVariable).instance(at(name)).t(on ? EX_True : EX_False);
        auto fn = forms.function();
        uint8_t parms[64]{};
        f.vm->call(other, fn.get(), parms);
    };
    for (const bool engine : {false, true}) {
        const auto set = [&](const char* name, bool on) {
            if (engine) w.set_bool(other, name, on);
            else let(name, on);
        };
        set("bCollideActors", true);
        CHECK(touches());
        set("bWorldGeometry", true);
        CHECK(!touches());
        set("bWorldGeometry", false);
        CHECK(touches());
        set("bCollideActors", false);
        CHECK(!touches());
    }
    // No component and no size of its own: nothing to touch until it gets one.
    w.set_bool(other, "bCollideActors", true);
    CHECK(touches());
    for (const char* name : {"CollisionCylinder", "CylinderComponent"})
        if (at(name)) w.set_object(other, name, nullptr);
    w.set_object(other, "CollisionComponent", nullptr);
    CHECK(!touches());
    w.set_object(other, "CollisionComponent", cylinder);
    CHECK(touches());
    // A checkpoint puts the fields back without a store that anyone sees.
    const auto* flag = at("bCollideActors");
    w.set_bool(other, "bCollideActors", false);
    CHECK(!touches());
    bool_set(flag, other->props + flag->offset, true);
    w.restore_checkpoint_clock(7, 1.);
    CHECK(touches());
    w.set_bool(other, "bCollideActors", false);
    CHECK(!touches());

    // An actor that joins the list is watched from then on. Nobody reports a move.
    auto* late = w.spawn(f.lk.find_class("Engine.Trigger"), nullptr, {}, {9000.f, 0.f, 0.f}, {}, nullptr, nullptr);
    CHECK(late);
    if (!late) return;
    CHECK(!touches());
    w.set_vec(late, "Location", {});
    CHECK(!touches());
    const auto now = actor_contacts(w, pawn).touching;
    CHECK(std::find(now.begin(), now.end(), late) != now.end());

    // A function that borrows the flag reports it before it stores. A check in between must not settle it.
    auto* lend = f.lk.find_function(other->cls, names().make("PlayerCanSeeMe"));
    CHECK(lend);
    if (!lend) return;
    static World* world;
    static Object* walker;
    world = &w, walker = pawn;
    CHECK(f.vm->register_native("Engine.Actor.PlayerCanSeeMe", [](Vm& vm, Frame& frame, Object*, uint8_t*) {
        uint32_t unused = 0;
        Property* lent = nullptr;
        auto* out = vm.get_ref(frame, reinterpret_cast<uint8_t*>(&unused), &lent);
        vm.finish(frame);
        CHECK(lent != nullptr);
        tick_actor_collision(*world, walker);
        if (lent) bool_set(lent, out, true);
    }));
    forms.t(EX_FinalFunction).object(lend).t(EX_BoolVariable).instance(flag).t(EX_EndFunctionParms);
    auto fn = forms.function();
    uint8_t parms[64]{};
    f.vm->call(other, fn.get(), parms);
    CHECK(w.get_bool(other, "bCollideActors"));
    CHECK(touches());
    actor_collision_reset();
}

// A sweep trusts the last look at the movers while mover_mark stays.
// Each way to move a door, or to switch it off, must change it.
TEST(mover_mark_hears_every_way_to_move_a_door) {
    const auto* root = configured_dir("ME_CAMPAIGN_PLAIN");
    if (!root) { amrtest::skip("set ME_CAMPAIGN_PLAIN to unpacked game data"); return; }
    Fixture f;
    std::string err;
    for (auto name : {"Core", "Engine"}) {
        auto package = Package::load_file(std::string(root) + "/" + name + ".upk", &err);
        if (!package) throw std::runtime_error(err);
        f.lk.add_package(std::move(package));
    }
    if (!f.load({})) { CHECK(false); return; }
    auto b = f.builder();
    auto& w = *f.world;
    auto* door = w.spawn(f.lk.find_class("Engine.InterpActor"), nullptr, {}, {}, {}, nullptr, nullptr);
    CHECK(door);
    if (!door) return;
    auto* mesh = w.get_object(door, "StaticMeshComponent");
    CHECK(mesh);
    if (!mesh) return;
    register_engine_actor_natives(*f.vm, w);
    CHECK_EQ(mover_mark, uint64_t(0));  // no tick runs
    const auto changes = [&](const char* way, bool want, auto&& store) {
        const MoverMarkScope tick;
        const uint64_t before = mover_mark;
        CHECK(before != 0);
        store();
        if ((mover_mark != before) != want) {
            std::printf("    %s: the mark %s\n", way, want ? "stayed" : "changed");
            CHECK(false);
        }
    };
    const auto hears = [&](const char* way, auto&& store) { changes(way, true, store); };
    // A plain actor stays unheard, or every step of a pawn would change the mark.
    auto* other = w.spawn(f.lk.find_class("Engine.Trigger"), nullptr, {}, {}, {}, nullptr, nullptr);
    CHECK(other);
    if (!other) return;
    changes("actor that is no mover", false, [&] { w.set_vec(other, "Location", {1, 0, 0}); });
    changes("flag of an actor that is no mover", false, [&] { w.set_bool(other, "bCollideActors", true); });

    // The setters of the engine, with the place of the field known and not known.
    const std::string location = "Location", turned = "Rotation";
    for (int i = 0; i < 3; ++i) {
        hears("set_vec", [&] { w.set_vec(door, "Location", {float(i), 2, 3}); });
        hears("set_vec of a buffer", [&] { w.set_vec(door, location.c_str(), {float(i), 4, 3}); });
        hears("set_rot", [&] { w.set_rot(door, "Rotation", {0, i, 0}); });
        hears("set_rot of a buffer", [&] { w.set_rot(door, turned.c_str(), {i, 0, 0}); });
        hears("set_float", [&] { w.set_float(door, "DrawScale", 1.f + float(i)); });
        hears("set_bool", [&] { w.set_bool(door, "bCollideActors", !w.get_bool(door, "bCollideActors")); });
        hears("set_vec of the component", [&] { w.set_vec(mesh, "Translation", {float(i), 0, 0}); });
        hears("set_object", [&] { w.set_object(door, "CollisionComponent", mesh); });
    }

    // Script, in both interpreters.
    amrtest::StoreForms forms{*f.vm, w, door, f.lk.find_function(door->cls, names().make("PostBeginPlay"))};
    const auto at = [&](const Object* o, const char* name) {
        const auto* p = o->cls->find_prop(names().make(name));
        if (!p) throw std::runtime_error(std::string("no field ") + name);
        return p;
    };
    const auto script = [&](const char* way, bool want = true) {
        auto fn = forms.function();
        for (const auto mode : {VmCode::Original, VmCode::Decoded}) {
            f.vm->configure_code(mode);
            for (int i = 0; i < 20; ++i) {
                // From another place each time: the engine does not store what is there already.
                w.set_vec(door, "Location", {0, 0, float(i)});
                w.set_rot(door, "Rotation", {0, 100 + i, 0});
                w.set_bool(door, "bCollideActors", false);
                changes(way, want, [&] {
                    uint8_t parms[64]{};
                    try { f.vm->call(door, fn.get(), parms); }
                    catch (const VmError& e) { throw std::runtime_error(std::string(way) + ": " + e.message); }
                });
            }
            CHECK_EQ(fn->decoded.script != nullptr, mode == VmCode::Decoded);
        }
        f.vm->configure_code(VmCode::Original);
    };
    const auto vector = [&](float x, float y, float z) {
        const Vec3 v{x, y, z};
        forms.t(EX_VectorConst).bytes(&v, sizeof v);
    };
    const auto call = [&](const char* name) -> amrtest::StoreForms& {
        auto* fn = f.lk.find_function(door->cls, names().make(name));
        if (!fn) throw std::runtime_error(std::string("no function ") + name);
        return forms.t(EX_FinalFunction).object(fn);
    };
    forms.t(EX_Let).instance(at(door, "Location")); vector(7, 8, 9); script("assignment of a vector");
    forms.t(EX_Let).instance(at(door, "Rotation")).t(EX_DefaultVariable).object(at(door, "Rotation"));
    script("assignment of a rotator");
    forms.t(EX_Let).instance(at(door, "DrawScale")).number(2.f); script("assignment of a number");
    forms.t(EX_Let).through_self(at(door, "DrawScale")).number(2.f); script("assignment through a context");
    forms.t(EX_LetBool).t(EX_BoolVariable).instance(at(door, "bCollideWorld")).t(EX_True); script("plain flag", false);
    forms.t(EX_LetBool).t(EX_BoolVariable).instance(at(door, "bCollideActors")).t(EX_True); script("watched flag");
    const auto part = [&](const char* field, const char* name) {
        const auto* p = at(door, field);
        const auto* type = static_cast<const Struct*>(p->ref);
        const Property* member = nullptr;
        for (const auto* q : type->own_props) if (names().str(q->name) == name) member = q;
        CHECK(member != nullptr);
        forms.t(EX_StructMember).object(member).object(type).t(0).t(1).instance(p);
    };
    forms.t(EX_Let); part("PrePivot", "Z"); forms.number(5.f); script("one part of a vector");
    forms.t(EX_Let); part("Rotation", "Yaw"); forms.t(EX_IntOne); script("one part of a rotator");
    // The functions of the engine that move an actor, and one that only answers.
    call("SetLocation"); vector(1, 2, 3); forms.t(EX_EndFunctionParms); script("SetLocation");
    call("Move"); vector(1, 0, 0); forms.t(EX_EndFunctionParms); script("Move");
    call("SetRotation").t(EX_DefaultVariable).object(at(door, "Rotation")).t(EX_EndFunctionParms); script("SetRotation");
    call("SetCollision").t(EX_True).t(EX_False).t(EX_EndFunctionParms); script("SetCollision");
    call("SetPhysics").t(EX_ByteConst).t(0).t(EX_EndFunctionParms); script("SetPhysics", false);
    forms.t(EX_Let).instance(at(door, "NetPriority")).number(2.f); script("any other field of the door", false);

    // A function has the address of a field: nothing is kept until the tick ends.
    {
        const MoverMarkScope tick;
        f.vm->lent(door, at(door, "Location"));
        CHECK_EQ(mover_mark, uint64_t(0));
        w.set_vec(door, "Location", {});
        CHECK_EQ(mover_mark, uint64_t(0));
    }

    // Matinee, and the action of a sequence that starts it.
    auto rig = make_rig(f, "Actor");
    CHECK(rig.interp && rig.track);
    if (!rig.interp || !rig.track) return;
    bind_actor(f, rig, door);
    Builder::vector_curve(rig.track, "PosTrack", {{0.f, {0, 0, 0}}, {1.f, {100, 0, 0}}});
    Builder::vector_curve(rig.track, "EulerTrack", {{0.f, {0, 0, 0}}, {1.f, {0, 0, 90}}});
    CHECK(f.kismet->adopt_sequence(rig.seq, &err));
    CHECK(f.kismet->activate_input(rig.interp, 0));
    for (int i = 0; i < 3; ++i) hears("Matinee", [&] { f.kismet->tick(.1f); });
    CHECK_EQ(mover_mark, uint64_t(0));
    // Switched off, no mark is ever given.
    struct Restore { bool slow = mover_mark_slow; ~Restore() { mover_mark_slow = slow; } } restore;
    mover_mark_slow = true;
    const MoverMarkScope tick;
    CHECK_EQ(mover_mark, uint64_t(0));
}

// The door of a cabin opens while the cabin goes up and turns. Its track starts from
// a place on the cabin (0x00e51ad0, 0x00e3ca00) and it keeps the place it reaches (0x00f04761).
TEST(matinee_me_door_opens_on_a_moving_cabin_and_stays_open) {
    const auto* root = configured_dir("ME_CAMPAIGN_PLAIN");
    if (!root) { amrtest::skip("set ME_CAMPAIGN_PLAIN to unpacked game data"); return; }
    Fixture f;
    std::string err;
    for (auto name : {"Core", "Engine"}) {
        auto package = Package::load_file(std::string(root) + "/" + name + ".upk", &err);
        if (!package) throw std::runtime_error(err);
        f.lk.add_package(std::move(package));
    }
    if (!f.load({})) { CHECK(false); return; }
    RetailMovement retail;
    auto b = f.builder();
    auto& w = *f.world;
    auto* cabin = b.make("Engine.InterpActor", nullptr, "Cabin");
    auto* door = b.make("Engine.InterpActor", nullptr, "Door");
    CHECK(cabin && door);
    if (!cabin || !door) return;
    w.adopt_streamed_level(nullptr, {cabin, door});
    w.set_vec(cabin, "Location", {50, 0, 0});
    w.set_vec(door, "Location", {60, 0, 5});
    w.set_vec(door, "RelativeLocation", {10, 0, 5});
    w.set_bool(door, "bHardAttach", true);
    w.set_bool(door, "bBlockActors", false);
    w.set_object(door, "Base", cabin);
    Builder::add_object(cabin, "Attached", door);
    auto ride = make_rig(f, "Actor"), open = make_rig(f, "Actor");
    bind_actor(f, ride, cabin);
    bind_actor(f, open, door);
    Builder::vector_curve(ride.track, "PosTrack", {{0.f, {50, 0, 0}}, {1.f, {50, 0, 100}}});
    Builder::vector_curve(ride.track, "EulerTrack", {{0.f, {0, 0, 0}}, {1.f, {0, 0, 90}}});
    Builder::set_byte(open.track, "MoveFrame", 1);  // IMF_RelativeToInitial
    Builder::vector_curve(open.track, "PosTrack", {{0.f, {0, 0, 0}}, {1.f, {0, 20, 0}}});
    CHECK(f.kismet->adopt_sequence(ride.seq, &err) && f.kismet->adopt_sequence(open.seq, &err));
    CHECK(f.kismet->activate_input(open.interp, 0));
    f.kismet->tick(.25f);
    CHECK(near(w.get_vec(door, "Location").y, 5.f));
    CHECK(near(w.get_vec(door, "RelativeLocation").y, 5.f));
    CHECK(f.kismet->activate_input(ride.interp, 0));
    f.kismet->tick(.75f);
    f.kismet->tick(.25f);
    f.kismet->tick(.25f);
    // Open, and a quarter turn with the cabin: (10, 20, 5) on it is (-20, 10, 5) in the world.
    const auto at = w.get_vec(door, "Location"), from = w.get_vec(cabin, "Location");
    CHECK(near(from.z, 100.f) && w.get_rot(cabin, "Rotation").yaw == 16384);
    CHECK(near(at.x - from.x, -20.f, .01f) && near(at.y - from.y, 10.f, .01f) && near(at.z - from.z, 5.f, .01f));
    const auto place = w.get_vec(door, "RelativeLocation");
    CHECK(near(place.x, 10.f, .01f) && near(place.y, 20.f, .01f) && near(place.z, 5.f, .01f));
}


// Play, Reverse, Stop, Pause and Change Dir of Mirror's Edge act from where the action is (0x00e52070, 0x00e522e0,
// 0x00e51d70, 0x00e51dd0), and the place of the end chooses the output (0x00e44f80).
TEST(matinee_me_inputs_go_on_from_the_present_position) {
    Fixture f;
    std::string err;
    if (!load_retail(f)) return;
    auto b = f.builder();
    auto& w = *f.world;
    auto& k = *f.kismet;
    auto* door = b.make("Engine.InterpActor", nullptr, "Door");
    CHECK(door);
    if (!door) return;
    w.adopt_streamed_level(nullptr, {door});
    w.set_vec(door, "Location", {100, 0, 0});
    auto rig = make_rig(f, "Actor");
    bind_actor(f, rig, door);
    Builder::set_byte(rig.track, "MoveFrame", 1);  // IMF_RelativeToInitial
    Builder::vector_curve(rig.track, "PosTrack", {{0.f, {0, 0, 0}}, {1.f, {80, 0, 0}}});
    CHECK(k.adopt_sequence(rig.seq, &err));
    enum { Play, Reverse, Stop, Pause, Turn };
    const auto* m = k.matinee();
    const auto x = [&] { return w.get_vec(door, "Location").x - 100.f; };
    const auto give = [&](int input, float dt) { CHECK(k.activate_input(rig.interp, input)); k.tick(dt); };
    const auto on = [&] { return w.get_bool(rig.interp, "bActive"); };

    give(Play, .25f);
    CHECK(near(x(), 20.f));
    give(Stop, .25f);  // the door stays, the action ends with the next update and sends nothing
    CHECK(near(x(), 20.f) && on());
    k.tick(.25f);
    CHECK(near(x(), 20.f) && !on());
    CHECK_EQ(m->completions() + m->reversals(), 0);
    give(Play, .25f);  // no bRewindOnPlay: it goes on
    CHECK(near(x(), 40.f));
    give(Reverse, .125f);  // from here, not from the end
    CHECK(near(x(), 30.f));
    give(Play, .125f);  // a Play during a Reverse turns it forward
    CHECK(near(x(), 40.f));
    give(Pause, .25f);
    k.tick(.25f);
    CHECK(near(x(), 40.f) && on());
    give(Pause, .125f);
    CHECK(near(x(), 50.f));
    give(Pause, .25f);
    give(Turn, .125f);  // turns and clears the pause
    CHECK(near(x(), 40.f));
    give(Turn, .75f);
    CHECK(near(x(), 80.f));
    k.tick(.1f);
    CHECK(!on());
    CHECK_EQ(m->completions(), 1);
    give(Play, .25f);  // already at the end
    k.tick(.1f);
    CHECK(near(x(), 80.f) && !on());
    CHECK_EQ(m->completions(), 2);
    give(Turn, .25f);  // on an action that sleeps the first update turns it once more: forward
    k.tick(.1f);
    CHECK(near(x(), 80.f) && !on());
    CHECK_EQ(m->completions(), 3);
    give(Reverse, .5f);
    CHECK(near(x(), 40.f));
    k.tick(.75f);
    k.tick(.1f);
    CHECK(near(x(), 0.f) && !on());
    CHECK_EQ(m->reversals(), 1);
    give(Pause, .1f);  // nothing to pause; it wakes up without its scene (0x00e520e0) and ends without an output
    k.tick(.1f);
    CHECK(!on());
    CHECK_EQ(m->reversals(), 1);

    w.set_bool(rig.interp, "bRewindOnPlay", true);
    give(Play, .5f);
    give(Play, .125f);  // plays already: bRewindOnPlay alone does not count
    CHECK(near(x(), 50.f));
    w.set_bool(rig.interp, "bRewindIfAlreadyPlaying", true);
    give(Play, .25f);
    CHECK(near(x(), 20.f));
    w.set_bool(rig.interp, "bNoResetOnRewind", true);
    give(Play, .25f);  // from where the door stands
    CHECK(near(x(), 40.f));
    give(Stop, .1f);
    k.tick(.1f);
    CHECK(!on());
    w.set_bool(rig.interp, "bForceStartPos", true);
    w.set_float(rig.interp, "ForceStartPosition", .5f);
    give(Play, 0.f);
    CHECK_EQ(w.get_float(rig.interp, "Position"), 0.f);  // forced, then rewound by the second reading of the input
    give(Stop, .1f);
    k.tick(.1f);
    w.set_bool(rig.interp, "bRewindIfAlreadyPlaying", false);
    give(Play, .125f);
    CHECK_EQ(w.get_float(rig.interp, "Position"), .625f);

    // Reset leaves its Stop on the link: read by the next update, over with the one after.
    Builder::input(rig.interp, Stop, "Stop");
    const auto pin = apt::property(rig.interp, "InputLinks").element(Stop).field("bHasImpulse");
    CHECK(pin.property && pin.data);
    if (!pin.property || !pin.data) return;
    bool_set(pin.property, const_cast<uint8_t*>(pin.data), true);
    k.tick(.1f);
    CHECK(on());
    k.tick(.1f);
    CHECK(!on());
}

// 0x00e41f70: a key on the new position waits for the next update, one at the very end does not.
TEST(matinee_me_event_keys_fire_once_on_every_way) {
    // key, last, now, length, reverse, jump, forwards, backwards, jumping
    CHECK(matinee_event_due(0.f, 0.f, .1f, 1.f, false, false, true, false, false));
    CHECK(!matinee_event_due(.1f, 0.f, .1f, 1.f, false, false, true, false, false));
    CHECK(matinee_event_due(.1f, .1f, .2f, 1.f, false, false, true, false, false));
    CHECK(matinee_event_due(1.f, .9f, 1.f, 1.f, false, false, true, false, false));
    CHECK(!matinee_event_due(.5f, 0.f, .9f, 1.f, false, true, true, true, false));
    CHECK(matinee_event_due(.5f, 0.f, .9f, 1.f, false, true, false, false, true));
    CHECK(!matinee_event_due(0.f, 1.f, 0.f, 1.f, false, true, true, true, true));
    CHECK(matinee_event_due(1.f, 1.f, .9f, 1.f, true, false, true, true, false));
    CHECK(!matinee_event_due(.9f, 1.f, .9f, 1.f, true, false, true, true, false));
    CHECK(matinee_event_due(0.f, .1f, 0.f, 1.f, true, false, false, true, false));
    CHECK(!matinee_event_due(0.f, .1f, 0.f, 1.f, true, false, true, false, false));
}

TEST(matinee_completed_dispatches_set_physics_before_pawn_tick) {
    if (skip_if_no_data()) return;
    Fixture f;
    CHECK(f.load({"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse", "AliceGame"}));
    if (!f.ok) return;
    World& world = *f.world;
    Builder b = f.builder();
    Rig rig = make_rig(f, "Actor");
    Object* action = b.make("Engine.SeqAct_SetPhysics", rig.seq, "StartWalking");
    Object* target = b.make("Engine.SeqVar_Object", rig.seq, "SpawnedPawn");
    Object* controller = b.make("Engine.Controller", nullptr, "PhysicsActionController");
    Object* pawn = world.spawn(f.lk.find_class("AliceGame.AliceGameDoomGeneralPawn"),
                               nullptr, {}, {}, {}, nullptr, nullptr);
    CHECK(rig.interp && action && target && controller && pawn);
    if (!rig.interp || !action || !target || !controller || !pawn) return;

    Builder::add_object(rig.seq, "SequenceObjects", action);
    Builder::add_object(rig.seq, "SequenceObjects", target);
    Builder::set_float(rig.data, "InterpLength", 0.015625f);
    Builder::output(rig.interp, 0, "Completed", action);
    Builder::input(action, 0, "In");
    Builder::variable(action, 0, "Target", target);
    world.set_object(target, "ObjValue", pawn);
    world.set_byte(action, "newPhysics", PHYS_Walking);
    world.set_byte(pawn, "Physics", PHYS_None);
    world.set_byte(pawn, "RemoteRole", 2);
    world.set_bool(pawn, "bUpdateSimulatedPosition", false);
    CHECK(get_bool(action, "bCallHandler"));
    bind_actor(f, rig, pawn);

    register_engine_actor_natives(*f.vm, world);
    register_kismet_natives(*f.vm, world);
    Kismet* kismet = world.kismet();
    CHECK(kismet && kismet->adopt_sequence(rig.seq, nullptr));
    if (!kismet) return;
    CHECK(kismet->activate_input(rig.interp, 0));
    world.tick(0.03125f);
    CHECK_EQ(kismet->frame(), 1);
    CHECK_EQ(kismet->matinee()->completions(), 1);
    CHECK_EQ(get_byte(pawn, "Physics"), PHYS_None);
    CHECK_EQ(get_int(action, "ActivateCount"), 0);

    world.set_vec(pawn, "Velocity", {0.f, 0.f, 42.f});
    world.tick(0.03125f);
    CHECK_EQ(kismet->frame(), 2);
    CHECK_EQ(get_int(action, "ActivateCount"), 1);
    CHECK(get_bool(pawn, "bUpdateSimulatedPosition"));  // Cooked Actor.OnSetPhysics side effect.
    CHECK_EQ(get_byte(pawn, "Physics"), PHYS_Walking);
    CHECK_EQ(world.get_vec(pawn, "Velocity").z, 0.f);  // Same frame's walking physics ran.

    world.set_bool(action, "bCallHandler", false);
    world.set_byte(action, "newPhysics", PHYS_None);
    CHECK(kismet->activate_input(action, 0));
    CHECK_EQ(get_byte(pawn, "Physics"), PHYS_Walking);

    world.set_bool(action, "bCallHandler", true);
    world.set_object(target, "ObjValue", controller);
    world.set_object(controller, "Pawn", pawn);
    world.set_byte(controller, "Physics", PHYS_Walking);
    CHECK(kismet->activate_input(action, 0));
    CHECK_EQ(get_byte(controller, "Physics"), PHYS_Walking);
    CHECK_EQ(get_byte(pawn, "Physics"), PHYS_None);  // Controller forwards to its pawn.
    CHECK(world.event_errors().empty());
}

// SeqAct_ToggleHidden calls the target's OnToggleHidden, which reads the
// impulse input: 0 Hide, 1 UnHide. The cooked spawner links its target as
// "Target", and a controller target forwards to its pawn.
TEST(kismet_toggle_hidden_uses_the_handler_and_the_input) {
    if (skip_if_no_data()) return;
    Fixture f;
    CHECK(f.load({"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse", "AliceGame"}));
    if (!f.ok) return;
    World& world = *f.world;
    Builder b = f.builder();
    Rig rig = make_rig(f, "Actor");
    Object* action = b.make("Engine.SeqAct_ToggleHidden", rig.seq, "ShowSpawned");
    Object* target = b.make("Engine.SeqVar_Object", rig.seq, "SpawnedPawn");
    Object* controller = b.make("Engine.Controller", nullptr, "HiddenActionController");
    Object* pawn = world.spawn(f.lk.find_class("AliceGame.AliceGameDoomGeneralPawn"),
                               nullptr, {}, {}, {}, nullptr, nullptr);
    CHECK(action && target && controller && pawn);
    if (!action || !target || !controller || !pawn) return;
    Builder::add_object(rig.seq, "SequenceObjects", action);
    Builder::add_object(rig.seq, "SequenceObjects", target);
    Builder::input(action, 0, "Hide");
    Builder::input(action, 1, "UnHide");
    Builder::variable(action, 0, "Target", target);
    world.set_object(target, "ObjValue", pawn);
    CHECK(get_bool(action, "bCallHandler"));

    register_engine_actor_natives(*f.vm, world);
    register_kismet_natives(*f.vm, world);
    Kismet* kismet = world.kismet();
    CHECK(kismet && kismet->adopt_sequence(rig.seq, nullptr));
    if (!kismet) return;
    world.set_bool(pawn, "bHidden", true);
    CHECK(kismet->activate_input(action, 1));
    CHECK(!get_bool(pawn, "bHidden"));
    CHECK(kismet->activate_input(action, 1));
    CHECK(!get_bool(pawn, "bHidden"));  // UnHide is not a toggle.
    CHECK(kismet->activate_input(action, 0));
    CHECK(get_bool(pawn, "bHidden"));

    world.set_object(target, "ObjValue", controller);
    world.set_object(controller, "Pawn", pawn);
    CHECK(kismet->activate_input(action, 1));
    CHECK(!get_bool(pawn, "bHidden"));  // Controller.OnToggleHidden forwards to its pawn.
    CHECK(world.event_errors().empty());
}

TEST(matinee_relative_move_uses_the_initial_frame) {
    if (skip_if_no_data()) return;
    Fixture f;
    if (!f.load(kEnginePackages)) return;
    Builder b = f.builder();
    Rig r = make_rig(f, "Actor");
    CHECK(r.interp && r.track);
    if (!r.interp || !r.track) return;
    Object* actor = b.make("Engine.InterpActor", nullptr, "RelativeActor");
    CHECK(actor != nullptr);
    if (!actor) return;
    f.world->set_vec(actor, "Location", Vec3{100.f, 200.f, 300.f});
    f.world->set_rot(actor, "Rotation", Rot3{0, 16384, 0});  // 90 degrees yaw
    bind_actor(f, r, actor);
    Builder::set_byte(r.track, "MoveFrame", 1);  // IMF_RelativeToInitial
    std::vector<Builder::Point> pos(2);
    pos[0].t = 0.f; pos[0].v[0] = 10.f; pos[0].mode = 0;
    pos[1].t = 1.f; pos[1].v[0] = 30.f; pos[1].mode = 0;
    Builder::vector_curve(r.track, "PosTrack", pos);
    std::string err;
    CHECK(f.kismet->adopt_sequence(r.seq, &err));
    CHECK(f.kismet->activate_input(r.interp, 0));
    f.kismet->tick(0.f);
    const Vec3 loc = f.world->get_vec(actor, "Location");
    CHECK(near(loc.x, 100.f, 0.5f));
    CHECK(near(loc.y, 200.f, 0.5f));
    CHECK(near(loc.z, 300.f, 0.5f));
    f.kismet->tick(0.5f);
    const Vec3 moved = f.world->get_vec(actor, "Location");
    CHECK(near(moved.x, 100.f, 0.5f));
    CHECK(near(moved.y, 210.f, 0.5f));
    CHECK(near(moved.z, 300.f, 0.5f));
}

TEST(matinee_relative_move_rebases_nonzero_position_and_rotation) {
    if (skip_if_no_data()) return;
    Fixture f;
    if (!f.load(kEnginePackages)) return;
    Builder b = f.builder();
    Rig r = make_rig(f, "Actor");
    Object* actor = b.make("Engine.InterpActor", nullptr, "RebasedActor");
    CHECK(r.interp && r.track && actor);
    if (!r.interp || !r.track || !actor) return;
    f.world->set_vec(actor, "Location", Vec3{100.f, 200.f, 300.f});
    f.world->set_rot(actor, "Rotation", Rot3{0, 16384, 0});
    bind_actor(f, r, actor);
    Builder::set_byte(r.track, "MoveFrame", 1);
    std::vector<Builder::Point> pos(2), euler(2);
    pos[0].v[0] = 1000.f;
    pos[0].v[1] = -2000.f;
    pos[0].v[2] = -3000.f;
    pos[1] = pos[0];
    pos[1].t = 1.f;
    pos[1].v[0] = 1040.f;
    euler[0].v[2] = -90.f;
    euler[1].t = 1.f;  // 90-degree yaw change from the first key
    Builder::vector_curve(r.track, "PosTrack", pos);
    Builder::vector_curve(r.track, "EulerTrack", euler);
    CHECK(f.kismet->adopt_sequence(r.seq, nullptr));
    CHECK(f.kismet->activate_input(r.interp, 0));
    f.kismet->tick(0.f);
    const Vec3 origin = f.world->get_vec(actor, "Location");
    CHECK(near(origin.x, 100.f, 0.01f));
    CHECK(near(origin.y, 200.f, 0.01f));
    CHECK(near(origin.z, 300.f, 0.01f));
    CHECK_EQ(f.world->get_rot(actor, "Rotation").yaw, 16384);
    f.kismet->tick(0.5f);
    const Vec3 middle = f.world->get_vec(actor, "Location");
    CHECK(near(middle.x, 80.f, 0.1f));
    CHECK(near(middle.y, 200.f, 0.1f));
    CHECK(near(middle.z, 300.f, 0.1f));
    CHECK(near(float(f.world->get_rot(actor, "Rotation").yaw), 24576.f, 2.f));
}

// The PC makes an instance of a group for each of its actors (0x00e4f688): all of them move.
TEST(matinee_me_every_actor_of_a_group_moves) {
    Fixture f;
    if (!load_retail(f)) return;
    Rig r = make_rig(f, "Actor");
    Object* first = f.builder().make("Engine.InterpActor", nullptr, "First");
    Object* second = f.builder().make("Engine.InterpActor", nullptr, "Second");
    CHECK(r.interp && r.track && first && second);
    if (!r.interp || !r.track || !first || !second) return;
    f.world->set_vec(second, "Location", Vec3{0.f, 500.f, 0.f});
    Builder::variable(r.interp, 1, "Actor", first);
    Builder::variable(r.interp, 2, "Actor", second);
    Builder::set_byte(r.track, "MoveFrame", 1);  // IMF_RelativeToInitial
    std::vector<Builder::Point> pos(2), euler(2);
    pos[1].t = euler[1].t = 1.f;
    pos[1].v[0] = 40.f;
    Builder::vector_curve(r.track, "PosTrack", pos);
    Builder::vector_curve(r.track, "EulerTrack", euler);
    CHECK(f.kismet->adopt_sequence(r.seq, nullptr));
    CHECK(f.kismet->activate_input(r.interp, 0));
    f.kismet->tick(0.5f);
    CHECK(near(f.world->get_vec(first, "Location").x, 20.f));
    CHECK(near(f.world->get_vec(second, "Location").x, 20.f));
    CHECK(near(f.world->get_vec(second, "Location").y, 500.f));
}

// The PC (0x00e41080): a track with bUseQuatInterpolation turns the short way between two keys, without their curve.
TEST(matinee_me_quaternion_track_turns_the_short_way) {
    Fixture f;
    if (!load_retail(f)) return;
    Rig r = make_rig(f, "Actor");
    Object* actor = f.builder().make("Engine.InterpActor", nullptr, "TurningActor");
    CHECK(r.interp && r.track && actor);
    if (!r.interp || !r.track || !actor) return;
    bind_actor(f, r, actor);
    std::vector<Builder::Point> pos(2), euler(2);
    pos[1].t = euler[1].t = 1.f;
    euler[1].v[2] = -270.f;
    Builder::vector_curve(r.track, "PosTrack", pos);
    Builder::vector_curve(r.track, "EulerTrack", euler);
    Builder::set_bool(r.track, "bUseQuatInterpolation", true);
    CHECK(f.kismet->adopt_sequence(r.seq, nullptr));
    CHECK(f.kismet->activate_input(r.interp, 0));
    f.kismet->tick(0.5f);
    CHECK(near(float(f.world->get_rot(actor, "Rotation").yaw), 8192.f, 4.f));  // 45 degrees, not -135
}

// The PC (0x00e413c5) turns the start by the key, with matrices. The fans of the air conditioners lie on their side:
// their yaw is a turn around their own axle, which must stay where it is.
TEST(matinee_me_relative_turn_keeps_the_axle_of_a_tilted_fan) {
    Fixture f;
    if (!load_retail(f)) return;
    Rig r = make_rig(f, "Actor");
    Object* fan = f.builder().make("Engine.InterpActor", nullptr, "TiltedFan");
    CHECK(r.interp && r.track && fan);
    if (!r.interp || !r.track || !fan) return;
    const Rot3 start{-15360, 0, 16392};
    f.world->set_rot(fan, "Rotation", start);
    bind_actor(f, r, fan);
    Builder::set_byte(r.track, "MoveFrame", 1);  // IMF_RelativeToInitial
    std::vector<Builder::Point> pos(2), euler(2);
    pos[1].t = euler[1].t = 1.f;
    euler[1].v[2] = -360.f;
    Builder::vector_curve(r.track, "PosTrack", pos);
    Builder::vector_curve(r.track, "EulerTrack", euler);
    CHECK(f.kismet->adopt_sequence(r.seq, nullptr));
    CHECK(f.kismet->activate_input(r.interp, 0));
    float x0[3], y0[3], axle[3], x[3], y[3], z[3];
    rot_axes(start.pitch, start.yaw, start.roll, x0, y0, axle);
    f.kismet->tick(0.f);
    for (int i = 1; i < 4; ++i) {
        f.kismet->tick(0.25f);
        const Rot3 now = f.world->get_rot(fan, "Rotation");
        rot_axes(now.pitch, now.yaw, now.roll, x, y, z);
        const float s = i == 1 ? -1.f : i == 2 ? 0.f : 1.f, c = i == 2 ? -1.f : 0.f;  // -90, -180, -270 degrees
        for (int k = 0; k < 3; ++k) {
            CHECK(near(z[k], axle[k], 2e-3f));
            CHECK(near(x[k], c * x0[k] + s * y0[k], 2e-3f));
        }
    }
}

// The PC (0x00e4163f) aims a camera from the place that it has before the move of this tick.
TEST(matinee_me_camera_looks_at_its_group_from_where_it_stood) {
    Fixture f;
    if (!load_retail(f)) return;
    Builder b = f.builder();
    Rig r = make_rig(f, "Actor");
    Object* camera = b.make("Engine.CameraActor", nullptr, "Camera");
    Object* target = b.make("Engine.InterpActor", nullptr, "Target");
    Object* group = b.make("Engine.InterpGroup", r.data, "TargetGroup");
    CHECK(r.interp && r.track && camera && target && group);
    if (!r.interp || !r.track || !camera || !target || !group) return;
    Builder::set_name(group, "GroupName", "Target");
    Builder::add_object(r.data, "InterpGroups", group);
    f.world->set_vec(target, "Location", Vec3{0.f, 100.f, 0.f});
    bind_actor(f, r, camera);
    Builder::variable(r.interp, 2, "Target", target);
    std::vector<Builder::Point> pos(2), euler(2);
    pos[1].t = euler[1].t = 1.f;
    pos[1].v[0] = 400.f;
    Builder::vector_curve(r.track, "PosTrack", pos);
    Builder::vector_curve(r.track, "EulerTrack", euler);
    Builder::set_byte(r.track, "RotMode", 1);  // IMR_LookAtGroup
    Builder::set_name(r.track, "LookAtGroupName", "Target");
    CHECK(f.kismet->adopt_sequence(r.seq, nullptr));
    CHECK(f.kismet->activate_input(r.interp, 0));
    f.kismet->tick(0.f);
    CHECK(near(float(f.world->get_rot(camera, "Rotation").yaw), 16384.f, 2.f));
    f.kismet->tick(0.25f);  // from (0, 0, 0), and the camera goes to (100, 0, 0)
    CHECK(near(f.world->get_vec(camera, "Location").x, 100.f));
    CHECK(near(float(f.world->get_rot(camera, "Rotation").yaw), 16384.f, 2.f));
    f.kismet->tick(0.25f);
    CHECK(near(float(f.world->get_rot(camera, "Rotation").yaw), 24576.f, 2.f));  // from (100, 0, 0)
}

// Each search among the keys goes on from the one before it. It has to find what a search from the first key finds:
// for times that go on, go back or jump, for keys out of order or at one time, and after another array.
TEST(matinee_keys_go_on_from_the_last_search) {
    uint32_t dice = 7;
    const auto roll = [&](uint32_t n) { return ((dice = dice * 1664525u + 1013904223u) >> 8) % n; };
    int went_on = 0, back = 0;
    for (int round = 0; round < 400; ++round) {
        std::vector<float> keys[2];
        for (auto& k : keys) {
            const int n = 1 + int(roll(9));  // often as many keys in both arrays
            float at = 0.f;
            for (int i = 0; i < n; ++i) k.push_back(at += .5f * float(roll(4)));
            if (round % 3 == 0) std::swap(k[roll(uint32_t(n))], k[roll(uint32_t(n))]);
        }
        for (const bool curve : {true, false}) {
            MatineeKeyPlace place;
            float time = 0.f;
            for (int step = 0; step < 60; ++step) {
                const auto& k = keys[step / 7 % 2];
                const uint32_t how = roll(8);
                const float before = time;
                time = how == 0 ? .25f * float(roll(60)) : how == 1 ? time - .5f : how == 2 ? k[roll(uint32_t(k.size()))] : time + .25f * float(roll(3));
                if (how == 3 && roll(6) == 0) time = std::nanf("");
                const int32_t n = int32_t(k.size());
                const auto at = [&](int32_t i) { return k[size_t(i)]; };
                int32_t from_first = 0;
                if (time <= k[0]) from_first = -1;
                else if (curve && time >= k.back()) from_first = n - 1;
                else while (from_first + 1 < n && (curve ? k[size_t(from_first) + 1] <= time : !(time < k[size_t(from_first) + 1]))) ++from_first;
                went_on += place.keys == k.data() && place.passed > 0 && time >= place.latest;
                back += time < before;
                CHECK_EQ(place.find(k.data(), n, time, curve, at), from_first);
                if (std::isnan(time)) time = 0.f;
            }
        }
    }
    CHECK(went_on > 1000);
    CHECK(back > 1000);
}

// A turn that is kept gives every bit of one that is made again, also when either end changes, or by whole turns only.
TEST(matinee_kept_turn_gives_the_same_bits) {
    const Rot3 ends[] = {{0, 0, 0}, {0, 0x8000, 0}, {0, -0x8000, 0}, {0, 0x18000, 0}, {0x10000, 0, 0}, {5, 3, -2},
                         {0x2000, 0x7000, 0x1234}, {-0x3000, 0x9000, 0x4000}};
    MatineeTurn kept;
    uint32_t dice = 3;
    int a = 0, b = 1;
    for (int step = 0; step < 4000; ++step) {
        dice = dice * 1664525u + 1013904223u;
        if (step % 5 == 0) (step % 10 ? a : b) = int(dice >> 10 & 7);
        const float alpha = float(dice >> 12 & 1023) / 1023.f;
        const Rot3 now = matinee_turn_between(kept, ends[a], ends[b], alpha), again = matinee_turn_between(ends[a], ends[b], alpha);
        CHECK_EQ(now.pitch, again.pitch);
        CHECK_EQ(now.yaw, again.yaw);
        CHECK_EQ(now.roll, again.roll);
    }
}

TEST(matinee_float_property_track) {
    if (skip_if_no_data()) return;
    Fixture f;
    if (!f.load(kEnginePackages)) return;
    Builder b = f.builder();
    Rig r = make_rig(f, "Actor");
    CHECK(r.interp && r.track);
    if (!r.interp || !r.track) return;
    Object* actor = b.make("Engine.InterpActor", nullptr, "ScaledActor");
    CHECK(actor != nullptr);
    if (!actor) return;
    bind_actor(f, r, actor);
    Object* prop_track = b.make("Engine.InterpTrackFloatProp", r.group, "ScaleTrack");
    CHECK(prop_track != nullptr);
    if (!prop_track) return;
    Builder::set_name(prop_track, "PropertyName", "DrawScale");
    Builder::float_curve(prop_track, "FloatTrack", {{0.f, 1.f}, {1.f, 3.f}});
    // Replace the move track with the property track (make_rig added one).
    Property* tp = Builder::prop(r.group, "InterpTracks");
    auto* arr = reinterpret_cast<ScriptArray*>(r.group->props + tp->offset);
    array_resize(*arr, 1, prop_element_stride(prop_inner(tp)));
    std::memcpy(arr->data, &prop_track, sizeof prop_track);
    std::string err;
    CHECK(f.kismet->adopt_sequence(r.seq, &err));
    CHECK(f.kismet->activate_input(r.interp, 0));
    for (int i = 0; i < 5; ++i) f.kismet->tick(0.1f);
    CHECK(near(get_float(actor, "DrawScale"), 2.f, 0.01f));
    for (int i = 0; i < 5; ++i) f.kismet->tick(0.1f);
    CHECK(near(get_float(actor, "DrawScale"), 3.f, 0.01f));
}

// A track is a store of the engine like any other.
TEST(matinee_property_track_reports_a_watched_field) {
    const auto* root = configured_dir("ME_CAMPAIGN_PLAIN");
    if (!root) { amrtest::skip("set ME_CAMPAIGN_PLAIN to unpacked game data"); return; }
    Fixture f;
    std::string load_error;
    for (auto name : {"Core", "Engine"}) {
        auto package = Package::load_file(std::string(root) + "/" + name + ".upk", &load_error);
        if (!package) throw std::runtime_error(load_error);
        f.lk.add_package(std::move(package));
    }
    if (!f.load({})) { CHECK(false); return; }
    Builder b = f.builder();
    Rig r = make_rig(f, "Actor");
    CHECK(r.interp && r.track);
    if (!r.interp || !r.track) return;
    Object* actor = b.make("Engine.InterpActor", nullptr, "ShortLived");
    Object* track = b.make("Engine.InterpTrackFloatProp", r.group, "LifeTrack");
    CHECK(actor && track);
    if (!actor || !track) return;
    bind_actor(f, r, actor);
    Builder::set_name(track, "PropertyName", "LifeSpan");
    Builder::float_curve(track, "FloatTrack", {{0.f, 1.f}, {1.f, 3.f}});
    Property* tp = Builder::prop(r.group, "InterpTracks");
    auto* arr = reinterpret_cast<ScriptArray*>(r.group->props + tp->offset);
    array_resize(*arr, 1, prop_element_stride(prop_inner(tp)));
    std::memcpy(arr->data, &track, sizeof track);
    std::string err;
    CHECK(f.kismet->adopt_sequence(r.seq, &err));
    CHECK(f.kismet->activate_input(r.interp, 0));
    for (int i = 0; i < 5; ++i) {
        const size_t before = f.world->watched_stores();
        actor->lifetime |= kAsleep;
        f.kismet->tick(0.1f);
        CHECK(f.world->watched_stores() > before && !(actor->lifetime & kAsleep));
    }
    CHECK(near(get_float(actor, "LifeSpan"), 2.f, 0.01f));
}

// The bound curve metadata must not freeze the keys: a script write to a key
// value, or to the bound bDisableTrack flag, has to change the next tick.
TEST(matinee_bound_track_reads_values_changed_between_ticks) {
    if (skip_if_no_data()) return;
    Fixture f;
    if (!f.load(kEnginePackages)) return;
    Builder b = f.builder();
    Rig r = make_rig(f, "Actor");
    CHECK(r.interp && r.track);
    if (!r.interp || !r.track) return;
    Object* actor = b.make("Engine.InterpActor", nullptr, "MutatedActor");
    CHECK(actor != nullptr);
    if (!actor) return;
    bind_actor(f, r, actor);
    Object* prop_track = b.make("Engine.InterpTrackFloatProp", r.group, "ScaleTrack");
    CHECK(prop_track != nullptr);
    if (!prop_track) return;
    Builder::set_name(prop_track, "PropertyName", "DrawScale");
    Builder::float_curve(prop_track, "FloatTrack", {{0.f, 1.f}, {1.f, 3.f}});
    Property* tp = Builder::prop(r.group, "InterpTracks");
    auto* arr = reinterpret_cast<ScriptArray*>(r.group->props + tp->offset);
    array_resize(*arr, 1, prop_element_stride(prop_inner(tp)));
    std::memcpy(arr->data, &prop_track, sizeof prop_track);
    std::string err;
    CHECK(f.kismet->adopt_sequence(r.seq, &err));
    CHECK(f.kismet->activate_input(r.interp, 0));
    for (int i = 0; i < 5; ++i) f.kismet->tick(0.1f);  // position 0.5
    CHECK(near(get_float(actor, "DrawScale"), 2.f, 0.01f));

    // Script-equivalent write to the second key's OutVal between ticks; the
    // bound Point/OutVal metadata must still read the live value.
    Property* sp = Builder::prop(prop_track, "FloatTrack");
    Struct* cs = prop_struct_type(sp);
    Property* ap = cs ? cs->find_prop(names().make("Points")) : nullptr;
    Property* inner = ap ? prop_inner(ap) : nullptr;
    Struct* ps = inner ? prop_struct_type(inner) : nullptr;
    const int32_t es = inner ? prop_element_stride(inner) : 0;
    Property* out = ps ? ps->find_prop(names().make("OutVal")) : nullptr;
    CHECK(sp && ap && out && es > 0);
    if (!sp || !ap || !out || es <= 0) return;
    auto* points = reinterpret_cast<ScriptArray*>(prop_track->props + sp->offset + ap->offset);
    const float five = 5.f;
    std::memcpy(static_cast<uint8_t*>(points->data) + size_t(es) + out->offset, &five, 4);
    for (int i = 0; i < 2; ++i) f.kismet->tick(0.1f);  // position 0.7
    CHECK(near(get_float(actor, "DrawScale"), 3.8f, 0.02f));

    // Script-equivalent bDisableTrack write between ticks: the track stops.
    Builder::set_bool(prop_track, "bDisableTrack", true);
    for (int i = 0; i < 2; ++i) f.kismet->tick(0.1f);  // position 0.9, track skipped
    CHECK(near(get_float(actor, "DrawScale"), 3.8f, 0.02f));
    Builder::set_bool(prop_track, "bDisableTrack", false);
    for (int i = 0; i < 2; ++i) f.kismet->tick(0.1f);  // position 1.0
    CHECK(near(get_float(actor, "DrawScale"), 5.f, 0.02f));
}

TEST(matinee_event_track_fires_own_named_output) {
    if (skip_if_no_data()) return;
    Fixture f;
    if (!f.load(kEnginePackages)) return;
    Builder b = f.builder();
    Rig r = make_rig(f, "Actor");
    CHECK(r.interp && r.track);
    if (!r.interp || !r.track) return;
    Object* after = b.make("Engine.SeqAct_SetBool", r.seq, "AfterEvent");
    Object* value = b.make("Engine.SeqVar_Bool", r.seq, "EventBool");
    CHECK(after && value);
    if (!after || !value) return;
    Builder::set_bool(after, "DefaultValue", true);
    Builder::output(r.interp, 2, "MatineeTestEvent", after);
    Builder::variable(after, 0, "Target", value);
    Builder::add_object(r.seq, "SequenceObjects", after);
    Builder::add_object(r.seq, "SequenceObjects", value);
    Object* ev_track = b.make("Engine.InterpTrackEvent", r.group, "EventTrack");
    CHECK(ev_track != nullptr);
    if (!ev_track) return;
    Builder::event_key(ev_track, 0.25f, "MatineeTestEvent");
    Builder::set_bool(ev_track, "bFireEventsWhenForwards", true);
    Property* tp = Builder::prop(r.group, "InterpTracks");
    auto* arr = reinterpret_cast<ScriptArray*>(r.group->props + tp->offset);
    array_resize(*arr, 1, prop_element_stride(prop_inner(tp)));
    std::memcpy(arr->data, &ev_track, sizeof ev_track);
    std::string err;
    CHECK(f.kismet->adopt_sequence(r.seq, &err));
    CHECK(f.kismet->activate_input(r.interp, 0));
    for (int i = 0; i < 3; ++i) f.kismet->tick(0.1f);
    CHECK(get_int(value, "bValue") == 0);
    for (int i = 0; i < 3; ++i) f.kismet->tick(0.1f);
    CHECK(get_int(value, "bValue") == 1);
    CHECK(f.matinee()->matinee_events() >= 1);
}

namespace {
// Run the same Matinee and Kismet code, including reflected nested arrays
// and named output dispatch, on machines without any retail packages.
bool load_event_engine(Fixture& f, bool synthetic = false) {
    if (!synthetic && data_available()) return f.load(kEnginePackages);
    amrtest::Pkg e;
    const auto object = e.imp("Core", "Class", "Object");
    const auto objects = e.add_prop(0, "ObjectRef", e.objp);
    auto array_of = [&](const char* name, int32_t type) {
        return amrtest::PropSpec{name, e.arrp, 0, e.add_prop(0, name, e.structp, 0, type)};
    };
    const auto link = e.add_named_struct("SeqOpOutputInputLink",
        {{"LinkedOp", e.objp}, {"InputLinkIdx", e.intp}});
    const auto output = e.add_named_struct("SeqOpOutputLink",
        {{"LinkDesc", e.strp}, {"bHasImpulse", e.boolp}, {"bDisabled", e.boolp},
         array_of("Links", link)});
    const auto variable = e.add_named_struct("SeqVarLink",
        {{"LinkDesc", e.strp}, {"LinkedVariables", e.arrp, 0, objects}});
    const auto key = e.add_named_struct("EventTrackKey", {{"Time", e.floatp}, {"EventName", e.namep}});
    const auto seq_obj = e.add_class("SequenceObject", object, {{"ParentSequence", e.objp}}, {});
    const auto op = e.add_class("SequenceOp", seq_obj,
        {{"bActive", e.boolp}, {"ActivateCount", e.intp}, array_of("OutputLinks", output),
         array_of("VariableLinks", variable)}, {});
    const auto action = e.add_class("SequenceAction", op, {}, {});
    const auto latent = e.add_class("SeqAct_Latent", action, {}, {});
    const auto event = e.add_class("SequenceEvent", op, {{"TriggerCount", e.intp}}, {});
    const auto var = e.add_class("SequenceVariable", seq_obj, {}, {});
    e.add_class("Sequence", op, {{"SequenceObjects", e.arrp, 0, objects}}, {});
    e.add_class("SeqEvent_RemoteEvent", event, {{"EventName", e.namep}}, {});
    e.add_class("SeqVar_Bool", var, {{"bValue", e.intp}}, {});
    e.add_class("SeqAct_SetBool", action, {{"DefaultValue", e.boolp}}, {});
    const auto interp = e.add_class("SeqAct_Interp", latent,
        {{"Position", e.floatp}, {"PlayRate", e.floatp}, {"bLooping", e.boolp},
         {"bIsPlaying", e.boolp}, {"bPaused", e.boolp}, {"bReversePlayback", e.boolp}}, {});
    e.add_class("InterpData", var, {{"InterpLength", e.floatp}, {"InterpGroups", e.arrp, 0, objects}}, {});
    const auto group = e.add_class("InterpGroup", object,
        {{"GroupName", e.namep}, {"InterpTracks", e.arrp, 0, objects},
         {"GroupAnimSets", e.arrp, 0, objects}}, {});
    e.add_class("AnimSet", object, {{"Sequences", e.arrp, 0, objects}}, {});
    e.add_class("AnimSequence", object, {{"SequenceName", e.namep}}, {});
    e.add_class("InterpGroupDirector", group, {}, {});
    const auto cut = e.add_named_struct("DirectorTrackCut",
        {{"Time", e.floatp}, {"TargetCamGroup", e.namep}});
    e.add_class("InterpTrackDirector", object,
        {array_of("CutTrack", cut), {"bDisableTrack", e.boolp}}, {});
    const auto vec = e.add_named_struct("Vector", {{"X", e.floatp}, {"Y", e.floatp}, {"Z", e.floatp}});
    const auto actor = e.add_class("Actor", object,
        {{"Location", e.structp, 0, vec}, {"bDeleteMe", e.boolp}, {"bHidden", e.boolp}}, {});
    e.add_class("CameraActor", actor, {}, {});
    const auto skeletal = e.add_class("SkeletalMeshActor", actor, {{"SkeletalMeshComponent", e.objp}}, {});
    e.add_class("SkeletalMeshActorMAT", skeletal, {}, {});
    e.add_class("TdPedSkeletalMeshActor", skeletal, {}, {});
    e.add_class("SeqVar_Object", var, {{"ObjValue", e.objp}}, {});
    e.add_class("SkeletalMeshComponent", object,
        {{"SkeletalMesh", e.objp}, {"Materials", e.arrp, 0, objects}}, {});
    e.add_class("InterpTrackMove", object, {}, {});
    e.add_class("InterpTrackEvent", object,
        {array_of("EventTrack", key), {"bFireEventsWhenForwards", e.boolp},
         {"bFireEventsWhenBackwards", e.boolp}, {"bFireEventsWhenJumpingForwards", e.boolp}}, {});
    if (synthetic) {
        const auto visibility = e.add_named_struct("VisibilityKey", {{"Time", e.floatp}, {"Action", e.bytep}});
        const auto track = e.add_class("InterpTrackVisibility", object, {array_of("VisibilityTrack", visibility)}, {});
        const auto anim = e.add_named_struct("AnimKey", {{"AnimSeqName", e.namep}});
        e.add_class("InterpTrackAnimControl", object, {array_of("AnimSeqs", anim)}, {});
        // Stable export paths for checkpoint lookup and level discovery.
        auto add_export = [&](int32_t cls, const char* name) {
            const auto idx = e.new_export(cls, 0, name);
            auto& data = e.b.body(idx);
            data.i32(0);
            e.b.put_name(data, "None");
            return idx;
        };
        add_export(track, "SharedVisibility");
        add_export(interp, "CastAction");
        add_export(skeletal, "CastActor");
        const auto mesh_class = e.add_class("SkeletalMesh", object, {}, {});
        const auto mesh = add_export(mesh_class, "CastMesh");
        // A little-endian v536 tagged property and one-bone native bind pose
        // after the synthetic v690 shell's tag terminator.
        auto& body = e.b.body(mesh);
        auto word = [&](uint32_t v) {
            for (int k = 0; k < 32; k += 8) body.u8(uint8_t(v >> k));
        };
        auto fname = [&](const char* n) { word(e.b.name(n)); word(0); };
        fname("Version"); fname("IntProperty"); word(4); word(0); word(1); fname("None");
        word(1); // UV sets
        for (int i = 0; i < 7; ++i) word(0); // bounds
        word(1); word(0); // one material
        for (int i = 0; i < 6; ++i) word(0); // origin and rotation
        word(1); fname("Root"); word(0);
        word(0); word(0); word(0); word(0x3f800000); // identity quaternion
        for (int i = 0; i < 6; ++i) word(0); // translation, children, parent, flags
        word(1); // depth
    }
    auto engine = Package::load("Engine", e.b.build(), nullptr);
    if (!engine || !f.load({}, std::move(engine))) return false;
    CHECK(f.lk.errors().empty());
    CHECK_EQ(f.inst.failures, 0);
    return true;
}

bool load_cast_engine(Fixture& f) {
    if (!load_event_engine(f, true)) return false;
    // The test builder emits reflection metadata in v690 format. Switch to
    // ME dispatch only after linking and instantiating the synthetic classes.
    auto& summary = const_cast<PackageSummary&>(f.lk.packages().front()->summary());
    summary.version = 536;
    summary.licensee = 43;
    return f.lk.profile() == GameProfile::MirrorsEdge;
}

Object* boundary_event_track(Fixture& f, Rig& r, const std::vector<float>& times,
                             bool backwards = false, const char* link_desc = "BoundaryEvent") {
    Builder b = f.builder();
    Object* track = b.make("Engine.InterpTrackEvent", r.group, "BoundaryTrack");
    CHECK(track);
    if (!track) return nullptr;
    Builder::output(r.interp, 2, link_desc, r.after_completed);
    for (float t : times) Builder::event_key(track, t, "BoundaryEvent");
    Builder::set_bool(track, "bFireEventsWhenForwards", true);
    Builder::set_bool(track, "bFireEventsWhenBackwards", backwards);
    Property* p = Builder::prop(r.group, "InterpTracks");
    CHECK(p);
    if (!p) return nullptr;
    auto* tracks = reinterpret_cast<ScriptArray*>(r.group->props + p->offset);
    array_resize(*tracks, 1, prop_element_stride(prop_inner(p)));
    std::memcpy(tracks->data, &track, sizeof track);
    std::string why;
    CHECK(f.kismet->adopt_sequence(r.seq, &why));
    return track;
}
}

TEST(matinee_counts_one_start_per_playback_regardless_of_group_count) {
    Fixture f;
    CHECK(load_event_engine(f));
    if (!f.ok) return;
    Rig r = make_rig(f, "First");
    auto* second = f.builder().make("Engine.InterpGroup", r.data, "SecondGroup");
    CHECK(r.interp && r.group && r.data && second);
    if (!r.interp || !r.group || !r.data || !second) return;
    Builder::set_name(second, "GroupName", "Second");
    Builder::add_object(r.data, "InterpGroups", second);
    Matinee* m = f.matinee();
    m->activate(r.interp, 0);  // Play starts both groups.
    Vec3 view{12.f, 0.f, 0.f};
    CHECK(m->director_view(view) == Matinee::DirectorView::None);
    CHECK_EQ(view.x, 12.f);
    CHECK_EQ(m->starts(), 1);
    m->activate(r.interp, 3);  // Pause then resume the same playback.
    m->activate(r.interp, 0);
    CHECK_EQ(m->starts(), 1);
    m->stop_input(r.interp);
    m->activate(r.interp, 1);  // Reverse starts both groups, once.
    CHECK_EQ(m->starts(), 2);
}

TEST(matinee_director_selects_live_camera_and_bounds_completion_handoff) {
    Fixture f;
    CHECK(load_event_engine(f));
    if (!f.ok) return;
    Rig r = make_rig(f, "CamA");
    auto b = f.builder();
    auto* a = b.make("Engine.CameraActor", nullptr, "CameraA");
    auto* c = b.make("Engine.CameraActor", nullptr, "CameraB");
    auto* group = b.make("Engine.InterpGroup", r.data, "SecondGroup");
    auto* director = b.make("Engine.InterpGroupDirector", r.data, "Director");
    auto* track = b.make("Engine.InterpTrackDirector", director, "Cuts");
    CHECK(a && c && group && director && track && r.interp);
    if (!a || !c || !group || !director || !track || !r.interp) return;
    Builder::set_name(group, "GroupName", "CamB");
    Builder::set_name(director, "GroupName", "Director");
    Builder::add_object(r.data, "InterpGroups", group);
    Builder::add_object(r.data, "InterpGroups", director);
    Builder::add_object(director, "InterpTracks", track);
    Builder::variable(r.interp, 1, "CamA", a);
    Builder::variable(r.interp, 2, "CamB", c);
    Builder::named_key(track, "CutTrack", "TargetCamGroup", 0.1f, "CamA");
    Builder::named_key(track, "CutTrack", "TargetCamGroup", 0.3f, "Missing");
    Builder::named_key(track, "CutTrack", "TargetCamGroup", 0.5f, "CamB");
    f.world->set_vec(a, "Location", {1.f, 2.f, 3.f});
    f.world->set_vec(c, "Location", {4.f, 5.f, 6.f});
    std::string why;
    CHECK(f.kismet->adopt_sequence(r.seq, &why));
    auto* m = f.matinee();
    using View = Matinee::DirectorView;
    Vec3 view{};
    Object* selected = a;
    m->activate(r.interp, 0);
    CHECK(m->director_view(view, &selected) == View::None); // before the first cut
    CHECK(!selected);
    m->set_position(r.interp, 0.1f, true);
    Matinee::DirectorSample sample;
    CHECK(m->director_view(view, &selected, &sample) == View::Active);
    CHECK(sample.data == r.data);
    CHECK_EQ(sample.position, 0.1f);
    CHECK(selected == a);
    CHECK_EQ(view.x, 1.f);
    m->set_position(r.interp, 0.4f, true);
    CHECK(m->director_view(view, &selected, &sample) == View::None); // unresolved target
    CHECK(!sample.data);
    CHECK_EQ(sample.position, 0.f);
    CHECK(!selected);
    m->set_position(r.interp, 0.5f, true);
    m->activate(r.interp, 3);
    CHECK(m->director_view(view, &selected, &sample) == View::Active);
    CHECK(sample.data == r.data);
    CHECK_EQ(sample.position, 0.5f);
    CHECK(selected == c);
    CHECK_EQ(view.y, 5.f);
    f.world->set_vec(c, "Location", {7.f, 8.f, 9.f});
    CHECK(m->director_view(view) == View::Active);
    CHECK_EQ(view.z, 9.f);
    Builder::set_bool(track, "bDisableTrack", true);
    CHECK(m->director_view(view) == View::None);
    Builder::set_bool(track, "bDisableTrack", false);
    m->activate(r.interp, 0);
    CHECK(m->update(r.interp, 0.6f));
    m->detach(r.interp);
    CHECK(m->director_view(view, &selected, &sample) == View::Handoff);
    CHECK(sample.data == r.data);
    CHECK(sample.position > 0.5f);
    CHECK(selected == c);
    f.kismet->tick(0.f); // completion output
    CHECK(m->director_view(view) == View::Handoff);
    f.kismet->tick(0.f); // linked action
    CHECK(m->director_view(view) == View::None);
    m->activate(r.interp, 1);
    CHECK(m->director_view(view) == View::Active);
    m->stop_input(r.interp);
    CHECK(m->director_view(view) == View::None); // explicit stop has no handoff
    m->activate(r.interp, 1);
    m->remove_level({track});
    CHECK(m->director_view(view) == View::None);
}

TEST(matinee_live_camera_recovers_replaced_pawn_without_director) {
    Fixture f;
    CHECK(load_event_engine(f));
    if (!f.ok) return;
    auto b = f.builder();
    auto* old = b.make("Engine.Actor", nullptr, "PreviousPawn");
    auto* pawn = b.make("Engine.Actor", nullptr, "NewPawn");
    auto* view = b.make("Engine.CameraActor", nullptr, "ExplicitView");
    CHECK(old && pawn && view);
    if (!old || !pawn || !view) return;
    LiveCameraTarget state;
    auto& w = *f.world;
    CHECK(state.select(w, view, old, pawn, nullptr, false) == view);
    Builder::set_bool(old, "bDeleteMe", true);
    CHECK(!w.is_live(old));
    CHECK(state.select(w, old, view, pawn, nullptr, false) == view);
    CHECK(state.select(w, old, old, pawn, nullptr, false) == pawn);
    CHECK(state.select(w, nullptr, old, nullptr, nullptr, false) == nullptr);
    // A handoff without a preceding cut cannot take over an ordinary camera.
    CHECK(state.select(w, pawn, pawn, pawn, view, true) == pawn);
}

TEST(matinee_live_camera_restores_only_owned_and_surviving_targets) {
    Fixture f;
    CHECK(load_event_engine(f));
    if (!f.ok) return;
    auto b = f.builder();
    auto* pawn = b.make("Engine.Actor", nullptr, "Pawn");
    auto* other = b.make("Engine.Actor", nullptr, "Other");
    auto* a = b.make("Engine.CameraActor", nullptr, "CameraA");
    auto* c = b.make("Engine.CameraActor", nullptr, "CameraB");
    CHECK(pawn && other && a && c);
    if (!pawn || !other || !a || !c) return;
    LiveCameraTarget state;
    auto& w = *f.world;
    CHECK(state.select(w, other, pawn, pawn, a, false) == a);
    CHECK(state.select(w, a, a, pawn, c, false) == c);
    CHECK(state.select(w, c, c, pawn, c, true) == c);
    CHECK(state.select(w, c, c, pawn, nullptr, false) == other);
    // An explicit switch during completion wins over the previous cut.
    CHECK(state.select(w, pawn, pawn, pawn, a, false) == a);
    CHECK(state.select(w, other, pawn, pawn, a, true) == other);
    // A replaced pawn and a level unload both invalidate old references.
    CHECK(state.select(w, other, other, other, a, false) == a);
    Builder::set_bool(other, "bDeleteMe", true);
    CHECK(state.select(w, a, a, pawn, nullptr, false) == pawn);
    Builder::set_bool(other, "bDeleteMe", false);
    CHECK(state.select(w, other, other, pawn, a, false) == a);
    state.clear_references({other});
    CHECK(state.select(w, a, a, pawn, nullptr, false) == pawn);
    CHECK(state.select(w, pawn, pawn, pawn, a, false) == a);
    state.clear_references({a});
    CHECK(state.select(w, nullptr, pawn, pawn, nullptr, false) == pawn);
}

TEST(matinee_event_names_ignore_display_case_on_the_owning_output) {
    Fixture f;
    CHECK(load_event_engine(f));
    if (!f.ok) return;
    Rig r = make_rig(f, "Actor");
    CHECK(boundary_event_track(f, r, {0.f}, false, "boundaryevent"));
    auto* matinee = f.matinee();
    matinee->activate(r.interp, 0);
    matinee->update(r.interp, .1f);
    f.kismet->tick(0.f);
    CHECK_EQ(matinee->matinee_events(), 1);
    CHECK_EQ(get_int(r.after_completed, "ActivateCount"), 1);
    CHECK_EQ(get_int(r.after_reversed, "ActivateCount"), 0);
}

TEST(matinee_zero_event_once_per_start_not_hold_pause_or_seek) {
    Fixture f;
    CHECK(load_event_engine(f));
    if (!f.ok) return;
    Rig r = make_rig(f, "Actor");
    Builder b = f.builder();
    Object* remote = b.make("Engine.SeqEvent_RemoteEvent", r.seq, "SameNameRemote");
    CHECK(remote);
    if (!remote) return;
    Builder::set_name(remote, "EventName", "BoundaryEvent");
    Builder::output(remote, 0, "Out", r.after_reversed);
    Builder::add_object(r.seq, "SequenceObjects", remote);
    CHECK(boundary_event_track(f, r, {0.f}));
    Matinee* m = f.matinee();
    m->activate(r.interp, 0);
    m->update(r.interp, 0.f);
    CHECK_EQ(m->matinee_events(), 0);
    m->update(r.interp, .1f);
    CHECK_EQ(m->matinee_events(), 1);
    f.kismet->tick(0.f);
    CHECK(get_int(r.value, "bValue") != 0);
    CHECK_EQ(get_int(r.after_completed, "ActivateCount"), 1);
    CHECK_EQ(get_int(r.after_reversed, "ActivateCount"), 0);
    CHECK_EQ(get_int(remote, "TriggerCount"), 0);
    m->update(r.interp, .1f);
    m->activate(r.interp, 0); // Already playing without rewind.
    m->activate(r.interp, 3);
    m->update(r.interp, .1f);
    m->activate(r.interp, 0); // Resume must not rearm the start boundary.
    m->update(r.interp, .1f);
    CHECK_EQ(m->matinee_events(), 1);
    m->stop_input(r.interp);
    m->activate(r.interp, 0);
    m->update(r.interp, .1f);
    CHECK_EQ(m->matinee_events(), 2);
    m->set_position(r.interp, .5f, true);
    m->set_position(r.interp, 0.f, true);
    m->update(r.interp, .1f);
    CHECK_EQ(m->matinee_events(), 2);
}

TEST(matinee_reset_does_not_repeat_the_opening_event) {
    Fixture f;
    CHECK(load_event_engine(f));
    if (!f.ok) return;
    Rig r = make_rig(f, "Actor");
    CHECK(boundary_event_track(f, r, {0.f}, true));
    Matinee* m = f.matinee();
    m->activate(r.interp, 0);
    m->update(r.interp, 1.1f);
    CHECK_EQ(m->matinee_events(), 1);
    m->set_position(r.interp, 0.f, false);  // SeqAct_Interp.Reset
    CHECK_EQ(m->matinee_events(), 1);
    m->activate(r.interp, 0);
    m->update(r.interp, .2f);
    CHECK_EQ(m->matinee_events(), 2);
    m->set_position(r.interp, 0.f, false);
    CHECK_EQ(m->matinee_events(), 2);
    m->activate(r.interp, 1);
    m->update(r.interp, 1.1f);
    CHECK_EQ(m->matinee_events(), 3);
}

TEST(matinee_forward_seek_respects_the_authored_event_track_flags) {
    Fixture f;
    CHECK(load_event_engine(f));
    if (!f.ok) return;
    Rig r = make_rig(f, "Actor");
    Object* track = boundary_event_track(f, r, {.25f}, true);
    if (!track) return;
    Matinee* m = f.matinee();
    Builder::set_bool(track, "bFireEventsWhenJumpingForwards", false);
    m->set_position(r.interp, .5f, true);
    CHECK_EQ(m->matinee_events(), 0);

    Builder::set_bool(track, "bFireEventsWhenJumpingForwards", true);
    m->set_position(r.interp, 0.f, true);
    CHECK_EQ(m->matinee_events(), 0);

    Builder::set_bool(track, "bFireEventsWhenForwards", false);
    m->set_position(r.interp, .5f, true);
    CHECK_EQ(m->matinee_events(), 0);
    Builder::set_bool(track, "bFireEventsWhenForwards", true);
    m->set_position(r.interp, 0.f, true);
    m->set_position(r.interp, .5f, true);
    CHECK_EQ(m->matinee_events(), 1);
    f.kismet->tick(0.f);
    CHECK_EQ(get_int(r.after_completed, "ActivateCount"), 1);
}

TEST(matinee_zero_event_repeats_only_on_forward_wrap) {
    Fixture f;
    CHECK(load_event_engine(f));
    if (!f.ok) return;
    Rig r = make_rig(f, "Actor", true);
    CHECK(boundary_event_track(f, r, {0.f}));
    Matinee* m = f.matinee();
    m->activate(r.interp, 0);
    m->update(r.interp, .5f);
    m->update(r.interp, .5f);
    CHECK_EQ(m->matinee_events(), 1);
    m->update(r.interp, .25f);
    CHECK_EQ(m->matinee_events(), 2);
    m->update(r.interp, .1f);
    CHECK_EQ(m->matinee_events(), 2);
}

TEST(matinee_reverse_includes_start_and_arrival_boundaries_once) {
    Fixture f;
    CHECK(load_event_engine(f));
    if (!f.ok) return;
    Rig r = make_rig(f, "Actor");
    CHECK(boundary_event_track(f, r, {0.f, 1.f}, true));
    Matinee* m = f.matinee();
    m->activate(r.interp, 1);
    m->update(r.interp, .5f);
    CHECK_EQ(m->matinee_events(), 1);
    m->update(r.interp, .5f);
    CHECK_EQ(m->matinee_events(), 2);
    m->update(r.interp, .1f);
    CHECK_EQ(m->matinee_events(), 2);
}

TEST(matinee_event_does_not_fire_early_near_upper_boundary) {
    Fixture f;
    CHECK(load_event_engine(f));
    if (!f.ok) return;
    Rig r = make_rig(f, "Actor");
    CHECK(boundary_event_track(f, r, {.25f}));
    Matinee* m = f.matinee();
    m->activate(r.interp, 0);
    m->update(r.interp, .249995f);
    CHECK_EQ(m->matinee_events(), 0);
    m->update(r.interp, .000006f);
    CHECK_EQ(m->matinee_events(), 1);
    m->update(r.interp, .000001f);
    CHECK_EQ(m->matinee_events(), 1);
}

// ---------------------------------------------------------------------------
// Looping, reverse, pause, stop
// ---------------------------------------------------------------------------
TEST(matinee_looping_wraps_without_completion) {
    if (skip_if_no_data()) return;
    Fixture f;
    if (!f.load(kEnginePackages)) return;
    Builder b = f.builder();
    Rig r = make_rig(f, "Actor", true);
    CHECK(r.interp && r.track);
    if (!r.interp || !r.track) return;
    Object* actor = b.make("Engine.InterpActor", nullptr, "LoopActor");
    CHECK(actor != nullptr);
    if (!actor) return;
    bind_actor(f, r, actor);
    std::vector<Builder::Point> pos(2);
    pos[0].t = 0.f; pos[0].v[0] = 0.f; pos[0].mode = 0;
    pos[1].t = 1.f; pos[1].v[0] = 10.f; pos[1].mode = 0;
    Builder::vector_curve(r.track, "PosTrack", pos);
    std::string err;
    CHECK(f.kismet->adopt_sequence(r.seq, &err));
    CHECK(f.kismet->activate_input(r.interp, 0));
    for (int i = 0; i < 15; ++i) f.kismet->tick(0.1f);
    CHECK(get_bool(r.interp, "bIsPlaying"));
    CHECK(get_int(r.value, "bValue") == 0);
    CHECK(near(f.world->get_vec(actor, "Location").x, 5.f, 0.2f));
    CHECK(get_float(r.interp, "Position") < 1.f);
}

// A Kismet restore replaces the matinee plays. A play started after the
// save must not survive the load (Title Continue reuses the process).
TEST(matinee_checkpoint_restore_drops_plays_absent_from_the_save) {
    if (skip_if_no_data()) return;
    Fixture f;
    if (!f.load(kEnginePackages)) return;
    Builder b = f.builder();
    Rig r = make_rig(f, "Actor", true);
    CHECK(r.interp && r.track);
    if (!r.interp || !r.track) return;
    Object* actor = b.make("Engine.InterpActor", nullptr, "RestoreActor");
    CHECK(actor != nullptr);
    if (!actor) return;
    bind_actor(f, r, actor);
    std::vector<Builder::Point> pos(2);
    pos[0].t = 0.f; pos[0].v[0] = 0.f; pos[0].mode = 0;
    pos[1].t = 1.f; pos[1].v[0] = 10.f; pos[1].mode = 0;
    Builder::vector_curve(r.track, "PosTrack", pos);
    std::string err;
    CHECK(f.kismet->adopt_sequence(r.seq, &err));
    const auto saved = f.kismet->checkpoint_capture();
    CHECK(f.kismet->activate_input(r.interp, 0));
    f.kismet->tick(0.1f);
    CHECK_EQ(f.kismet->matinee()->tracked(), size_t(1));
    f.kismet->checkpoint_restore(saved, [&](const std::string& path) { return f.lk.find(path); });
    CHECK_EQ(f.kismet->matinee()->tracked(), size_t(0));
}

TEST(matinee_reverse_fires_reversed) {
    if (skip_if_no_data()) return;
    Fixture f;
    if (!f.load(kEnginePackages)) return;
    Builder b = f.builder();
    Rig r = make_rig(f, "Actor");
    CHECK(r.interp && r.track && r.after_reversed);
    if (!r.interp || !r.track || !r.after_reversed) return;
    Object* actor = b.make("Engine.InterpActor", nullptr, "ReverseActor");
    CHECK(actor != nullptr);
    if (!actor) return;
    bind_actor(f, r, actor);
    std::vector<Builder::Point> pos(2);
    pos[0].t = 0.f; pos[0].v[0] = 0.f; pos[0].mode = 0;
    pos[1].t = 1.f; pos[1].v[0] = 10.f; pos[1].mode = 0;
    Builder::vector_curve(r.track, "PosTrack", pos);
    std::string err;
    CHECK(f.kismet->adopt_sequence(r.seq, &err));
    CHECK(f.kismet->activate_input(r.interp, 1));
    CHECK(near(get_float(r.interp, "Position"), 1.f));
    for (int i = 0; i < 11; ++i) f.kismet->tick(0.1f);
    CHECK(!get_bool(r.interp, "bIsPlaying"));
    CHECK(get_int(r.value, "bValue") != 0);
    CHECK(near(get_float(r.interp, "Position"), 0.f));
    CHECK(near(f.world->get_vec(actor, "Location").x, 0.f, 0.05f));
}

TEST(matinee_pause_and_change_direction) {
    if (skip_if_no_data()) return;
    Fixture f;
    if (!f.load(kEnginePackages)) return;
    Builder b = f.builder();
    Rig r = make_rig(f, "Actor");
    CHECK(r.interp && r.track);
    if (!r.interp || !r.track) return;
    Object* actor = b.make("Engine.InterpActor", nullptr, "PauseActor");
    CHECK(actor != nullptr);
    if (!actor) return;
    bind_actor(f, r, actor);
    std::vector<Builder::Point> pos(2);
    pos[0].t = 0.f; pos[0].v[0] = 0.f; pos[0].mode = 0;
    pos[1].t = 1.f; pos[1].v[0] = 10.f; pos[1].mode = 0;
    Builder::vector_curve(r.track, "PosTrack", pos);
    std::string err;
    CHECK(f.kismet->adopt_sequence(r.seq, &err));
    CHECK(f.kismet->activate_input(r.interp, 0));
    for (int i = 0; i < 3; ++i) f.kismet->tick(0.1f);
    float before = get_float(r.interp, "Position");
    CHECK(before > 0.f);
    CHECK(f.kismet->activate_input(r.interp, 3));  // Pause
    for (int i = 0; i < 3; ++i) f.kismet->tick(0.1f);
    CHECK(near(get_float(r.interp, "Position"), before));
    CHECK(f.kismet->activate_input(r.interp, 0));  // Play resumes, no rewind flag
    for (int i = 0; i < 2; ++i) f.kismet->tick(0.1f);
    CHECK(get_float(r.interp, "Position") > before);
    float resume = get_float(r.interp, "Position");
    CHECK(f.kismet->activate_input(r.interp, 4));  // Change Dir
    f.kismet->tick(0.1f);
    CHECK(get_float(r.interp, "Position") < resume);
}

TEST(matinee_stop_restores_the_saved_transform) {
    if (skip_if_no_data()) return;
    Fixture f;
    if (!f.load(kEnginePackages)) return;
    Builder b = f.builder();
    Rig r = make_rig(f, "Actor");
    CHECK(r.interp && r.track);
    if (!r.interp || !r.track) return;
    Object* actor = b.make("Engine.InterpActor", nullptr, "StopActor");
    CHECK(actor != nullptr);
    if (!actor) return;
    f.world->set_vec(actor, "Location", Vec3{7.f, 8.f, 9.f});
    f.world->set_rot(actor, "Rotation", Rot3{10, 20, 30});
    bind_actor(f, r, actor);
    std::vector<Builder::Point> pos(2);
    pos[0].t = 0.f; pos[0].v[0] = 0.f; pos[0].mode = 0;
    pos[1].t = 1.f; pos[1].v[0] = 100.f; pos[1].mode = 0;
    Builder::vector_curve(r.track, "PosTrack", pos);
    std::string err;
    CHECK(f.kismet->adopt_sequence(r.seq, &err));
    CHECK(f.kismet->activate_input(r.interp, 0));
    for (int i = 0; i < 3; ++i) f.kismet->tick(0.1f);
    CHECK(f.world->get_vec(actor, "Location").x > 7.f);
    CHECK(f.kismet->activate_input(r.interp, 2));  // Stop
    Vec3 loc = f.world->get_vec(actor, "Location");
    Rot3 rot = f.world->get_rot(actor, "Rotation");
    CHECK(near(loc.x, 7.f) && near(loc.y, 8.f) && near(loc.z, 9.f));
    CHECK(rot.pitch == 10 && rot.yaw == 20 && rot.roll == 30);
    CHECK(!get_bool(r.interp, "bIsPlaying"));
}

// ---------------------------------------------------------------------------
// A real Matinee: the Cin_114 opening camera move
// ---------------------------------------------------------------------------
TEST(matinee_real_cinematic_camera_track) {
    if (skip_if_no_data()) return;
    Fixture f;
    if (!f.load({"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse", "AliceGame",
                 "Chapter1_L1_Cin_114"}))
        return;
    Object* interp = f.lk.find(
        "Chapter1_L1_Cin_114.TheWorld.PersistentLevel.Main_Sequence.SeqAct_Interp_0");
    Object* camera = f.lk.find("Chapter1_L1_Cin_114.TheWorld.PersistentLevel.CameraActor_0");
    CHECK(interp != nullptr);
    CHECK(camera != nullptr);
    if (!interp || !camera) return;
    std::string err;
    CHECK(f.kismet->adopt_sequence(
        f.lk.find("Chapter1_L1_Cin_114.TheWorld.PersistentLevel.Main_Sequence"), &err));
    CHECK(f.kismet->activate_input(interp, 0));
    f.kismet->tick(0.f);
    Vec3 loc = f.world->get_vec(camera, "Location");
    CHECK(near(loc.x, 36766.72f, 0.2f));
    CHECK(near(loc.y, 2029.60f, 0.2f));
    CHECK(near(loc.z, 116804.89f, 0.2f));
    Rot3 rot = f.world->get_rot(camera, "Rotation");
    CHECK(std::abs(rot.yaw - 13758) < 200);  // 75.5 degrees
    f.kismet->tick(27.f);
    loc = f.world->get_vec(camera, "Location");
    CHECK(near(loc.x, 36760.19f, 0.5f));
    CHECK(near(loc.y, 1881.81f, 0.5f));
    CHECK(near(loc.z, 116812.89f, 0.5f));
    CHECK(get_bool(interp, "bIsPlaying"));
    CHECK(f.matinee()->playing() >= 1);
}

// A real non-looping Matinee: the LSP_Road walker's 15.67 s move. Its Completed
// output starts the looping idle (SeqAct_Interp_9), the chain the level uses.
TEST(matinee_real_nonlooping_completion_starts_the_next_interp) {
    if (skip_if_no_data()) return;
    Fixture f;
    if (!f.load({"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse", "AliceGame",
                 "Chapter1_L1_LSP_Road"}))
        return;
    Object* seq = f.lk.find("Chapter1_L1_LSP_Road.TheWorld.PersistentLevel.Main_Sequence");
    Object* mover = f.lk.find(
        "Chapter1_L1_LSP_Road.TheWorld.PersistentLevel.Main_Sequence.SeqAct_Interp_1");
    Object* idle = f.lk.find(
        "Chapter1_L1_LSP_Road.TheWorld.PersistentLevel.Main_Sequence.SeqAct_Interp_9");
    Object* actor =
        f.lk.find("Chapter1_L1_LSP_Road.TheWorld.PersistentLevel.SkeletalMeshActorMAT_0");
    CHECK(seq && mover && idle && actor);
    if (!seq || !mover || !idle || !actor) return;
    const Vec3 before = f.world->get_vec(actor, "Location");
    std::string err;
    CHECK(f.kismet->adopt_sequence(seq, &err));
    CHECK(f.kismet->activate_input(mover, 0));
    for (int i = 0; i < 17; ++i) f.kismet->tick(1.f);
    CHECK(!get_bool(mover, "bIsPlaying"));
    CHECK(near(get_float(mover, "Position"), 15.67f, 0.01f));
    CHECK(f.matinee()->completions() >= 1);
    const Vec3 after = f.world->get_vec(actor, "Location");
    const float moved = std::sqrt((after.x - before.x) * (after.x - before.x) +
                                  (after.y - before.y) * (after.y - before.y) +
                                  (after.z - before.z) * (after.z - before.z));
    CHECK(moved > 100.f);
    CHECK(get_int(idle, "ActivateCount") == 1);
    CHECK(get_bool(idle, "bIsPlaying"));
}

TEST(matinee_unplayed_animcontrol_agrees_with_native_retention_policy) {
    if (skip_if_no_data()) return;
    Fixture f;
    if (!f.load(kEnginePackages)) return;
    Rig rig = make_rig(f, "Actor");
    auto* track = f.builder().make("Engine.InterpTrackAnimControl", rig.group, "AnimControl");
    auto* actor = f.builder().make("Engine.SkeletalMeshActor", nullptr, "AnimControlActor");
    CHECK(rig.interp && track && actor);
    if (!rig.interp || !track || !actor) return;
    bind_actor(f, rig, actor);
    Builder::add_object(rig.group, "InterpTracks", track);
    f.matinee()->activate(rig.interp, 0);
    const auto& classes = f.matinee()->track_classes();
    CHECK(classes.count("Engine.InterpTrackAnimControl") == 1);
    const auto& log = f.matinee()->log();
    const bool dropped = std::any_of(log.begin(), log.end(), [](const auto& text) {
        return text.find("its slots and sequences are counted and dropped") != std::string::npos;
    });
    CHECK_EQ(dropped, !kMatineeConsumesAnimControl);
}

TEST(matinee_me_ordinary_and_derived_connectors_keep_mat_primary) {
    Fixture f;
    if (!load_event_engine(f, true)) { CHECK(false); return; }
    auto b = f.builder();
    auto r = make_rig(f, "Cast");
    auto* ordinary = b.make("Engine.SkeletalMeshActor", nullptr, "Office");
    auto* derived = b.make("Engine.TdPedSkeletalMeshActor", nullptr, "Ped");
    auto* var = b.make("Engine.SeqVar_Object", r.seq, "Role");
    f.world->set_object(var, "ObjValue", ordinary);
    Builder::variable(r.interp, 1, "Cast", var);
    Builder::variable(r.interp, 2, "CAST", derived);
    Builder::variable(r.interp, 3, "Cast", ordinary);
    CHECK(me_group_actors(r.interp).at("cast") == std::vector<Object*>({ordinary, derived}));
    auto* mat = b.make("Engine.SkeletalMeshActorMAT", nullptr, "Primary");
    Builder::variable(r.interp, 4, "Cast", mat);
    CHECK(me_group_actors(r.interp).at("cast") == std::vector<Object*>({mat, ordinary, derived}));
}

TEST(matinee_me_shared_track_checkpoint_and_unload) {
    Fixture f;
    if (!load_cast_engine(f)) { CHECK(false); return; }
    auto b = f.builder();
    auto r = make_rig(f, "Cast");
    auto* a = b.make("Engine.SkeletalMeshActor", nullptr, "Primary");
    auto* other = b.make("Engine.TdPedSkeletalMeshActor", nullptr, "Other");
    auto* visibility = f.lk.find("Engine.SharedVisibility");
    auto* anim = b.make("Engine.InterpTrackAnimControl", r.group, "Channel");
    CHECK(a && other && visibility && anim);
    if (!a || !other || !visibility || !anim) return;
    Builder::variable(r.interp, 1, "Cast", a);
    Builder::variable(r.interp, 2, "CAST", other);
    Builder::named_key(visibility, "VisibilityTrack", "None", .1f, "None");
    Builder::named_key(anim, "AnimSeqs", "AnimSeqName", 0.f, "Walk");
    Builder::add_object(r.group, "InterpTracks", visibility);
    Builder::add_object(r.group, "InterpTracks", anim);
    auto* m = f.matinee();
    m->register_anim_channel(a);
    m->register_anim_channel(other);
    f.world->set_vec(a, "Location", {10, 0, 0});
    f.world->set_vec(other, "Location", {20, 0, 0});
    Builder::set_bool(other, "bHidden", true);
    m->activate(r.interp, 0);
    Builder::set_bool(other, "bHidden", false);
    m->set_position(r.interp, .25f, false);
    float position = 0;
    for (auto* actor : {a, other}) {
        CHECK(f.world->get_bool(actor, "bHidden"));
        CHECK(m->anim_control(actor, position) == anim);
        CHECK(near(position, .25f));
        f.world->set_vec(actor, "Location", {99, 0, 0});
    }
    CheckpointWriter saved;
    m->checkpoint_capture(r.interp, saved);
    m->checkpoint_clear();
    CheckpointReader reader{saved.bytes};
    m->checkpoint_restore(r.interp, reader);
    reader.end();
    CheckpointWriter roundtrip;
    m->checkpoint_capture(r.interp, roundtrip);
    CHECK(saved.bytes == roundtrip.bytes);
    m->remove_level({anim});
    CHECK(!m->anim_control(a, position) && !m->anim_control(other, position));
    CheckpointWriter cleared;
    m->checkpoint_capture(r.interp, cleared);
    CHECK(cleared.bytes == CheckpointBytes{0});
}

TEST(matinee_me_helper_skips_missing_clip_and_cast_drops_level) {
    Fixture f;
    if (!load_cast_engine(f)) { CHECK(false); return; }
    auto b = f.builder();
    auto* actor = f.lk.find("Engine.CastActor");
    auto* op = f.lk.find("Engine.CastAction");
    auto* mesh = f.lk.find("Engine.CastMesh");
    CHECK(actor && op && mesh);
    if (!actor || !op || !mesh) return;
    auto* component = b.make("Engine.SkeletalMeshComponent", actor, "Component");
    auto* transparent = b.make("Engine.Actor", nullptr, "M_Transparent");
    auto r = make_rig(f, "Cast");
    Builder::variable(op, 0, "Data", r.data);
    Builder::variable(op, 1, "Cast", actor);
    f.world->set_object(component, "SkeletalMesh", mesh);
    f.world->set_object(actor, "SkeletalMeshComponent", component);
    register_kismet_natives(*f.vm, *f.world);
    auto* anim = b.make("Engine.InterpTrackAnimControl", r.group, "Missing");
    Builder::named_key(anim, "AnimSeqs", "AnimSeqName", 0.f, "Absent");
    Builder::add_object(r.group, "InterpTracks", anim);
    MeMatineeCast cast;
    std::string error;
    CHECK(!cast.prepare_level(*f.world, "Engine", error));
    CHECK(error.find("missing sequence") != std::string::npos);
    CHECK(!cast.find(component));
    Builder::add_object(component, "Materials", transparent);
    error.clear();
    CHECK(cast.prepare_level(*f.world, "Engine", error));
    CHECK(error.empty() && !cast.find(component));
    // Keep only the movement track and remove the material override.
    auto clear = [](Object* o, const char* name, int count) {
        auto* p = Builder::prop(o, name);
        auto& array = *reinterpret_cast<ScriptArray*>(o->props + p->offset);
        array_resize(array, count, prop_element_stride(prop_inner(p)));
    };
    clear(component, "Materials", 0);
    clear(r.group, "InterpTracks", 1);
    CHECK(cast.prepare_level(*f.world, "Engine", error));
    CHECK(cast.find(component) && cast.bind_mesh(mesh));
    cast.begin_player(actor, nullptr);
    cast.drop("Elsewhere");
    CHECK(cast.find(component));
    cast.drop("Engine");
    CHECK(!cast.find(component) && !cast.bind_mesh(mesh) && !cast.player_track(nullptr));
    cast.update(*f.world);
}

TEST(matinee_me_trimmed_lead_in) {
    bool looping = true;
    CHECK(near(me_clip_time(.7f, .4f, 4.f, false, looping), .7f));
    CHECK(!looping);
    looping = true;
    CHECK(near(me_clip_time(.7f, .7f, 4.f, true, looping), .7f));
    CHECK(!looping);
    CHECK(near(me_clip_time(.5f, 1.f, 2.f, false, looping), 1.f));
    looping = true;
    CHECK(near(me_clip_time(.5f, 1.f, 1.125f, true, looping), .875f));
    CHECK(looping);
}

TEST(matinee_me_fixed32_stream) {
    AnimSequenceSource source;
    source.package_version = 536;
    source.metadata.rot_format = kAcfFixed32NoW;
    source.metadata.track_count = 1;
    source.metadata.num_frames = 2;
    source.track_offsets = {0, 1, 12, 2};
    auto word = [&](uint32_t v) {
        for (int k = 0; k < 32; k += 8) source.cooked.push_back(uint8_t(v >> k));
    };
    word(44); word(0x3f800000); word(0); word(0);
    for (int i = 0; i < 6; ++i) word(0); // rotation range
    word((1023u << 21) | (1023u << 10) | 511u);
    word((2046u << 21) | (1023u << 10) | 511u);
    AnimSequence decoded;
    std::string error;
    if (!read_anim_sequence(source, &decoded, &error)) { CHECK(false); return; }
    CHECK(decoded.ok && decoded.pc_keys && decoded.compressed_bytes == 44);
    CHECK(near(decoded.tracks.at(0).pos.at(0).x, 1.f));
    CHECK(near(decoded.tracks.at(0).rot[0].w, 1.f));
    CHECK(near(decoded.tracks.at(0).rot[1].x, 1.f));
    source.track_offsets[2] = 8;
    CHECK(!read_anim_sequence(source, &decoded, &error));
    source.track_offsets[2] = 12;
    source.cooked.pop_back();
    CHECK(!read_anim_sequence(source, &decoded, &error));
    source.track_offsets.clear();
    CHECK(!read_anim_sequence(source, &decoded, &error));
}

TEST(me_cast_names_an_actor_without_a_mesh_as_empty) {
    Fixture f;
    if (!load_event_engine(f, true)) { CHECK(false); return; }
    auto b = f.builder();
    auto* actor = b.make("Engine.SkeletalMeshActor", nullptr, "Man");
    CHECK(cast_stand(actor) == CastStand::empty);  // not even a component
    auto* component = b.make("Engine.SkeletalMeshComponent", actor, "Component");
    f.world->set_object(actor, "SkeletalMeshComponent", component);
    CHECK(cast_stand(actor) == CastStand::empty);
    auto* mesh = b.make("Engine.Actor", nullptr, "SK_Man");
    auto* archetype = b.make("Engine.SkeletalMeshComponent", nullptr, "Archetype");
    component->archetype = archetype;
    CHECK(cast_stand(actor) == CastStand::empty);
    f.world->set_object(archetype, "SkeletalMesh", mesh);
    CHECK(cast_stand(actor) == CastStand::body);  // only its archetype names the mesh
    component->archetype = nullptr;
    f.world->set_object(component, "SkeletalMesh", mesh);
    CHECK(cast_stand(actor) == CastStand::body);
    actor->flags |= RF_ArchetypeObject;
    CHECK(cast_stand(actor) == CastStand::none);
    CHECK(cast_stand(mesh) == CastStand::none);
}

TEST(me_crowd_is_empty_only_without_a_spawner) {
    CHECK(empty_street(0, 0));
    CHECK(!empty_street(2, 3));
    bool red = false;
    try { empty_street(0, 1); } catch (const std::exception&) { red = true; }
    CHECK(red);
}

TEST(matinee_me_transparency_requires_all_slots_and_driver_follows_mesh) {
    Fixture f;
    if (!load_event_engine(f, true)) { CHECK(false); return; }
    auto b = f.builder();
    auto* actor = b.make("Engine.SkeletalMeshActor", nullptr, "Ordinary");
    auto* component = b.make("Engine.SkeletalMeshComponent", actor, "Component");
    auto* transparent = b.make("Engine.Actor", nullptr, "M_Transparent");
    auto* driver = b.make("Engine.Actor", nullptr, "CINE_Female1p");
    f.world->set_object(component, "SkeletalMesh", driver);
    CHECK(me_first_person_rig(me_cast_mesh(component)));
    CHECK(!me_first_person_rig(actor));
    auto r = make_rig(f, "Player");
    auto* pawn = b.make("Engine.Actor", nullptr, "LocalPawn");
    Builder::variable(r.interp, 1, "Player", pawn);
    Builder::variable(r.interp, 2, "Player", actor);
    CHECK(me_group_actors(r.interp).at("player") == std::vector<Object*>({actor}));
    // Equal sequence names, different root orientations. An ordinary
    // cinematic driver must use the pawn's first-person set.
    auto clip = [&](const char* label) {
        auto* set = b.make("Engine.AnimSet", r.group, label);
        auto* sequence = b.make("Engine.AnimSequence", set, "Sequence");
        Builder::set_name(sequence, "SequenceName", "Shared");
        Builder::add_object(set, "Sequences", sequence);
        Builder::add_object(r.group, "GroupAnimSets", set);
        return sequence;
    };
    auto* first = clip("First");
    auto* third = clip("Third");
    CHECK(me_matinee_clip(r.group, names().make("Shared"), me_cast_mesh(component)) == first);
    CHECK(me_matinee_clip(r.group, names().make("Shared"), actor) == third);
    for (int i = 0; i < 7; ++i) Builder::add_object(component, "Materials", transparent);
    CHECK(me_transparent_rig(component, 6));
    CHECK(!me_transparent_rig(component, 8));
    Builder::add_object(component, "Materials", nullptr);
    CHECK(!me_transparent_rig(component, 8));
}

#ifndef __vita__
// The root of these flags is on track 21 of their clip. In the PC game's
// memory it is still, at every sample of ten seconds (tape: Edge After_Intro).
TEST(me_edge_flags_hang_as_on_pc) {
    using namespace amr::vita;
    const auto* stage = configured_dir("ME_SP01_STAGE");
    const auto* data = configured_dir("ME_SP01_DATA");
    if (!stage || !data) return;
    Sp01VitaOptions opt;
    opt.language = "FRA";
    opt.root = data;
    opt.stage = stage;
    Sp01VitaSession session;
    std::string why;
    if (!session.boot(opt, why) || !session.start(why)) throw std::runtime_error("Edge flags: " + why);
    auto& w = session.story().scene.world;
    auto* cast = w.vm().me_state->matinee_cast;
    PadSample pad;
    pad.dt = 1.f/30;
    for (int i = 0; i < 60; ++i) CHECK(session.tick_pad(pad));
    const struct { Vec3 at, x, pos; } pc[] = {
        {{5952, -2672, 6976}, {-.50022f, -.8659f, 0}, {5970.54f, -2639.9f, 6976}},
        {{5968, -4128, 6976}, {-.70711f, -.70711f, 0}, {5994.21f, -4101.79f, 6976}},
        {{5952, -1328, 6976}, {-.82912f, -.55907f, 0}, {5982.74f, -1307.27f, 6976}},
    };
    size_t found = 0;
    for (auto* a : w.actors()) {
        if (!a || !a->package || a->package->name() != "Edge_Pt1_Lw") continue;
        const auto at = w.get_vec(a, "Location");
        for (const auto& flag : pc) {
            if (std::hypot(at.x-flag.at.x, at.y-flag.at.y, at.z-flag.at.z) > 1.f) continue;
            const auto* binding = cast->find(apt::property(a, "SkeletalMeshComponent").object());
            BoneXform root;
            if (!binding || !binding->bone_transform(w, names().make("root"), 0, root))
                throw std::runtime_error("a flag has no pose");
            const auto x = quat_rotate(root.rot, {1, 0, 0}), z = quat_rotate(root.rot, {0, 0, 1});
            std::printf("    flag #%d x=(%.3f %.3f %.3f) z=%.3f pos=(%.1f %.1f %.1f)\n", a->export_index+1,
                        x.x, x.y, x.z, z.z, root.pos.x, root.pos.y, root.pos.z);
            CHECK_NEAR(x.x, flag.x.x, .001f); CHECK_NEAR(x.y, flag.x.y, .001f); CHECK_NEAR(z.z, -1, .001f);
            CHECK(std::hypot(root.pos.x-flag.pos.x, root.pos.y-flag.pos.y, root.pos.z-flag.pos.z) < .1f);
            ++found;
        }
    }
    CHECK_EQ(found, 3u);
}

TEST(me_cinematic_cast_flight_office_and_player) {
    using namespace amr::vita;
    namespace fs = std::filesystem;
    const auto* stage = configured_dir("ME_FLIGHT_STAGE");
    if (!stage) return;
    const auto* data = configured_dir("ME_SP01_DATA");
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    const auto* cooked = configured_dir("ME_CAST_CHARACTERS");
    amrtest::TempDir temp("me-office-cast-XXXXXX");
    const fs::path root(temp.path);
    for (const char* entry : {"E0", "E2", "textures", "audio"})
        fs::create_directory_symlink(fs::absolute(stage) / entry, root / entry);
    if (cooked) {
        fs::create_directory(root / "characters");
        for (auto file : {"faith-upper.vsk", "faith-lower.vsk"})
            fs::create_symlink(fs::absolute(stage) / "characters" / file, root / "characters" / file);
        for (const auto& file : fs::directory_iterator(fs::absolute(cooked)))
            if (!fs::exists(root / "characters" / file.path().filename()))
                fs::create_symlink(file.path(), root / "characters" / file.path().filename());
    }
    Sp01VitaOptions opt;
    opt.chapter = "SP01b";
    opt.language = "FRA";
    opt.root = data;
    opt.stage = temp.path;
    Sp01VitaSession session;
    std::string why;
    if (!session.boot(opt, why) || !session.start(why) || !session.advance_to_playable_start(why) ||
        (cooked && !session.load_characters(why)) || !session.resume_checkpoint("Office", why))
        throw std::runtime_error("Office cast: " + why);
    std::vector<SceneBinding> scene;
    if (!load_scene_bindings(session.zone_scene_path(2), &scene, &why) ||
        !session.commit_zone_swap(2, SceneBindingPlan(scene), why)) throw std::runtime_error(why);
    auto& story = session.story();
    auto& w = story.scene.world;
    auto* cast = w.vm().me_state->matinee_cast;
    auto actor = [&](const char* level, int id) -> Object* {
        for (auto* a : w.actors())
            if (a && a->package && a->package->name() == level && a->export_index+1 == id) return a;
        throw std::runtime_error("missing actor " + std::to_string(id));
    };
    auto rig = [&](Object* a) { return cast->find(apt::property(a, "SkeletalMeshComponent").object()); };
    auto* kate = actor("Escape_Off_CS", 405);
    auto* helper = actor("Escape_Off_CS", 403);
    auto* faith = actor("Escape_Off_CS", 406);
    const auto* binding = rig(kate);
    CHECK(!rig(helper) || rig(helper)->pose_only());
    CHECK(rig(actor("Escape_Off_CS", 404)));
    CHECK(w.get_bool(kate, "bHidden"));
    if (!binding || !rig(faith)) throw std::runtime_error("missing Office rig");
    auto* later = actor("Escape_Off_Spt", 12166);
    CHECK(rig(later));
    auto* matinee = w.kismet()->matinee();
    bool kate_link = false;
    for (const auto& target : matinee->skeletal_targets("Escape_Off_CS"))
        if (target.actor == kate && target.op->export_index+1 == 371 && target.group->export_index+1 == 52 &&
            target.track->export_index+1 == 55) kate_link = true;
    CHECK(kate_link);
    std::set<int> tracks;
    for (auto* t : matinee->bind_anim_controls(later)) tracks.insert(t->export_index+1);
    CHECK(tracks == std::set<int>({4600,4601,4602,4603,4604}));
    auto* pc = w.local_player()->controller();
    auto* pawn = w.get_object(pc, "Pawn");
    int frame = 0, shown = -1, start = -1, hidden = -1;
    story.set_action_observer([&](Object* op, int) {
        if (!op || !op->package || op->package->name() != "Escape_Off_CS") return;
        if (op->export_index+1 == 384) shown = frame;
        if (op->export_index+1 == 385) hidden = frame;
    });
    PadSample pad;
    pad.dt = 1.f/30;
    Vec3 first{}, camera{};
    bool moved = false, camera_moved = false, visible = false;
    int paper_shown = 0, paper_drawn = 0;
    const auto* paper = rig(actor("Escape_Off_CS", 404));
    // The paper in the PC game's memory while Faith picks it up: X axis,
    // Z axis and position of its mesh in the world, every five frames.
    // Its clock was laid on ours by the movement itself; our scene starts where the chain of the script ends.
    const struct { int frame; Vec3 x, z, pos; } paper_pc[] = {
        {3451, {-0.906f, 0.423f, -0.009f}, {-0.423f, -0.906f, 0.009f}, {3904, 8017.4f, 12832}},
        {3456, {-0.907f, 0.422f, -0.009f}, {-0.422f, -0.907f, 0.008f}, {3904.1f, 8017.4f, 12832}},
        {3461, {-0.907f, 0.422f, -0.01f}, {-0.422f, -0.907f, 0.007f}, {3904.1f, 8017.3f, 12832}},
        {3466, {-0.907f, 0.422f, -0.01f}, {-0.422f, -0.907f, 0.007f}, {3903.9f, 8016.7f, 12832}},
        {3471, {-0.907f, 0.422f, -0.01f}, {-0.334f, -0.704f, 0.626f}, {3904.2f, 8013.1f, 12832}},
        {3476, {-0.909f, 0.39f, 0.147f}, {0.144f, -0.037f, 0.989f}, {3903.1f, 8011.5f, 12835}},
        {3481, {-0.865f, 0.307f, 0.398f}, {0.381f, -0.116f, 0.917f}, {3900.1f, 8009.2f, 12842}},
        {3486, {-0.524f, 0.412f, 0.746f}, {0.408f, -0.648f, 0.644f}, {3895.7f, 8006.8f, 12849}},
        {3491, {-0.027f, 0.399f, 0.916f}, {0.797f, -0.545f, 0.261f}, {3889.8f, 8002.8f, 12860}},
        {3496, {0.379f, 0.504f, 0.776f}, {0.913f, -0.341f, -0.225f}, {3887.5f, 7998.7f, 12868}},
        {3501, {0.478f, 0.564f, 0.673f}, {0.865f, -0.17f, -0.472f}, {3883.4f, 7994.3f, 12871}},
        {3506, {0.453f, 0.549f, 0.703f}, {0.849f, -0.023f, -0.528f}, {3879.2f, 7992.2f, 12873}},
        {3511, {0.423f, 0.56f, 0.712f}, {0.834f, 0.066f, -0.548f}, {3874.9f, 7989.8f, 12874}},
        {3516, {0.412f, 0.569f, 0.711f}, {0.816f, 0.117f, -0.566f}, {3871.1f, 7986.8f, 12875}},
        {3521, {0.418f, 0.577f, 0.702f}, {0.792f, 0.147f, -0.592f}, {3867.2f, 7983.4f, 12876}},
    };
    size_t paper_checked = 0;
    float paper_far = 0.f;
    for (; frame < 4300 && hidden < 0; ++frame) {
        if (frame == 255) w.set_vec(pawn, "Location", {5888,5696,12416});
        PlayerCameraPOV view;
        if (!session.tick_pad(pad) || !session.player_view(view, why)) throw std::runtime_error(why);
        if (frame == shown) CHECK(!w.get_bool(kate, "bHidden"));
        for (const auto& pc_paper : paper_pc) {
            if (pc_paper.frame != frame) continue;
            BoneXform root_bone;
            if (!paper || !paper->bone_transform(w, names().make(paper->mesh().bones.at(0).name), 0, root_bone))
                throw std::runtime_error("the paper has no pose");
            const auto x = quat_rotate(root_bone.rot, {1, 0, 0}), z = quat_rotate(root_bone.rot, {0, 0, 1});
            CHECK_NEAR(x.x, pc_paper.x.x, .02f); CHECK_NEAR(x.y, pc_paper.x.y, .02f); CHECK_NEAR(x.z, pc_paper.x.z, .02f);
            CHECK_NEAR(z.x, pc_paper.z.x, .02f); CHECK_NEAR(z.y, pc_paper.z.y, .02f); CHECK_NEAR(z.z, pc_paper.z.z, .02f);
            const float far = std::hypot(root_bone.pos.x-pc_paper.pos.x, root_bone.pos.y-pc_paper.pos.y, root_bone.pos.z-pc_paper.pos.z);
            paper_far = std::max(paper_far, far);
            CHECK(far < 2.f);
            // 0x00d1d770: it hangs on the socket of the hands that she sees.
            auto* sheet = actor("Escape_Off_CS", 404);
            CHECK(apt::property(sheet, "BaseSkelComponent").object() == apt::property(pawn, "Mesh1p").object());
            ++paper_checked;
        }
        float position = 0;
        auto* track = matinee->anim_control(kate, position);
        if (start < 0 && track) start = frame;
        if (start < 0 || hidden >= 0 || (frame-start)%30 != 0 || frame == start) continue;
        if (!track || !binding->sequence()) throw std::runtime_error("inactive Office rig");
        CHECK_EQ(track->export_index+1, 55);
        CHECK_EQ(binding->sequence()->object->export_index+1, 7);
        CHECK(paper && paper->sequence() && paper->sequence() == rig(faith)->sequence());
        if (frame-start == 30) {
            const auto names_on_clip = apt::property(binding->sequence()->object->outer, "TrackBoneNames");
            int mapped = 0;
            for (int i = 0; i < names_on_clip.array().num; ++i)
                if (binding->bone_index(names_on_clip.element(i).as<Name>(PropKind::Name)) >= 0) ++mapped;
            std::printf("    Office Kate mapped=%d/%d bones=%zu\n", mapped, names_on_clip.array().num,
                        binding->mesh().bones.size());
            CHECK_EQ(mapped, 102);
            CHECK_EQ(mapped, names_on_clip.array().num);
        }
        CHECK(!w.get_bool(kate, "bHidden"));
        if (position < 14.f) CHECK_NEAR(binding->time(), 0, .001f);
        if (position > 15.f) CHECK(binding->time() > 0);
        CHECK(w.get_object(pc, "Pawn") == pawn);
        CHECK(cast->player_track(apt::property(pawn, "Mesh1p").object()) == rig(faith));
        CHECK(std::isfinite(view.location.z) && view.fov > 0);
        BoneXform root_bone;
        CHECK(binding->bone_transform(w, names().make("root"), 0, root_bone));
        const auto p = root_bone.pos;
        if (frame-start == 30) { first = p; camera = view.location; }
        moved |= !near(p.x,first.x) || !near(p.y,first.y) || !near(p.z,first.z);
        camera_moved |= !near(camera.z,view.location.z);
        if (frame-start == 30 || frame-start == 900)
            std::printf("    Office #%d clip #%d t=%.3f root=(%.2f %.2f %.2f)\n",
                        track->export_index+1, binding->sequence()->object->export_index+1,
                        binding->time(), p.x, p.y, p.z);
        if (!cooked) continue;
        if (!session.capture_characters(why)) throw std::runtime_error(why);
        auto& chars = session.characters();
        for (const auto& line : chars.undrawn()) throw std::runtime_error("not drawn: " + line);
        // The sheet of paper Faith takes from the desk, as soon as it is shown.
        auto* sheet = actor("Escape_Off_CS", 404);
        if (!w.get_bool(sheet, "bHidden")) {
            const auto* component = apt::property(sheet, "SkeletalMeshComponent").object();
            size_t slot = Sp01VitaCharacters::kFirstProp;
            while (slot < Sp01VitaCharacters::kMaxDraws && chars.prop_component(slot) != component) ++slot;
            ++paper_shown;
            if (slot < Sp01VitaCharacters::kMaxDraws) {
                ++paper_drawn;
                const auto& mesh = chars.npcs.at(size_t(chars.draw_mesh(slot)));
                CHECK_EQ(mesh.vertices.size(), 108u);
                for (const auto& section : mesh.sections) CHECK(mesh.materials.at(section.material).texture >= 0);
                std::vector<std::vector<AliceDrawVertex>> storage;
                for (auto n : chars.draw_capacities()) storage.emplace_back(n);
                std::vector<AliceDrawVertex*> out;
                for (auto& s : storage) out.push_back(s.data());
                std::vector<AliceDrawVertex> a(chars.upper.vertices.size()), b(chars.parts[0].vertices.size());
                CHECK(chars.skin_multi(a.data(), b.data(), out.data(), out.size()));
                CHECK(std::all_of(out[slot], out[slot] + 108, [](const auto& v) {
                    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
                }));
            }
        }
        for (size_t i = 0; i < chars.live_npc_count(); ++i) {
            const auto& row = chars.live_npc(i);
            CHECK(row.actor != helper && row.actor != faith);
            if (row.actor != kate || !row.visible) continue;
            CHECK(row.matinee && row.live_pose && row.kind == Sp01NpcMeshKind::Kate);
            const auto& mesh = chars.npcs.at(row.mesh);
            CHECK_EQ(mesh.vertices.size(), 10064u);
            CHECK_EQ(mesh.bones.size(), 102u);
            CHECK_EQ(mesh.materials.size(), 6u);
            CHECK(mesh.materials.at(3).name == "CH_TKY_Cop_Patrol_Female.MI_Kate_Skin_CSOffice");
            CHECK(mesh.materials.at(3).texture >= 0);
            for (const auto& texture : mesh.textures)
                CHECK(fs::is_regular_file(fs::path(session.character_directory()) / (texture + ".vtex")));
            if (visible || binding->time() == 0) continue;
            std::vector<AliceDrawVertex> upper(chars.upper.vertices.size()), lower(chars.parts[0].vertices.size());
            std::vector<AliceDrawVertex> vertices(mesh.vertices.size());
            std::vector<AliceDrawVertex*> outputs(chars.live_npc_count());
            outputs[i] = vertices.data();
            CHECK(chars.skin_multi(upper.data(), lower.data(), outputs.data(), outputs.size()));
            CHECK(chars.npc_skin_serial(i) > 0);
            CHECK(std::all_of(vertices.begin(), vertices.end(), [](const auto& v) {
                return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
            }));
            std::printf("    Office skin vertices=%zu indices=%zu\n", vertices.size(), mesh.indices.size());
            visible = true;
        }
    }
    story.set_action_observer({});
    std::printf("    the paper: %.2f units from the PC at most\n", paper_far);
    std::printf("    Office show=%d start=%d hide=%d visible=%d\n", shown, start, hidden, visible);
    CHECK_EQ(shown, 256);
    CHECK_EQ(start, 281);
    CHECK_EQ(hidden, 4192);
    CHECK(moved && camera_moved && w.get_bool(kate, "bHidden"));
    CHECK_EQ(paper_checked, std::size(paper_pc));
    if (cooked) {
        CHECK(visible);
        std::printf("    Office paper shown=%d drawn=%d\n", paper_shown, paper_drawn);
        CHECK(paper_drawn > 0);
    }
}
#endif

// 0x00f04201: a scene moves a pawn along its track while his clip gives the speed. He goes as far as the clip went, and
// no further than the track.
TEST(matinee_me_a_pawn_with_a_clip_goes_no_further_than_the_clip) {
    Fixture f;
    std::string err;
    if (!load_retail(f)) return;
    RetailMovement retail;
    struct Case { uint8_t mode, previous; float clip, x, left; } cases[] = {
        {1, 1, 3.f, 3.f, 0.f},    // the clip is shorter than the track
        {1, 1, 40.f, 10.f, 0.f},  // the track is shorter
        {1, 1, 0.f, 0.f, 0.f},    // a clip that stands still
        {1, 2, 3.f, 10.f, 3.f},   // the first tick after RMM_Ignore
        {0, 1, 3.f, 10.f, 3.f},   // the clip does not give the speed
        {2, 1, 3.f, 10.f, 3.f},
    };
    auto& w = *f.world;
    auto b = f.builder();
    int n = 0;
    for (const auto& c : cases) {
        auto* pawn = b.make("Engine.Pawn", nullptr, ("Walker" + std::to_string(++n)).c_str());
        auto* mesh = b.make("Engine.SkeletalMeshComponent", pawn, "Mesh");
        CHECK(pawn && mesh);
        if (!pawn || !mesh) return;
        w.set_object(pawn, "Mesh", mesh);
        w.adopt_streamed_level(nullptr, {pawn});
        w.set_byte(mesh, "RootMotionMode", c.mode);
        w.set_byte(mesh, "PreviousRMM", c.previous);
        auto* delta = Builder::prop(mesh, "RootMotionDelta");
        auto* part = delta ? prop_struct_type(delta)->find_prop(names().make("Translation")) : nullptr;
        CHECK(part);
        if (!part) return;
        auto* at = mesh->props + delta->offset + part->offset;
        const Vec3 step{0.f, c.clip, 0.f};  // the way of the clip does not count, only its length
        std::memcpy(at, &step, sizeof step);
        auto rig = make_rig(f, "Actor");
        bind_actor(f, rig, pawn);
        Builder::vector_curve(rig.track, "PosTrack", {{0.f, {0, 0, 0}}, {1.f, {100, 0, 0}}});
        CHECK(f.kismet->adopt_sequence(rig.seq, &err));
        CHECK(f.kismet->activate_input(rig.interp, 0));
        f.kismet->tick(.1f);
        const auto place = w.get_vec(pawn, "Location");
        CHECK(near(place.x, c.x) && near(place.y, 0.f));
        Vec3 left;
        std::memcpy(&left, at, sizeof left);
        CHECK(near(left.y, c.left));
        w.destroy(pawn);
    }
}

// 0x00e44e90: a scene ends with its level. What it moved stays, no output fires, and the action takes no more input.
TEST(matinee_me_a_scene_ends_with_its_level) {
    Fixture f;
    std::string err;
    if (!load_retail(f)) return;
    RetailMovement retail;
    auto& w = *f.world;
    auto b = f.builder();
    auto* level = b.make("Core.Object", nullptr, "Leaving");
    auto* door = b.make("Engine.InterpActor", nullptr, "Door");
    CHECK(level && door);
    if (!level || !door) return;
    w.adopt_streamed_level(nullptr, {door});
    auto rig = make_rig(f, "Actor");
    rig.seq->outer = level;
    bind_actor(f, rig, door);
    Builder::set_bool(rig.interp, "bRewindOnPlay", true);
    Builder::vector_curve(rig.track, "PosTrack", {{0.f, {0, 0, 0}}, {1.f, {100, 0, 0}}});
    CHECK(f.kismet->adopt_sequence(rig.seq, &err));
    CHECK(f.kismet->activate_input(rig.interp, 0));
    f.kismet->tick(.25f);
    f.kismet->tick(.25f);
    const float reached = w.get_vec(door, "Location").x;
    CHECK(near(reached, 50.f));
    CHECK(f.matinee()->wants_update(rig.interp));
    f.kismet->clean_up_level(level);
    CHECK(!f.matinee()->wants_update(rig.interp));
    for (int i = 0; i < 8; ++i) f.kismet->tick(.25f);
    CHECK(near(w.get_vec(door, "Location").x, reached));
    CHECK(!get_int(rig.value, "bValue"));
    CHECK(!f.kismet->activate_input(rig.interp, 0));
    f.kismet->tick(.25f);
    CHECK(near(w.get_vec(door, "Location").x, reached));
}
