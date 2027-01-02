#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <set>
#include <stdexcept>

#include "core/audio_runtime.h"
#include "core/body_blob.h"
#include "core/kismet.h"
#include "core/me_sp01.h"
#include "core/perf.h"
#include "core/scene_binding.h"
#include "vita/scene_file.h"

namespace {
using namespace amr;

void check(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
}

void report(World& w) {
    auto& vm = w.vm();
    const auto& s = vm.stats();
    auto& k = *w.kismet();
    std::cout << "frame=" << k.frame() << " activations=" << k.activations()
              << " sequences=" << k.sequences().size() << " events=" << k.events().size()
              << " calls=" << s.calls << " native_calls=" << s.native_calls << " steps=" << s.steps
              << " errors=" << w.event_errors().size() << " missing=" << vm.missing_natives().size() << '\n';
    for (const auto& e : w.event_errors()) std::cout << "event " << e.second << "x " << e.first << '\n';
    for (const auto& path : vm.missing_natives()) std::cout << "missing " << path << '\n';
}

void clean(World& w) {
    if (auto errors = take_native_export_errors(); !errors.empty()) throw std::runtime_error(errors.front());
    if (w.event_errors().empty() && w.vm().missing_natives().empty()) return;
    report(w);
    throw std::runtime_error("incomplete VM execution");
}

void check_transfer(const sp01::Session& session, const sp01::Levels& initial,
                    const sp01::Levels& first, const sp01::Levels& last) {
    using Set = std::set<std::string>;
    Set live(initial.begin(), initial.end()), bridge;
    for (const auto& level : last)
        if (std::find(first.begin(), first.end(), level) != first.end()) bridge.insert(level);
    bool loading = false;
    for (const auto& ev : session.changes) {
        if (!ev.loaded) {
            check(!loading && !bridge.count(ev.package) && live.erase(ev.package), "invalid stream-out");
        } else if (!live.count(ev.package)) {
            if (!loading) {
                check(live == bridge && live.size() == 10, "Pt2 opened before Pt1 retirement");
                std::cout << "bridge=" << live.size() << " first_load_frame=" << ev.frame << '\n';
                loading = true;
            }
            live.insert(ev.package);
        }
    }
    check(loading && live == Set(last.begin(), last.end()), "incorrect stream delta");
    const std::vector<std::pair<int, int>> pins{{1298, 0}, {1279, 1}, {1274, 0}, {1280, 1}, {1278, 0}};
    auto it = session.actions.begin();
    for (const auto& pin : pins) {
        it = std::find(it, session.actions.end(), pin);
        check(it != session.actions.end(), "missing or out-of-order action #" + std::to_string(pin.first));
        ++it;
    }
    check(session.active_checkpoint() == "News_Chopper", "checkpoint action did not advance");
}

void trace_calls(Linker& linker) {
    size_t distinct = 0;
    uint64_t checkpoint_calls = 0;
    for (const auto& row : perf::natives) {
        auto* obj = linker.find(row.path, "Function");
        if (!obj || obj->kind != ObjKind::Function) continue;
        const bool native = (static_cast<Function*>(obj)->func_flags & FUNC_Native) != 0;
        distinct += native;
        if (row.path == "TdGame.TdCheckpointManager.FindCurrentCheckpoint") checkpoint_calls += row.calls;
        if (row.path.compare(0, 7, "TdGame.") == 0 && (native || row.path == "TdGame.TdAIManager.Tick"))
            std::cout << (native ? "native " : "script ") << row.path << " " << row.calls << '\n';
    }
    std::cout << "profiled_native_functions=" << distinct << '\n';
    check(checkpoint_calls > 0, "story bytecode bypassed FindCurrentCheckpoint");
}


Object* pawn_move(World& w, Object* pawn, int index) {
    auto* p = w.prop_of(pawn, "Moves");
    if (!p || p->pk != PropKind::Array || prop_element_stride(prop_inner(p)) != sizeof(Object*)) return nullptr;
    ScriptArray moves;
    std::memcpy(&moves, pawn->props + p->offset, sizeof moves);
    return moves.data && index >= 0 && index < moves.num ? static_cast<Object**>(moves.data)[index] : nullptr;
}

std::string pawn_move_class(World& w, Object* pawn, int index) {
    auto* move = pawn_move(w, pawn, index);
    return move && move->cls ? move->cls->path() : std::string();
}

void position(World& w, Object* pawn, const char* label) {
    const auto p = w.get_vec(pawn, "Location");
    const int state = w.get_byte(pawn, "MovementState");
    const auto move = pawn_move_class(w, pawn, state);
    std::printf("%s xyz=%.3f,%.3f,%.3f state=%d physics=%d move=%s\n", label, p.x, p.y, p.z,
                state, w.get_byte(pawn, "Physics"), move.c_str());
}

Object* persistent_export(World& w, int one_based) {
    for (auto* obj : w.actors())
        if (obj && obj->package == w.world_info()->package && obj->export_index + 1 == one_based) return obj;
    return nullptr;
}

int count_live(World& w, const char* type) {
    auto* cls = w.linker().find_class(type);
    if (!cls) return -1;
    int count = 0;
    for (auto* actor : w.actors())
        if (actor && actor->is_a(cls)) ++count;
    return count;
}

int active_ai_moves(World& w) {
    auto* base = w.linker().find_class("Engine.SeqAct_AIMoveToActor");
    if (!base || !w.kismet()) return -1;
    int count = 0;
    for (auto* seq : w.kismet()->sequences()) {
        for (auto* node : w.kismet()->sequence_objects(seq)) {
            if (!node || !node->cls || !node->is_a(base)) continue;
            Property* p = node->cls->find_prop(names().make("LatentActors"));
            if (!p || p->pk != PropKind::Array || !node->props) continue;
            const auto* arr = reinterpret_cast<const ScriptArray*>(node->props + p->offset);
            if (arr->num > 0) ++count;
        }
    }
    return count;
}

void place_near_trigger(sp01::Session& session, World& w, Object* pawn, Object* anchor) {
    auto at = w.get_vec(anchor, "Location");
    const Vec3 start{at.x, at.y, at.z + 256.f};
    const Vec3 end{at.x, at.y, at.z - 4096.f};
    const auto floor = session.scene.collision.trace(start, end);
    if (floor.hit) at.z = floor.location.z + 91.f;
    else at.z += 96.f;
    w.set_vec(pawn, "Location", at);
    w.set_vec(pawn, "Velocity", Vec3{});
    // The teleport is a Kismet/AI stimulus harness, not a fall-damage test.
    // Start each phase in the walking move instead of manufacturing a Landed
    // event from an arbitrary height above the trigger volume.
    w.set_byte(pawn, "Physics", 1);
    w.set_byte(pawn, "MovementState", 1);
}

void epilogue(sp01::Session& session, Object* pawn) {
    auto& w = session.scene.world;
    auto& k = *w.kismet();
    PadSample neutral;
    neutral.dt = 1.f / 60;
    bool complete = true;
    auto snapshot = [&](const char* label) {
        const auto p = w.get_vec(pawn, "Location");
        std::cout << "epilogue " << label << " frame=" << k.frame() << " checkpoint=" << session.active_checkpoint()
                  << " actors=" << w.actors().size() << " xyz=" << p.x << ',' << p.y << ',' << p.z
                  << " ai=" << count_live(w, "TdGame.TdAIController")
                  << " bots=" << count_live(w, "TdGame.TdBotPawn")
                  << " heli=" << count_live(w, "TdGame.TdVehicle_Helicopter")
                  << " heli_ai=" << count_live(w, "TdGame.TdAI_HeliController")
                  << " aimove=" << active_ai_moves(w)
                  << " cover=" << count_live(w, "TdGame.TdCover")
                  << " touch=" << k.touch_activations()
                  << " errors=" << w.event_errors().size() << " missing=" << w.vm().missing_natives().size() << '\n';
    };
    auto ticks = [&](int count, const char* label) {
        for (int i = 0; i < count; ++i) {
            try {
                if (!session.tick(neutral)) {
                    std::cout << "epilogue " << label << " stopped player tick at frame=" << k.frame() << '\n';
                    complete = false;
                    return false;
                }
            } catch (const std::exception& e) {
                std::cout << "epilogue " << label << " exception frame=" << k.frame() << " what=" << e.what() << '\n';
                complete = false;
                return false;
            }
        }
        return true;
    };
    auto touch = [&](int id, int frames, const char* label) {
        auto* actor = persistent_export(w, id);
        std::cout << "epilogue stimulus " << label << " export=" << id << " actor="
                  << (actor ? actor->path() : "missing") << '\n';
        if (!actor) {
            complete = false;
            return;
        }
        place_near_trigger(session, w, pawn, actor);
        const int before = k.touch_activations();
        k.notify_touch(actor, pawn, true);
        if (ticks(2, label)) {
            k.notify_touch(actor, pawn, false);
            ticks(std::max(0, frames - 2), label);
        }
        std::cout << "epilogue stimulus " << label << " accepted=" << (k.touch_activations() - before) << '\n';
        snapshot(label);
    };
    auto remote = [&](const char* name, int frames, const char* label) {
        const bool accepted = k.send_remote(names().make(name), pawn);
        std::cout << "epilogue remote " << name << " accepted=" << accepted << '\n';
        ticks(frames, label);
        snapshot(label);
    };
    auto factories = [&] {
        auto* base = w.linker().find_class("Engine.SeqAct_ActorFactory");
        int found = 0, accepted = 0;
        for (auto* seq : k.sequences()) {
            for (auto* node : k.sequence_objects(seq)) {
                if (!base || !node || !node->cls || !node->is_a(base)) continue;
                ++found;
                const bool fired = k.activate_input(node, 0);
                accepted += fired;
                std::cout << "epilogue factory " << node->path() << " accepted=" << fired;
                std::cout.put(10);
            }
        }
        std::cout << "epilogue factories found=" << found << " accepted=" << accepted;
        std::cout.put(10);
        ticks(240, "Actor_Factories");
        snapshot("Actor_Factories");
    };

    if (ticks(60, "pt2-settle")) snapshot("pt2-settle");
    touch(1996, 180, "Cops");
    touch(1930, 180, "Rooftop_Action");
    touch(1995, 180, "SWAT_Response");
    remote("Activate_SWAT2_Checkpoint", 180, "SWAT_Response2");
    factories();
    touch(1999, 120, "Finish_Trigger");
    remote("Final_VO_Finished", 120, "Final_VO");
    remote("Finish_Level", 180, "Finish_Level");
    std::cout << "epilogue_complete=" << complete << " frame=" << k.frame()
              << " errors=" << w.event_errors().size() << " missing=" << w.vm().missing_natives().size() << '\n';
    trace_calls(w.linker());
    std::cout << "epilogue kismet_log=" << k.log().size();
    std::cout.put(10);
    for (const auto& line : k.log()) {
        std::cout << "kismet-log " << line;
        std::cout.put(10);
    }
    report(w);
}

}  // namespace

