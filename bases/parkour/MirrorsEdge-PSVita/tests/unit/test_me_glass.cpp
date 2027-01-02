// Every pane of glass of Flight is an actor of the level with a script of its own: a hit hides it and takes its
// collision away, makes an effect and plays a sound. The script of each pane says what must happen. Here each one is
// broken with shots, with the damage of the shoulder (TdDmgType_Barge), and by the barge move of Faith from just before it,
// in the chapter as it is played.
//
//     ME_GLASS_TABLE=FILE    one line for each pane and way
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/actor_collision.h"
#include "core/collision.h"
#include "core/kismet.h"
#include "core/me_campaign.h"
#include "core/me_sp01.h"
#include "core/me_trace.h"
#include "core/particle_life.h"
#include "core/particle_source.h"
#include "core/player.h"
#include "test.h"
#include "vita/me_sp01_vita.h"

using namespace amr;
using namespace amr::vita;

namespace {
constexpr float kStep = 1.f / 30;

struct Flight {
    Sp01VitaSession session;

    Flight(const char* data, const char* stage, const std::string& point) {
        Sp01VitaOptions opt;
        opt.chapter = "SP01b";
        opt.language = "FRA";
        opt.root = data;
        opt.stage = stage;
        std::string why;
        if (!session.boot(opt, why) || !session.start(why) || !session.advance_to_playable_start(why) ||
            !session.resume_checkpoint(point, why))
            throw std::runtime_error(point + ": " + why);
    }
    World& w() { return session.story().scene.world; }
    Object* controller() { return w().local_player()->controller(); }
    void tick() {
        PadSample pad{};
        pad.dt = kStep;
        if (!session.tick_pad(pad)) throw std::runtime_error("the game stopped");
    }
};

std::vector<Object*> list(Object* owner, const char* name) {
    std::vector<Object*> out;
    auto rows = apt::property(owner, name);
    for (int i = 0; i < rows.array().num; ++i) out.push_back(rows.element(i).object());
    return out;
}

// One pane: the actors that break one after the other, the first being the whole glass.
struct Pane {
    Object* script = nullptr;
    std::vector<Object*> glass, events;
    bool barge = false;
};

std::vector<Pane> panes(World& w) {
    std::map<Object*, Pane> by_script;
    std::vector<Object*> order;
    for (auto* event : w.kismet()->events()) {
        if (apt::type_name(event) != "SeqEvent_TakeDamage") continue;
        auto* actor = w.get_object(event, "Originator");
        auto* script = w.get_object(event, "ParentSequence");
        if (!w.is_live(actor) || !script || !apt::is_a(actor, "InterpActor")) continue;
        auto& pane = by_script[script];
        if (!pane.script) order.push_back(script);
        pane.script = script;
        pane.events.push_back(event);
        for (auto* type : list(event, "DamageTypes")) pane.barge |= type && names().str(type->name) == "TdDmgType_Barge";
        if (std::find(pane.glass.begin(), pane.glass.end(), actor) == pane.glass.end()) pane.glass.push_back(actor);
    }
    std::vector<Pane> out;
    for (auto* script : order) {
        auto& pane = by_script[script];
        // Glass makes an effect when it breaks; a thing that only counts its hits is no pane.
        const auto ops = list(script, "SequenceObjects");
        if (std::none_of(ops.begin(), ops.end(), [](Object* op) { return op && apt::type_name(op) == "SeqAct_ActorFactory"; })) continue;
        std::stable_sort(pane.glass.begin(), pane.glass.end(),
                         [&](Object* a, Object* b) { return w.get_bool(a, "bHidden") < w.get_bool(b, "bHidden"); });
        out.push_back(pane);
    }
    return out;
}

bool gone(World& w, Object* actor) { return !w.is_live(actor) || w.get_bool(actor, "bHidden"); }

// Where on the way the actor stops a ray, or a body of this size, before anything else does. Below zero: it does not.
float meets(World& w, Object* actor, Vec3 from, Vec3 to, Vec3 size) {
    SweepHit hit;
    auto* pawn = w.get_object(w.local_player()->controller(), "Pawn");
    return me_trace::movement_hit(w, pawn, from, to, size, 0x209f, hit) && hit.actor == actor ? hit.time : -1;
}

struct Line { Vec3 from, to; float at = -1; bool found = false; };

// A line that meets the actor, looked for around its place along the three axes.
Line line_to(World& w, Object* actor, Vec3 size) {
    const Vec3 at = w.get_vec(actor, "Location");
    for (const float d : {60.f, 150.f})
        for (int far = 0; far <= 7; ++far)
            for (int a = -far; a <= far; ++a)
                for (int b = -far; b <= far; ++b) {
                    if (std::max(std::abs(a), std::abs(b)) != far) continue;
                    const float u = a * 50.f + 7, v = b * 50.f + 7;
                    for (int axis = 0; axis < 6; ++axis) {
                        const Vec3 mid = axis / 2 == 0 ? Vec3{at.x, at.y + u, at.z + v} : axis / 2 == 1 ? Vec3{at.x + u, at.y, at.z + v} : Vec3{at.x + u, at.y + v, at.z};
                        const float e = axis % 2 ? -d : d;
                        const Vec3 out = axis / 2 == 0 ? Vec3{e, 0, 0} : axis / 2 == 1 ? Vec3{0, e, 0} : Vec3{0, 0, e};
                        const Vec3 from{mid.x + out.x, mid.y + out.y, mid.z + out.z}, to{mid.x - out.x, mid.y - out.y, mid.z - out.z};
                        if (const float t = meets(w, actor, from, to, size); t >= 0) return {from, to, t, true};
                    }
                }
    return {};
}

bool hurt(World& w, Object* by, Object* actor, const char* type) {
    auto* kind = w.linker().find_class(std::string("TdGame.") + type);
    const Vec3 at = w.get_vec(actor, "Location"), push{1000, 0, 0};
    const int32_t amount = 100;
    return w.event_parms(actor, "TakeDamage", [&](Function* fn, uint8_t* p) {
        int vectors = 0, numbers = 0;
        for (const Property* one : fn->own_props) {
            if (!(one->prop_flags & CPF_Parm)) continue;
            const auto name = names().str(one->name);
            if (one->pk == PropKind::Int && !numbers++) std::memcpy(p + one->offset, &amount, 4);
            else if (one->pk == PropKind::Struct && one->size() == sizeof at) std::memcpy(p + one->offset, vectors++ ? &push : &at, sizeof at);
            else if (name == "EventInstigator") std::memcpy(p + one->offset, &by, sizeof by);
            else if (name == "DamageType") std::memcpy(p + one->offset, &kind, sizeof kind);
        }
    });
}

// She stands before the glass and runs at it: her move looks for what is in its way and hits it, in its own script.
// What the move does not find she runs into and does not break.
bool barge(World& w, Object* actor, const char* kind, const Line& way) {
    auto* pawn = w.get_object(w.local_player()->controller(), "Pawn");
    Object* move = nullptr;
    for (auto* one : list(pawn, "Moves")) if (one && apt::type_name(one) == kind) move = one;
    if (!move || !way.found) return false;
    const Vec3 was = w.get_vec(pawn, "Location"), speed = w.get_vec(pawn, "Velocity");
    const Rot3 turn = w.get_rot(pawn, "Rotation");
    const Vec3 all{way.to.x - way.from.x, way.to.y - way.from.y, way.to.z - way.from.z};
    const float length = std::sqrt(all.x * all.x + all.y * all.y + all.z * all.z);
    const Vec3 ahead{all.x / length, all.y / length, all.z / length};
    const float before = way.at * length - 40;
    w.set_vec(pawn, "Location", {way.from.x + ahead.x * before, way.from.y + ahead.y * before, way.from.z + ahead.z * before});
    w.set_vec(pawn, "Velocity", {ahead.x * 500, ahead.y * 500, ahead.z * 500});
    w.set_rot(pawn, "Rotation", {ahead.z ? -16384 : 0, int32_t(std::atan2(ahead.y, ahead.x) * 32768 / 3.14159265f), 0});
    w.event_parms(move, "CanDoMove", [](Function*, uint8_t*) {});
    bool found = false;
    auto rows = apt::property(move, "BargeActorList");
    for (int i = 0; i < rows.array().num; ++i) found |= rows.element(i).field("BargeActor").object() == actor;
    w.set_vec(pawn, "Location", was);
    w.set_vec(pawn, "Velocity", speed);
    w.set_rot(pawn, "Rotation", turn);
    if (!found) return false;
    w.set_bool(move, "bHasDealtDamage", false);
    w.event_parms(move, "BargeHitNotify", [](Function*, uint8_t*) {});
    w.set_bool(move, "bHasDealtDamage", false);
    return true;
}

int number(World& w, Object* o, const char* field) {
    const auto* p = w.prop_of(o, field);
    int32_t v = 0;
    if (p && o->props) std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

// What the level says of an actor that did not do as it should.
std::string facts(World& w, Object* actor) {
    auto* part = w.get_object(actor, "CollisionComponent");
    auto* mesh = w.get_object(part, "StaticMesh");
    std::string out = names().str(actor->name);
    const auto add = [&](Object* from, const char* name) { out += std::string(" ") + name + (w.get_bool(from, name) ? "=1" : "=0"); };
    for (const char* name : {"bInteractable", "bCollideActors", "bBlockActors", "bProjTarget"}) add(actor, name);
    if (part) for (const char* name : {"CollideActors", "BlockActors", "BlockZeroExtent", "BlockNonZeroExtent"}) add(part, name);
    if (mesh) for (const char* name : {"UseSimpleLineCollision", "UseSimpleBoxCollision"}) add(mesh, name);
    const Vec3 at = w.get_vec(actor, "Location");
    const Rot3 turn = w.get_rot(actor, "Rotation");
    char text[200];
    std::snprintf(text, sizeof text, " at %.0f %.0f %.0f yaw %d mesh %s", at.x, at.y, at.z, turn.yaw, mesh ? mesh->path().c_str() : "none");
    return out + text;
}

const char* kWays[] = {"shot", "barge", "her barge"};

// `covered`: panes that the level itself keeps from everybody. (Nine of the plaza were, by a box over the roof glass. The box is stretched
// unevenly, and the PC passes such boxes, 0x00dd450a: of 400 lines and 400 boxes at it none stops.)
// `passed_by`: panes that her move leaves alone, their actors are not interactable (the display cases).
void break_all(int zone, int covered = 0, int passed_by = 0) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    std::string point;
    for (const auto& c : campaign::chapter_for_id("SP01b")->checkpoints)
        if (c.zone == zone && point.empty()) point = c.name;
    CHECK(!point.empty());
    const char* path = std::getenv("ME_GLASS_TABLE");
    FILE* table = path ? std::fopen(path, "a") : nullptr;
    if (table) std::setvbuf(table, nullptr, _IOLBF, 4096);  // several zones write at the same time
    int broken = 0, seen = 0, kept = 0, passed = 0;
    std::set<std::string> done;
    int session = 0;
    for (int way = 0; way < 3; ++way) for (bool left = true; left && session < 12; ++session) {
        // A level goes away while the panes of the others break: what is left waits for the next session.
        left = false;
        Flight f(data, stage, point);
        auto& w = f.w();
        auto* by = f.controller();
        std::vector<Object*> started;
        int started_here = 0;
        w.kismet()->set_action_observer([&](Object* op, int) { started.push_back(op); });
        // The events of a pane stay with its script; they go when its level goes.
        const auto still_there = [&](const Pane& pane) {
            const auto& all = w.kismet()->events();
            return std::find(all.begin(), all.end(), pane.events.front()) != all.end();
        };
        std::vector<std::pair<std::string, Pane>> rows;
        for (const auto& pane : panes(w)) rows.push_back({pane.script->path(), pane});
        for (const auto& [name, pane] : rows) {
            if ((way && !pane.barge) || done.count(kWays[way] + name)) continue;
            if (!still_there(pane)) {
                left = true;
                continue;
            }
            // The blow that broke another pane of this session may have reached this one too.
            if (started_here && gone(w, pane.glass.front())) {
                left = true;
                continue;
            }
            ++started_here;
            ++seen;
            started.clear();
            std::string wrong;
            const auto fault = [&](const std::string& text) { wrong += (wrong.empty() ? "" : ", ") + text; };
            auto* first = pane.glass.front();
            const Vec3 body{20, 20, 20};  // what her move sweeps, 0x011fa370
            std::vector<std::pair<Object*, Line>> shots, walks;
            const auto look = [&](Object* actor) {
                shots.push_back({actor, line_to(w, actor, {})});
                walks.push_back({actor, line_to(w, actor, body)});
            };
            std::string about;
            for (auto* actor : pane.glass) about += facts(w, actor) + "; ";
            if (gone(w, first)) fault("not there at the start");
            else look(first);
            const bool reached = !shots.empty() && shots.front().second.found;
            std::string note;
            if (!reached) note = "a solid thing of the level covers it";
            else if (way == 2 && !w.get_bool(first, "bInteractable")) note = "her move passes it by";
            if (!note.empty() && way == 2) {
                ++(reached ? passed : kept);
                if (reached && barge(w, first, "TdMove_Barge", shots.front().second)) fault("her move finds it");
            }
            // The first hit cracks the glass, a second one breaks it. The shoulder does both at once.
            const bool struck = way < 2 || note.empty();
            for (size_t hit = 0; struck && hit < pane.glass.size(); ++hit) {
                Object* now = nullptr;
                for (auto* actor : pane.glass) if (!gone(w, actor)) { now = actor; break; }
                if (!now || (way && hit)) break;
                if (hit) {
                    look(now);
                    if (reached && !shots.back().second.found) fault(names().str(now->name) + " stops no shot before");
                }
                if (way == 2 && now == first && !barge(w, now, "TdMove_Barge", shots.front().second)) fault("her move does not find it");
                if (way < 2) hurt(w, by, now, way ? "TdDmgType_Barge" : "TdDmgType_Bullet");
                for (int i = 0; i < 4; ++i) f.tick();
            }
            if (!still_there(pane)) {
                // Its level went away under the blow.
                left = true;
                --seen;
                continue;
            }
            done.insert(kWays[way] + name);
            if (struck) for (auto* actor : pane.glass) if (!gone(w, actor)) fault(names().str(actor->name) + " is still seen");
            if (struck) for (const auto& [actor, line] : shots) if (line.found && w.is_live(actor) && meets(w, actor, line.from, line.to, {}) >= 0) fault(names().str(actor->name) + " stops a shot after");
            if (struck) for (const auto& [actor, line] : walks) if (line.found && w.is_live(actor) && meets(w, actor, line.from, line.to, body) >= 0) fault(names().str(actor->name) + " stops her after");
            std::set<Object*> ran(started.begin(), started.end());
            int effects = 0, sounds = 0;
            for (auto* op : ran) {
                const auto type = apt::type_name(op);
                if (type == "SeqAct_ActorFactory") {
                    ++effects;
                    if (number(w, op, "SpawnedCount") < 1) fault(names().str(op->name) + "_" + std::to_string(op->export_index + 1) + " makes no effect");
                } else if (type == "SeqAct_TdPlaySound") {
                    ++sounds;
                    if (!w.get_object(op, "PlaySound")) fault("a sound without a cue");
                }
            }
            if (struck && !effects) fault("no effect starts");
            if (struck && !sounds) fault("no sound starts");
            broken += wrong.empty();
            if (table) std::fprintf(table, "%s\t%s\t%s\t%d\t%d\t%d\t%s\n", point.c_str(), name.c_str(), kWays[way], int(pane.glass.size()), effects, sounds, wrong.empty() ? ((struck ? "breaks" : "") + std::string(struck && !note.empty() ? ", " : "") + note).c_str() : wrong.c_str());
            else if (!wrong.empty()) std::printf("    %s %s: %s\n", name.c_str(), kWays[way], wrong.c_str());
            if (!wrong.empty()) std::printf("    %s %s: %s\n", name.c_str(), kWays[way], about.c_str());
        }
        for (const auto& [error, times] : w.event_errors()) std::printf("    error %s\n", error.c_str());
        for (const auto& native : w.vm().missing_natives()) std::printf("    missing %s\n", native.c_str());
        CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
    }
    if (table) std::fclose(table);
    std::printf("    %s: %d of %d blows as they should be, %d panes covered, %d passed by\n", point.c_str(), broken, seen, kept, passed);
    CHECK(seen > 0);
    CHECK_EQ(broken, seen);
    CHECK_EQ(kept, covered);
    CHECK_EQ(passed, passed_by);
}
}  // namespace

