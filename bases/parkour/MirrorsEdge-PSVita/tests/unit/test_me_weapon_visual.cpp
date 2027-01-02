#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <stdexcept>
#include <set>
#include <string>
#include <vector>

#include "core/animtree.h"
#include "core/audio_runtime.h"
#include "core/me_decal_marks.h"
#include "core/me_runtime.h"
#include "core/me_world.h"
#include "core/mesh.h"
#include "core/particle_source.h"
#include "core/ue_math.h"
#include "test.h"
#include "vita/me_characters.h"
#include "vita/me_mark_draw.h"

using namespace amr;

namespace {

struct WeaponTestOptions {
    AudioRuntimeOptions previous = audio_options();
    vita::SkinImpl skin = vita::skin_impl();
    WeaponTestOptions() {
        AudioRuntimeOptions options;
        if (const char* banks = std::getenv("ME_AUDIO_BANKS"))
            options.asset_dir = std::string(banks) + "/FRA";
        audio_set_options(options);
        vita::set_skin_impl(vita::SkinImpl::Neon);
    }
    ~WeaponTestOptions() {
        audio_set_options(previous);
        vita::set_skin_impl(skin);
    }
};

}  // namespace

namespace {
void give(Function* fn, uint8_t* args, const char* name, const void* data, size_t size) {
    auto* p = fn->find_prop(names().make(name));
    if (!p) throw std::runtime_error(name);
    std::memcpy(args + p->offset, data, size);
}

// The same mark with a picture that multiplies the frame, then with one that adds light as on glass.
void marks_are_drawn(World& w) {
    const auto path = w.get_object(w.decal_marks()->marks().front().component, "DecalMaterial")->path();
    const auto dir = std::filesystem::temp_directory_path() / ("marks-" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(dir);
    for (const bool light : {false, true}) {
        std::ofstream(dir / "marks.tsv") << "sheet\t2\t0\nshines\t2\t0.6\n" << path << (light ? "\t3\t0.5\n" : "\t3\n");
        vita::MeMarkDraw draw;
        std::string why;
        const bool loaded = draw.load(w, dir.string(), why);
        CHECK(loaded);
        // The picture of a mark is chosen at its birth.
        w.decal_marks()->attached(w.decal_marks()->marks().front().component);
        draw.capture(w);
        std::vector<vita::SceneVertex> out(vita::MeMarkDraw::kCorners);
        const auto& now = w.decal_marks()->marks().back();
        CHECK_EQ(draw.write(0, out.data()), draw.corners());
        CHECK_EQ(draw.plain(), light ? size_t(0) : now.corners.size());
        CHECK_EQ(draw.shines().size(), size_t(light));
        for (size_t i = 0; i < draw.corners(); ++i) CHECK(half_to_float(out[i].u) >= .5f && half_to_float(out[i].v) >= .5f);  // the last of four cells
        for (const auto& one : draw.shines()) {
            const Vec3 n = w.get_vec(now.component, "HitNormal");
            CHECK(std::fabs(std::fabs(one.normal[0] * n.x + one.normal[1] * n.y + one.normal[2] * n.z) - 1) < .01f);
            const float before[3] = {one.at[0] + n.x * 100, one.at[1] + n.y * 100, one.at[2] + n.z * 100};
            CHECK(one.strength(before) < .15f && one.count == now.corners.size());
        }
    }
    std::filesystem::remove_all(dir);
}

// The scripts keep 100 marks, the oldest goes first. Each lives 30 seconds (0x00fc3940).
void marks_end(World& w) {
    auto& marks = *w.decal_marks();
    if (marks.marks().empty()) return;
    const auto manager = std::find_if(w.actors().begin(), w.actors().end(), [](Object* o) { return apt::is_a(o, "DecalManager"); });
    CHECK(manager != w.actors().end());
    if (manager == w.actors().end()) return;
    auto* first = marks.marks()[0].component;
    auto* material = w.get_object(first, "DecalMaterial");
    auto* on = w.get_object(first, "HitComponent");
    const Vec3 at = w.get_vec(first, "Location");
    const Rot3 way = w.get_rot(first, "Orientation");
    const float side = 12, thick = 10, life = 30;
    const auto shoot = [&] {
        w.event_parms(*manager, "SpawnDecal", [&](Function* fn, uint8_t* args) {
            give(fn, args, "DecalMaterial", &material, sizeof material);
            give(fn, args, "DecalLocation", &at, sizeof at);
            give(fn, args, "DecalOrientation", &way, sizeof way);
            for (const char* k : {"Width", "Height"}) give(fn, args, k, &side, sizeof side);
            give(fn, args, "Thickness", &thick, sizeof thick);
            give(fn, args, "HitComponent", &on, sizeof on);
            give(fn, args, "InDecalLifeSpan", &life, sizeof life);
        });
    };
    for (int i = 0; i < 120; ++i) shoot();
    CHECK_EQ(marks.marks().size(), size_t(100));
    std::set<Object*> each;
    for (const auto& mark : marks.marks()) each.insert(mark.component);
    CHECK_EQ(each.size(), size_t(100));
    marks.tick(*manager, 29.9f);
    CHECK_EQ(marks.marks().size(), size_t(100));
    marks.tick(*manager, .2f);
    CHECK_EQ(marks.marks().size(), size_t(0));
    shoot();  // from the pool
    CHECK_EQ(marks.marks().size(), size_t(1));
    marks.tick(*manager, 31);
}

// Four emitters take turns (0x01262550) and stay before the camera (0x01262260).
void sparks_of_a_hit(World& w, Object* manager, Object* pawn) {
    CHECK(manager != nullptr);
    if (!manager) return;
    for (int hit = 0; hit < 5; ++hit) {
        const auto* slots = w.prop_of(manager, "DirectionalParticleSystemSlots");
        Object* emitter = nullptr;
        std::memcpy(&emitter, manager->props + slots->offset + (hit % 4) * slots->elem_size +
                    prop_struct_type(slots)->find_prop(names().make("EffectEmitter"))->offset, sizeof emitter);
        CHECK(emitter != nullptr);
        if (!emitter) return;
        auto* sparks = w.get_object(emitter, "ParticleSystemComponent");
        w.set_float(manager, "SpazzElapse", 0);
        const Vec3 dir{1, 0, 0};
        const int damage = 1;
        const uint8_t bullet = 0;
        w.event_parms(manager, "DisplayHit", [&](Function* fn, uint8_t* args) {
            give(fn, args, "HitDir", &dir, sizeof dir);
            give(fn, args, "Damage", &damage, sizeof damage);
            give(fn, args, "DamageType", &bullet, sizeof bullet);
        }, {}, true);
        auto* system = w.get_object(sparks, "Template");
        CHECK(system && system == w.get_object(w.get_object(manager, "BulletHitEffect"), "Particles"));
        CHECK(w.get_bool(sparks, "bAttached") && w.get_bool(sparks, "bIsActive") && w.get_object(sparks, "Owner") == pawn);
        const Vec3 at = w.get_vec(sparks, "Translation");
        std::printf("sparks %s at %.1f %.1f %.1f of her\n", system ? system->path().c_str() : "-", at.x, at.y, at.z);
        const float far = std::sqrt(at.x * at.x + at.y * at.y + at.z * at.z);
        CHECK(far > 20 && far < 200);
    }
}
}  // namespace

TEST(me_weapon_visual_sp00_disarm_and_fire) {
    const char* data = std::getenv("ME_SIM_PERF_PACK");
    const char* alc = std::getenv("ME_SIM_PERF_ALC");
    const char* dir = std::getenv("ME_CHARACTER_DIR");
    if (!data || !alc || !dir) return;
    WeaponTestOptions options;
    MeRuntime runtime;
    if (!runtime.boot(data, "FRA", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 boot failed");
    MeWorld session(runtime);
    std::string error;
    if (!session.prepare(alc, error)) throw std::runtime_error(error);
    MeProfile profile = default_me_profile();
    auto& hud = session.enable_hud(MeHudLanguage::FRA);
    hud.bind_profile(&profile);
    hud.set_resume_only(false);
    const auto game = session.start();
    if (!game.error.empty() || !game.pawn) throw std::runtime_error("SP00 start failed " + game.error);
    auto& w = session.world;
    vita::MeCharacters cast;
    if (!cast.load(w, dir, error)) throw std::runtime_error(error);
    const bool weapons = cast.weapon_warning().empty();
    if (!weapons) {
        // A pre-weapon pack must still render the original three streams.
        CHECK(cast.weapon_warning().find("cannot open ") == 0);
        CHECK(cast.weapon_warning().find("/weapon-") != std::string::npos);
        CHECK(cast.instance_meshes == std::vector<int>{0});
        CHECK(cast.npcs.size() == 1 && cast.visible.size() == 1);
    } else if (cast.instance_meshes != std::vector<int>{0, 1, 1, 1} ||
               cast.npcs.size() != 2 || cast.visible.size() != 4) {
        throw std::runtime_error("SP00 must share one weapon mesh across the three instances");
    }
    std::vector<vita::AliceDrawVertex> arms(cast.upper.vertices.size());
    std::vector<vita::AliceDrawVertex> legs(cast.parts[0].vertices.size());
    std::vector<vita::AliceDrawVertex> body(cast.npcs[0].vertices.size());
    PlayerCameraPOV view;
    int frame = 0;
    auto step = [&](int count, uint32_t buttons = 0, uint8_t ly = 128,
                    uint8_t lx = 128, uint8_t rx = 128, uint8_t ry = 128) {
        PadSample pad{};
        pad.dt = 1.f / 30.f;
        pad.buttons = buttons;
        pad.ly = ly;
        pad.lx = lx;
        pad.rx = rx;
        pad.ry = ry;
        for (int i = 0; i < count; ++i) {
            hud.tick((frame + 1) * 1000 / 30 - frame * 1000 / 30);
            ++frame;
            if (!session.tick_pad(pad) || !session.player_view(view, error) || !cast.capture(w))
                throw std::runtime_error("SP00 pose unavailable " + error);
            if (weapons) CHECK(!cast.visible[1] || !cast.visible[2]);
        }
    };
    for (int i = 0; i < 720 && hud.state().prompt.find("[L]") == std::string::npos; ++i) step(1);
    step(20);
    if (!weapons) {
        CHECK(cast.skin(arms.data(), legs.data(), body.data()));
        return;
    }
    CHECK(!cast.visible[1] && !cast.visible[2]);
    step(5, MeL1);
    step(65);
    step(15, MeL2);
    step(12);
    CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Objectives);
    CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Resume);
    step(15);
    const int32_t challenge = 30;
    CHECK(w.event_parms(game.game, "StartMovementChallenge", [&](Function* fn, uint8_t* args) {
        auto* p = fn->find_prop(names().make("Index"));
        if (!p || p->pk != PropKind::Int) throw std::runtime_error("invalid challenge index");
        std::memcpy(args + p->offset, &challenge, sizeof challenge);
    }));
    CHECK(w.event(game.game, "ReStartCurrentMovementChallenge"));
    step(20);
    auto locked = [&] { return w.get_byte(game.player_controller, "bIgnoreMoveInput") ||
                               w.get_byte(game.player_controller, "bIgnoreLookInput"); };
    for (int i = 0; i < 320 && locked(); ++i) step(1);
    step(8);
    CHECK(!locked() && cast.visible[0] && cast.visible[2]);

    // Both components must follow the socket in the pose that was actually
    // rendered. A bind-pose gun, or applying the pawn's root track twice,
    // puts the vertices outside this radius or outside the view.
    const auto& mesh = cast.npcs[1];
    std::vector<vita::AliceDrawVertex> local(mesh.vertices.size()), other(mesh.vertices.size());
    auto draw = [&](Object* pawn, bool first_person) {
        auto* comp = apt::property(w.get_object(pawn, "Weapon"), "Mesh").object();
        const auto attachment = w.skeletal_attachment(comp);
        CHECK(attachment.parent == apt::property(pawn, first_person ? "Mesh1p" : "Mesh3p").object());
        CHECK(attachment.socket == names().make("WeaponSocket"));
        const auto* parent = w.find_animtree_runtime(attachment.parent);
        Vec3 socket;
        if (!parent || !parent->bone_transform(names().make("RightWeapon"), 0, &socket, nullptr))
            throw std::runtime_error("missing weapon bone");
        CHECK(cast.skin(arms.data(), legs.data(), body.data(), local.data(), other.data()));
        float forward[3], right[3], up[3];
        rot_axes(view.rotation.pitch, view.rotation.yaw, view.rotation.roll, forward, right, up);
        const float tangent = std::tan(view.fov * .008726646f);
        size_t in_view = 0;
        for (const auto& v : first_person ? local : other) {
            const float dx = v.x - socket.x, dy = v.y - socket.y, dz = v.z - socket.z;
            if (!(dx*dx + dy*dy + dz*dz < 25.f*25.f))
                throw std::runtime_error("weapon geometry detached from the socket");
            auto dot = [&](float* a) { return (v.x-view.location.x)*a[0] +
                (v.y-view.location.y)*a[1] + (v.z-view.location.z)*a[2]; };
            const float depth = dot(forward);
            if (depth >= session.near_clip() && std::abs(dot(right)) < depth*tangent &&
                std::abs(dot(up)) < depth*tangent*544.f/960.f) ++in_view;
        }
        CHECK(in_view > mesh.vertices.size() / 2);
        return comp;
    };
    auto* ai = w.get_object(game.game, "AiTutorialController");
    auto* partner = w.get_object(ai, "Pawn");
    auto* held = draw(partner, false);
    w.set_bool(held, "bOnlyOwnerSee", true);
    CHECK(cast.capture(w) && cast.visible[0] && !cast.visible[2]);
    w.set_bool(held, "bOnlyOwnerSee", false);
    // Jitter all three axes for a reproducible off-centre approach.
    std::mt19937 input(42);
    for (int i = 0; i < 16; ++i) {
        const auto ly = std::uniform_int_distribution<int>(0, 11)(input);
        const auto lx = std::uniform_int_distribution<int>(133, 183)(input);
        const auto rx = std::uniform_int_distribution<int>(102, 124)(input);
        step(1, 0, ly, lx, rx);
    }
    step(3, MeTriangle);
    CHECK(w.get_byte(game.pawn, "MovementState") == 18 && cast.visible[2]);
    for (int i = 0; i < 150; ++i) {
        step(1);
        CHECK(cast.visible[1] || cast.visible[2]);
    }
    CHECK(cast.visible[1] && !cast.visible[2]);
    step(15, 0, 128, 128, 255);
    auto* gun = draw(game.pawn, true);
    w.set_bool(gun, "HiddenGame", true);
    CHECK(cast.capture(w) && cast.first_person_visible() && !cast.visible[1]);
    w.set_bool(gun, "HiddenGame", false);
    w.set_bool(gun, "bOwnerNoSee", true);
    CHECK(cast.capture(w) && !cast.visible[1]);
    w.set_bool(gun, "bOwnerNoSee", false);
    CHECK(cast.capture(w) && cast.visible[1]);

    // StandFire has a single encoded clip and separate tracks for the
    // player's arm skeleton and the gun's moving slide.
    auto slide = [&] {
        const auto it = std::find_if(mesh.bones.begin(), mesh.bones.end(),
                                     [](const auto& bone) { return bone.name == "Wep_Slide"; });
        std::vector<BoneXform> pose;
        const auto* tree = w.find_animtree_runtime(gun);
        if (!tree || it == mesh.bones.end() || !tree->live_render_bones(&pose))
            throw std::runtime_error("missing weapon pose");
        return pose.at(size_t(it - mesh.bones.begin())).pos.z;
    };
    const float rest = slide();
    step(3, MeSquare);
    CHECK(std::abs(slide() - rest) > .5f);
    CHECK(draw(game.pawn, true) == gun);
    const auto* arms_tree = w.find_animtree_runtime(w.skeletal_attachment(gun).parent);
    const auto* gun_tree = w.find_animtree_runtime(gun);
    const auto fire = names().make("StandFire");
    CHECK(arms_tree && gun_tree && gun_tree->find_sequence(fire) &&
          gun_tree->find_sequence(fire) == arms_tree->find_sequence(fire));
    step(8);
    CHECK_NEAR(slide(), rest, .01f);
    // That bullet went into the sky. The next one meets the roof and leaves its mark there (0x00fc73f0).
    auto* eyes = w.get_object(game.pawn, "Controller");
    const auto ahead = w.get_rot(eyes, "Rotation");
    step(12, 0, 128, 128, 128, 255);
    std::printf("she looks from %d to %d\n", ahead.pitch, w.get_rot(eyes, "Rotation").pitch);
    step(3, MeSquare);
    step(8);
    const auto& marks = w.decal_marks()->marks();
    std::printf("marks %zu faces %zu material %s\n", marks.size(), marks.empty() ? 0 : marks[0].corners.size() / 3,
                marks.empty() ? "-" : w.get_object(marks[0].component, "DecalMaterial")->path().c_str());
    CHECK(!marks.empty());
    for (const auto& mark : marks) {
        const Vec3 at = w.get_vec(mark.component, "Location"), n = w.get_vec(mark.component, "HitNormal");
        CHECK(!mark.corners.empty() && mark.shown);
        // `new` with a template: the flags of its word come along, not only the last one of the class.
        CHECK(w.get_bool(mark.component, "bProjectOnBSP") && w.get_bool(mark.component, "bProjectOnStaticMeshes"));
        for (const auto& c : mark.corners)
            CHECK(std::abs((c.at.x - at.x) * n.x + (c.at.y - at.y) * n.y + (c.at.z - at.z) * n.z) < 8.f);
    }
    if (marks.size() == 1) marks_are_drawn(w);
    marks_end(w);
    sparks_of_a_hit(w, w.get_object(w.get_object(w.get_object(game.pawn, "Controller"), "myHUD"), "EffectManager"), game.pawn);
    step(26);
    CHECK(!cast.visible[3]);
    step(3, MeTriangle);
    std::vector<vita::AliceDrawVertex> dropped(mesh.vertices.size());
    int drawn = 0, lit = 0;
    const auto* pickup = w.linker().find_class("TdGame.TdPickup");
    const auto look_at = [&](Object* o) {
        const Vec3 at = w.get_vec(o, "Location"), to{at.x - view.location.x, at.y - view.location.y, at.z - view.location.z};
        w.set_rot(game.player_controller, "Rotation", {int(std::atan2(to.z, std::hypot(to.x, to.y)) * 10430.378f),
                                                       int(std::atan2(to.y, to.x) * 10430.378f), 0});
    };
    for (int i = 0; i < 90; ++i) {
        for (auto* o : w.actors())  // it is empty, and goes once nobody sees it
            if (w.is_live(o) && o->is_a(pickup)) look_at(o);
        step(1);
        if (!cast.visible[3]) continue;
        ++drawn;
        lit += cast.take_dropped_light();
        const auto last = dropped;
        if (i == 89) for (auto& v : dropped) v.z = -1.e9f;
        CHECK(cast.skin(arms.data(), legs.data(), body.data(), local.data(), other.data(), dropped.data()));
        if (i < 89) continue;
        // It lies still: this slot of the ring has its vertices already.
        CHECK(std::all_of(dropped.begin(), dropped.end(), [](const auto& v) { return v.z == -1.e9f; }));
        dropped = last;
    }
    CHECK(!w.get_object(game.pawn, "Weapon") && !cast.visible[1] && cast.visible[2]);
    look_at(partner);  // the lesson goes on with him
    // The one that she threw away lies on the floor before her.
    const Vec3 her = w.get_vec(game.pawn, "Location");
    float low = 1.e9f, far = 0;
    for (const auto& v : dropped) {
        low = std::min(low, v.z);
        far = std::max(far, std::hypot(v.x - her.x, v.y - her.y));
    }
    const float floor = her.z - w.get_float(w.get_object(game.pawn, "CylinderComponent"), "CollisionHeight");
    std::printf("dropped weapon drawn for %d ticks, lowest point %.2f over her floor, %.0f units from her\n", drawn, low - floor, far);
    CHECK_EQ(lit, 2);  // in the air and where it lies
    CHECK(drawn > 40 && cast.visible[3] && std::fabs(low - floor) < 6 && far < 400);

    // The front disarm plays the same sequence on two skeletons. Simulate
    // removing its level, then just the weapon mesh, during playback.
    step(14, 0, 0);
    step(17);
    step(3, MeTriangle);
    step(28);
    auto* weapon = apt::property(w.get_object(partner, "Weapon"), "Mesh").object();
    auto* parent = w.skeletal_attachment(weapon).parent;
    const auto* rig = w.find_animtree_runtime(parent);
    const auto* attachment = w.find_animtree_runtime(weapon);
    auto* clip = rig ? rig->find_sequence(names().make("SnatchFwd")) : nullptr;
    if (!clip || !attachment) throw std::runtime_error("missing SnatchFwd");
    auto bound = [&](const AnimTreeRuntime* tree) {
        return std::any_of(tree->nodes().begin(), tree->nodes().end(), [&](auto* node) {
            return w.get_object(node, "AnimSeq") == clip;
        });
    };
    CHECK(bound(rig) && bound(attachment));
    animtree_remove_level(w, {clip});
    if (w.find_animtree_runtime(parent) != rig || w.find_animtree_runtime(weapon) != attachment)
        throw std::runtime_error("clip removal invalidated a live tree");
    CHECK(!bound(rig) && !bound(attachment));
    animtree_remove_level(w, {w.get_object(weapon, "SkeletalMesh")});
    CHECK(w.find_animtree_runtime(parent) == rig && !w.find_animtree_runtime(weapon));
    CHECK(cast.capture(w) && cast.visible[0] && !cast.visible[2]);
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}
