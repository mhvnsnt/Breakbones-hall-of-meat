#include "core/game.h"
#include "core/actor_collision.h"
#include "core/kismet.h"
#include "core/movement.h"
#include "core/natives_engine.h"
#include "core/natives_gfx.h"

#include "core/scenario.h"
#include "core/ue_math.h"

#include "core/npc_notifies.h"
#include "core/streaming.h"
#include "core/sphinx/compiler.h"
#include "core/sphinx/fight.h"
#include "core/sphinx/runner.h"
#include "core/world.h"
#include "core/weapon_contact.h"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>

#include "core/props.h"
#include "core/vm.h"

using namespace amr;

namespace {

class Host final : public ScenarioHost {
public:
    int frame = -1;
    double now_ms() override {
        return std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    std::unique_ptr<Package> load_package(const std::string& path, bool, std::string* error) override {
        return Package::load_file(path, Package::Mode::kStream, error);
    }
    bool file_exists(const std::string& path) override { return std::ifstream(path).good(); }
    void log(const std::string& line) override { std::cout << line << '\n'; }
    void error(const std::string& line) override { std::cerr << "f" << frame << " " << line << '\n'; }
};

// Keep authored traces, but supply a floor under the isolated combat
// station after the authored approach witness. The streamed junk platform
// does not support falling actors in this fixture once they leave its rim.
struct CombatFloor final : CollisionWorld {
    GeometryCollisionWorld floor;
    CollisionWorld* original = nullptr;
    void support(Vec3 center) {
        if (collision_world() != this) {
            original = collision_world();
            set_collision_world(this);
        }
        floor.geometry.add_box({center.x,center.y,center.z-12.f},{650.f,650.f,12.f});
        floor.geometry.finalize();
    }
    void restore() { if (collision_world() == this) set_collision_world(original); }
    ~CombatFloor() override { restore(); }
    bool sweep_cylinder(const Vec3& a, const Vec3& b, float r, float h,
                        SweepHit* hit,const Vec3* delta,const LineTraceQuery* query) override {
        SweepHit first, second;
        const bool real = original && original->sweep_cylinder(a,b,r,h,&first,delta,query);
        const bool stage = floor.sweep_cylinder(a,b,r,h,&second,delta,query);
        if (hit && (real || stage)) *hit = real && (!stage || first.time <= second.time) ? first : second;
        return real || stage;
    }
    bool line_trace(const Vec3& a,const Vec3& b,const Vec3& e,SweepHit* hit,
                    const Object* only,float z,bool cull,SweepContact contact,const LineTraceQuery* query) override {
        SweepHit first, second;
        const bool real = original && original->line_trace(a,b,e,&first,only,z,cull,contact,query);
        // Only movement/support can see the added floor. Surface and aim
        // rays continue to consult the authored collision scene.
        const bool box_move = e.x != 0.f || e.y != 0.f || e.z != 0.f;
        const bool stage = box_move && !only && floor.line_trace(a,b,e,&second,nullptr,z,cull,contact,query);
        if (hit && (real || stage)) *hit = real && (!stage || first.time <= second.time) ? first : second;
        return real || stage;
    }
    const CollisionStats& stats() const override { return original ? original->stats() : floor.stats(); }
};
struct Encounter {
    std::string level;
    int entry;
    bool touch;
    const char* pawn_class;
    int health;
};

Object* resolve(const ScenarioFrame& frame, const std::string& level, int id) {
    for (const auto& pkg : frame.linker->packages())
        if (pkg->name() == level) return frame.linker->resolve(pkg.get(), id);
    return nullptr;
}

bool start(const ScenarioFrame& frame, const std::string& level, int id, bool touch) {
    auto& world = *frame.world;
    auto* entry = resolve(frame, level, id);
    if (!entry || !world.kismet()) return false;
    auto* originator = touch ? world.get_object(entry, "Originator") : entry->outer;
    const std::vector<int> outputs{0};
    const bool accepted = world.kismet()->activate_event(entry, originator, frame.game->pawn, &outputs);
    std::cout << "entry f" << frame.frame << ' ' << id << ' ' << entry->path() << " accepted=" << accepted << '\n';
    return accepted;
}

bool grant_vorpal(const ScenarioFrame& frame, int32_t level = 1) {
    auto& world = *frame.world;
    Object* blade = frame.linker->find_class("AliceGame.VorpalBlade");
    if (!blade) return false;
    return world.event_parms(frame.game->player_controller, "AddNewAliceWeapon",
        [&](Function* fn, uint8_t* parms) {
            for (const Property* p : fn->own_props) {
                if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm)) continue;
                if (p->pk == PropKind::Class) put_object(parms + p->offset, blade);
                if (p->pk == PropKind::Int) put_int(parms + p->offset, level);
            }
        });
}

