// Host gate for the supplied tutorial: distinguish adoption from actual login.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <unordered_set>
#include <vector>

#include "core/animtree.h"
#include "core/audio_runtime.h"
#include "core/kismet.h"
#include "core/me_matinee.h"
#include "core/me_placement.h"
#include "core/me_runtime.h"
#include "core/me_world.h"
#include "core/props.h"
#include "core/scene_binding.h"
#include "core/skelmesh.h"
#include "core/ue_math.h"
#include "vita/frame_pipeline.h"
#include "vita/me_characters.h"
#include "vita/scene_file.h"

namespace {
using namespace amr;
void require(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
}

void check_player(World& world, const GameStartup& game) {
    auto* pawn = game.pawn;
    auto* pc = game.player_controller;
    require(world.is_live(pawn) && world.is_live(pc) && world.get_object(pc, "Pawn") == pawn &&
            world.get_object(pawn, "Controller") == pc, "player possession missing");
    require(game.player_camera && world.get_object(game.player_camera, "PCOwner") == pc,
            "player camera ownership missing");
    const auto pos = world.get_vec(pawn, "Location");
    auto array = [&](const char* name) {
        auto* p = world.prop_of(pawn, name);
        require(p && p->pk == PropKind::Array && prop_element_stride(prop_inner(p)) == sizeof(Object*),
                std::string("unexpected player array: ") + name);
        ScriptArray a;
        std::memcpy(&a, pawn->props + p->offset, sizeof a);
        return a;
    };
    auto classes = array("MoveClasses");
    auto moves = array("Moves");
    auto* first = world.get_object(pawn, "MasterSync1p");
    auto* third = world.get_object(pawn, "MasterSync3p");
    std::printf("player %s location=%.1f,%.1f,%.1f movement=%u moves=%d/%d sync=%d/%d\n",
                pawn->cls->path().c_str(), pos.x, pos.y, pos.z, unsigned(world.get_byte(pawn, "MovementState")),
                moves.num, classes.num, int(first != nullptr), int(third != nullptr));
    require(classes.num > 40 && classes.num == moves.num && classes.data && moves.data,
            "player movement table incomplete");
    auto** types = static_cast<Object**>(classes.data);
    auto** instances = static_cast<Object**>(moves.data);
    require(instances[4] && instances[4] == instances[5] && instances[4] == instances[40],
            "wall-run states lost shared instance");
    std::unordered_set<Object*> unique;
    for (int i = 0; i < classes.num; ++i) {
        auto* move = instances[i];
        if (!types[i]) {
            require(!move, "move created for empty slot");
            continue;
        }
        const int source = i == 4 || i == 5 ? 40 : i;
        require(move && move->cls == types[source] && move->outer == pawn &&
                world.get_object(move, "PawnOwner") == pawn, "invalid move at slot " + std::to_string(i));
        if (i != 5 && i != 40) require(unique.insert(move).second, "unrelated move instances aliased");
    }
    std::printf("player unique moves=%zu\n", unique.size());
    require(world.get_object(pc, "myPawn") == pawn, "TdPlayerController.Possess did not bind myPawn");
    require(classes.num == 94 && unique.size() == 61, "unexpected tutorial move coverage");
    require(first && third && first != third && !first->package && !third->package &&
            world.get_name(first, "NodeName") == names().make("MasterSync") &&
            world.get_name(third, "NodeName") == names().make("MasterSync"),
            "script did not cache both live MasterSync nodes");
}

void check_audio(Vm& vm, Object* controller) {
    auto* audio = audio_instance(vm);
    require(audio, "missing session audio runtime");
    std::printf("audio ready=%d %s\n", int(audio->ready()), audio->error().c_str());
    if (audio_options().capture) {
        audio->flush_output();
        const auto& stats = audio->stats();
        const auto& pcm = audio->mixer().captured();
        const auto nonzero = std::count_if(pcm.begin(), pcm.end(), [](int16_t s) { return s != 0; });
        std::printf("SP00 mix samples=%zu nonzero=%td ambient=%d requests=%d steals=%d errors=%d\n",
                    pcm.size(), nonzero, stats.ambient_started, stats.requests,
                    audio->mixer().stats().voice_steals, stats.errors);
        require(stats.output_threaded && !stats.output_failed && stats.errors == 0 &&
                audio->mixer().stats().voice_steals == 0 &&
                pcm.size() == 96000 && nonzero > 0, "silent or incomplete SP00 startup mix");
        audio->set_capture(false);
    }
    const Name music = names().make("Music");
    const auto previous = audio->mixer().sound_class_volume("Music");
    const auto apply = [&](float gain) {
        const bool called = vm.world->event_parms(controller, "SetAudioGroupVolume",
            [&](Function* fn, uint8_t* args) {
                auto* group = fn->find_prop(names().make("GroupName"));
                auto* volume = fn->find_prop(names().make("Volume"));
                require(group && group->pk == PropKind::Name && volume && volume->pk == PropKind::Float,
                        "unexpected SetAudioGroupVolume ABI");
                std::memcpy(args + group->offset, &music, sizeof music);
                std::memcpy(args + volume->offset, &gain, sizeof gain);
            }, {}, true);
        require(called && audio->mixer().sound_class_volume("Music") == gain, "lost PC music gain");
    };
    apply(previous == .375f ? .625f : .375f);
    apply(previous);
}

void check_ambient_range(MeRuntime& runtime, World& world) {
    auto* audio = audio_instance(*runtime.vm);
    auto* emitter = runtime.linker.find("Tutorial_Aud.TheWorld.PersistentLevel.AmbientSound_125");
    auto* component = runtime.linker.find("Tutorial_Aud.TheWorld.PersistentLevel.AmbientSound_125.AudioComponent_148");
    require(audio && world.is_live(emitter) && component && component->outer == emitter, "missing city/wind emitter");
    const auto p = world.get_vec(emitter, "Location");
    auto listen = [&](float distance, bool playing) {
        audio->set_listener({p.x + distance, p.y, p.z}, 0, 0);
        audio->tick(1.f / 60);
        require(audio->component_is_playing(component) == playing,
                "incorrect ambient range at " + std::to_string(distance) + ", active starts=" +
                std::to_string(audio->stats().ambient_started));
    };
    listen(2100, false);
    listen(1900, true);
    const auto starts = audio->stats().ambient_started;
    listen(1900, true);
    require(audio->stats().ambient_started == starts, "ambient restarted without leaving range");
    listen(2100, false);
    listen(1900, true);
    audio->flush_output();
    require(!audio->stats().output_failed && !audio->stats().errors, "ambient mix failed");
    std::puts("SP00 ambient enter, hold, leave and re-enter passed");
}

void check_presentation(MeRuntime& runtime, World& world, MeHud& hud) {
    auto* op = runtime.linker.find("Tutorial_p.TheWorld.PersistentLevel.Main_Sequence.SeqAct_TdTutorialMessage_60");
    require(op && world.kismet()->activate_input(op, 0), "cannot activate jump prompt");
    require(hud.state().prompt.find("[L] pour") == 0, "missing localized Kismet prompt");
    require(hud.press(MeHudKey::Start) == MeHudAction::Pause && hud.state().items.size() == 1 &&
            hud.state().items.front() == "REPRENDRE", "missing live pause action");
    require(hud.press(MeHudKey::Cross) == MeHudAction::Resume, "cannot resume");
    auto* mix = audio_instance(*runtime.vm);
    // The opening Merc timeline is still playing. Isolate the stop check
    // so resuming that covered line cannot be mistaken for a stale hint.
    mix->invalidate_captions();
    auto* cue = mix->find_cue("A_VO_SP00_CUE.Single.A_VO_SP00_Hint_5_1_Celeste_Cue");
    const auto id = mix->play_director_cue(cue, 1, 1);
    require(id != 0, "missing Celeste cue");
    for (int i = 0; i < 40; ++i) {
        hud.tick(100);
        mix->tick(.1f);
    }
    require(hud.state().subtitle.find("Salut Faith") == 0, "missing FRA speech subtitle");
    mix->stop_director_cue(id);
    require(hud.state().subtitle.empty(), "subtitle survived voice stop");
    std::puts("SP00 isolated Kismet prompt, pause, voice start and stop passed");
}

void check_cast(World& world, const char* path, const PlayerCameraPOV& camera, bool on_course) {
    vita::MeCharacters cast;
    std::string why;
    require(cast.load(world, path, why), why);
    std::vector<vita::AliceDrawVertex> arms(cast.upper.vertices.size()), legs(cast.parts[0].vertices.size()),
        npc(cast.npcs[0].vertices.size());
    const auto& celeste = *world.vm().me_state->matinee_cast->celeste();
    auto* actor = celeste.component()->outer;
    require(actor && world.get_bool(actor, "bHidden") == !on_course, "unexpected scripted Celeste visibility");
    vita::FramePipeline pipeline(true);
    const auto skin = [&] { return cast.skin(arms.data(), legs.data(), npc.data()); };
    require(cast.capture(world) && bool(cast.visible[0]) == on_course && pipeline.call(skin),
            "missing first-person pose or incorrect NPC visibility");
    if (!on_course) {
        const auto initial = arms;
        world.set_bool(actor, "bHidden", false);
        const bool shown = cast.capture(world) && cast.visible[0];
        world.set_bool(actor, "bHidden", true);
        require(shown && pipeline.call(skin) && cast.visible[0], "snapshot lost NPC after actor changed");
        require(!std::memcmp(initial.data(), arms.data(), arms.size() * sizeof(arms[0])),
                "NPC visibility changed the captured first-person pose");
        require(cast.capture(world) && !cast.visible[0] && pipeline.call(skin),
                "Celeste visibility did not follow the actor");
    }
    double near_z = 1.e9, far_z = -1.e9;
    BoneXform root;
    require(celeste.bone_transform(world, names().make("root"), 0, root), "missing Celeste root");
    for (const auto* stream : {&arms, &legs, &npc}) {
        const auto center = stream == &npc ? root.pos : camera.location;
        for (const auto& v : *stream) {
            require(std::abs(v.x-center.x) < 300 && std::abs(v.y-center.y) < 300 &&
                    std::abs(v.z-center.z) < 300, "skinned vertex outside its actor");
            if (stream == &npc) continue;
            near_z = std::min(near_z, double(v.z));
            far_z = std::max(far_z, double(v.z));
        }
    }
    require(far_z - near_z > 100., "collapsed first-person pose");
    std::printf("SP00 skin upper=%zu lower=%zu celeste=%zu height=%.2f visibility passed\n",
                arms.size(), legs.size(), npc.size(), far_z - near_z);
}

void check_intro(MeWorld& session, const GameStartup& game, MeHud& hud, bool late) {
    auto& w = session.world;
    int last_track = -1, last_move = -1;
    std::string previous;
    auto tick = [&](uint32_t buttons, uint8_t ly = 128, uint8_t rx = 128) {
        PadSample pad{};
        pad.dt = .025f;
        pad.buttons = buttons;
        pad.ly = ly;
        pad.rx = rx;
        hud.tick(25);
        session.tick_pad(pad);
        if (!w.event_errors().empty()) throw std::runtime_error(w.event_errors().begin()->first);
        if (!w.vm().missing_natives().empty()) throw std::runtime_error(*w.vm().missing_natives().begin());
        const int track = w.get_byte(game.game, "ActiveMovementChallenge");
        const int move = w.get_byte(game.pawn, "MovementState");
        const auto& prompt = hud.state().prompt;
        if (last_track != track || last_move != move || previous != prompt) {
            std::printf("intro frame=%d track=%d move=%d prompt=%s\n", w.kismet()->frame(), track, move, prompt.c_str());
            last_track = track;
            last_move = move;
            previous = prompt;
        }
    };
    for (int i = 0; i < 720 && previous.empty(); ++i) tick(0);
    require(last_track == 36 && previous.find("[L]") != std::string::npos,
            "pan did not lead to the first French button prompt");
    for (int i = 0; i < 30; ++i) tick(0);
    require(last_track == 36 && previous.find("[L]") != std::string::npos, "jump completed without input");
    auto* audio = audio_instance(w.vm());
    const auto before_jump = audio->mixer().encoded_bytes();
    const int starts = audio->mixer().stats().voices_started;
    for (int i = 0; i < 8; ++i) tick(MeL1);
    require(last_move == 11, "L did not produce a jump");
    for (int i = 0; i < 100; ++i) tick(0);
    require(previous.find("[R]") != std::string::npos, "jump did not advance the button tutorial");
    if (audio->ready()) {
        const auto& mix = audio->mixer().stats();
        std::printf("intro landing new_bytes=%zu voices=%d steals=%d errors=%d\n",
                    audio->mixer().encoded_bytes() - before_jump, mix.voices_started - starts,
                    mix.voice_steals, audio->stats().errors);
        require(audio->mixer().encoded_bytes() == before_jump && mix.voices_started > starts &&
                !mix.voice_steals && !audio->stats().errors, "cold or missing first landing audio");
    }
    for (int i = 0; i < 20; ++i) tick(MeL2);
    require(last_move == 15, "R did not crouch");
    for (int i = 0; i < 12; ++i) tick(0);
    require(last_track == 36 && previous.find("[SELECT]") != std::string::npos, "no objectives request");
    require(session.press_hud(MeHudKey::Select) == MeHudAction::Objectives &&
            hud.state().menu == MeHudMenu::Objectives && hud.state().items.size() == 5 &&
            hud.state().items.front() == "MOUVEMENTS DE BASE", "no French training objectives");
    require(session.press_hud(MeHudKey::Select) == MeHudAction::Resume, "cannot dismiss objectives");
    for (int i = 0; i < 12; ++i) tick(0);
    require(last_track == 1 && previous.empty(), "button challenge did not unlock the first course");
    for (int i = 0; i < 130; ++i) tick(0, 0);
    const auto before = w.get_vec(game.pawn, "Location");
    require(before.x > -3100 && previous.find("franchir ce vide") != std::string::npos,
            "first course failed to trigger the gap prompt");
    require(session.press_hud(MeHudKey::Start) == MeHudAction::Pause && hud.state().items.size() == 2,
            "no checkpoint command in pause");
    session.press_hud(MeHudKey::Down);
    require(session.press_hud(MeHudKey::Cross) == MeHudAction::LastCheckpoint &&
            hud.state().menu == MeHudMenu::None, "checkpoint did not resume");
    for (int i = 0; i < 12; ++i) tick(0);
    const auto after = w.get_vec(game.pawn, "Location");
    std::printf("intro checkpoint x=%.1f -> %.1f track=%d\n", before.x, after.x, last_track);
    require(last_track == 1 && last_move == 1 && after.x < before.x - 100 &&
            previous.find("franchir ce vide") != std::string::npos, "checkpoint restart did not restore the course");

    // Jump too early. The long fall uses the full scripted restart, unlike
    // the pause command which only invokes ReStartCurrentMovementChallengeLight.
    for (int i = 0; i < 160 && w.get_vec(game.pawn, "Location").x < -1400.f; ++i) tick(0, 0);
    const auto takeoff = w.get_vec(game.pawn, "Location");
    require(takeoff.x >= -1400.f && takeoff.x < -1350.f, "missed the early takeoff window");
    const auto fall_bytes = audio->mixer().encoded_bytes();
    bool fell = false, reset = false;
    for (int i = 0; i < 380; ++i) {
        tick(i < 12 ? MeL1 : 0, i < 105 ? 0 : 128);
        const auto pos = w.get_vec(game.pawn, "Location");
        if ((last_move == 2 || last_move == 72) && pos.z < takeoff.z - 1000.f) fell = true;
        if (fell && last_track == 1 && last_move == 1 && std::abs(pos.x - after.x) < 25.f &&
            std::abs(pos.z - after.z) < 25.f && previous.empty()) {
            reset = true;
            break;
        }
    }
    std::printf("intro fall=%d reset=%d track=%d x=%.1f new_bytes=%zu\n", fell, reset, last_track,
                w.get_vec(game.pawn, "Location").x, audio->mixer().encoded_bytes() - fall_bytes);
    require(fell && reset, "missed jump did not restore the first course");
    if (audio->ready())
        require(audio->mixer().encoded_bytes() == fall_bytes && !audio->stats().errors &&
                !audio->mixer().stats().voice_steals, "cold or failed audio during gap recovery");
    // A full restart clears the old scene. Only crossing checkpoint 106
    // again should bring back the instruction.
    for (int i = 0; i < 12; ++i) tick(0);
    for (int i = 0; i < 200 && w.get_vec(game.pawn, "Location").x < -950.f; ++i) tick(0, 0);
    require(w.get_vec(game.pawn, "Location").x >= -950.f, "input locked after fall");
    require(previous.find("franchir ce vide") != std::string::npos, "missing prompt on second approach");
    for (int i = 0; i < 105 && last_track != 2; ++i) tick(i < 12 ? MeL1 : 0, 0);
    for (int i = 0; i < 30 && previous.find("glisser") == std::string::npos; ++i) tick(0, 0);
    std::printf("intro gap track=%d move=%d x=%.1f\n", last_track, last_move, w.get_vec(game.pawn, "Location").x);
    require(last_track == 2 && last_move == 1 && previous.find("glisser") != std::string::npos,
            "successful retry did not start the slide challenge");
    for (int i = 0; i < 120 && w.get_vec(game.pawn, "Location").x < 945.f; ++i) tick(0, 0);
    bool slid = false;
    for (int i = 0; i < 34; ++i) {
        tick(MeL2, 0);
        slid |= last_move == 16;
    }
    for (int i = 0; i < 34; ++i) tick(0);
    // Keep running out of the vent after the slide releases movement.
    for (int i = 0; i < 45 && last_track != 3; ++i) tick(0, 0);
    const auto exit = w.get_vec(game.pawn, "Location");
    std::printf("intro slide=%d track=%d move=%d xyz=%.1f,%.1f,%.1f\n", slid, last_track, last_move,
                exit.x, exit.y, exit.z);
    require(slid && last_move == 1 && last_track == 3 && exit.x > 1300.f,
            "slide did not clear the first vent and start the next jump");

    if (late) return;  // Take the lower-roof line from the same slide exit.
    // Reproduce the left-hand approach that used to land on the rail.
    // Clearing it is distinct from reaching the lower roof on this line.
    for (int i = 0; i < 95 && w.get_vec(game.pawn, "Location").x < 2270.f; ++i) tick(0, 0);
    for (int i = 0; i < 30; ++i) tick(0);
    for (int i = 0; i < 50 && w.get_rot(game.player_controller, "Rotation").yaw < 15600; ++i)
        tick(0, 128, 255);
    for (int i = 0; i < 16; ++i) tick(0);
    bool vaulted = false;
    for (int i = 0; i <= 60; ++i) {
        tick((i >= 22 && i < 37 ? MeL1 : 0) | (i >= 14 && i < 58 ? MeCircle : 0), 0);
        vaulted |= last_move == 9;
    }
    const auto beyond = w.get_vec(game.pawn, "Location");
    std::printf("intro rail vault=%d track=%d move=%d y=%.1f z=%.1f\n",
                vaulted, last_track, last_move, beyond.y, beyond.z);
    require(vaulted && last_track == 3 && last_move == 2 && beyond.y > -7300.f && beyond.z < exit.z,
            "third course vault did not clear the rail into free fall");
}

// Play JumpTimingTwo through its actual checkpoint chain. Only the later
// combat cases use the script's challenge selector and restart point.
void probe_late(MeWorld& session, const GameStartup& game, MeHud& hud) {
    auto& w = session.world;
    auto track = [&] { return w.get_byte(game.game, "ActiveMovementChallenge"); };
    auto move = [&] { return w.get_byte(game.pawn, "MovementState"); };
    auto pos = [&] { return w.get_vec(game.pawn, "Location"); };
    auto step = [&](int count, uint32_t buttons = 0, uint8_t ly = 128, uint8_t rx = 128, uint8_t lx = 128) {
        PadSample pad{};
        pad.dt = .025f;
        pad.buttons = buttons;
        pad.ly = ly;
        pad.rx = rx;
        pad.lx = lx;
        for (int i = 0; i < count; ++i) {
            hud.tick(25);
            session.tick_pad(pad);
            if (!w.event_errors().empty()) throw std::runtime_error(w.event_errors().begin()->first);
            if (!w.vm().missing_natives().empty()) throw std::runtime_error(*w.vm().missing_natives().begin());
        }
    };
    for (int i = 0; i < 145 && pos().x < 2690.f; ++i) step(1, 0, 0);
    step(30);
    step(22, 0, 128, 255);
    step(16);
    for (int i = 0; i < 50 && pos().y < -7748.f; ++i) step(1, 0, 0);
    step(15, MeL1, 0);
    require(track() == 3 && move() == 9 && std::abs(pos().x - 2800.f) < 40.f,
            "missed the rail vault into the stepped lane");
    step(45, 0, 0);
    const auto shelf = pos();
    require(move() == 1 && shelf.y > -7000 && shelf.y < -6700 && std::abs(shelf.z - 5482.f) < 5,
            "missed the lower shelf after the vault");
    for (int i = 0; i < 104 && pos().y < -5445.f; ++i) step(1, 0, 0);
    const auto lip = pos();
    const auto* cp = w.get_object(game.game, "LastCheckPoint");
    require(cp && cp->name == names().make_split("TdTutorialCheckpoint_46") && move() == 1 &&
            lip.y < -5300 && std::abs(lip.z - 5132.f) < 5, "missed checkpoint 46 at the gap");
    step(14, MeL1, 0);
    for (int i = 0; i < 95 && track() == 3; ++i) step(1, 0, 0);
    step(20);
    const auto landing = pos();
    std::printf("late vault shelf=%.1f,%.1f,%.1f cp46=%.1f,%.1f,%.1f landing=%.1f,%.1f,%.1f track=%d\n",
                shelf.x, shelf.y, shelf.z, lip.x, lip.y, lip.z, landing.x, landing.y, landing.z, track());
    const auto& celeste = *w.vm().me_state->matinee_cast->celeste();
    auto clip = [&](const char* name) { return celeste.sequence() && celeste.sequence()->name == name; };
    auto root = [&] {
        BoneXform pose;
        require(celeste.bone_transform(w, names().make("root"), 0, pose), "missing SP00 runner root");
        return pose.pos;
    };
    auto focus = [&] { return w.get_object(game.player_controller, "CurrentForcedLookAtPoint"); };
    require(track() == 5 && move() == 1 && clip("movementtutorial_route1") && focus() &&
            w.get_byte(game.player_controller, "bIgnoreMoveInput"),
            "JumpTimingTwo did not start Celeste's demonstration");
    const auto start = root();
    step(480);
    const auto lower = root();
    require(clip("movementtutorial_route1") && focus() && lower.z < start.z - 600 &&
            !w.get_bool(celeste.component()->outer, "bHidden"), "Celeste did not descend to the lower roof");
    PlayerCameraPOV view;
    std::string why;
    require(session.player_view(view, why), why);
    BoneXform neck;
    require(celeste.bone_transform(w, names().make("Neck"), 0, neck), "missing Celeste neck");
    float forward[3];
    rot_to_vector(view.rotation.pitch, view.rotation.yaw, forward);
    const auto dx = neck.pos.x - view.location.x, dy = neck.pos.y - view.location.y,
               dz = neck.pos.z - view.location.z;
    require(dx * forward[0] + dy * forward[1] + dz * forward[2] > .96f * std::sqrt(dx*dx + dy*dy + dz*dz),
            "camera lost Celeste during the drop");
    if (const auto* path = std::getenv("ME_CHARACTER_DIR")) check_cast(w, path, view, true);
    step(140);
    require(clip("movementtutorial_route1") && !focus() &&
            !w.get_byte(game.player_controller, "bIgnoreMoveInput") &&
            !w.get_byte(game.player_controller, "bIgnoreButtonInput") &&
            !w.get_byte(game.player_controller, "bIgnoreLookInput"), "route event did not restore input");
    step(100);
    const auto end = root();
    std::printf("late Celeste start=%.1f,%.1f,%.1f lower=%.1f,%.1f,%.1f end=%.1f,%.1f,%.1f\n",
                start.x, start.y, start.z, lower.x, lower.y, lower.z, end.x, end.y, end.z);
    require(clip("movementtutorial_stand2") && end.x < lower.x - 400 &&
            std::abs(end.z - lower.z) < 12.f, "Celeste did not wait beyond the vault");

    // Test the attack inputs and recovery from the authored starts. The
    // separate training test closes the distance and checks real hits.
    for (const auto& test : {std::pair{24, 17}, {25, 63}, {26, 32}, {27, 48}, {30, 18}, {31, 18}}) {
        const int32_t index = test.first;
        auto fill = [&](Function* fn, uint8_t* args) {
            auto* p = fn->find_prop(names().make("Index"));
            require(p && p->pk == PropKind::Int, "unexpected tutorial challenge signature");
            std::memcpy(args + p->offset, &index, sizeof index);
        };
        bool combat = false;
        require(w.event_parms(game.game, "IsCombatTutorialChallenge", fill,
                    [&](Function* fn, const uint8_t* args) {
                        auto* p = fn->return_prop;
                        combat = p && p->pk == PropKind::Bool && bool_get(p, args + p->offset);
                    }) && combat, "expected a combat tutorial challenge");
        require(w.event_parms(game.game, "StartMovementChallenge", fill) &&
                w.event(game.game, "ReStartCurrentMovementChallenge"), "combat challenge setup failed");
        step(60);
        // The punch and rear disarm have first-time demonstrations.
        // Let their actual animation-end events release the controls.
        for (int i = 0; i < 420 && w.get_byte(game.player_controller, "bIgnoreMoveInput"); ++i)
            step(1);
        require(!w.get_byte(game.player_controller, "bIgnoreMoveInput") &&
                !w.get_byte(game.player_controller, "bIgnoreLookInput"),
                "combat demonstration did not release controls");
        require(track() == index && move() == 1, "combat challenge did not start");
        switch (index) {
        case 24: step(5, MeSquare); break;
        case 25: step(25, MeL2); step(5, MeL2 | MeSquare); break;
        case 26: step(10, MeL1, 0); step(5, MeSquare, 0); break;
        case 27:
            // Diagonal run-up keeps the slide clear of the obstacle ahead.
            step(49, 0, 0, 128, 0);
            step(5, MeL2, 0, 128, 0);
            step(5, MeL2 | MeSquare, 0);
            break;
        default: step(5, MeTriangle); break;
        }
        const int action = move();
        step(80);
        std::printf("late combat track=%d move=%d recovered=%d\n", index, action, move());
        require(action == test.second && move() == 1 && track() == index,
                "unexpected combat move or recovery on challenge " + std::to_string(index));
    }
}

void trace_pad(MeWorld& session, const GameStartup& game, const std::vector<PadSample>& samples) {
    auto& w = session.world;
    auto* pawn = game.pawn;
    auto* pc = game.player_controller;
    auto* input = game.player_input;
    auto* player = w.local_player();
    require(player && input && player->player_input() == input, "unbound PC input");
    int expected_tick = player->ticks();
    std::string why;
    for (const auto& sample : samples) {
        const bool active = session.tick_pad(sample);
        if (!w.event_errors().empty()) break;
        ++expected_tick;
        require(active && player->ticks() == expected_tick,
                "pad sample did not reach PlayerTick");
        require(w.is_live(pawn) && w.get_object(pc, "Pawn") == pawn && w.get_object(pc, "myPawn") == pawn &&
                w.get_object(pc, "PlayerInput") == input, "player changed during stick replay");
        const auto pos = w.get_vec(pawn, "Location");
        const auto vel = w.get_vec(pawn, "Velocity");
        const auto acc = w.get_vec(pawn, "Acceleration");
        const auto rot = w.get_rot(pawn, "Rotation");
        PlayerCameraPOV view;
        require(session.player_view(view, why), why);
        const auto control = w.get_rot(pc, "Rotation");
        std::printf("view %d %.9g %.9g %.9g %d %d %d %.9g %d %d\n",
                    player->ticks(), view.location.x, view.location.y, view.location.z,
                    view.rotation.pitch, view.rotation.yaw, view.rotation.roll, view.fov,
                    control.pitch, control.yaw);
        std::printf("pad %d %d %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %d %d %d %d\n",
                    player->ticks(), sample.ly, w.get_float(input, "aForward"),
                    pos.x, pos.y, pos.z, vel.x, vel.y, vel.z, acc.x, acc.y, acc.z, rot.yaw,
                    int(w.get_byte(pawn, "Physics")), int(w.get_byte(pawn, "MovementState")),
                    w.kismet()->activations());
    }
}

void check_rotation(Vm& vm) {
    auto* base = vm.linker().find_class("Core.Object");
    auto* fn = base ? vm.find_function(base->cdo, names().make("QuatFromRotator")) : nullptr;
    auto* input = fn ? fn->find_prop(names().make("A")) : nullptr;
    require(input && input->size() == sizeof(Rot3) && fn->return_prop &&
            fn->return_prop->size() == sizeof(Quat), "unexpected rotator ABI");
    std::vector<uint8_t> args(size_t(fn->props_size));
    const Rot3 yaw{0, 16384, 0};
    std::memcpy(args.data() + input->offset, &yaw, sizeof yaw);
    vm.call(base->cdo, fn, args.data(), true);
    Quat q;
    std::memcpy(&q, args.data() + fn->return_prop->offset, sizeof q);
    const auto dir = quat_rotate(q, {1, 0, 0});
    require(std::abs(dir.x) < .0001f && std::abs(dir.y - 1.f) < .0001f && std::abs(dir.z) < .0001f,
            "PC rotation lost axis or handedness");
}

void check_world(MeWorld& session, const char* scene_path) {
    auto& world = session.world;
    std::string why;
    vita::SceneData scene;
    require(vita::load_scene_file(scene_path, &scene, &why), why);
    const auto states = sync_scene_bindings(scene.bindings, world, nullptr);
    const auto resolved = std::count_if(states.begin(), states.end(), [](auto& s) { return s.resolved; });
    const auto visible = std::count_if(states.begin(), states.end(), [](auto& s) { return s.visible; });
    Object* start = nullptr;
    int checkpoints = 0;
    std::unordered_set<std::string> movers;
    std::unordered_set<Object*> inherited;
    for (auto* a : world.actors()) {
        if (a->cls->name == names().make("TdCheckpoint")) start = a;
        if (a->cls->name == names().make("TdTutorialCheckpoint")) ++checkpoints;
        if (a->cls->name == names().make("InterpActor")) {
            movers.insert(a->path());
            if (auto* child = me_inherited_mesh(a)) inherited.insert(child);
        }
    }
    std::printf("world levels=%zu actors=%zu checkpoints=%d resolved=%td visible=%td "
                "collision=%zu triggers=%zu\n", session.levels().size(), world.actors().size(),
                checkpoints, resolved, visible, session.collision.stats().triangles,
                session.volumes.stats().triangles);
    require(start && world.actors().size() == 3744 && checkpoints == 159, "incomplete actor route");
    require(movers.size() == 29 && inherited.size() == 8, "unexpected SP00 InterpActor census");
    for (const auto& binding : scene.bindings)
        require(movers.erase(binding.actor) == 1, "duplicate or unplaced binding: " + binding.actor);
    require(movers.empty() && resolved == 29 && visible == 28, "unresolved or hidden binding mismatch");
    auto& candidates = world.motion_candidates();
    std::printf("SP00 motion candidates=%zu of %zu\n", candidates.size(), world.actors().size());
    auto contains = [](const auto& list, auto* actor) {
        return std::find(list.begin(), list.end(), actor) != list.end();
    };
    auto* floor_actor = world.linker().find("Tutorial_p.TheWorld.PersistentLevel.StaticMeshActor_162");
    require(floor_actor && !contains(candidates, floor_actor), "cooked floor not excluded");
    auto* prop = world.prop_of(floor_actor, "CollisionComponent");
    require(prop && (prop->pk == PropKind::Component || prop->pk == PropKind::Object) &&
            world.get_bool(floor_actor, "bCollideActors"), "unexpected floor collider");
    // The motion candidate snapshot is keyed on hooked writes: the VM stores,
    // the World setters and any Kismet activation. Exercise that contract
    // through World::set_bool on a retained actor rather than a raw memory
    // write, which the write-keyed design intentionally no longer scans for.
    auto* retained = floor_actor;
    for (auto* actor : world.actors())
        if (contains(candidates, actor) && world.get_bool(actor, "bCollideActors")) {
            retained = actor;
            break;
        }
    require(retained && contains(candidates, retained), "no retained actor to exercise");
    world.set_bool(retained, "bCollideActors", false);
    const bool invalidated = !contains(world.motion_candidates(), retained);
    world.set_bool(retained, "bCollideActors", true);
    require(invalidated && contains(world.motion_candidates(), retained),
            "live component change not observed by motion filter");
    SceneBindingPlan plan(scene.bindings);
    const auto& live = plan.sync(world, nullptr);
    for (size_t i = 0; i < states.size(); ++i)
        require(live[i].resolved && live[i].visible == states[i].visible &&
                !std::memcmp(live[i].delta, states[i].delta, sizeof live[i].delta),
                "live binding differs from full resolution");
    const auto index = size_t(std::find_if(live.begin(), live.end(), [](const auto& s) {
        return s.visible;
    }) - live.begin());
    require(index < live.size(), "no visible mover to exercise");
    auto* mover = world.linker().find(scene.bindings[index].actor);
    require(mover && world.is_live(mover), "missing mover for live binding check");
    const auto location = world.get_vec(mover, "Location");
    const auto x = live[index].delta[12];
    world.set_vec(mover, "Location", {location.x + 30.f, location.y, location.z});
    world.set_bool(mover, "bHidden", true);
    const auto shifted = plan.sync(world, nullptr)[index];
    world.set_bool(mover, "bHidden", false);
    world.set_vec(mover, "Location", location);
    require(shifted.resolved && !shifted.visible && std::abs(shifted.delta[12] - x - 30.f) < .02f &&
            plan.sync(world, nullptr)[index].visible, "live binding cached transform or visibility");
    const auto name = mover->name;
    mover->name = {};
    const bool stale = plan.sync(world, nullptr)[index].resolved;
    mover->name = name;
    require(!stale && plan.sync(world, nullptr)[index].resolved, "stale or unrecoverable actor slot");
    require(session.volumes.stats().triangles == 744 && session.collision.size() == 7, "ALC3 coverage");
    Vec3 point = world.get_vec(start, "Location");
    const auto floor = session.collision.trace({point.x,point.y,point.z+100},
                                               {point.x,point.y,point.z-500}, {}, nullptr, .7f);
    require(floor.hit && floor.actor && floor.actor->path() ==
            "Tutorial_p.TheWorld.PersistentLevel.StaticMeshActor_162" &&
            std::abs(floor.location.z - 5760.f) < .1f && floor.normal.z > .99f,
            "unexpected blocking floor under the authored checkpoint");
    std::printf("floor=%.2f normal=%.3f actor=%s\n", floor.location.z, floor.normal.z,
                floor.actor ? floor.actor->path().c_str() : "BSP");
}
}  // namespace