// Zone 0 has no pane, and zone 1 is another entry to levels of the zones 4 and 5.
TEST(me_glass_zone_2) { break_all(2, 0, 14); }
TEST(me_glass_zone_3) { break_all(3, 0, 14); }
TEST(me_glass_zone_4) { break_all(4); }
TEST(me_glass_zone_5) { break_all(5); }
TEST(me_glass_zone_6) { break_all(6); }
TEST(me_glass_zone_7) { break_all(7); }
TEST(me_glass_zone_8) { break_all(8); }

namespace {
// The gunfire at the two footbridges before the Plaza stands behind gates for the PhysX hardware: eleven invisible
// shooters, each aimed at a pane. Here Faith stands in the volume that starts each volley, as when she runs over the bridge.
struct Volley {
    Flight game;
    std::vector<Pane> glass;
    std::map<Object*, int> hits;  // by the script of a pane
    int gates = 0, fired = 0, planned = 0, hurt = 0, most_emitters = 0, most_particles = 0, heard = 0;

    explicit Volley(const char* data, const char* stage) : game(data, stage, "Elev_R1-St1"), glass(panes(game.w())) {}

    int emitters(int* particles = nullptr) {
        auto& w = game.w();
        int n = 0;
        for (auto* actor : w.actors()) {
            if (!actor || !w.is_live(actor) || !apt::is_a(actor, "Emitter") || apt::is_a(actor, "EmitterCameraLensEffectBase")) continue;
            ++n;
            if (particles) *particles += int(w.particle_life()->live_particles(w.get_object(actor, "ParticleSystemComponent")));
        }
        return n;
    }
    void run(uint32_t seed) {
        auto& w = game.w();
        auto* pawn = w.get_object(game.controller(), "Pawn");
        core_natives_seed(seed);
        std::vector<Object*> starts, shooters;
        for (auto* event : w.kismet()->events()) {
            if (event->path().find("Escape_St1_Spt.") != 0 || apt::type_name(event) != "SeqEvent_Touch") continue;
            for (auto* op : w.kismet()->linked_ops(event, nullptr, false))
                if (apt::type_name(op) == "SeqAct_TdPhysXGate") starts.push_back(event);
        }
        for (auto* op : w.linker().objects())
            if (op && op->props && op->path().find("Escape_St1_Spt.") == 0 && apt::type_name(op) == "SeqAct_TdDummyWeaponFire") {
                shooters.push_back(op);
                planned += number(w, op, "ShotsToFire");
            }
        std::map<Object*, int> before;
        for (auto& pane : glass) for (auto* event : pane.events) before[event] = number(w, event, "TriggerCount");
        int particles_before = 0;
        const int emitters_before = emitters(&particles_before);
        const Vec3 was = w.get_vec(pawn, "Location");
        for (auto* event : starts) {
            ++gates;
            const int health = number(w, pawn, "Health");
            w.set_vec(pawn, "Location", w.get_vec(w.get_object(event, "Originator"), "Location"));
            for (auto* op : w.kismet()->linked_ops(event, nullptr, false)) CHECK(w.kismet()->activate_input(op, 0));
            for (int i = 0; i < 90; ++i) {
                game.tick();
                int particles = -particles_before;
                most_emitters = std::max(most_emitters, emitters(&particles) - emitters_before);
                most_particles = std::max(most_particles, particles);
                for (auto* op : shooters) {
                    auto* shooter = w.get_object(op, "DummyPawn");
                    heard += w.is_live(shooter) && w.get_object(shooter, "Controller");
                }
            }
            hurt += health - number(w, pawn, "Health");
        }
        w.set_vec(pawn, "Location", was);
        for (auto* op : shooters) fired += number(w, op, "ShotsFired");
        for (auto& pane : glass) for (auto* event : pane.events)
            if (const int n = number(w, event, "TriggerCount") - before[event]) hits[pane.script] += n;
    }
};

struct OpenGates {
    const bool was = physx_gate_shots;
    explicit OpenGates(bool open) { physx_gate_shots = open; }
    ~OpenGates() { physx_gate_shots = was; }
};
}  // namespace