void stage_alice(const ScenarioFrame& frame, Object* target, float distance, int32_t yaw_offset = 0) {
    auto& world = *frame.world;
    const auto location = world.get_vec(target, "Location");
    const auto rotation = world.get_rot(target, "Rotation");
    float forward[3];
    rot_to_vector(0, rotation.yaw + yaw_offset, forward);
    auto* alice = frame.game->pawn;
    world.set_vec(alice, "Location", {location.x + distance * forward[0],
                                     location.y + distance * forward[1], location.z});
    world.set_vec(alice, "Velocity", {});
    if (distance < 200.f) place_pawn_on_floor(world, alice);
    const Rot3 facing{0, rotation.yaw + yaw_offset + 32768, 0};
    world.set_rot(alice, "Rotation", facing);
    world.set_rot(alice, "DesiredRotation", facing);
    world.set_rot(frame.game->player_controller, "Rotation", facing);
}

// Single pose placement during the wind-up, using the previous animation
// sample to remove traversal/approach from the combat witness. The normal
// notify, shape test and damage dispatch still run on the next weapon tick.
void stage_blade_contact(const ScenarioFrame& frame, Object* target) {
    auto& world = *frame.world;
    Object* alice = frame.game->pawn;
    Object* blade = world.get_object(alice, "Weapon");
    if (!blade || !blade->is_a(frame.linker->find_class("AliceGame.VorpalBlade"))) return;
    auto component = [&](Object* actor) {
        const auto* field = world.prop_of(actor, "Mesh");
        Object* value = nullptr;
        if (field && actor->props) std::memcpy(&value, actor->props + field->offset, sizeof value);
        return value;
    };
    Object* mesh = component(blade);
    Object* target_mesh = component(target);
    auto first_asset = [&](Object* actor, const char* property) -> Object* {
        const auto* field = world.prop_of(actor, property);
        if (!field || field->pk != PropKind::Array || !actor->props) return nullptr;
        const auto& array = *reinterpret_cast<const ScriptArray*>(actor->props + field->offset);
        return array.num > 0 ? static_cast<Object**>(array.data)[0] : nullptr;
    };
    Object* attack_asset = first_asset(blade, "SelfCollisionPhysicsAsset");
    Object* target_asset = first_asset(target, "CollisionPhysicsAssets");
    if (!target_asset) target_asset = world.get_object(target_mesh, "PhysicsAsset");
    std::vector<MeleeBounds> blade_bounds, target_bounds;
    if (!weapon_melee_bounds(world, blade, mesh, attack_asset, blade_bounds, alice) ||
        !weapon_melee_bounds(world, target, target_mesh, target_asset, target_bounds)) return;
    const auto& a = blade_bounds.front();
    const auto& b = target_bounds.front();
    auto loc = world.get_vec(alice, "Location");
    loc.x += (b.min.x + b.max.x - a.min.x - a.max.x) * .5f;
    loc.y += (b.min.y + b.max.y - a.min.y - a.max.y) * .5f;
    loc.z += (b.min.z + b.max.z - a.min.z - a.max.z) * .5f;
    world.set_vec(alice, "Location", loc);
    world.set_vec(alice, "Velocity", {});
}

bool pending_blade_contact(World& world, Object* alice) {
    auto* weapon = world.get_object(alice,"Weapon");
    const auto* prop = world.prop_of(weapon,"MeleeAttackMessageArray");
    const auto* elem = prop_inner(prop);
    const auto* type = prop_struct_type(elem);
    const auto* kind = type ? type->find_prop(names().make("MeleeAttackMsg")) : nullptr;
    if (!kind || !weapon->props) return false;
    const auto& queue = *reinterpret_cast<const ScriptArray*>(weapon->props+prop->offset);
    const size_t stride = prop_element_stride(elem);
    for (int32_t i=0; queue.data && i<queue.num; ++i)
        if (static_cast<const uint8_t*>(queue.data)[size_t(i)*stride+kind->offset] == 1) return true;
    return false;
}

int32_t health(World& world, Object* pawn) {
    int32_t value{};
    if (const auto* p = world.prop_of(pawn, "Health"); p && pawn->props && p->pk == PropKind::Int)
        std::memcpy(&value, pawn->props + p->offset, sizeof value);
    return value;
}

