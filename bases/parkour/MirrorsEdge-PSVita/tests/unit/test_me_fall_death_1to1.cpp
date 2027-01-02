#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <utility>
#include <vector>

#include "read_progress.h"
#include "core/animtree.h"
#include "core/audio_runtime.h"
#include "core/kismet.h"
#include "core/me_fade.h"
#include "core/me_sp01.h"
#include "core/me_ui_pack.h"
#include "core/movement.h"
#include "core/ue_math.h"
#include "test.h"

using namespace amr;

TEST(me_fall_death_hud_covers_prompts_and_releases_after_respawn) {
    ConfigDb db;
    std::string why;
    CHECK(merge_pc_config("TdGameUI.int", "[TdTutorialMessages]\nStep=<StringAliasBindings:GBA_Jump> "
                          "<StringAliasBindings:GBA_Crouch> <StringAliasBindings:GBA_InGameMenu>\n", &db, &why));
    MeHud hud(db, MeHudLanguage::INT);
    CHECK(hud.prompt("Step"));
    CHECK(hud.state().prompt == "[L] [R] [SELECT]");
    std::vector<MeHudRect> spans;
    hud.draw(spans);
    CHECK(spans.size() > 2);
    const auto count = spans.size();
    hud.set_hit_flash(1.f);
    hud.draw(spans);
    CHECK(spans.size() > count && spans.front().rgba == 0xe31b2380);
    hud.set_hit_flash(0.f);
    hud.set_disarm_window(true);
    hud.draw(spans);
    CHECK(spans.size() == count + 2 && spans.back().rgba == 0xe31b23ff);
    hud.update_death(true, .1f, 1.f);
    hud.draw(spans);
    CHECK(!hud.state().disarm_window);
    CHECK(!spans.empty() && spans.back().w == 960 && spans.back().h == 544 &&
          (spans.back().rgba & 255) > 0 && (spans.back().rgba & 255) < 255);
    hud.notify_saved(1000);
    hud.update_death(true, 1.f, 1.f);
    hud.draw(spans);
    CHECK(!spans.empty() && spans.back().rgba == 0x000000ff);
    hud.update_death(false, .1f, 1.f);
    CHECK(hud.state().death_fade > 0.f && hud.state().death_fade < 1.f);
    hud.update_death(false, 1.f, 1.f);
    CHECK(!hud.state().dying && hud.state().death_fade == 0.f);

    if (const char* stage = std::getenv("ME_UI_STAGE")) {
        MeUiPack pack;
        if (!pack.load(std::string(stage) + "/me_ui.pak", &why)) throw std::runtime_error(why);
        std::vector<MeHudSprite> sprites;
        hud.set_hit_flash(1.f);
        hud.set_disarm_window(true);
        CHECK(hud.draw_textured(pack, sprites));
        const auto* blood = pack.sprite(MeUiSpriteId::PlayerHitBlood);
        CHECK(blood && std::none_of(sprites.begin(), sprites.end(), [&](const MeHudSprite& s) {
            return s.texture_id == blood->texture;
        }));
        CHECK(!sprites.empty() && sprites.back().rgba == 0xe31b23ff);
        const auto* buttons = pack.font(MeUiFontRole::Buttons);
        if (!buttons) throw std::runtime_error("missing button font");
        // Physical Vita L/R use Helvetica shoulder badges (see 5dd5f91);
        // Select remains a PS3 MultiFont glyph ('4').
        const auto* glyph = pack.glyph(*buttons, '4');
        CHECK(glyph && std::any_of(sprites.begin(), sprites.end(), [&](const MeHudSprite& s) {
            return s.texture_id == glyph->texture &&
                   std::abs(s.u0 * pack.texture(s.texture_id)->width - glyph->u) < .01f &&
                   std::abs(s.v0 * pack.texture(s.texture_id)->height - glyph->v) < .01f;
        }));
        const auto* small_bold = pack.font(MeUiFontRole::SmallBold);
        if (!small_bold) throw std::runtime_error("missing SmallBold font");
        for (const char label : {'L', 'R'}) {
            const auto* letter = pack.glyph(*small_bold, label);
            CHECK(letter && std::any_of(sprites.begin(), sprites.end(), [&](const MeHudSprite& s) {
                return s.rgba == 0x101b2cffu && s.texture_id == letter->texture &&
                       std::abs(s.u0 * pack.texture(s.texture_id)->width - letter->u) < .01f &&
                       std::abs(s.v0 * pack.texture(s.texture_id)->height - letter->v) < .01f;
            }));
        }
        hud.checkpoint_blackout();
        CHECK(hud.draw_textured(pack, sprites));
        CHECK(!sprites.empty() && sprites.back().w == 960 && sprites.back().h == 544 &&
              sprites.back().rgba == 0x000000ff);
    }
}