// TdDummyPawn.GetPawnViewLocation is the place of the gun's muzzle flash. The gun stands at the marker of its shooter.
TEST(me_glass_dummy_gun_fires_from_its_muzzle) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Flight game(data, stage, "Elev_R1-St1");
    auto& w = game.w();
    std::vector<Object*> shooters;
    for (auto* op : w.linker().objects())
        if (op && op->props && op->path().find("Escape_St1_Spt.") == 0 && apt::type_name(op) == "SeqAct_TdDummyWeaponFire") shooters.push_back(op);
    CHECK_EQ(shooters.size(), size_t(11));
    auto muzzle = [&](Object* op, bool aimed) {
        auto* shooter = w.get_object(op, "DummyPawn");
        CHECK(w.is_live(shooter));
        auto* gun = w.get_object(shooter, "Weapon");
        auto* flash = w.get_object(gun, "MuzzleFlashPSC");
        CHECK(flash);
        float m[4][4];
        std::memcpy(m, flash->props + w.prop_of(flash, "LocalToWorld")->offset, sizeof m);
        const Vec3 marker = w.get_vec(w.get_object(op, "Origin"), "Location"), target = w.get_vec(w.get_object(op, "Target"), "Location");
        const Vec3 d{m[3][0] - marker.x, m[3][1] - marker.y, m[3][2] - marker.z}, aim{target.x - marker.x, target.y - marker.y, target.z - marker.z};
        const float away = std::sqrt(d.x*d.x + d.y*d.y + d.z*d.z), length = std::sqrt(aim.x*aim.x + aim.y*aim.y + aim.z*aim.z);
        CHECK(away > 1.f && away < 150.f);  // the barrel of a rifle
        if (aimed) CHECK((d.x*aim.x + d.y*aim.y + d.z*aim.z) / (away * length) > .9f);  // and it points at the target
    };
    for (auto* op : shooters) {
        CHECK(w.kismet()->activate_input(op, 0));
        muzzle(op, false);
        game.tick();
        muzzle(op, true);
    }
}