// Run the cooked health programs with a spy for their engine side effects.
// This does not fire an event on the live fixture or force any pawn's HP.
struct HealthProgramProbe : sphinx::QueryPort, sphinx::AnimationPort {
    sphinx::Brain* brain = nullptr;
    bool attachment = false;
    int slot = -1;
    int destroy = -1;
    int loop_sound = -1;
    bool groups_enabled = false;
    std::vector<int> conditions, animations;
    std::vector<std::pair<int, bool>> shields;
    std::vector<std::string> steam;
    std::optional<sphinx::ActionToken> animation;

    void visit(sphinx::Handle, sphinx::Id, uint32_t cursor) override {
        slot = int(cursor);
        if (slot == 1 || slot == 18 || slot == 35) conditions.push_back(slot);
    }
    std::optional<int32_t> condition(sphinx::Handle, const sphinx::Inputs&, const sphinx::Condition& row) override {
        if (row.selector == sphinx::Selector::CheckCurrentConditionIndex) {
            return brain->variant();
        }
        if (row.selector == sphinx::Selector::CheckComponentAttach) return row.extra == 4 && attachment;
        return std::nullopt;
    }
    bool action(sphinx::Handle, const sphinx::Image& image, const sphinx::Action& node) override {
        const sphinx::Config fields{image, image.data().records[node.record].fields};
        switch (uint8_t(node.opcode)) {
            case 3: {
                const auto socket = fields.text("Socket");
                if (fields.integer("bAttach") && socket.substr(0, 9) == "Steam_FX_") steam.emplace_back(socket);
                break;
            }
            case 6: if (fields.integer("ComponentIndex", -1) == 2) destroy = slot; break;
            case 12: shields.emplace_back(fields.integer("ShieldIndex"), fields.integer("Actived") != 0); break;
            case 43: if (slot == 45) groups_enabled = true; break;
            case 44: if (fields.integer("bEnable")) loop_sound = fields.integer("SoundID"); break;
            default: break;
        }
        return true;
    }
    bool start(sphinx::ActionToken token, const sphinx::Animation& clip, std::string_view) override {
        animations.push_back(clip.index);
        animation = token;
        return true;
    }
    void release(sphinx::ActionToken, sphinx::AnimationEnd) override { animation.reset(); }

    sphinx::Status run(sphinx::Brain& runner, int hp, bool attached) {
        brain = &runner;
        attachment = attached;
        sphinx::Inputs in;
        in.health = hp;
        in.player_position = sphinx::Vec3{100,0,0};
        sphinx::Ports ports{*this, this};
        for (int i = 0; i < 80; ++i) {
            const auto status = brain->step(1.f/30.f, in, ports);
            if (status == sphinx::Status::Complete || status == sphinx::Status::Failed ||
                status == sphinx::Status::Transfer) return status;
            if (animation) brain->deliver_anim_end(*animation, sphinx::AnimationEnd::Completed);
        }
        return brain->status();
    }
};