namespace {
struct AudioOptionsScope {
    AudioRuntimeOptions previous = audio_options();
    // `reader`: the thread that reads the sounds, as on the console. Without it the whole score of the tutorial is read first,
    // and the end of its plan has no room.
    explicit AudioOptionsScope(const std::string& path, bool reader = false) {
        AudioRuntimeOptions options;
        options.asset_dir = path;
        options.threaded = reader;
        audio_set_options(options);
    }
    ~AudioOptionsScope() { audio_set_options(previous); }
};

struct FallTrace {
    bool uncontrolled = false, loop = false, impact = false, fall_sound = false, impact_sound = false;
    bool camera_motion = false, sampled_view = false, combat_pose = false;
    Rot3 first_view{};
    float peak = 0.f;
    bool fading = false;
    std::vector<MeScreenFade> blink;  // the last fade of the HUD, from its first tick to its last
    void observe_audio(AudioRuntime& audio) {
        audio.set_voice_observer([this](const AudioMixer::Event& e) {
            if (e.kind != AudioMixer::Event::Kind::Start) return;
            fall_sound |= e.cue.find("Death_Fall") != std::string::npos;
            impact_sound |= e.cue.find("Death_Impact") != std::string::npos;
        });
    }
    void sample(World& w, Object* pawn, const MeHud& hud, const PlayerCameraPOV& view) {
        const auto fade = me_screen_fade(w);
        peak = std::max(peak, fade.death);
        if (fade.amount > 0.f && !std::exchange(fading, true)) blink.clear();
        if (fade.amount > 0.f) blink.push_back(fade);
        else fading = false;
        if (!pawn) return;
        const auto* sf = w.script_state(pawn);
        uncontrolled |= w.get_byte(pawn, "MovementState") == 72 && sf && sf->state &&
                        sf->state->name == names().make("UncontrolledFall");
        auto* slot = w.get_object(pawn, "CustomCannedNode1p");
        auto* tree = slot ? animtree_runtime_for_object(w, slot) : nullptr;
        if (!tree) return;
        const auto clip = tree->played_animation(slot);
        if (clip == names().make("fallinguncontrolled") &&
            w.get_bool(tree->custom_sequence(slot), "bPlaying")) {
            loop = true;
            if (!sampled_view) first_view = view.rotation;
            sampled_view = true;
            camera_motion |= first_view.pitch != view.rotation.pitch || first_view.roll != view.rotation.roll;
        }
        impact |= clip == names().make("FallingLandDie");
        combat_pose |= clip == names().make("die") || clip == names().make("diecrouch");
    }
    void report() const {
        std::printf("    uncontrolled=%d loop=%d camera=%d impact=%d combat=%d audio=%d/%d fade=%.3f\n",
                    uncontrolled, loop, camera_motion, impact, combat_pose, fall_sound, impact_sound, peak);
    }
};

void check_world(World& w) {
    if (!w.event_errors().empty()) throw std::runtime_error(w.event_errors().begin()->first);
    if (!w.vm().missing_natives().empty()) throw std::runtime_error(*w.vm().missing_natives().begin());
}

void complete_chapter(World& w, MeHud& hud, const char* action) {
    auto& k = *w.kismet();
    for (auto* sequence : k.sequences())
        for (auto* op : k.sequence_objects(sequence))
            if (op && op->cls && op->cls->name == names().make(action)) {
                CHECK(k.activate_input(op, 0));
                check_world(w);
                CHECK(hud.state().menu == MeHudMenu::Complete);
                CHECK(hud.press(MeHudKey::Cross) == MeHudAction::QuitToMenu);
                return;
            }
    throw std::runtime_error(std::string("missing chapter action ") + action);
}
}  // namespace