// The helicopter over the roof before: its gunfire may pass, the force fields of its rotor may not, and one gate has both.
TEST(me_glass_gate_lets_only_gunfire_through) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    std::map<std::string, std::pair<int, int>> gates;  // of a level: opened, shut
    for (const auto& point : campaign::chapter_for_id("SP01b")->checkpoints) {
        if (point.zone < 5 || point.zone > 7) continue;
        Flight game(data, stage, point.name);
        std::map<std::string, std::pair<int, int>> here;
        for (auto* op : game.w().linker().objects()) {
            if (!op || !op->props || apt::type_name(op) != "SeqAct_TdPhysXGate" || (op->flags & RF_ClassDefaultObject)) continue;
            auto& count = here[op->path().substr(0, op->path().find('.'))];
            ++(game.w().kismet()->only_shots_behind(op) ? count.first : count.second);
        }
        for (const auto& [level, count] : here) gates[level] = count;
    }
    for (const auto& [level, count] : gates) std::printf("    %s: %d open, %d shut\n", level.c_str(), count.first, count.second);
    CHECK((gates["Escape_St1_Spt"] == std::pair{4, 0}));
    CHECK((gates["Escape_R1_Spt"] == std::pair{4, 5}));
}

TEST(me_glass_volley_waits_for_the_switch) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    OpenGates off(false);
    Volley v(data, stage);
    v.run(1);
    CHECK_EQ(v.gates, 4);
    CHECK_EQ(v.fired, 0);
    CHECK(v.hits.empty());
}