int main(int argc, char** argv) try {
    if (argc < 3 || argc > 5) {
        std::cerr << "usage: me_sp01_play <data root> <stage> [FRA|INT] [--epilogue]\n";
        return 2;
    }
    std::cout << std::unitbuf;
    const std::string root = argv[2];
    const std::string language = argc >= 4 ? argv[3] : "FRA";
    const bool run_epilogue = argc == 5 && std::string(argv[4]) == "--epilogue";
    check(language == "FRA" || language == "INT", "expected FRA or INT");
    check(argc < 5 || run_epilogue, "expected --epilogue");
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime rt;
    const auto before = body_blob_counters();
    sp01::boot(rt, argv[1], root + "/plain", levels, language);
    const auto blobs = body_blob_delta(before);
    std::cout << "AMB1=" << blobs.used << " misses=" << blobs.misses << '\n';
    check(blobs.used == sp01::packages(levels).size() && blobs.misses.empty(), "incomplete AMB1 deployment");
    auto& lk = rt.linker;
    std::cout << "maps=" << levels.size() << " scripts=" << lk.stats().scripts_ok
              << " instances=" << rt.instances.objects << '\n';
    audio_set_options(AudioRuntimeOptions{root + "/audio/" + language});
    sp01::Session session(rt);
    session.prepare(levels, root);
    auto& w = session.scene.world;
    auto& k = *w.kismet();
    auto* audio = audio_instance(*rt.vm);
    check(audio && audio->ready(), audio ? audio->error() : "missing mixer");
    audio->set_capture(true);
    check(w.actors().size() == 4462 && session.streaming->stats().initial == 18 &&
          session.streaming->stats().levels == 23, "incomplete initial adoption");
    std::cout << "adopted=" << w.actors().size() << " stream=" << session.streaming->stats().initial
              << "/" << session.streaming->stats().levels << " graph=" << lk.memory_report().accounted() << '\n';
    vita::SceneData scene;
    std::string why;
    if (!vita::load_scene_file(root + "/scene/Edge_p.vsc", &scene, &why)) throw std::runtime_error(why);
    const auto body = [&](const auto& draw) { return draw.binding_index >= 0 && scene.bindings[size_t(draw.binding_index)].body(); };
    size_t triangles = 0, draws = 0;
    for (const auto& draw : scene.draws) if (!body(draw)) { ++draws; triangles += draw.index_count / 3; }
    const auto placed = std::count_if(scene.bindings.begin(), scene.bindings.end(), [](const auto& b) { return !b.body(); });
    check(triangles == 938148 && draws == 4310 && placed == 101, "unexpected Edge geometry");
    SceneBindingPlan plan(scene.bindings);
    perf::on = true;
    const auto game = session.start();
    for (const auto& step : game.steps) std::cout << "startup " << step << '\n';
    if (game.pawn) position(w, game.pawn, "spawn");
    if (game.player_start) std::cout << "start " << game.player_start->path() << '\n';
    for (const auto& row : perf::natives)
        if (row.path.find("Checkpoint") != std::string::npos || row.path.find("Cloth") != std::string::npos)
            std::cout << "native " << row.path << " " << row.calls << '\n';
    if (!game.error.empty()) std::cout << "startup error " << game.error << '\n';
    clean(w);
    check(game.error.empty() && game.game && game.game->cls == lk.find_class("TdGame.TdSPStoryGame") &&
          game.pawn && game.player_input && game.player_camera && game.player_controller &&
          w.get_object(game.player_controller, "Pawn") == game.pawn &&
          w.get_object(game.pawn, "Controller") == game.player_controller, "story login/possession failed");
    check(game.player_start == sp01::checkpoint(w, "Edge_Start"), "unexpected StartSpot");
    const auto spawn = w.get_vec(game.pawn, "Location");
    check(std::abs(spawn.x - 32206.53f) < .01f && std::abs(spawn.y + 4798.87f) < .01f &&
          std::abs(spawn.z - 15277.21f) < .01f, "wrong Edge_Start position");
    report(w);
    float peak_z = spawn.z;
    bool saw_jump = false, saw_slide = false;
    int land_frame = -1;
    for (int i = 0; i < 220; ++i) {
        PadSample pad;
        pad.dt = 1.f / 60;
        if (i >= 30) pad.ly = 0;
        if (i >= 50 && i < 55) pad.buttons |= MeL1;
        // This short approach lands at 289 u/s. Allow forward input to
        // regain Slide.CanDoMove's 350 u/s before the 16-tick press.
        if (land_frame >= 0 && i >= land_frame + 8 && i < land_frame + 24) pad.buttons |= MeL2;
        const int before = w.local_player()->ticks();
        const bool active = session.tick(pad);
        clean(w);
        check(active && w.local_player()->ticks() == before + 1, "pad did not reach PlayerTick");
        check(w.is_live(game.pawn) && w.get_object(game.player_controller, "Pawn") == game.pawn,
              "pawn changed during replay");
        const auto now = w.get_vec(game.pawn, "Location");
        peak_z = std::max(peak_z, now.z);
        const int move_state = w.get_byte(game.pawn, "MovementState");
        const auto move_class = pawn_move_class(w, game.pawn, move_state);
        saw_jump = saw_jump || move_class.find("TdMove_Jump") != std::string::npos;
        saw_slide = saw_slide || move_class.find("TdMove_Slide") != std::string::npos;
        if (land_frame < 0 && saw_jump && w.get_byte(game.pawn, "Physics") == 1) {
            land_frame = i;
            std::cout << "pad landing frame=" << i << " move=" << move_class;
            std::cout.put(10);
        }
        if (i == 29 || i == 49 || i == 51 || i == 89 || i == 99 || i == 101 || i == 115 || i == 139 ||
            i == land_frame || i == land_frame + 17 || i == 219)
            position(w, game.pawn, "pad");
    }
    check(saw_jump, "rooftop jump input did not enter MOVE_Jump");
    check(saw_slide, "rooftop crouch input did not enter slide");
    report(w);
    const auto moved = w.get_vec(game.pawn, "Location");
    check(moved.x < spawn.x - 10 && peak_z > spawn.z + 20, "no stick displacement or jump");
    PlayerCameraPOV view;
    if (!session.player_view(view, why)) throw std::runtime_error(why);
    check(std::isfinite(view.location.x) && std::isfinite(view.location.y) && std::isfinite(view.location.z) &&
          view.fov > 0 && view.fov < 180, "invalid camera");
    const auto& bindings = plan.sync(w, nullptr);
    std::cout << "camera_fov=" << view.fov << " near=" << session.near_clip()
              << " resolved=" << std::count_if(bindings.begin(), bindings.end(), [](auto& b) { return b.resolved; })
              << " visible=" << std::count_if(bindings.begin(), bindings.end(), [](auto& b) { return b.visible; }) << '\n';
    check(std::all_of(bindings.begin(), bindings.end(), [](auto& b) { return b.resolved; }), "stale binding");
    // The runtime publishes decoder counters only when the mixer is flushed.
    audio->flush_output();
    const auto& mix = audio->stats();
    const auto& pcm = audio->mixer().captured();
    const auto nonzero = std::count_if(pcm.begin(), pcm.end(), [](int16_t s) { return s != 0; });
    std::cout << language << " assets=" << mix.assets << " frames=" << mix.frames << " requests=" << mix.requests
              << " IMA_blocks=" << mix.ima_blocks << " nonzero_samples=" << nonzero
              << " encoded_bytes=" << mix.encoded_bytes << " errors=" << mix.errors << '\n';
    check(mix.assets > 0 && mix.frames && mix.ima_blocks && nonzero && !mix.errors && !mix.output_failed,
          "audio playback failed");
    audio->set_capture(false);
    trace_calls(lk);
    const auto restored = [&](const char* name) {
        return sp01::restore_levels(w, sp01::checkpoint(w, name));
    };
    const auto z1 = restored("After_Intro"), z2 = restored("News_Chopper");
    size_t action = 0, change = 0;
    PadSample neutral;
    neutral.dt = 1.f / 60;
    auto until = [&](const sp01::Levels& want) {
        const auto matches = [&] {
            const auto got = session.streaming->loaded_levels();
            return std::is_permutation(got.begin(), got.end(), want.begin(), want.end());
        };
        for (int i = 0; i < 120 && !matches(); ++i) {
            check(session.tick(neutral), "player tick stopped during streaming");
            clean(w);
            if (session.streaming->stats().failed) break;
        }
        while (action < session.actions.size()) {
            const auto [id, pin] = session.actions[action++];
            std::cout << "pin " << id << ":" << pin << '\n';
        }
        while (change < session.changes.size()) {
            const auto& ev = session.changes[change++];
            std::cout << "stream " << ev.frame << " " << ev.package << " " << ev.loaded << "/" << ev.visible << '\n';
        }
        std::cout << "resident=" << session.streaming->loaded_levels().size()
                  << " actors=" << w.actors().size() << " checkpoint=" << session.active_checkpoint() << '\n';
        if (!matches()) {
            for (auto& line : session.streaming->log()) std::cerr << line << '\n';
        }
        check(matches() && !session.streaming->stats().failed && !session.streaming->stats().tags_failed,
              "Kismet did not reach checkpoint closure");
        for (const auto& name : want) check(session.scene.collision.level(name), name + ": missing collision");
        check(session.scene.collision.size() == want.size(), "stale level collision");
    };
    check(session.streaming->loaded_levels() == levels && session.active_checkpoint() == "Edge_Start",
          "initial replay changed levels");
    check(k.send_remote(names().make("IntroCS_Finished"), game.pawn), "no intro remote");
    until(z1);
    check(session.active_checkpoint() == "After_Intro", "intro checkpoint was not recorded");
    Object* trigger = nullptr;
    for (auto* obj : w.actors())
        if (obj && obj->package == w.world_info()->package && obj->export_index + 1 == 2000) trigger = obj;
    check(trigger && trigger->export_index + 1 == 2000, "missing Pt1 trigger");
    k.notify_touch(trigger, game.pawn, true);
    until(z2);
    check_transfer(session, levels, z1, z2);
    check(lk.stats().imports_unresolved == 0 && lk.errors().empty(), "stream link errors");
    check(session.scene.volumes.level("Edge_Pt2") && !session.scene.volumes.level("Edge_Pt1"),
          "movement triggers not replaced");
    auto expected = sp01::packages(z2);
    for (const auto& p : lk.packages()) {
        check(p && p->released(), "open stream package");
        const auto found = std::find(expected.begin(), expected.end(), p->name());
        check(found != expected.end(), "stale package: " + p->name());
        expected.erase(found);
    }
    check(expected.empty(), "missing resident package");
    size_t hidden = 0;
    for (const auto& name : z2) {
        if (std::find(z1.begin(), z1.end(), name) != z1.end()) continue;
        check(!session.streaming->level_visible(name), "unexpected visibility on Pt2 preload");
        ++hidden;
    }
    check(hidden == 5, "wrong Pt2 preload count");
    check(w.local_player()->ticks() == k.frame(), "streaming skipped player ticks");
    check(w.get_object(game.player_controller, "Pawn") == game.pawn && w.is_live(game.pawn),
          "lost player possession during streaming");
    audio->flush_output();
    check(!audio->stats().errors && !audio->stats().output_failed, "stream audio error");
    std::cout << "player_ticks=" << w.local_player()->ticks() << " Pt2_loaded_hidden=" << hidden << '\n';
    report(w);
    if (run_epilogue) epilogue(session, game.pawn);
    return 0;
} catch (const std::exception& e) {
    std::cerr << "me_sp01_play: " << e.what() << '\n';
    return 1;
}
