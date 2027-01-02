#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/kismet.h"
#include "core/me_sp01.h"
#include "core/particle_life.h"
#include "core/ue_math.h"
#include "test.h"

using namespace amr;

TEST(me_barge_sp00_shoulder_kick_and_misses) {
    const char* data = std::getenv("ME_SIM_PERF_PACK");
    const char* alc = std::getenv("ME_SIM_PERF_ALC");
    if (!data && !alc) return;
    if (!data || !alc) throw std::runtime_error("SP00 requires ME_SIM_PERF_PACK and ME_SIM_PERF_ALC");
    MeRuntime runtime;
    if (!runtime.boot(data, "FRA", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 boot failed");
    MeProfile profile = default_me_profile();
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    auto& w = session.world;
    auto& hud = session.enable_hud(MeHudLanguage::FRA);
    hud.bind_profile(&profile);
    hud.set_resume_only(false);
    const auto game = session.start();
    if (!game.pawn || !game.error.empty()) throw std::runtime_error("SP00 start failed " + game.error);
    auto pawn = [&] { return w.get_object(game.player_controller, "Pawn"); };
    auto position = [&] { return w.get_vec(pawn(), "Location"); };
    auto track = [&] { return w.get_byte(game.game, "ActiveMovementChallenge"); };
    auto move = [&] { return w.get_byte(pawn(), "MovementState"); };
    int frame = 0;
    auto hold = [&](int count, uint32_t buttons = 0, int ly = 128, int lx = 128) {
        PadSample pad;
        pad.dt = 1.f / 30;
        pad.buttons = buttons;
        pad.ly = ly;
        pad.lx = lx;
        for (int i = 0; i < count; ++i) {
            hud.tick(++frame % 3 ? 33 : 34);
            if (!session.tick_pad(pad)) throw std::runtime_error("SP00 playback stopped");
            if (!w.event_errors().empty()) throw std::runtime_error(w.event_errors().begin()->first);
            if (!w.vm().missing_natives().empty()) throw std::runtime_error(*w.vm().missing_natives().begin());
        }
    };

    // Let the authored intro release its input locks before restarting a track.
    for (int i = 0; i < 1200 && hud.state().prompt.find("[L]") == std::string::npos; ++i) hold(1);
    hold(20);
    hold(5, MeL1);
    hold(65);
    hold(15, MeL2);
    hold(12);
    CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Objectives);
    CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Resume);
    hold(15);
    CHECK_EQ(track(), 1);
    auto restart = [&] {
        CHECK(w.event_parms(game.game, "StartMovementChallenge", [](Function* fn, uint8_t* args) {
            auto* p = fn->find_prop(names().make("Index"));
            if (!p || p->pk != PropKind::Int) throw std::runtime_error("invalid challenge index");
            const int32_t barge = 9;
            std::memcpy(args + p->offset, &barge, sizeof barge);
        }));
        CHECK(w.event(game.game, "ReStartCurrentMovementChallenge"));
        hold(30);
        CHECK_EQ(track(), 9);
    };
    restart();

    // Identify the ray-only damage proxy and solid leaf independently from
    // the same view. The actor pivot must work at the cooked nonuniform scale.
    const auto start = position();
    float dir[3];
    rot_to_vector(0, w.get_rot(pawn(), "Rotation").yaw, dir);
    const Vec3 end{start.x + dir[0] * 600, start.y + dir[1] * 600, start.z};
    const auto ray = session.collision.trace(start, end);
    const auto leaf = session.collision.trace(start, end, {.1f, .1f, .1f});
    CHECK(ray.actor && w.get_bool(ray.actor, "bInteractable"));
    CHECK(leaf.actor && leaf.actor != ray.actor && !w.get_bool(leaf.actor, "bInteractable"));
    if (!ray.actor || !leaf.actor) return;
    auto* damage_class = w.linker().find_class("Engine.SeqEvent_TakeDamage");
    Object* event = nullptr;
    for (auto* sequence : w.kismet()->sequences())
        for (auto* op : w.kismet()->sequence_objects(sequence))
            if (op && op->is_a(damage_class) && w.get_object(op, "Originator") == ray.actor)
                event = op;
    auto* count = w.prop_of(event, "TriggerCount");
    if (!count || count->pk != PropKind::Int) throw std::runtime_error("SP00 damage event missing");
    auto triggers = [&] {
        int32_t n;
        std::memcpy(&n, event->props + count->offset, sizeof n);
        return n;
    };
    auto progress = [&] {
        const auto p = position();
        return (p.x - ray.location.x) * dir[0] + (p.y - ray.location.y) * dir[1];
    };
    const auto closed = w.get_rot(leaf.actor, "Rotation").yaw;
    auto passed = [&] {
        CHECK_EQ(triggers(), 1);
        CHECK(!w.get_bool(ray.actor, "bCollideActors"));
        CHECK(w.get_rot(leaf.actor, "Rotation").yaw != closed);
        CHECK(progress() > 200);
        CHECK_EQ(track(), 10);
        CHECK_EQ(move(), 1);
        hold(150);
        CHECK(w.get_bool(ray.actor, "bCollideActors"));
        CHECK(w.get_bool(leaf.actor, "bCollideActors"));
        // The two independently authored curves round to slightly different
        // angles. Their closed keys must agree within one UE3 sine-table step.
        CHECK_NEAR(w.get_rot(leaf.actor, "Rotation").yaw, closed, 4);
    };
    for (int lx : {128, 115, 141}) {
        if (lx != 128) restart();
        hold(20, 0, 0, lx);
        hold(8, MeSquare, 0);
        CHECK_EQ(move(), 19);
        hold(35, 0, 0);
        passed();
    }

    // A punch outside the trace distance leaves the door closed. Retrying
    // at rest must use the kick's animation key at 0.3272 s.
    restart();
    hold(12, 0, 0);
    hold(8, MeSquare, 0);
    CHECK_EQ(move(), 17);
    hold(43, 0, 0);
    CHECK_EQ(triggers(), 0);
    CHECK(progress() < 0);
    hold(1, MeSquare, 0);
    CHECK_EQ(move(), 19);
    hold(8, 0, 0);
    CHECK_EQ(triggers(), 0);
    hold(2, 0, 0);
    CHECK_EQ(triggers(), 1);
    hold(42, 0, 0);
    passed();

    // At either jamb the ray can hit the door while the pawn is still
    // obstructed. A short sidestep must allow passage without another hit.
    for (int lx : {100, 160}) {
        restart();
        hold(20, 0, 0, lx);
        hold(8, MeSquare, 0);
        CHECK_EQ(move(), 19);
        hold(35, 0, 0);
        CHECK_EQ(triggers(), 1);
        CHECK_EQ(track(), 9);
        CHECK(progress() < 0);
        hold(6, 0, 128, lx < 128 ? 236 : 20);
        hold(40, 0, 0);
        passed();
    }

    // The wider secondary trace may not select a door beside a missed ray.
    restart();
    hold(20, 0, 0, 84);
    CHECK(progress() > -250.f);
    const auto p = position();
    const auto jamb = session.collision.trace(p, {p.x + dir[0] * 250, p.y + dir[1] * 250, p.z});
    CHECK(jamb.actor && jamb.actor != ray.actor && !w.get_bool(jamb.actor, "bInteractable"));
    hold(8, MeSquare, 0);
    CHECK_EQ(move(), 17);
    hold(35, 0, 0);
    CHECK_EQ(triggers(), 0);
    CHECK(w.get_bool(ray.actor, "bCollideActors"));
    CHECK(progress() < 0);
}