TEST(me_glass_volley_cracks_and_breaks) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    OpenGates on(true);
    int cracked = 0, broken = 0;
    for (uint32_t seed = 1; seed <= 6; ++seed) {
        Volley v(data, stage);
        v.run(seed);
        auto& w = v.game.w();
        CHECK_EQ(v.gates, 4);
        CHECK(v.fired >= v.planned);
        CHECK_EQ(v.hurt, 0);
        CHECK_EQ(v.heard, 0);  // HearNoise of a policeman asks for a shooter with a controller
        int one = 0, two = 0;
        for (auto& pane : v.glass) {
            const int hits = v.hits.count(pane.script) ? v.hits[pane.script] : 0;
            if (!hits) continue;
            const auto left = std::count_if(pane.glass.begin(), pane.glass.end(), [&](Object* a) { return !gone(w, a); });
            // The first shot leaves the cracked glass, the second one nothing.
            CHECK_EQ(int(left), hits == 1 ? 1 : 0);
            CHECK(gone(w, pane.glass.front()));
            ++(hits == 1 ? one : two);
        }
        CHECK(v.most_particles > 0);  // the splinters of the plain effect
        cracked += one;
        broken += two;
        std::printf("    seed %u: %d shots of %d, %d panes cracked, %d broken, at most %d emitters and %d particles more\n", seed, v.fired, v.planned, one, two, v.most_emitters, v.most_particles);
        for (const auto& [error, times] : w.event_errors()) std::printf("    error %s\n", error.c_str());
        CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
    }
    CHECK(cracked > 0 && broken > 0);
}