// The restarts of TdSPTutorialGame call TriggerCustomColorBlink(0, 0.4, 0, 0, 0) before the pawn moves:
// black in the first tick, then the picture comes back in 0.4 s.
static void check_blink(const FallTrace& trace, float step = .025f) {
    float t = 0.f;
    for (const auto& fade : trace.blink) {
        CHECK_NEAR(fade.amount, 1 - t * t * (3 - 2 * t), 2e-3f);
        for (float c : fade.color) CHECK_EQ(c, 0.f);
        t = std::min(1.f, t + step / .4f);
    }
    CHECK(trace.blink.size() == 16 || trace.blink.size() == 17);
}

TEST(me_fall_death_sp00_first_gap) {
    const char* data = std::getenv("ME_SIM_PERF_PACK");
    const char* alc = std::getenv("ME_SIM_PERF_ALC");
    if (!data || !alc) return;
    const char* banks = std::getenv("ME_AUDIO_BANKS");
    AudioOptionsScope options(banks ? std::string(banks) + "/FRA" : "", banks != nullptr);
    FallTrace trace;
    MeRuntime rt;
    if (!rt.boot(data, "FRA", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 boot failed");
    MeWorld session(rt);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    auto& hud = session.enable_hud(MeHudLanguage::FRA);
    const auto game = session.start();
    if (!game.error.empty() || !game.pawn) throw std::runtime_error("SP00 start failed " + game.error);
    auto& w = session.world;
    auto* audio = audio_instance(w.vm());
    if (banks) {
        CHECK(audio && audio->ready());
        if (audio) trace.observe_audio(*audio);
        CHECK(amrtest::wait_for_reads([&] { return audio->mixer().prefetch_finished(); }));
    }
    auto step = [&](int frames, uint32_t buttons = 0, uint8_t ly = 128, float dt = .025f) {
        PadSample pad;
        pad.dt = dt;
        pad.buttons = buttons;
        pad.ly = ly;
        while (frames-- > 0) {
            hud.tick(uint32_t(dt * 1000.f));
            CHECK(session.tick_pad(pad));
            check_world(w);
            PlayerCameraPOV view;
            if (!session.player_view(view, why)) throw std::runtime_error(why);
            trace.sample(w, game.pawn, hud, view);
        }
    };
    for (int i = 0; i < 720 && hud.state().prompt.empty(); ++i) step(1);
    CHECK(hud.state().prompt.find("[L]") != std::string::npos);
    step(30);
    step(8, MeL1);
    step(100);
    CHECK(hud.state().prompt.find("[R]") != std::string::npos);
    step(20, MeL2);
    step(12);
    CHECK(hud.state().prompt.find("[SELECT]") != std::string::npos);
    CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Objectives);
    CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Resume);
    step(12);
    CHECK(w.get_byte(game.game, "ActiveMovementChallenge") == 1);
    auto position = [&] { return w.get_vec(game.pawn, "Location"); };
    step(130, 0, 0);
    CHECK(session.press_hud(MeHudKey::Start) == MeHudAction::Pause);
    session.press_hud(MeHudKey::Down);
    CHECK(session.press_hud(MeHudKey::Cross) == MeHudAction::LastCheckpoint);
    step(12);
    const auto checkpoint = position();
    size_t warm_bytes = 0;
    size_t late_sounds = 0;
    // Run, jump too early and fall. The PC with the same stick at 30 ticks a second passes the trim of the far wall (top
    // at 5413) without a hold: at tick 158 she is at -381.57 -7914.59 5023.23, still in the plain fall (state 2).
    auto fall_past_the_trim = [&](bool as_on_pc) {
        constexpr float dt = 1.f / 30.f;
        if (as_on_pc) step(92, 0, 0, dt);
        else for (int i = 0; i < 200 && position().x < -1700.f; ++i) step(1, 0, 0, dt);
        CHECK(position().x > -1700.f && position().x < -1670.f);
        warm_bytes = banks ? audio->mixer().encoded_bytes() : 0;
        late_sounds = banks ? audio->cold_waves().size() : 0;
        step(9, MeL1, 0, dt);
        bool hung = false;
        for (int tick = 101; tick < 220 && !(trace.uncontrolled && trace.loop); ++tick) {
            step(1, 0, tick < 159 ? 0 : 128, dt);
            hung = hung || w.get_byte(game.pawn, "MovementState") == 3;
            if (!as_on_pc || tick != 158) continue;
            const auto at = position();
            std::printf("    SP00 past the trim %.2f %.2f %.2f\n", at.x, at.y, at.z);
            CHECK_NEAR(at.x, -381.57f, 1.f);
            CHECK_NEAR(at.y, -7914.59f, .1f);
            CHECK_NEAR(at.z, 5023.23f, .1f);
            CHECK_EQ(w.get_byte(game.pawn, "MovementState"), 2);
        }
        CHECK(!hung && trace.uncontrolled && trace.loop);
    };
    fall_past_the_trim(true);
    step(260);
    trace.report();
    CHECK(trace.uncontrolled && trace.loop && trace.camera_motion);
    check_blink(trace);
    CHECK_EQ(trace.peak, 0.f);  // nobody dies in the training
    if (banks) {
        // UncontrolledFall.Landed asks for the impact only at zero health, and PreventDeath has put hers back by then.
        CHECK(trace.fall_sound && !trace.impact_sound);
        // Only a few new sounds of her steps, clothes and breath come in during the fall, 2 to 24 KB each.
        CHECK(audio->mixer().encoded_bytes() - warm_bytes < 256 * 1024 && !audio->stats().errors);
        // They come from what was read ahead: no sound of the fall waits for the card.
        audio->flush_output();
        const auto& late = audio->cold_waves();
        for (size_t i = late_sounds; i < late.size(); ++i) std::printf("    read late: %s\n", late[i].c_str());
        CHECK_EQ(late.size(), late_sounds);
        CHECK_EQ(audio->stats().game_thread_reads, 0);
    }
    std::printf("    SP00 checkpoint %.1f %.1f %.1f respawn %.1f %.1f %.1f\n",
                checkpoint.x, checkpoint.y, checkpoint.z, position().x, position().y, position().z);
    CHECK(std::abs(position().x - checkpoint.x) < 25.f && std::abs(position().y - checkpoint.y) < 25.f &&
          std::abs(position().z - checkpoint.z) < 25.f);
    CHECK(w.get_byte(game.pawn, "MovementState") == 1 && hud.state().death_fade == 0.f);
    auto* slot = w.get_object(game.pawn, "CustomCannedNode1p");
    auto* tree = slot ? animtree_runtime_for_object(w, slot) : nullptr;
    CHECK(tree && (tree->played_animation(slot) != names().make("fallinguncontrolled") ||
                   !w.get_bool(tree->custom_sequence(slot), "bPlaying")));
    const float x = position().x;
    step(30, 0, 0);
    CHECK(position().x > x + 20.f);

    // The first gap normally hits a surface above KillZ. Raise the kill
    // plane in this second run to cover the collision-free death path.
    trace = {};
    fall_past_the_trim(false);
    const float kill_z = w.get_float(w.world_info(), "KillZ");
    w.set_float(w.world_info(), "KillZ", position().z + 1.f);
    step(1);
    w.set_float(w.world_info(), "KillZ", kill_z);
    step(140);
    trace.report();
    check_blink(trace);
    CHECK(!w.get_bool(game.pawn, "bHidden") && w.get_byte(game.pawn, "MovementState") == 1);
    CHECK(std::abs(position().x - checkpoint.x) < 25.f && hud.state().death_fade == 0.f);
    if (banks) CHECK(trace.fall_sound && !trace.impact_sound);

    // Enumerate the challenges that actually have a start action in this
    // map. The enum also contains unused challenges and wildcard entries.
    // This exercises script setup and restart, not successful traversal.
    bool authored[38]{};
    auto& k = *w.kismet();
    for (auto* sequence : k.sequences())
        for (auto* op : k.sequence_objects(sequence))
            if (op && op->cls && op->cls->name == names().make("SeqAct_TdStartMovementChallenge")) {
                const auto index = w.get_byte(op, "MovementChallege");
                if (index < 38) authored[index] = true;
            }
    int count = 0;
    for (int32_t index = 1; index < 38; ++index) {
        if (!authored[index] || index == 36) continue;  // button test already played
        CHECK(w.event_parms(game.game, "StartMovementChallenge", [&](Function* fn, uint8_t* args) {
            auto* p = fn->find_prop(names().make("Index"));
            if (!p || p->pk != PropKind::Int) throw std::runtime_error("invalid challenge index");
            std::memcpy(args + p->offset, &index, sizeof index);
        }));
        CHECK(w.event(game.game, "ReStartCurrentMovementChallenge"));
        step(30);
        const auto active = w.get_byte(game.game, "ActiveMovementChallenge");
        CHECK(active == index && w.get_byte(game.pawn, "MovementState") == 1);
        ++count;
    }
    std::printf("    SP00 authored challenge restarts=%d\n", count);
    CHECK(count == 27 && authored[30] && authored[31] && authored[33]);
    MeProfile profile;
    hud.bind_profile(&profile);
    complete_chapter(w, hud, "SeqAct_TdTutorialCompleted");
    CHECK(profile.sp00_completed && profile.current_chapter == MeChapter::SP01);
}

