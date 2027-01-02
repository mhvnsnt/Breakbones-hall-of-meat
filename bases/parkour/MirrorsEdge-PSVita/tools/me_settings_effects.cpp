#include "me_settings_effects.h"

#include <cmath>
#include <ostream>

#include "core/audio_runtime.h"
#include "core/me_menus.h"
#include "core/me_parkour.h"
#include "core/ui/base.h"
#include "core/ui/data.h"
#include "vita/me_pad.h"

namespace amr {
namespace {

struct Pad {  // the fields of SceCtrlData that the console reads
    uint64_t timeStamp = 0;
    uint32_t buttons = 0;
    uint8_t lx = 128, ly = 128, rx = 128, ry = 128;
};

// Some frames with one stick held, the one that looks or the one that walks, through the pad code of the console.
void hold(sp01::Session& session, const MeProfile& profile, bool look, int count, uint8_t x, uint8_t y) {
    const bool swapped = session.scene.world.vm().me_state->input->sticks_swapped();
    vita::MePad<Pad> pad;
    auto& sticks = pad.input.last;
    (look != swapped ? sticks.rx : sticks.lx) = x;
    (look != swapped ? sticks.ry : sticks.ly) = y;
    for (int i = 0; i < count; ++i) session.tick(pad.gameplay(1.f / 30.f, false, false, &profile, swapped));
}

// How far the camera turns in ten frames.
Rot3 turn(sp01::Session& session, const MeProfile& profile, uint8_t rx, uint8_t ry) {
    auto& w = session.scene.world;
    auto* controller = w.local_player()->controller();
    const auto frames = [&](int count, uint8_t x, uint8_t y) { hold(session, profile, true, count, x, y); };
    frames(10, 128, 128);
    const auto before = w.get_rot(controller, "Rotation");
    frames(10, rx, ry);
    const auto after = w.get_rot(controller, "Rotation");
    frames(10, uint8_t(255 - rx), uint8_t(255 - ry));  // back to where it was
    const auto apart = [](int32_t a, int32_t b) { return int32_t(int16_t(uint16_t(a - b))); };
    return {apart(after.pitch, before.pitch), apart(after.yaw, before.yaw), 0};
}

// Where the stick that is pushed up takes her: 1 forward, -1 back, 0 nowhere.
int walk(sp01::Session& session, const MeProfile& profile) {
    auto& w = session.scene.world;
    auto* controller = w.local_player()->controller();
    auto* pawn = w.get_object(controller, "Pawn");
    const double yaw = w.get_rot(controller, "Rotation").yaw * 3.14159265358979 / 32768.;
    const auto before = w.get_vec(pawn, "Location");
    hold(session, profile, false, 10, 128, 20);
    const auto after = w.get_vec(pawn, "Location");
    const double way = (after.x - before.x) * std::cos(yaw) + (after.y - before.y) * std::sin(yaw);
    return way > 5. ? 1 : way < -5. ? -1 : 0;
}

template <class T> T number(Object* o, const char* name, PropKind kind) {
    const auto value = o ? apt::property(o, name) : apt::Value{};
    return value.data ? value.as<T>(kind) : T{};
}

}  // namespace

void print_settings_effects(sp01::Session& session, const MeProfile& profile, std::ostream& out) {
    auto& w = session.scene.world;
    auto* controller = w.local_player()->controller();
    auto* pawn = w.get_object(controller, "Pawn");
    const auto& state = *w.vm().me_state;
    const auto say = [&](const char* name, auto value) { out << "effect\t" << name << '\t' << value << '\n'; };

    if (auto* players = session.menus() ? session.menus()->store("OnlinePlayerData") : nullptr) {
        auto* provider = w.get_object(players, "ProfileProvider");
        auto* settings = provider ? w.get_object(provider, "Profile") : nullptr;
        for (const int32_t id : {250, 251, 252, 253, 254, 255, 256, 257, 300, 301, 302, 303, 350, 351, 352, 353, 400, 401, 402, 1000}) {
            float value = 0.f;
            if (settings && ui::setting_number(settings, id, value)) out << "setting\t" << id << '\t' << value << '\n';
        }
    }
    say("pitch", turn(session, profile, 128, 220).pitch);
    say("yaw", turn(session, profile, 220, 128).yaw);
    say("sticks_swapped", state.input->sticks_swapped());
    for (const auto& [name, bit] : {std::pair("l", MeL1), std::pair("r", MeL2), std::pair("right", MeR1), std::pair("left", MeR2)})
        out << "effect\tbutton_" << name << '\t' << state.input->actions(bit) << '\n';
    if (const auto* audio = audio_instance())
        for (const char* group : {"Master", "Music", "VO"})
            out << "effect\tvolume_" << group << '\t' << audio->groups().volume[audio->groups().index(names().make(group))] << '\n';
    say("subtitles", w.get_bool(w.game_engine(), "bSubtitlesEnabled"));
    say("subtitles_hud", profile.subtitles_enabled);
    say("gamma", state.display_gamma);
    say("contrast", state.display_contrast);
    say("vision", w.get_bool(controller, "bCanSeeLOI"));
    say("vision_index", number<int32_t>(controller, "LOIIndex", PropKind::Int));
    say("energy_rate", number<float>(controller, "ReactionTimeEnergyBuildRate", PropKind::Float));
    say("reticle", int(session.hud_telemetry().reticle));
    auto* held = w.get_object(pawn, "Weapon");  // anything in the hand will do for the rule of the option
    w.set_object(pawn, "Weapon", w.get_object(controller, "myHUD"));
    say("reticle_armed", int(session.scene.hud_telemetry().reticle));
    w.set_object(pawn, "Weapon", held);
    say("walk", walk(session, profile));
}

}  // namespace amr