int main(int argc, char** argv) try {
    const bool pad = argc == 5 && !std::strcmp(argv[4], "--pad");
    const bool intro = argc == 5 && !std::strcmp(argv[4], "--intro");
    const bool late = argc == 5 && !std::strcmp(argv[4], "--late");
    if ((argc != 4 && argc != 5) || (argc == 5 && !pad && !intro && !late && std::strcmp(argv[4], "--play"))) {
        std::fprintf(stderr, "usage: me_world <data> <ALC3 dir> <scene.vsc> [--play | --intro | --late | --pad < samples.txt]\n");
        return 2;
    }
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::vector<PadSample> samples;
    std::string why;
    if (pad) {
        const std::string text(std::istreambuf_iterator<char>(std::cin), {});
        require(parse_pad_script(text, &samples, &why), why);
    }
    MeRuntime runtime;
    if (!runtime.boot(argv[1], "FRA", [](const auto& s) { std::puts(s.c_str()); },
                      MeRuntime::Use::PrepareWorld)) return 1;
    if (const char* banks = std::getenv("ME_AUDIO_BANKS"); banks && *banks && argc == 5) {
        auto options = audio_options();
        options.asset_dir = std::string(banks) + "/FRA";
        options.threaded = true;
        options.capture = true;
        audio_set_options(options);
    }
    MeWorld session(runtime);
    require(session.prepare(argv[2], why), why);
    for (const auto& pkg : runtime.linker.packages()) require(pkg->released(), "package bytes retained");
    check_world(session, argv[3]);
    check_rotation(*runtime.vm);
    auto& world = session.world;
    auto& k = *world.kismet();
    const bool play = argc == 5;
    GameStartup game;
    auto* hud = play ? &session.enable_hud(MeHudLanguage::FRA) : nullptr;
    if (play) {
        k.set_trace(true);
        game = session.start();
        for (const auto& line : game.steps) std::printf("startup %s\n", line.c_str());
        if (!game.error.empty()) std::printf("startup error: %s\n", game.error.c_str());
        if (game.pawn && game.player_controller && game.error.empty()) {
            for (int i = 0; i < 60; ++i) {
                const bool gameplay = world.tick(1.f/60);
                audio_tick(1.f/60, !gameplay);
            }
            check_audio(*runtime.vm, game.player_controller);
            if (intro || late) check_intro(session, game, *hud, late);
            if (late) probe_late(session, game, *hud);
            if (pad && world.event_errors().empty() && runtime.vm->missing_natives().empty())
                trace_pad(session, game, samples);
        }
    } else {
        require(k.initialize(session.levels(), &why), why);
    }
    const auto& stats = runtime.vm->stats();
    std::printf("Kismet sequences=%zu events=%zu activations=%d frame=%d VM calls=%llu steps=%llu "
                "errors=%zu missing=%zu\n", k.sequences().size(), k.events().size(), k.activations(),
                k.frame(), (unsigned long long)stats.calls, (unsigned long long)stats.steps,
                world.event_errors().size(), runtime.vm->missing_natives().size());
    for (const auto& e : world.event_errors()) std::printf("event %dx %s\n", e.second, e.first.c_str());
    for (const auto& name : runtime.vm->missing_natives()) std::printf("missing %s\n", name.c_str());
    if (play && game.pawn) check_player(world, game);
    // The level graph contains both Engine SeqEvent_* (127) and Td SeqEvt_* (104).
    const auto td_events = std::count_if(k.events().begin(), k.events().end(), [](const auto* event) {
        return names().str(event->cls->name).compare(0, 7, "SeqEvt_") == 0;
    });
    require(k.root_sequence() && k.events().size() == 231 && td_events == 104 && k.sequences().size() == 35,
            "Kismet graph incomplete");
    require(world.event_errors().empty() && runtime.vm->missing_natives().empty(), "script execution incomplete");
    if (play) require(game.error.empty() && game.pawn && game.player_controller && game.player_input &&
                      k.activations() && k.frame() >= 60 + int(samples.size()), "tutorial did not reach player tick");
    if (play) {
        PlayerCameraPOV view;
        require(session.player_view(view, why), why);
        require(world.get_object(game.player_controller, "ViewTarget") == game.pawn, "incorrect camera target");
        const auto memory = animtree_asset_memory(runtime.linker);
        std::printf("animation mesh=%zu clips=%zu retained=%zu decoded=%zu near=%.2f\n",
                    memory.mesh.decoded, memory.sequence.decoded,
                    memory.mesh.retained_bytes + memory.sequence.retained_bytes,
                    memory.mesh.decoded_bytes + memory.sequence.decoded_bytes, session.near_clip());
        require(memory.mesh.decoded >= 2 && memory.sequence.decoded > 0, "player pose was not decoded");
        if (const auto* path = std::getenv("ME_CHARACTER_DIR")) check_cast(world, path, view, intro);
        if (audio_options().capture && !pad && !intro && !late) {
            check_ambient_range(runtime, world);
            check_presentation(runtime, world, *hud);
        }
    }
    return 0;
} catch (const amr::VmError& e) {
    std::fprintf(stderr, "me_world VM: %s\n", e.message.c_str());
    return 1;
} catch (const std::exception& e) {
    std::fprintf(stderr, "me_world: %s\n", e.what());
    return 1;
}