TEST(me_fall_death_sp01_rooftop_then_combat) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) return;
    const std::string root(stage);
    AudioOptionsScope options(root + "/audio/FRA");
    FallTrace trace;
    MeRuntime rt;
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    sp01::boot(rt, data, root + "/plain", levels, "FRA");
    sp01::Session session(rt);
    session.prepare(levels, root);
    auto& hud = session.enable_hud(MeHudLanguage::FRA);
    const auto game = session.start();
    std::string why;
    if (!game.error.empty() || !session.advance_to_playable_start(why))
        throw std::runtime_error(game.error + why);
    auto& w = session.scene.world;
    auto* audio = audio_instance(w.vm());
    if (!audio || !audio->ready()) throw std::runtime_error("SP01 audio unavailable");
    trace.observe_audio(*audio);
    auto* pc = game.player_controller;
    auto pawn = [&] { return w.get_object(pc, "Pawn"); };
    PadSample pad;
    pad.dt = 1.f / 60;
    auto step = [&] {
        CHECK(session.tick(pad));
        check_world(w);
        PlayerCameraPOV view;
        if (!session.player_view(view, why)) throw std::runtime_error(why);
        trace.sample(w, pawn(), hud, view);
    };
    for (int i = 0; i < 60; ++i) step();
    auto* victim = pawn();
    const auto checkpoint = w.get_vec(victim, "Location");
    CHECK(victim && session.active_checkpoint() == "After_Intro");
    // Recorded roof departure, then ordinary swept pawn physics through
    // the height gate and the collision at street level.
    w.set_vec(victim, "Location", {17449.f, -4635.f, 8190.f});
    w.set_vec(victim, "Velocity", {-500.f, -450.f, -20.f});
    CHECK(w.event_parms(victim, "SetMove", [](Function* fn, uint8_t* args) {
        args[fn->find_prop(names().make("NewMove"))->offset] = 2;
    }));
    w.set_byte(victim, "Physics", PHYS_Falling);
    w.set_float(victim, "EnterFallingHeight", 8190.f);
    auto respawn = [&](float darkness) {
        bool dying = false, dead = false, gap = false;
        for (int i = 0; i < 720; ++i) {
            step();
            const auto* sf = w.script_state(pc);
            if (sf && sf->state) {
                dying |= sf->state->name == names().make("PlayerDying");
                dead |= sf->state->name == names().make("Dead");
            }
            gap |= !pawn();
            if (pawn() && pawn() != victim) break;
        }
        trace.report();
        CHECK(dying && dead && gap);
        CHECK_EQ(trace.peak, darkness);
        CHECK(pawn() && pawn() != victim && w.is_live(pawn()));
        CHECK(session.active_checkpoint() == "After_Intro");
        CHECK(!w.get_bool(w.world_info(), "bReloadScriptLevels"));
        CHECK(std::abs(w.get_vec(pawn(), "Location").x - checkpoint.x) < 1.f);
        for (int i = 0; i < 60; ++i) step();
        CHECK(!hud.state().dying && hud.state().death_fade == 0.f);
    };
    // TdPlayerPawn.Dying.BeginState: after an uncontrolled fall the pawn goes in 0.4 s, without the death effect.
    respawn(0.f);
    CHECK(trace.uncontrolled && trace.loop && trace.camera_motion && trace.impact);
    CHECK(trace.fall_sound && trace.impact_sound);
    trace = {};
    victim = pawn();
    CHECK(w.event_parms(victim, "TakeDamage", [&](Function* fn, uint8_t* args) {
        const int32_t damage = 10000;
        Object* type = w.linker().find_class("TdGame.TdDmgType_Bullet");
        const auto location = w.get_vec(victim, "Location");
        for (auto* p : fn->own_props) {
            const auto key = names().str(p->name);
            if (key == "Damage" || key == "DamageAmount") std::memcpy(args + p->offset, &damage, sizeof damage);
            if (key == "DamageType") std::memcpy(args + p->offset, &type, sizeof type);
            if (key == "HitLocation") std::memcpy(args + p->offset, &location, sizeof location);
        }
    }));
    respawn(1.f);
    CHECK(!trace.uncontrolled && !trace.loop && !trace.fall_sound && trace.combat_pose);
    CHECK(audio->stats().errors == 0);

    // Exercise the real target search and QueryDisarmState with a front
    // attack, including the early miss interval before the weapon cue.
    auto& k = *w.kismet();
    auto* factory = w.linker().find_class("TdGame.SeqAct_TdActorFactory");
    for (auto* seq : k.sequences())
        for (auto* op : k.sequence_objects(seq))
            if (op && op->is_a(factory)) CHECK(k.activate_input(op, 0));
    for (int i = 0; i < 120; ++i) step();
    Object* bot = nullptr;
    for (const auto& pair : k.spawned())
        if (pair.pawn && pair.controller && w.is_live(pair.pawn) && w.get_object(pair.pawn, "Weapon")) {
            bot = pair.pawn;
            break;
        }
    if (!bot) throw std::runtime_error("no armed bot for disarm cue");
    auto* moves = w.prop_of(bot, "Moves");
    if (!moves || moves->pk != PropKind::Array) throw std::runtime_error("no bot moves");
    ScriptArray table;
    std::memcpy(&table, bot->props + moves->offset, sizeof table);
    if (!table.data || table.num <= 17) throw std::runtime_error("missing melee move");
    auto* melee = static_cast<Object**>(table.data)[17];
    if (!melee) throw std::runtime_error("missing melee instance");
    auto cue = [&](float elapsed) {
        const auto p = w.get_vec(pawn(), "Location");
        const auto yaw = w.get_rot(pc, "Rotation").yaw;
        const auto& math = UeMath::get();
        w.set_vec(bot, "Location", {p.x + 115 * math.cos_u(yaw), p.y + 115 * math.sin_u(yaw), p.z});
        w.set_rot(bot, "Rotation", {0, yaw + 32768, 0});
        w.set_float(melee, "MoveActiveTime", elapsed);
        w.set_byte(bot, "MovementState", 17);
        // A teleported bot has not rendered or entered LocalEnemies yet.
        // Give the native its usual visibility pass before querying the HUD.
        w.set_float(bot, "LastRenderTime", w.get_float(w.world_info(), "TimeSeconds"));
        CHECK(w.event(pc, "MaintainEnemyList"));
        hud.set_enemy_targeted(session.hud_telemetry().enemy_targeted);
        CHECK(hud.state().enemy_targeted);
        CHECK(w.event(pawn(), "Tick"));
        check_world(w);
        return hud.state().disarm_window;
    };
    CHECK(!cue(0.f));
    CHECK(cue(1.f));
    complete_chapter(w, hud, "SeqAct_TdLevelCompleted");
    CHECK(hud.state().chapter_id == "SP01");
}
