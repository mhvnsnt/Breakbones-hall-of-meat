// Host replay of the Vita game, snapshot and two retained skin slots.
// Compare CSV state columns across builds. Optional prefix writes raw draw rows
// and the runtime trace for byte comparison, outside the timed regions.
#include "me_skin_rows.h"
#include "core/animtree.h"
#include "core/me_navigation.h"
#include "core/me_parkour.h"
#include "core/actor_collision.h"
#include "core/player.h"
#include "core/script_profile.h"
#include "core/vm.h"
#include "core/world.h"
#include "vita/me_sp01_vita.h"
#include "vita/frame_pipeline.h"
#include "vita/frame_probe.h"
#include "vita/me_pad_replay.h"
#include "vita/me_pad.h"
#include "vita/scene_file.h"
#include "me_census.h"
#include "me_host_display.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <mutex>
#include <thread>

#include "me_host_audio.h"

using namespace amr;
using namespace amr::vita;

struct Pad {
    uint64_t timeStamp = 0;
    uint32_t buttons = 0;
    uint8_t lx = 128, ly = 128, rx = 128, ry = 128;
};

struct Slot {
    std::vector<AliceDrawVertex> arms, legs;
    std::vector<std::vector<AliceDrawVertex>> rows;
    std::vector<AliceDrawVertex*> outputs;
};