// The door that Faith breaks open in the Edge: its Matinee switches four sparks on after 0.07 s and the dust after
// 0.37 s (InterpTrackToggle, 0x00e418b0). They do not start by themselves.
TEST(me_barge_sp01_door_throws_sparks_and_dust) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) {
        amrtest::skip("SP01 packages and stage unset");
        return;
    }
    const std::string root(stage);
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime runtime;
    sp01::boot(runtime, data, root + "/plain", levels, "FRA");
    sp01::Session story(runtime);
    story.prepare(levels, root);
    auto& w = story.scene.world;
    const auto game = story.start();
    CHECK(game.error.empty());
    const auto part = [&](int id) {
        for (const auto& package : runtime.linker.packages())
            if (package->name() == "Edge_Pt2_Spt") return runtime.linker.resolve(package.get(), id);
        throw std::runtime_error("Edge_Pt2_Spt is not loaded");
    };
    auto* door = part(8108);
    const auto dust = w.get_object(part(3665), "ParticleSystemComponent");
    std::vector<Object*> sparks;
    for (int id : {3661, 3660, 3663, 3666}) sparks.push_back(w.get_object(part(id), "ParticleSystemComponent"));
    PadSample pad{};
    pad.dt = 1.f / 30;
    for (int i = 0; i < 4; ++i) CHECK(story.tick(pad));
    const auto runs = [&](Object* c) { return w.get_bool(c, "bIsActive"); };
    CHECK(!runs(dust));
    for (auto* c : sparks) CHECK(c && !runs(c));
    CHECK(w.kismet()->activate_input(door, 0));
    size_t most = 0;
    int first_spark = 0, first_dust = 0;
    for (int i = 1; i <= 45; ++i) {
        CHECK(story.tick(pad));
        size_t live = w.particle_life() ? w.particle_life()->live_particles(dust) : 0;
        for (auto* c : sparks) live += w.particle_life() ? w.particle_life()->live_particles(c) : 0;
        most = std::max(most, live);
        if (!first_spark && std::all_of(sparks.begin(), sparks.end(), runs)) first_spark = i;
        if (!first_dust && runs(dust)) first_dust = i;
    }
    std::printf("door: sparks at tick %d, dust at tick %d, %zu particles at most\n", first_spark, first_dust, most);
    CHECK_EQ(first_spark, 3);  // the first update past 0.0667 s
    CHECK_EQ(first_dust, 12);  // the first update past 0.3667 s
    CHECK(most > 0);
}
