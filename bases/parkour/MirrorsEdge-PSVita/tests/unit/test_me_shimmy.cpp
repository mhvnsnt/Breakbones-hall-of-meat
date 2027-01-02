#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

#include "core/actor_collision.h"
#include "core/me_runtime.h"
#include "core/me_world.h"
#include "core/particle_source.h"
#include "test.h"

using namespace amr;

namespace {

void check_training_grab(const char* data, const char* alc, int hz, int strafe_frames) {
    MeRuntime runtime;
    if (!runtime.boot(data, "INT", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 grab boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    auto& w = session.world;
    auto& hud = session.enable_hud(MeHudLanguage::INT);
    const auto game = session.start();
    auto* pawn = game.pawn;
    if (!game.error.empty() || !pawn || !game.game) throw std::runtime_error("SP00 grab start failed");
    auto state = [&] { return w.get_byte(pawn, "MovementState"); };
    auto challenge = [&] { return w.get_byte(game.game, "ActiveMovementChallenge"); };
    int frame = 0;
    auto play = [&](int count, uint32_t buttons = 0, int ly = 128, int lx = 128) {
        PadSample pad{};
        pad.dt = 1.f / hz;
        pad.buttons = buttons;
        pad.ly = ly;
        pad.lx = lx;
        for (int i = 0; i < count; ++i) {
            hud.tick((frame + 1) * 1000 / hz - frame * 1000 / hz);
            ++frame;
            if (!session.tick_pad(pad)) throw std::runtime_error("lost SP00 grab tick");
        }
    };
    // Let the button tutorial release its input lock before changing the
    // active challenge. Use the script's start and the normal jump input.
    for (int i = 0; i < 30 * hz && hud.state().prompt.find("[L]") == std::string::npos; ++i) play(1);
    play(hz / 2);
    play(hz / 6, MeL1);
    play(2 * hz);
    play(hz / 2, MeL2);
    play(hz / 3);
    CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Objectives);
    CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Resume);
    play(hz / 2);
    CHECK(challenge() == 1);
    CHECK(w.event_parms(game.game, "StartMovementChallenge", [&](Function* fn, uint8_t* args) {
        auto* p = fn->find_prop(names().make("Index"));
        if (!p || p->pk != PropKind::Int) throw std::runtime_error("unexpected challenge ABI");
        const int32_t index = 15;
        std::memcpy(args + p->offset, &index, sizeof index);
    }));
    CHECK(w.event(game.game, "ReStartCurrentMovementChallenge"));
    play(5 * hz / 3);
    if (strafe_frames) {
        play(strafe_frames * hz / 30, 0, 128, 255);
        play(hz / 2);
    }
    play(hz, MeL1, 0);
    play(hz / 2);
    CHECK(challenge() == 15 && state() == 3);
    const std::string level = "Tutorial_p.TheWorld.PersistentLevel.";
    auto* cp = w.linker().find(level + "TdTutorialCheckpoint_19");
    CHECK(cp && w.get_object(game.game, "LastCheckPoint") == cp);
    const auto lip = w.get_vec(pawn, "MoveLedgeLocation");
    // 011F4E39..011F4E95 uses the zero-extent contact on the 5024 parapet.
    // Both the brush (00F0DC28) and simple body (00DBB00E) back up one unit.
    CHECK_NEAR(lip.z, 5025.f, .1f);
    auto* cable = w.linker().find(level + "TdZiplineVolume_0");
    if (!cable) throw std::runtime_error("missing SP00 cable");
    const auto spline = apt::property(cable, "SplineLocations");
    CHECK(spline.array().num > 1);
    CHECK(volume_contains_point(w, cable, spline.element(1).as<Vec3>(PropKind::Struct)));
    CHECK(!volume_contains_point(w, cable, lip));

    auto* corner = w.linker().find(level + "TdTutorialCheckpoint_15");
    auto* climb = w.linker().find(level + "TdTutorialCheckpoint_69");
    auto* grab = apt::property(pawn, "Moves").element(3).object();
    auto* controller = w.get_object(pawn, "Controller");
    if (!corner || !climb || !grab || !controller) throw std::runtime_error("missing SP00 shimmy data");
    auto at = [&](Object* checkpoint) { return w.get_object(game.game, "LastCheckPoint") == checkpoint; };
    auto position = [&] { return w.get_vec(pawn, "Location"); };
    auto yaw = [&] { return w.get_rot(pawn, "Rotation").yaw; };
    const int initial = yaw();
    auto angle = [&] { return int(int16_t(yaw() - initial)); };
    auto traverse = [&](int lx, auto reached) {
        bool root_turn = false, smooth = true;
        for (int i = 0; i < 12 * hz && state() == 3 && !reached(); ++i) {
            const auto prior = position();
            play(1, 0, 128, lx);
            const auto now = position();
            const auto dx = now.x - prior.x, dy = now.y - prior.y;
            smooth &= dx * dx + dy * dy < 10.f * 10.f;
            if (angle() > 4000 && angle() < 12000 && w.get_byte(grab, "CurrentShimmyMove") == 2 &&
                w.get_bool(pawn, "bIsUsingRootRotation")) {
                root_turn = true;
                smooth &= std::abs(int(int16_t(yaw() - w.get_rot(controller, "Rotation").yaw))) < 64;
            }
        }
        CHECK(root_turn && smooth);
        CHECK(reached() && state() == 3 && challenge() == 15);
    };
    traverse(0, [&] { return at(corner); });
    if (strafe_frames) {
        // Reverse the corner and come back. The checkpoint remains active
        // while the animation and both yaw deltas must run in reverse.
        play(3 * hz / 2, 0, 128, 0);
        play(3 * hz / 2);
        CHECK_NEAR(angle(), 16384, 64);
        const auto start = position();
        traverse(255, [&] { return position().x < start.x - 149.f; });
        play(3 * hz / 2);
        CHECK_NEAR(angle(), 0, 64);
        traverse(0, [&] { return at(climb); });
    } else {
        for (int i = 0; i < 6 * hz && state() == 3 && !at(climb); ++i) play(1, 0, 128, 0);
    }
    CHECK(at(climb) && state() == 3);
    play(hz, 0, 128, 0);
    play(3 * hz / 2);
    const auto stopped = position();
    play(hz);
    CHECK_NEAR(position().x, stopped.x, .1f);
    CHECK_NEAR(position().y, stopped.y, .1f);
    CHECK_NEAR(angle(), 16384, 64);
    // 011F7E8E scales the signed speed by the animation weight. The timeout
    // at 011F7F17 passes false to TdGame export 13613 (AbortShimmy), which
    // fades the animation without clearing the speed set by 13602@68.
    CHECK_NEAR(w.get_float(grab, "ShimmyVelocity"), -60.f, .001f);
    CHECK_NEAR(w.get_vec(pawn, "Velocity").x, 0.f, .001f);
    CHECK_NEAR(w.get_vec(pawn, "Velocity").y, 0.f, .001f);
    play(2 * hz / 3, MeL1, 0);
    CHECK(state() == 10);
    play(hz, 0, 0);
    CHECK(challenge() == 17 && state() == 1);
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

}  // namespace

TEST(me_shimmy_sp00_grab_below_cable) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data || !alc) return;
    check_training_grab(data, alc, 30, 0);
    check_training_grab(data, alc, 60, 6);
}