static double us() {
    return std::chrono::duration<double, std::micro>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

int main(int argc, char** argv) {
    if (argc < 5 || argc > 7) {
        std::fprintf(stderr, "usage: me_pad_bench ROOT STAGE CHAPTER PAD [FRAMES [PROOF_PREFIX]]\n");
        return 2;
    }
    const int limit = argc >= 6 ? std::atoi(argv[5]) : INT_MAX;
    MePadReplay tape;
    if (limit <= 0 || !tape.load(argv[4])) return 2;
    Sp01VitaSession session;
    Sp01VitaOptions opt;
    opt.root = argv[1];
    opt.stage = argv[2];
    opt.chapter = argv[3];
    opt.audio_checkpoint = tape.checkpoint();
    opt.language = "FRA";
    std::string error;
    auto fail = [&](const char* step) {
        std::fprintf(stderr, "%s: %s\n", step, error.c_str());
        return 1;
    };
    if (!session.boot(opt, error) || !session.start(error) || !session.advance_to_playable_start(error))
        return fail("start");
    if (!tape.checkpoint().empty() && !session.resume_checkpoint(tape.checkpoint(), error))
        return fail("checkpoint");
    auto& world = session.story().scene.world;
    world.configure_touch_broadphase(TouchBroadphaseMode::On);
    // The seed and the table of tools/me_auto_player.cpp, so that one pad gives as many fights as asked.
    if (const char* seed = std::getenv("ME_ROUTE_SEED")) core_natives_seed(uint32_t(std::strtoul(seed, nullptr, 0)));
    std::unique_ptr<Census> census;
    if (const char* path = std::getenv("ME_CENSUS")) {
        const char* every = std::getenv("ME_CENSUS_EVERY");
        census = std::make_unique<Census>(path, every ? std::max(1, std::atoi(every)) : 5, 20000.f);
    }
    const bool timers = std::getenv("ME_TIMERS");
    const auto before = timers ? animtree_asset_memory(world.linker()).mesh : AnimAssetClassMemory{};
    perf::FrameTimers boot{};
    const auto begin_load = us();
    if (std::getenv("ME_SPLIT_SKIN")) session.characters().skin_layout(SkinLayout::Split);
    if (std::getenv("ME_FULL_MESHES")) session.characters().full_meshes(true);
    {
        perf::TickTimers scope(timers ? &boot : nullptr);
        if (!session.load_characters(error)) return fail("characters");
    }
    if (timers) {
        const double elapsed = us() - begin_load;
        const auto after = animtree_asset_memory(world.linker()).mesh;
        std::fprintf(stderr, "characters_us=%.2f mesh_us=%u decoded_meshes=%zu decoded_bytes=%zu\n",
                     elapsed, boot.mesh, after.decoded - before.decoded, after.decoded_bytes - before.decoded_bytes);
    }
    const bool check = std::getenv("ME_CHECK_BINDINGS") != nullptr;
    std::vector<SceneBinding> bindings;
    SceneBindingPlan plan({});
    auto bind = [&](int zone) {
        bindings.clear();
        if (!load_scene_bindings(session.zone_scene_path(zone), &bindings, &error)) return false;
        plan = SceneBindingPlan(bindings);
        return zone == session.active_zone_index() || session.commit_zone_swap(zone, plan, error);
    };
    for (int i = 0; i < 3 && session.pending_zone_swap(); ++i)
        if (!bind(session.target_zone_index())) return fail("swap");
    if (!bind(session.active_zone_index())) return fail("bindings");

    HostDisplay display;
    display.open(opt.chapter, opt.stage);
    auto publish = [&] {
        if (display.frame(session)) {
            bindings = display.scene.bindings;
            plan.replace(bindings);
        }
    };
    publish();
    auto& ch = session.characters();
    Slot slots[2];
    Sp01VitaCharacters::NpcSkinSlot retained, copy_rows[2];
    const auto capacities = ch.draw_capacities();
    for (auto& slot : slots) {
        slot.arms.resize(ch.upper.vertices.size());
        slot.legs.resize(ch.parts.at(0).vertices.size());
        for (size_t size : capacities) slot.rows.emplace_back(size);
        for (auto& row : slot.rows) slot.outputs.push_back(row.data());
    }
    // Model the preceding submission until the next skin has finished,
    // including rows hidden on the new frame. Only enabled in proof mode.
    struct InFlight {
        const AliceDrawVertex* stream = nullptr;
        std::vector<uint8_t> bytes;
        bool drawn = false;
    };
    std::vector<InFlight> busy(argc == 7 ? slots[0].rows.size() : 0);
    size_t bodies = 0, weapons = 0, props_drawn = 0, returns = 0;
    std::ofstream draws, trace, props;
    if (argc == 7) {
        draws.open(std::string(argv[6]) + ".draws", std::ios::binary);
        trace.open(std::string(argv[6]) + ".trace");
        props.open(std::string(argv[6]) + ".props", std::ios::binary);
        if (!draws || !trace || !props) return fail("proof files");
    }
    const bool check_audio = std::getenv("ME_CHECK_AUDIO") != nullptr;
    int cold = 0;
    if (check_audio) {
        auto* audio = audio_instance();
        if (!audio) return fail("missing audio");
        const auto deadline = us() + 5000000;
        while (!audio->mixer().prefetch_finished() && us() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (!audio->mixer().prefetch_finished() || audio->mixer().encoded_bytes() > 16u * 1024 * 1024)
            return fail("bank warm-up");
        cold = audio->stats().bank_fallback_reads;
    }
    MePad<Pad> input;
    MeProfile profile;
    Pad pad;
    uint64_t hash = 1469598103934665603ull;
    auto mix = [&](const void* data, size_t size) {
        for (size_t i = 0; i < size; ++i) {
            hash ^= static_cast<const uint8_t*>(data)[i];
            hash *= 1099511628211ull;
        }
    };
    // Collect script and native edges separately from timed runs.
    const char* report = std::getenv("ME_SCRIPT_PROFILE");
    std::unique_ptr<std::FILE, int(*)(std::FILE*)> out(
        report ? std::fopen(report, "w") : nullptr, std::fclose);
    if (report && !out) return fail("script profile");
    script_profile::Session scripts(out.get());
    perf::exclusive_on = bool(out);
    me_path_slow = std::getenv("ME_PATH_SLOW");
    teleport_full = std::getenv("ME_TELEPORT_FULL");
    me_fall_step = std::getenv("ME_FALL_FRAME") ? 0.f : 1.f / 60;
    me_edge_push_stops_grab = std::getenv("ME_EDGE_EVADE");
    const bool copy = std::getenv("ME_SKIN_COPY");
    if (std::getenv("ME_TICK_ALL")) world.filter_static_ticks(false);
    if (std::getenv("ME_PROP_FULL")) ch.cache_prop_bounds(false);
    FramePipeline render(!std::getenv("ME_SERIAL_LANES") && !std::getenv("ME_SNAPSHOT_SERIAL"));
    int frame = 0;
    std::printf("frame,tick_us,bind_us,capture_us,skin_us,skinned,uploaded,movers,hash%s\n",
                timers ? ",path,walk,destination,factory,mesh,music,bound,full,lane_wait,miss" : "");
    while (frame < limit) {
        float dt = 1.f / 30;
        if (!input.input.poll(pad, [&](Pad* p, int) { return int(tape.next(*p, dt)); })) break;
        if (argc == 7 && audio_instance()) audio_instance()->set_trace(true);
        auto sample = input.gameplay(dt, false, false, &profile);
        auto& slot = slots[frame & 1];
        FrameRecord cost{};
        const double start = us();
        {
            perf::TickTimers scope(timers ? &cost.timers : nullptr);
            if (!session.tick_pad(sample)) return fail("tick");
        }
        const double tick = us();
        if (census) {
            PlayerCameraPOV view;
            session.player_view(view, error);
            auto* player = world.local_player();
            census->observe(world, player && player->controller() ? world.get_object(player->controller(), "Pawn") : nullptr,
                            view.rotation);
        }
        publish();
        if (check && frame == limit / 2 && !bindings.empty()) {
            // Simulate replacing the draw list mid-route. The render lane
            // must decline the cold plan and the game thread must resolve it.
            plan = SceneBindingPlan(bindings);
            if (plan.sync_bound(world, &session.story().streaming->state()))
                return fail("expected binding miss");
        }
        const auto* snapshot = session.capture_snapshot(plan, render, error, &cost);
        if (!snapshot) return fail("capture");
        const auto& states = *snapshot;
        const double captured = us();
        const double bound = captured - (cost.player + cost.guards + cost.props + cost.weapons);
        const size_t movers = states.size();
        if (check) {
            const auto reference = sync_scene_bindings(bindings, world, &session.story().streaming->state());
            if (reference.size() != movers) return fail("binding count");
            for (size_t i = 0; i < movers; ++i) {
                const auto& a = states[i];
                const auto& b = reference[i];
                if (a.visible != b.visible || a.resolved != b.resolved ||
                    std::memcmp(a.delta, b.delta, sizeof a.delta)) {
                    std::fprintf(stderr, "binding mismatch frame=%d row=%zu\n", frame + 1, i);
                    return 1;
                }
            }
        }
        const double skin = us();
        SkinRows::check(ch, capacities);
        if (!ch.skin_multi(slot.arms.data(), slot.legs.data(), copy ? slot.outputs.data() : slots[0].outputs.data(),
                           slot.outputs.size(), copy ? &copy_rows[frame & 1] : &retained,
                           copy ? nullptr : slots[1].outputs.data())) return fail("skin");
        const double end = us();
        if (argc == 7) {
            for (const auto* row : {&slot.arms, &slot.legs})
                draws.write(reinterpret_cast<const char*>(row->data()), std::streamsize(row->size() * sizeof(AliceDrawVertex)));
            for (size_t i = 0; i < slot.rows.size(); ++i) {
                auto& row = busy[i];
                if (row.stream && std::memcmp(row.stream, row.bytes.data(), row.bytes.size())) {
                    std::fprintf(stderr, "in-flight overwrite frame=%d row=%zu\n", frame + 1, i);
                    return 1;
                }
                const bool hidden = !row.stream;
                row.stream = nullptr;
                const int mesh = ch.draw_mesh(i);
                draws.write(reinterpret_cast<const char*>(&mesh), sizeof mesh);
                if (mesh < 0) continue;
                const size_t count = ch.npcs.at(mesh).vertices.size();
                if (count > slot.rows[i].size()) return fail("draw capacity");
                row.stream = copy ? slot.outputs[i] : retained.rows[i].output;
                if (!row.stream) return fail("missing draw stream");
                if (hidden && row.drawn) ++returns;
                row.drawn = true;
                if (i < ch.kPlayerWeapon) ++bodies;
                else if (i < ch.kFirstProp) ++weapons;
                else ++props_drawn;
                row.bytes.resize(count * sizeof(AliceDrawVertex));
                std::memcpy(row.bytes.data(), row.stream, row.bytes.size());
                draws.write(reinterpret_cast<const char*>(row.bytes.data()), row.bytes.size());
            }
            // Include both row ownership and offscreen actors. An extra
            // LastRenderTime write can change gameplay even with identical pixels.
            for (size_t i = Sp01VitaCharacters::kFirstProp; i < ch.kMaxDraws; ++i) {
                const auto* component = ch.prop_component(i);
                const uint32_t id = component ? component->id : UINT32_MAX;
                props.write(reinterpret_cast<const char*>(&id), sizeof id);
            }
            for (auto* actor : world.actors()) {
                const float time = world.get_float(actor, "LastRenderTime");
                props.write(reinterpret_cast<const char*>(&time), sizeof time);
            }
            if (auto* audio = audio_instance()) {
                for (auto& line : audio->trace_lines()) trace << frame << ' ' << line << '\n';
                audio->clear_trace();
            }
        }
        if (session.pending_zone_swap() && !bind(session.target_zone_index())) return fail("swap");
        auto* pawn = world.get_object(world.local_player()->controller(), "Pawn");
        auto pos = world.get_vec(pawn, "Location");
        auto vel = world.get_vec(pawn, "Velocity");
        uint64_t steps = world.vm().stats().steps;
        mix(&pos, 12);
        mix(&vel, 12);
        mix(&steps, 8);
        std::printf("%d,%.2f,%.2f,%.2f,%.2f,%zu,%zu,%zu,%016llx", ++frame, tick - start,
                    bound - tick, captured - bound, end - skin, ch.last_npc_skin_vertices(),
                    ch.last_npc_upload_vertices(), movers, static_cast<unsigned long long>(hash));
        if (timers) {
            const auto& t = cost.timers;
            std::printf(",%u,%u,%u,%u,%u,%u,%u,%u,%u,%d", t.path, t.walk, t.destination, t.factory,
                        t.mesh, t.music, t.bound, t.full, t.lane_wait, int(bool(cost.flags & FrameProbe::BoundMiss)));
        }
        std::putchar('\n');
    }
    perf::exclusive_on = false;
    if (!scripts.finish()) return fail("profile write");
    if (argc == 7) {
        std::fprintf(stderr, "in-flight bodies=%zu weapons=%zu props=%zu returns=%zu\n",
                     bodies, weapons, props_drawn, returns);
        draws.close();
        trace.close();
        props.close();
        if (!draws || !trace || !props) return fail("proof write");
    }
    if (auto* audio = audio_instance())
        std::fprintf(stderr, "bank_fallback_reads=%d\n", audio->stats().bank_fallback_reads);
    if (check_audio && (!audio_instance() || audio_instance()->stats().bank_fallback_reads != cold))
        return fail("cold audio after warm-up");
    return frame && world.event_errors().empty() ? 0 : fail("replay");
}