bool verify_health_program_vectors(const ScenarioFrame& frame, const std::string& npc, bool madcap) {
    namespace sx = sphinx;
    const Package* package = nullptr;
    for (const auto& pkg : frame.linker->packages()) if (pkg->name() == npc) package = pkg.get();
    if (!package) return false;
    const auto compiled = sx::compile_level(*frame.linker, *package);
    if (!compiled.image) return false;
    const auto& image = *compiled.image;
    const auto pawn = image.find_pawn(npc, madcap ? 462 : 147);
    if (pawn == sx::invalid_id) return false;
    if (madcap) {
        const auto package_id = image.find_package(npc, 3648);
        if (sx::health_package(image, pawn, 16, 30) != package_id ||
            sx::health_package(image, pawn, 17, 30) != sx::invalid_id) return false;
        struct Case { int variant; bool attachment; int destroy, animation, next; std::vector<int> branches; };
        const Case rows[] = {
            {1, true, 5, 16, 1, {1}}, {2, true, 21, 26, 1, {1,18}},
            {0, false, 39, -1, 0, {1,18,35}}, {0, true, -1, -1, 0, {1,18,35}},
            {2, false, -1, -1, 0, {1,18,35}}, {1, true, 5, 16, 1, {1}}
        };
        for (const auto& test : rows) {
            HealthProgramProbe probe;
            auto brain = sx::Brain::create(compiled.image, pawn, {0,1}, {0,test.variant,0});
            const auto outcome = brain && brain->start(package_id) ? probe.run(*brain, 16, test.attachment) : sx::Status::Failed;
            if (outcome != sx::Status::Complete ||
                probe.destroy != test.destroy || probe.conditions != test.branches || brain->variant() != test.next ||
                probe.groups_enabled != (test.next == 0) ||
                probe.animations != (test.animation < 0 ? std::vector<int>{} : std::vector<int>{test.animation})) {
                std::cerr << "TV-0030 health branch mismatch variant=" << test.variant << " attachment="
                          << test.attachment << " destroy=" << probe.destroy << " slot=" << probe.slot
                          << " status=" << int(outcome) << " next_variant=" << (brain ? brain->variant() : -1)
                          << " groups=" << probe.groups_enabled << " animations=";
                for (auto index : probe.animations) std::cerr << ' ' << index;
                std::cerr << " branches=";
                for (auto index : probe.conditions) std::cerr << ' ' << index;
                std::cerr << '\n';
                return false;
            }
        }
    } else {
        struct Case { int hp, entry, tail; std::vector<std::pair<int,bool>> shields; int sound; std::vector<std::string> steam; };
        const Case rows[] = {{45,3791,3767,{{0,false},{0,true}},-1,{}},
                             {25,3790,3782,{},0,{"Steam_FX_01","Steam_FX_02","Steam_FX_04"}},
                             {20,3789,3767,{{1,true},{0,false}},-1,{}}};
        for (const auto& test : rows) {
            const auto package_id = image.find_package(npc, test.entry);
            HealthProgramProbe probe;
            auto brain = sx::Brain::create(compiled.image, pawn, {0,1});
            if (sx::health_package(image, pawn, test.hp, 50) != package_id || !brain || !brain->start(package_id) ||
                probe.run(*brain, test.hp, true) != sx::Status::Transfer ||
                brain->transfer().package != image.find_package(npc, test.tail) || brain->variant() != 1 ||
                probe.shields != test.shields || probe.loop_sound != test.sound || probe.steam != test.steam) {
                std::cerr << "TV-0030 EyePot health graph mismatch export=" << test.entry << " slot=" << probe.slot << '\n';
                return false;
            }
        }
        HealthProgramProbe probe;
        auto brain = sx::Brain::create(compiled.image, pawn, {0,1}, {0,1,0});
        if (!brain || !brain->start(image.find_package(npc, 3768)) ||
            probe.run(*brain, 20, true) != sx::Status::Complete || brain->variant() != 4 ||
            brain->location().cursor != 12 || !probe.animations.empty()) return false;
    }
    std::cout << "TV-0030 cooked health program vectors passed " << (madcap ? 6 : 4) << '\n';
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    bool prefix_test = false;
    bool release_packages = false;
    for (int i = 2; i < argc; ++i) {
        const std::string flag = argv[i];
        if (flag == "--verify-prefix" && !prefix_test) prefix_test = true;
        else if (flag == "--release-packages" && !release_packages) release_packages = true;
        else return 2;
    }
    const std::string family = argv[1];
    const bool grub = family == "doomgrub";
    const bool madcap_intro = family == "madcap-intro";
    const bool madcap_loss = family == "madcap-loss";
    const bool madcap = family == "madcap" || madcap_intro || madcap_loss;
    const bool eye_direct = family == "eyepot-direct";
    const bool eye_area = family == "eyepot-area";
    const bool eye_probe = eye_direct || eye_area;
    if (!grub && !madcap && family != "eyepot" && !eye_probe) return 2;
    const Encounter encounter = grub ? Encounter{"Chapter1_W1_VoT_06", 4099, false, "AliceGameDoomGrubPawn", 5}
        : madcap ? Encounter{"Chapter1_W1_JUNK_01", madcap_intro ? 2719 : 2730, false, "AliceGameMadcapPawn", 30}
                 : Encounter{"Chapter1_W1_TMaker_01", 2913, false, "AliceGameEyePotPawn", 50};
    const char* packages = std::getenv("AMR_PACKAGE_DIR");
    const char* coalesced = std::getenv("AMR_W1_COALESCED");
    if (!packages || !coalesced || !std::ifstream(coalesced).good() ||
        !std::ifstream(std::string(packages) + "/" + encounter.level + "_NPC.upk").good()) {
        std::cout << "W1 family cooked packages and Coalesced_INT.bin are required\n";
        return 77;
    }
    std::cout << std::unitbuf;
    Host host;
    ScenarioOptions opt;
    opt.package_dir = packages;
    opt.coalesced = coalesced;
    opt.release_packages = release_packages;
    opt.ticks = grub ? 1700 : madcap ? 4700 : eye_probe ? 240 : 2000;
    if (madcap_intro) {
        std::string input_error;
        if (!parse_input_schedule("accept:181-181,accept:220-220,accept:260-260", &opt.inputs, &input_error))
            return 2;
    }
    if (madcap_loss) {
        // Press and release once after the generic emitter finishes. There is
        // no saved checkpoint provider in this isolated scenario.
        std::string input_error;
        if (!parse_input_schedule("ui_accept:2357-2357", &opt.inputs, &input_error))
            return 2;
        // Record actual emitter completion, not a guessed death timeout.
        if (const char* trace = std::getenv("AMR_DEATH_PARTICLE_TRACE"))
            opt.particle_trace = trace;
    }
    opt.every = 30;
    opt.kismet_trace = true;
    opt.start = "w1_blade_approach";
    opt.levels = {"Chapter1_W1_P", encounter.level, encounter.level + "_S", encounter.level + "_NPC"};
    if (madcap) opt.levels.push_back("Chapter1_W1_JUNK_World");
    if (grub) {
        opt.levels.push_back("Chapter1_W1_VoT_06a");
        opt.levels.push_back("Chapter1_W1_VoT_06a_S");
    }
    const auto npc = encounter.level + "_NPC";
    bool admitted = false;
    bool spawned = false;
    bool input_ok = true;
    bool saw_grub_attack = false;
    bool saw_shield = false;
    bool complete = false;
    bool second_wave_clear = false;
    int shield_contacts = 0;
    bool one_expected_shield_hit = false;
    int launches = 0;
    int first_launch = -1;
    int direct_hits = 0;
    int area_windows = 0;
    int first_area_begin = -1;
    int area_hits = 0;
    int surface_rays = 0;
    int weapon_radius_hits = 0;
    CombatFloor combat_floor;
    std::unordered_set<Object*> supported;
    bool shield_dead = false;
    bool staged_direct = false;
    bool clean = true;
    int deaths = 0;
    int last_death = -1;
    int grub_death_outputs = 0;
    size_t next_trace = 0;
    std::string boundary;
    Object* first_pawn = nullptr;
    Object* blade_target = nullptr;
    int last_swing = -100;
    int swings = 0;
    float swing_distance = 100.f;
    int32_t swing_yaw = 0;
    std::map<Object*, int32_t> previous;
    int dead_frame = 0, pawn_timer_frame = 0, emitter_frame = 0, hidden_frame = 0;
    int completion_frame = 0, focus_release_frame = 0;
    bool death_hud_focused = false;
    uint64_t death_dialog_calls = 0;
    std::string last_death_state;
    const auto death_timer = names().make("PlayDeathRagdoll");
    const auto effect_timer = names().make("PlayDeadEffect");
    opt.frames.begin = [&](const ScenarioFrame& frame, float*) {
        host.frame = frame.frame;
        auto& world = *frame.world;
        if (frame.frame == 0 && streaming_instance()) {
            // The fixture packages are explicitly resident. Keep spatial
            // streaming from following the staged combat inputs to other rooms.
            streaming_instance()->set_view_location({1.e8f, 1.e8f, 1.e8f});
        }
        if (frame.frame == 2) {
            if (prefix_test && !grub && !madcap_intro && !eye_probe && !verify_health_program_vectors(frame, npc, madcap))
                return input_ok = false;
            admitted = start(frame, npc, encounter.entry, encounter.touch);
            if (!admitted || !grant_vorpal(frame, grub || madcap || eye_probe ? 1 : 3)) return input_ok = false;
            // Later encounters assume the completed weapon tutorial.
            world.set_bool(frame.game->pawn, "bCanCombat", true);
        }
        // Stop staging positions and sending Vorpal inputs once natural
        // damage enters Dead. Continue ticking the unmodified authored flow.
        if (madcap_loss && dead_frame) return true;
        if (eye_probe && launches == 1 && !staged_direct) {
            for (auto* object : world.actors()) {
                if (!world.is_live(object) || object->cls != frame.linker->find_class("AliceGame.EyepotProjectile")) continue;
                if (world.get_bool(object,"bInExplodeDamage") != eye_area) continue;
                const auto p = world.get_vec(object,"Location");
                const auto v = world.get_vec(object,"Velocity");
                const auto a = world.get_vec(object,"Acceleration");
                // Stage only Alice. Test the next swept contact, or enter
                // the settled explosion sphere after a real wall impact.
                constexpr float dt = 1.f / 30.f;
                const Vec3 point = eye_area ? Vec3{p.x+90.f,p.y,p.z} :
                    Vec3{p.x+(v.x+a.x*dt)*dt,p.y+(v.y+a.y*dt)*dt,p.z+(v.z+a.z*dt)*dt};
                auto* alice = frame.game->pawn;
                world.set_vec(alice,"Location",point);
                world.set_vec(alice,"Velocity",{});
                staged_direct = true;
                std::cout << "staged EyePot " << (eye_area ? "area" : "direct") << " shot f" << frame.frame << '\n';
                break;
            }
        }
        if (!grub && first_pawn && frame.frame == (madcap_intro ? 255 : madcap ? 42 : 91))
            stage_alice(frame, first_pawn, madcap ? 275.f : 1350.f);
        if (grub && first_pawn && frame.frame == 117)
            stage_alice(frame, first_pawn, 285.f);
        if (grub && frame.frame == 250 && !start(frame, npc, 4114, true))
            return input_ok = false;
        if (madcap && !madcap_intro && frame.frame >= 260) {
            if (frame.frame == 260 && !madcap_loss) {
                // Keep the scripted Alice inputs available for the long
                // secondary wave after witnessing the f255 damage packet.
                world.set_float(frame.game->pawn,"ClothDefence_Percent",.90f);
            }
            for (auto* target : world.actors()) {
                const auto found = previous.find(target);
                if (found == previous.end() || found->second <= 0 || !world.is_live(target) ||
                    !supported.insert(target).second) continue;
                const auto body = actor_shape(world,target);
                auto center = world.get_vec(target,"Location");
                center.z -= body.half_extent.z + 24.f;
                combat_floor.support(center);
                std::cout << "staged fixture floor f" << frame.frame << " z=" << center.z
                          << " target=" << target->path() << '\n';
            }
        }
        if (blade_target && world.is_live(blade_target) && health(world, blade_target) > 0) {
            const bool fixed_prefix = grub || (madcap && frame.frame < 260);
            if (fixed_prefix ? frame.frame == last_swing + 5 : pending_blade_contact(world,frame.game->pawn))
                stage_blade_contact(frame, blade_target);
        }
        if (!eye_probe && frame.frame >= (grub ? 170 : madcap ? 105 : 198) &&
            frame.frame - last_swing >= (grub || madcap ? 36 : 24)) {
            blade_target = nullptr;
            for (auto* object : world.actors()) {
                if (!previous.count(object) || !world.is_live(object) || health(world, object) <= 0 ||
                    world.get_bool(object, "bHidden")) continue;
                if (!blade_target) blade_target = object;
                const bool mini_turn = grub && frame.frame >= 310 && swings % 3 == 2;
                const bool desired_target = grub ? (object->archetype->export_index == 152) == mini_turn
                                                : object == first_pawn;
                if (desired_target) {
                    blade_target = object;
                    break;
                }
            }
            if (blade_target) {
                swing_distance = 98.f + 32.f * float(swings % 3);
                swing_yaw = (swings % 4) * 16384;
                if (!grub && !madcap && !npc_is_shield_active(world,blade_target,1))
                    swing_yaw = (swings % 2) * 16384;
                ++swings;
                stage_alice(frame, blade_target, swing_distance, swing_yaw);
                if (!grub && frame.frame > (madcap ? 260 : 197) &&
                    place_pawn_on_floor(world,frame.game->pawn))
                    actor_set_physics(world,frame.game->pawn,PHYS_Walking);
                last_swing = frame.frame;
                const bool sent = world.event(frame.game->player_controller, "VorpalBladeFirePress");
                auto* weapon = world.get_object(frame.game->pawn, "Weapon");
                std::cout << "vorpal f" << frame.frame << ' ' << blade_target->path() << " dispatched=" << sent
                          << " weapon=" << (weapon ? weapon->path() : "None") << '\n';
                if (!sent) return input_ok = false;
            }
        } else if (frame.frame == last_swing + 1 &&
                   !world.event(frame.game->player_controller, "VorpalBladeFireRelease")) {
            return input_ok = false;
        }
        return true;
    };
    opt.frames.end = [&](const ScenarioFrame& frame, double) {
        auto& world = *frame.world;
        for (auto* object : world.actors()) {
            if (!object || !object->archetype || !object->archetype->package ||
                object->archetype->package->name() != npc || !object->is_a(world.pawn_class()))
                continue;
            const auto hp = health(world, object);
            if (object->archetype->export_index == (grub ? 153 : madcap ? 461 : 146)) {
                saw_grub_attack |= grub && world.get_bool(object, "bSkipBlockingCheckWithAlice");
                saw_shield |= !grub && npc_can_shield(world, object);
            }
            auto it = previous.find(object);
            if (it != previous.end() && it->second == hp) continue;
            if (it != previous.end() && it->second > 0 && hp <= 0 &&
                object->cls == frame.linker->find_class(std::string("AliceGame.") + encounter.pawn_class)) {
                ++deaths;
                if (madcap && object->archetype->export_index == 461) shield_dead = true;
                last_death = frame.frame;
            }
            previous[object] = hp;
            std::cout << "pawn f" << frame.frame << " " << object->cls->path() << " arch="
                      << (object->archetype->export_index + 1) << " hp=" << hp << '\n';
            if (hp == encounter.health && object->cls == frame.linker->find_class(
                    std::string("AliceGame.") + encounter.pawn_class)) {
                if (!first_pawn) first_pawn = object;
                spawned = true;
            }
        }
        if (madcap_loss) {
            auto* alice = frame.game->pawn;
            auto* pc = frame.game->player_controller;
            const auto* sf = world.script_state(pc);
            const auto state = sf && sf->state ? names().str(sf->state->name) : std::string{};
            if (state == "Dead" && !dead_frame) dead_frame = world.frame();
            if (dead_frame) {
                const bool pawn_pending = world.is_timer_active(alice, death_timer, nullptr);
                const bool effect_pending = world.is_timer_active(pc, effect_timer, nullptr);
                auto* emitter = world.get_object(alice, "DeathParticleEmitter");
                const bool hidden = world.get_bool(alice, "bHidden");
                const int hp = health(world, alice);
                if (!pawn_pending && !pawn_timer_frame) pawn_timer_frame = world.frame();
                if (emitter && !emitter_frame) emitter_frame = world.frame();
                if (hidden && !hidden_frame) hidden_frame = world.frame();
                death_dialog_calls = 0;
                for (const auto& [call, count] : gfx_stats().action_script)
                    if (call.find("|_root.showDeath") != std::string::npos) death_dialog_calls += count;
                if (death_dialog_calls && !completion_frame) completion_frame = world.frame();
                auto* game = world.get_object(world.world_info(), "Game");
                auto* hud = world.get_object(game, "GFxHUDMenu");
                const bool capture = world.ui().runtime().captures();
                const bool focus = hud && world.ui().focused() == hud;
                if (completion_frame && focus && capture) death_hud_focused = true;
                if (death_hud_focused && !focus && !capture && !focus_release_frame)
                    focus_release_frame = world.frame();
                uint8_t level = 255;
                if (const auto* info = world.prop_of(pc, "respawn_info")) {
                    if (auto* type = prop_struct_type(info))
                        if (const auto* member = type->find_prop(names().make("Level")))
                            level = pc->props[info->offset + member->offset];
                }
                std::ostringstream line;
                line << "health=" << hp << " state=" << state
                     << " start=" << names().str(world.get_name(world.game_engine(), "StartStateName"))
                     << " physics=" << int(world.get_byte(alice, "Physics"))
                     << " collision=" << world.get_bool(alice, "bCollideActors")
                     << " ragdoll=" << world.get_bool(alice, "bInDeathRagdoll")
                     << " death_material=" << world.get_bool(alice, "bUseDeathMaterial")
                     << " move=" << int(world.get_byte(alice, "SpecialMove"))
                     << " pawn_timer=" << pawn_pending << " controller_timer=" << effect_pending
                     << " template=" << bool(world.get_object(alice, "DeathParticle"))
                     << " emitter=" << bool(emitter) << " hidden=" << hidden
                     << " hud=" << bool(hud)
                     << " dialog=" << death_dialog_calls << " focus=" << focus << " capture=" << capture
                     << " respawn_level=" << int(level)
                     << " confirm=" << world.get_bool(pc, "bConfirmToRespawn")
                     << " travel=" << world.ui().title_continue();
                if (line.str() != last_death_state) {
                    last_death_state = line.str();
                    std::cout << "Alice death f" << world.frame() << ' ' << last_death_state << '\n';
                }
            }
        }
        for (const auto& [message, count] : world.event_errors())
            std::cerr << "boundary f" << frame.frame << ' ' << message << " (" << count << ")\n";
        clean = world.event_errors().empty();
        if (auto* kismet = world.kismet()) {
            const auto& trace = kismet->trace_lines();
            for (; next_trace < trace.size(); ++next_trace) {
                const auto& line = trace[next_trace].second;
                if (line.find("finish sequence") != std::string::npos) {
                    if (line.find("W_DoomGrub_Spawner_Seq") != std::string::npos &&
                        line.find("\"NPC Dead\"") != std::string::npos) ++grub_death_outputs;
                    const char* finish = grub ? "Doom Grub Intro Done" : madcap ? "The combat finished"
                                                                                  : "PlatformA clear";
                    complete |= line.find(finish) != std::string::npos;
                }
                if (line.find("ShieldDamage ") != std::string::npos) {
                    ++shield_contacts;
                    one_expected_shield_hit |= line.find("f111 melee ") != std::string::npos &&
                        line.find(" row=0 shield_result=1 health=30") != std::string::npos;
                }
                if (line.find(" NPC projectile launch ") != std::string::npos) {
                    if (launches++ == 0) first_launch = world.frame();
                }
                if (line.find(" NPC projectile TakeDamage ") != std::string::npos) ++direct_hits;
                if (line.find(" NPC projectile radius TakeDamage ") != std::string::npos) ++area_hits;
                if (line.find(" NPC projectile radius begin ") != std::string::npos) {
                    if (area_windows++ == 0) first_area_begin = world.frame();
                }
                if (line.find("NPC weapon initial radius ray") != std::string::npos) ++surface_rays;
                if (line.find("NPC weapon radius TakeDamage") != std::string::npos) ++weapon_radius_hits;
                if (line.find("unresolved NPC initial radius query") != std::string::npos ||
                    line.find("unresolved NPC projectile") != std::string::npos ||
                    line.find("unresolved NPC weapon-radius shield") != std::string::npos ||
                    line.find("unresolved other-weapon shield contact") != std::string::npos) {
                    boundary = line;
                    std::cout << "fixture boundary f" << frame.frame << ' ' << line << '\n';
                    break;
                }
            }
        }
        if (madcap && complete && !second_wave_clear) {
            auto* receiver = resolve(frame, "Chapter1_W1_JUNK_01_S", 956);
            if (receiver && names().str(world.get_name(receiver, "EventName")) == "Second wave Madcap clear") {
                int32_t triggers{};
                const auto* count = world.prop_of(receiver, "TriggerCount");
                if (count && count->pk == PropKind::Int && receiver->props)
                    std::memcpy(&triggers, receiver->props + count->offset, sizeof triggers);
                if (triggers > 0) {
                    second_wave_clear = true;
                    std::cout << "Madcap second wave clear f" << world.frame() << '\n';
                }
            }
        }
        // Stop on the first unsupported combat operation rather than
        // continuing after a dropped hit or notify.
        const bool grub_settled = grub && complete && deaths == 4 && grub_death_outputs == 4 &&
                                  frame.frame >= last_death + 100;
        const bool family_settled = !grub && complete && deaths > 0 &&
            frame.frame >= last_death + (madcap ? 180 : 240);
        if (madcap_loss && dead_frame)
            return clean && world.frame() < dead_frame + 180;
        return clean && boundary.empty() && !grub_settled && !family_settled &&
               !(eye_direct && direct_hits && area_windows && frame.frame >= 174) &&
               !(eye_area && area_hits && frame.frame >= 191);
    };
    ScenarioStats stats;
    const int result = run_scenario(host, opt, &stats);
    std::cout << "fixture receipt ticks=" << stats.ticks_done << " family_deaths=" << deaths
              << " grub_death_outputs=" << grub_death_outputs << " attack_override=" << saw_grub_attack
              << " shields_active=" << saw_shield << " shield_contacts=" << shield_contacts
              << " launches=" << launches << " first_launch=" << first_launch << " direct_hits=" << direct_hits << " area_hits=" << area_hits << " area_windows=" << area_windows << " surface_rays=" << surface_rays
              << " weapon_radius_hits=" << weapon_radius_hits << " completion=" << complete
              << " second_wave_clear=" << second_wave_clear << '\n';
    if (result || !admitted || !spawned || !input_ok || !clean) return 1;
    if (madcap_loss) {
        std::cout << "Alice loss receipt dead=" << dead_frame << " pawn_timer=" << pawn_timer_frame
                  << " emitter=" << emitter_frame << " hidden=" << hidden_frame
                  << " show_death=" << completion_frame << " dialog=" << death_dialog_calls
                  << " focus_release=" << focus_release_frame << '\n';
        return !(dead_frame && pawn_timer_frame > dead_frame && emitter_frame > pawn_timer_frame &&
                 hidden_frame > emitter_frame && completion_frame > emitter_frame &&
                 death_dialog_calls == 1 && focus_release_frame == 2359);
    }
    if (!prefix_test) return !(deaths > 0 && complete && boundary.empty());
    // Prefix regressions assert positive witnesses. A missing actor, a lost
    // output or a different boundary must not pass as a completed encounter.
    if (grub) return !(deaths == 4 && grub_death_outputs == 4 && saw_grub_attack && complete);
    if (madcap_intro) return 0;
    if (madcap) return !(saw_shield && one_expected_shield_hit && shield_dead && surface_rays > 0 &&
                        weapon_radius_hits > 0 && deaths == 5 && complete && second_wave_clear);
    if (eye_direct) return !(launches == 1 && direct_hits == 1 && area_windows == 1 && area_hits == 0);
    if (eye_area) return !(launches == 1 && direct_hits == 0 && area_windows == 1 && first_area_begin == 182 &&
                          area_hits == 1);
    return !(saw_shield && launches > 0 && first_launch == 166 && area_windows > 0 && deaths == 1 && complete);
}
