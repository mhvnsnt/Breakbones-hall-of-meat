#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/audio_ring.h"
#include "core/me_runtime.h"
#include "core/world.h"
#include "flight_sound_ticks.h"
#include "temp_dir.h"
#include "test.h"
#include "vita/me_audio_bridge.h"
#include "vita/mix_priority.h"
#include "vita/me_hud_gxm.h"

using namespace amr;
using namespace amr::vita;

TEST(me_vita_glue_hud_straight_alpha_clip_and_order) {
    MeHudGxm stream;
    const MeHudRect rects[] = {
        {-2, -3, 5, 10, 0x80402010}, {0, 0, 1, 1, 0xffffff00},
        {960, 4, 5, 6, 0xffffffff}, {958, 540, 6, 9, 0x80402010},
        {0, 0, 5, 5, 0xffffffff}, {1, 1, 3, 3, 0x80402010},
    };
    CHECK(!stream.update(rects, 6));
    CHECK(stream.init());
    CHECK(stream.update(rects, 6));
    CHECK_EQ(stream.batch_count(), 3u);
    CHECK_EQ(stream.batch(0).quads, 2u);
    CHECK_EQ(stream.batch(1).rgba, 0xffffffffu);
    CHECK_EQ(stream.batch(2).first_quad, 3u);
    const auto& tint = stream.batch(0).tint;
    for (int i = 0; i < 4; ++i) CHECK_NEAR(tint[i], (128 >> i) / 255.f, 0.00001f);
    const auto* v = stream.vertices();
    CHECK(v[0].x == 0 && v[0].y == 0 && v[1].x == 3 && v[1].y == 0);
    CHECK(v[2].x == 3 && v[2].y == 7 && v[3].x == 0 && v[3].y == 7);
    CHECK(v[6].x == 960 && v[6].y == 544);
    std::vector<MeHudRect> full(MeHudGxm::max_quads, {1, 2, 3, 4, 0xffffffff});
    CHECK(stream.update(full.data(), full.size()));
    CHECK_EQ(stream.batch(0).quads, 512u);
    CHECK_EQ(stream.batch(1).first_quad, 512u);
    const auto last = stream.batch(stream.batch_count() - 1);
    CHECK_EQ(last.first_quad + last.quads, full.size());
    full.push_back(full.back());
    CHECK(!stream.update(full.data(), full.size()));
    CHECK_EQ(stream.batch_count(), 0u);
    const size_t overflow = MeHudGxm::max_batches + 1;
    for (size_t i = 0; i < overflow; i += 2) full[i].rgba = 0x12345678;
    CHECK(!stream.update(full.data(), overflow));
    CHECK_EQ(stream.batch_count(), 0u);
    CHECK(stream.vertices() == v);
    stream.shutdown();
    stream.shutdown();
    CHECK(!stream.vertices());
}

TEST(me_vita_glue_hud_matches_french_spans_and_pause) {
    ConfigDb db;
    std::string why;
    CHECK(merge_pc_config("TdGameUI.fra", "[TdTutorialMessages]\nJump=Sautez \xc3\xa0 "
                          "l'\xc3\xa9" "chelle\n", &db, &why));
    MeHud hud(db, MeHudLanguage::FRA);
    MeHudGxm stream;
    CHECK(stream.init());
    const auto* v = stream.vertices();
    auto compare = [&] {
        CHECK(stream.sync(hud));
        std::vector<MeHudRect> expected;
        hud.draw(expected);
        size_t next = 0;
        for (size_t i = 0; i < stream.batch_count(); ++i) {
            const auto& b = stream.batch(i);
            CHECK_EQ(b.first_quad, next);
            for (size_t j = 0; j < b.quads && next < expected.size(); ++j, ++next) {
                const auto& r = expected[next];
                CHECK_EQ(b.rgba, r.rgba);
                CHECK(v[next*4].x == r.x && v[next*4].y == r.y);
                CHECK(v[next*4+2].x == r.x+r.w && v[next*4+2].y == r.y+r.h);
            }
        }
        CHECK_EQ(next, expected.size());
        CHECK(stream.vertices() == v);
    };
    compare();
    CHECK_EQ(stream.batch_count(), 2u);
    CHECK(hud.prompt("Jump", 2000));
    hud.set_progress("Objectif", "01");
    stream.stage(hud);
    CHECK_EQ(stream.batch_count(), 2u);
    hud.press(MeHudKey::Start);
    CHECK(stream.flush());
    CHECK(stream.batch_count() > 2u);
    hud.press(MeHudKey::Start);
    compare();
    hud.press(MeHudKey::Start);
    compare();
    CHECK_EQ(stream.batch(0).rgba, 0x061525abu);
    hud.enter_game();
    hud.set_reticle(MeHudState::Reticle::Off);
    compare();
    CHECK_EQ(stream.batch_count(), 0u);
}

// Replace only the Vita port. The real runtime worker pushes through the same
// SPSC implementation; the test controls when the consumer takes a grain.
namespace amr::vita {
namespace {
AudioRing<kAudioOutputRingFrames> ring;
bool port_open = false, last_open = false, fail_open = false;
int opens = 0;  // of the port itself
}

bool audio_out_open(int rate, void (*)(const char*), bool tone, bool threaded) {
    ring.reset();
    opens += !port_open;
    port_open = !fail_open && rate == 48000 && !tone && threaded;
    last_open = port_open;
    return port_open;
}

void audio_out_push(const int16_t* frames, size_t count) {
    ring.push(frames, count);
}

AudioOutStats audio_out_stats() {
    AudioOutStats out;
    const auto s = ring.stats();
    out.opened = last_open;
    out.open_error = fail_open ? -1 : 0;
    out.frames_submitted = s.submitted_frames;
    out.frames_played = s.consumed_frames;
    out.frames_queued = s.queued_frames;
    out.frames_dropped = s.dropped_frames;
    out.underruns = s.underrun_grains;
    return out;
}

void audio_out_close(AudioOutStats* out) {
    if (out) *out = audio_out_stats();
    port_open = false;
}

void audio_out_rest(AudioOutStats* out) {
    if (out) *out = audio_out_stats();
    last_open = false;
}
}  // namespace amr::vita

TEST(me_vita_glue_audio_ownership_and_cleanup) {
    const auto saved = audio_options();
    MeAudioBridge bridge;
    CHECK(!bridge.pump(1.f / 30));
    CHECK(!bridge.init(""));
    fail_open = true;
    CHECK(!bridge.init("ux0:data/MirrorsEdge/audio/FRA"));
    CHECK_EQ(bridge.stats().output.open_error, -1);
    CHECK(audio_options().asset_dir == saved.asset_dir);
    fail_open = false;
    {
        MeAudioBridge owner;
        CHECK(owner.init("ux0:data/MirrorsEdge/audio/INT"));
        CHECK(!owner.bind());
        CHECK(!bridge.init("ux0:data/MirrorsEdge/audio/FRA"));
        bridge.shutdown();
        CHECK(port_open && audio_options().threaded);
        CHECK(audio_options().asset_dir == "ux0:data/MirrorsEdge/audio/INT");
    }
    CHECK(!port_open && audio_options().asset_dir == saved.asset_dir);
    CHECK(audio_options().threaded == saved.threaded);
    CHECK(bridge.init("ux0:data/MirrorsEdge/audio/FRA"));
    bridge.shutdown();
    CHECK(!port_open && !bridge.stats().output.opened);
}

// From the title to a level and back: the world and its bank go, the port stays, and the end closes it.
TEST(me_vita_glue_audio_keeps_one_port_for_all_worlds) {
    amrtest::TempDir bank("me-glue-XXXXXX");
    std::ofstream(bank.path + "/audio-manifest.txt")
        << "wave\tTest\tA\tima\t48000\t1\t512\t260\tunused.ima\tsfx\t0\t0\t1\t1\n";
    const auto saved = audio_options();
    MeAudioBridge bridge;
    bridge.set_menus("menus of the program");
    opens = 0;
    for (int world_number = 0; world_number < 3; ++world_number) {
        Linker linker;
        Vm vm(linker);
        World world(linker, vm);
        CHECK(bridge.init(bank.path));
        CHECK(audio_options().menus == "menus of the program");
        register_audio_runtime(vm, world);
        CHECK(bridge.bind() && bridge.start_live_output());
        CHECK(bridge.pump(1.f / 30));
        bridge.leave_world();
        CHECK(port_open && !bridge.stats().output.opened);
        CHECK_EQ(bridge.stats().samples_mixed, 3200u);  // of this world alone
        CHECK(!bridge.pump(1.f / 30) && audio_options().asset_dir == saved.asset_dir);
    }
    CHECK_EQ(opens, 1);
    bridge.shutdown();
    CHECK(!port_open);
}

// The title gives the volumes of the player to the groups before its sound is bound: they stay.
TEST(me_vita_glue_audio_keeps_the_volume_that_the_menus_gave) {
    amrtest::TempDir bank("me-glue-XXXXXX");
    std::ofstream(bank.path + "/audio-manifest.txt")
        << "wave\tTest\tA\tima\t48000\t1\t512\t260\tunused.ima\tsfx\t0\t0\t1\t1\n";
    for (const bool own : {false, true}) {
        Linker linker;
        Vm vm(linker);
        World world(linker, vm);
        MeAudioBridge bridge;
        CHECK(bridge.init(bank.path));
        register_audio_runtime(vm, world);
        float master = -1.f;  // the last one that the mixer got
        audio_instance()->on_group_volume = [&](const std::string& group, float gain) { if (group == "Master") master = gain; };
        audio_instance()->set_group_volume("Master", .3f);
        if (own) bridge.set_master_volume(.8f);
        CHECK(bridge.bind());
        CHECK_EQ(master, own ? .8f : .3f);
        audio_instance()->on_group_volume = nullptr;
    }
}

// Chapter 1 changes its bank on the way (Sp01VitaSession::restart_audio), then the player goes back to the title: 30 % stays 30 %.
TEST(me_vita_glue_audio_a_change_of_zone_gives_no_volume_of_its_own) {
    amrtest::TempDir bank("me-glue-XXXXXX");
    std::ofstream(bank.path + "/audio-manifest.txt")
        << "wave\tTest\tA\tima\t48000\t1\t512\t260\tunused.ima\tsfx\t0\t0\t1\t1\n";
    MeAudioBridge bridge;
    float master = -1.f;
    const auto open = [&](Vm& vm, World& world) {
        CHECK(bridge.init(bank.path));
        register_audio_runtime(vm, world);
        audio_instance()->on_group_volume = [&](const std::string& group, float gain) { if (group == "Master") master = gain; };
    };
    {
        Linker linker;
        Vm vm(linker);
        World world(linker, vm);
        open(vm, world);
        audio_instance()->set_group_volume("Master", .3f);
        CHECK(bridge.bind());
        const auto before = audio_instance()->device_state();
        bridge.leave_world();
        release_world_audio(world);
        open(vm, world);
        CHECK(bridge.bind());
        audio_instance()->continue_from(before);
        CHECK_EQ(master, .3f);
        CHECK_EQ(audio_instance()->device_state().master, before.master);
        bridge.leave_world();
    }
    Linker linker;
    Vm vm(linker);
    World world(linker, vm);
    open(vm, world);
    audio_instance()->set_group_volume("Master", .3f);
    CHECK(bridge.bind());
    CHECK_EQ(master, .3f);
    audio_instance()->on_group_volume = nullptr;
}

TEST(me_vita_glue_audio_threaded_frames_pause_and_ring_pressure) {
    amrtest::TempDir bank("me-glue-XXXXXX");
    std::ofstream(bank.path + "/audio-manifest.txt")
        << "wave\tTest\tA\tima\t48000\t1\t512\t260\tunused.ima\tsfx\t0\t0\t1\t1\n";
    Linker linker;
    Vm vm(linker);
    World world(linker, vm);
    MeAudioBridge bridge;
    CHECK(bridge.init(bank.path));
    bridge.set_master_volume(1.5f);
    CHECK_EQ(bridge.master_volume(), 1.f);
    register_audio_runtime(vm, world);
    const bool ready = bridge.bind();
    CHECK(ready);
    if (!ready) return;
    CHECK(audio_instance()->stats().output_threaded);
    bridge.set_master_volume(std::numeric_limits<float>::quiet_NaN());
    CHECK_EQ(bridge.master_volume(), 0.f);
    CHECK(!bridge.pump(0));
    CHECK(!bridge.pump(std::numeric_limits<float>::infinity()));
    CHECK(bridge.pump(1.f / 30));
    bridge.set_paused(true);
    CHECK(bridge.paused() && bridge.pump(1.f / 60));
    audio_instance()->flush_output();
    CHECK_EQ(bridge.stats().samples_mixed, 4800u);
    CHECK_EQ(bridge.stats().active_voices, 0);
    std::vector<int16_t> pcm(2500 * 2, -1);
    CHECK_EQ(ring.pop(pcm.data(), 2500), 2400u);
    CHECK(std::all_of(pcm.begin(), pcm.end(), [](int16_t x) { return x == 0; }));
    CHECK_EQ(bridge.stats().output.underruns, 1u);
    for (int i = 0; i < 25; ++i) CHECK(bridge.pump(1.f / 60));
    // No explicit flush: shutdown must join the producer before port close.
    bridge.shutdown();
    bridge.shutdown();
    CHECK(!bridge.stats().output.opened && !port_open && !bridge.paused());
    CHECK_EQ(bridge.stats().samples_mixed, 44800u);
    CHECK_EQ(bridge.stats().output.frames_dropped, 20000u - kAudioOutputRingFrames);
    CHECK(!bridge.pump(1.f / 60));
}

TEST(me_vita_glue_audio_deferred_boot_still_advances_the_mixer) {
    amrtest::TempDir bank("me-defer-XXXXXX");
    std::ofstream(bank.path + "/audio-manifest.txt")
        << "wave\tTest\tA\tima\t48000\t1\t512\t260\tunused.ima\tsfx\t0\t0\t1\t1\n";
    Linker linker;
    Vm vm(linker);
    World world(linker, vm);
    MeAudioBridge bridge;
    CHECK(!bridge.start_live_output());
    CHECK(bridge.init(bank.path));
    register_audio_runtime(vm, world);
    CHECK(bridge.bind(MeAudioBridge::Output::Deferred));
    for (int i = 0; i < 60; ++i) CHECK(bridge.pump(1.f / 60));
    CHECK(bridge.start_live_output());
    CHECK_EQ(audio_instance()->mixer().stats().frames, 48000u);
    CHECK_EQ(bridge.stats().output.frames_submitted, 0u);
    CHECK(bridge.pump(1.f / 30));
    CHECK(bridge.start_live_output());
    bridge.set_paused(true);
    CHECK(bridge.pump(1.f / 60));
    audio_instance()->flush_output();
    CHECK_EQ(bridge.stats().output.frames_submitted, 2400u);
    CHECK_EQ(audio_instance()->mixer().stats().frames, 50400u);
    bridge.shutdown();
    CHECK(!bridge.start_live_output());
}

TEST(me_vita_glue_audio_shutdown_waits_for_drain_priority_change) {
    for (bool throws : {false, true}) for (bool refused : {false, true}) {
        MixPriority priority;
        std::atomic<bool> armed{false}, claimed{false}, waiting{false}, joined{false};
        int retry = -1;
        bool sent = false;
        const auto until = [](auto ready) {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (!ready() && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
        };
        AudioMixer mixer;
        const bool threaded = mixer.configure_output(true, {});
        CHECK(threaded);
        if (!threaded) return;
        mixer.set_output_sink([&](const int16_t*, size_t) { sent = true; },
            [&](uint32_t frames, uint32_t) {
                if (!frames) return 0u;
                priority.begin(42);
                armed = true;
                until([&] { return claimed.load(); });
                if (throws) throw std::runtime_error("mix failed after lowering priority");
                return 0u;
            }, [&] {
                retry = priority.finish([&] {
                    waiting = true;
                    std::this_thread::yield();
                });
            });
        mixer.tick(1.f / 30);
        until([&] { return armed.load(); });
        CHECK(armed.load());
        // Hold the drain between claiming the ID and returning from the system
        // call. The mixer must reach the wait even when it never calls the sink.
        std::thread close([&] { mixer.shutdown_output(); joined = true; });
        const bool rescued = priority.rescue([&](int id) {
            claimed = true;
            until([&] { return waiting || joined; });
            CHECK_EQ(id, 42);
            CHECK(waiting && !joined);
            CHECK(!priority.rescue([](int) { return true; }));
            return !refused;
        });
        close.join();
        CHECK(rescued);
        CHECK(sent == !throws);
        CHECK_EQ(retry, refused ? 42 : 0);
        CHECK(!priority.low());
        CHECK(!priority.rescue([](int) { return true; }));
        // A later mixer owns a different ID. Without a drain claim it restores itself.
        priority.begin(77);
        CHECK_EQ(priority.finish([] {}), 77);
        CHECK(!priority.rescue([](int) { return true; }));
    }
}

TEST(me_vita_glue_audio_mix_below_the_skin_keeps_the_same_frames) {
    amrtest::TempDir bank("me-low-XXXXXX");
    std::ofstream(bank.path + "/audio-manifest.txt")
        << "wave\tTest\tA\tima\t48000\t1\t512\t260\tunused.ima\tsfx\t0\t0\t1\t1\n";
    for (bool low : {false, true}) {
        Linker linker;
        Vm vm(linker);
        World world(linker, vm);
        MeAudioBridge bridge;
        bridge.mix_below_skin(low);
        CHECK(bridge.init(bank.path));
        register_audio_runtime(vm, world);
        CHECK(bridge.bind(MeAudioBridge::Output::Deferred));
        CHECK(bridge.start_live_output());
        // Nothing is lowered before the port has played its first grain.
        for (int i = 0; i < 8; ++i) CHECK(bridge.pump(1.f / 30));
        audio_instance()->flush_output();
        CHECK_EQ(bridge.stats().output.frames_submitted, 12800u);
        CHECK_EQ(bridge.stats().low_mixes, 0u);
        std::vector<int16_t> pcm(2 * 4096);
        CHECK_EQ(ring.pop(pcm.data(), 4096), 4096u);
        for (int i = 0; i < 8; ++i) CHECK(bridge.pump(1.f / 30));
        audio_instance()->flush_output();
        const auto stats = bridge.stats();
        // The queue is shared at the usual priority again after each block.
        CHECK(!stats.mix_low);
        CHECK_EQ(stats.low_mixes, low ? 8u : 0u);
        CHECK_EQ(stats.mix_low_error, 0);
        CHECK_EQ(audio_instance()->mixer().stats().frames, 25600u);
        CHECK_EQ(stats.output.frames_submitted, 25600u + stats.extra_frames);
        CHECK_EQ(bridge.take_lowest_queue(), 8704);
        CHECK_EQ(bridge.take_lowest_queue(), -1);
        // A late tick finds only two device grains left. Its recovery
        // block must run at the mixer's usual priority, even on pinned cores.
        const auto left = ring.queued_frames() - 2 * kAudioOutputGrainFrames;
        pcm.resize(left * 2);
        CHECK_EQ(ring.pop(pcm.data(), left), left);
        CHECK(bridge.pump(1.f / 30));
        audio_instance()->flush_output();
        CHECK_EQ(bridge.stats().low_mixes, stats.low_mixes);
        CHECK_EQ(audio_instance()->mixer().stats().frames, 27200u);
        CHECK(bridge.stats().extra_frames > stats.extra_frames);
        bridge.shutdown();
    }
}

TEST(me_vita_glue_audio_live_reserve_preserves_stereo_and_block_endpoints) {
    ring.reset();
    MeLiveAudioSink live;
    std::vector<int16_t> pcm(2 * kAudioThreadPrerollFrames);
    for (size_t i = 0; i < pcm.size(); ++i) pcm[i] = int16_t(i);
    // No resampling until the port has consumed its first grain.
    live(pcm.data(), 1600);
    CHECK_EQ(ring.queued_frames(), 1600u);
    std::vector<int16_t> out(pcm.size());
    CHECK_EQ(ring.pop(out.data(), 1600), 1600u);
    CHECK(std::equal(out.begin(), out.begin() + 3200, pcm.begin()));

    for (int n : {1600, 4800}) {
        for (int i = 0; i < n; ++i) {
            pcm[2*i] = int16_t(i * 65535 / (n - 1) - 32768);
            pcm[2*i+1] = int16_t(-1 - pcm[2*i]);
        }
        live(pcm.data(), n);
        const int sent = int(ring.queued_frames());
        CHECK(sent > n && sent <= n + (n + 191) / 192);
        CHECK_EQ(ring.pop(out.data(), sent), size_t(sent));
        CHECK_EQ(out[0], -32768);
        CHECK_EQ(out[2*sent - 2], 32767);
        for (int i = 1; i < sent; ++i) {
            CHECK(out[2*i] >= out[2*i - 2]);
            CHECK(out[2*i+1] <= out[2*i - 1]);
            CHECK(std::abs(out[2*i] + out[2*i+1] + 1) <= 1);
        }
    }
}

TEST(me_vita_glue_audio_live_reserve_survives_periodic_long_frames) {
    // The output drains 1024 frames every 21.33 ms. Every two seconds,
    // one wall interval exceeds the 50 ms cap. Exercise the measured 54.8 ms
    // p99 and occasional 115.26 ms outliers. Stress also interleaves larger
    // hitches at two different periods. Following frames catch up.
    enum class Timing { Steady, Playtest, Stress };
    auto run = [](int hz, Timing timing, bool compensate) {
        ring.reset();
        std::atomic<int64_t> extra{0};
        MeLiveAudioSink live(&extra);
        int16_t pcm[2 * 2400] = {}, grain[2 * kAudioOutputGrainFrames];
        const double period = 1000.8 / hz;
        double wall = 0, next = 0, carry = 0;
        uint64_t supplied = 0;
        for (int i = 0; i < 180 * hz; ++i) {
            const int phase = i % (2 * hz);
            double dt = period;
            const bool long_frame = i % (40 * hz) < 2 * hz;
            double spike = long_frame ? 115.26 : 54.8;
            if (timing == Timing::Stress)
                spike = long_frame ? 125. : (i % (22 * hz) < 2 * hz ? 90. : 53.25);
            if (timing != Timing::Steady && phase == 0) dt = spike;
            if (timing != Timing::Steady && phase >= 1 && phase <= 12) dt -= (spike - period) / 12;
            wall += dt;
            while (next && next <= wall) {
                ring.pop(grain, kAudioOutputGrainFrames);
                next += kAudioOutputGrainFrames / 48.;
            }
            carry += std::min(dt, 50.) * 48.;
            const auto frames = size_t(carry);
            carry -= frames;
            supplied += frames;
            if (compensate) live(pcm, frames);
            else audio_out_push(pcm, frames);
            if (!next && ring.queued_frames() >= kAudioThreadPrerollFrames) next = wall;
        }
        const auto result = ring.stats();
        CHECK_EQ(result.dropped_frames, 0u);
        CHECK_EQ(result.submitted_frames, supplied + extra.load());
        CHECK(result.submitted_frames <= supplied + supplied / 192);
        if (timing == Timing::Steady) CHECK_EQ(result.submitted_frames, supplied);
        return result.underrun_grains;
    };
    for (int hz : {30, 60}) {
        CHECK_EQ(run(hz, Timing::Steady, true), 0u);
        CHECK(run(hz, Timing::Playtest, false) > 0);
        CHECK_EQ(run(hz, Timing::Playtest, true), 0u);
        CHECK_EQ(run(hz, Timing::Stress, true), 0u);
    }
}

namespace {
// The mixer thread, the port and the game of the console on one clock, in
// microseconds. The real reserve rule, the real sink and the real queue run.
struct LateMixer {
    uint64_t dropped = 0, underruns = 0;
    size_t lowest = SIZE_MAX, highest_end = 0, end = 0;
    int64_t extra = 0;
};
template <class Cost> LateMixer play_late_mixer(size_t queued, bool count_waiting, Cost cost) {
    constexpr uint32_t tick = 1600;
    constexpr double grain_us = kAudioOutputGrainFrames / .048;
    constexpr size_t ticks = std::size(kFlightSoundTicks) + 1;
    ring.reset();
    std::atomic<int64_t> extra{0};
    MeLiveAudioSink live(&extra);
    std::vector<int16_t> pcm(2 * 4800);
    int16_t grain[2 * kAudioOutputGrainFrames];
    audio_out_push(pcm.data(), kAudioOutputGrainFrames);
    ring.pop(grain, kAudioOutputGrainFrames);
    for (size_t left = queued; left; left -= std::min<size_t>(left, 4800)) ring.push(pcm.data(), std::min<size_t>(left, 4800));
    std::vector<double> given(ticks);
    for (size_t i = 1; i < ticks; ++i) given[i] = given[i-1] + kFlightSoundTicks[i-1];
    double pop = grain_us, free = 0;
    LateMixer out;
    auto play_until = [&](double now) {
        for (; pop <= now; pop += grain_us) ring.pop(grain, kAudioOutputGrainFrames);
    };
    for (size_t i = 0; i < ticks; ++i) {
        // Without a tick the mixer wakes every 10 ms and only looks at the queue.
        while (given[i] - free > 10000) {
            free += 10000;
            play_until(free);
            if (const uint32_t more = audio_reserve_frames(ring.queued_frames(), 0)) {
                extra += more;
                free += cost(i) * more / tick;
                play_until(free);
                live(pcm.data(), more);
            }
        }
        free = std::max(free, given[i]);
        play_until(free);
        uint32_t waiting = 0;
        for (size_t j = i + 1; count_waiting && j < ticks && given[j] <= free; ++j) waiting += tick;
        const size_t before = ring.queued_frames();
        out.lowest = std::min(out.lowest, before);
        const uint32_t more = audio_reserve_frames(before, tick, waiting);
        extra += more;
        free += cost(i) * (tick + more) / tick;
        play_until(free);
        live(pcm.data(), tick + more, waiting);
        if (i + 60 >= ticks) out.highest_end = std::max(out.highest_end, ring.queued_frames());
    }
    const auto s = ring.stats();
    CHECK_EQ(int64_t(s.submitted_frames), int64_t(kAudioOutputGrainFrames + queued + ticks * tick) + extra.load());
    out.dropped = s.dropped_frames;
    out.underruns = s.underrun_grains;
    out.extra = extra;
    out.end = s.queued_frames;
    return out;
}
}  // namespace

// Flight, before RPA_Lower: 14,881 and 11,545 frames refused in two plays of the
// console, no underrun, 3,083 and 3,082 frames left at the lowest, 13,568 and
// 13,696 queued at the end of that part. MEASURED: the times of the ticks, 5,122
// frames at the start and 28.5 s of the mixer thread for these 1,264 ticks.
// GUESS, fitted to the lowest queue: that 50 of them, one after the other,
// cost 35 ms each, a little more than the 33.3 ms of a tick.
TEST(me_vita_glue_audio_late_mixer_does_not_fill_the_queue) {
    constexpr size_t first = 850, dear = 50, part = 1264;
    constexpr double peak = 35000, usual = (28500000 - dear * peak) / (part - dear);
    auto cost = [](size_t i) { return i >= first && i < first + dear ? peak : usual; };
    // Without the ticks that wait, every late tick gets more to mix.
    const auto before = play_late_mixer(5122, false, cost);
    CHECK(before.dropped > 5000);
    CHECK_EQ(before.underruns, 0u);
    CHECK_EQ(before.lowest, 3083u);  // as on the console
    const auto after = play_late_mixer(5122, true, cost);
    CHECK_EQ(after.dropped, 0u);
    CHECK_EQ(after.underruns, 0u);
    CHECK(after.extra < before.extra);
    CHECK(after.highest_end <= kAudioThreadPrerollFrames + 1600);
}

TEST(me_vita_glue_audio_surplus_leaves_the_queue_slowly) {
    // As full as the console was left. 1,747 ticks are 58 s.
    const auto played = play_late_mixer(13568, true, [](size_t) { return 20000.; });
    CHECK_EQ(played.dropped, 0u);
    CHECK_EQ(played.underruns, 0u);
    CHECK(played.extra < 0);
    CHECK(played.end <= kAudioThreadPrerollFrames);
    CHECK(played.end >= kAudioThreadPrerollFrames / 2);

    // A block loses one frame in 192 at most, and keeps its ends and its order.
    ring.reset();
    std::atomic<int64_t> extra{0};
    MeLiveAudioSink live(&extra);
    std::vector<int16_t> pcm(2 * kAudioOutputRingFrames), out(pcm.size());
    live(pcm.data(), kAudioOutputGrainFrames);
    ring.pop(out.data(), kAudioOutputGrainFrames);
    ring.push(pcm.data(), 12000);
    constexpr int n = 1600;
    for (int i = 0; i < n; ++i) {
        pcm[2*i] = int16_t(i * 65535 / (n - 1) - 32768);
        pcm[2*i+1] = int16_t(-1 - pcm[2*i]);
    }
    bool shorter = false;
    for (int block = 0; block < 12; ++block) {
        ring.pop(out.data(), ring.queued_frames() - 12000);
        live(pcm.data(), n);
        const int sent = int(ring.queued_frames()) - 12000;
        CHECK(sent <= n && sent >= n - (n + 191) / 192);
        shorter |= sent < n;
        ring.pop(out.data(), 12000);
        CHECK_EQ(ring.pop(out.data(), sent), size_t(sent));
        CHECK_EQ(out[0], -32768);
        CHECK_EQ(out[2*sent - 2], 32767);
        for (int i = 1; i < sent; ++i) {
            CHECK(out[2*i] >= out[2*i - 2]);
            CHECK(std::abs(out[2*i] + out[2*i+1] + 1) <= 1);
        }
        std::vector<int16_t> quiet(2 * 12000);
        ring.push(quiet.data(), 12000);
    }
    CHECK(shorter);
    CHECK(extra < 0);
}

TEST(me_vita_glue_audio_localized_sp00) {
    const char* root = std::getenv("ME_AUDIO_DATA_ROOT");
    const char* banks = std::getenv("ME_AUDIO_BANKS");
    if (!root || !banks) return;
    for (const std::string lang : {"FRA", "INT"}) {
        MeRuntime runtime;
        const bool booted = runtime.boot(root, lang, [](const auto&) {});
        CHECK(booted);
        if (!booted) return;
        World world(runtime.linker, *runtime.vm);
        MeAudioBridge bridge;
        CHECK(bridge.init(std::string(banks) + "/" + lang));
        register_audio_natives(*runtime.vm, world);
        const bool ready = bridge.bind();
        CHECK(ready);
        if (!ready) return;
        auto* audio = audio_instance();
        auto* cue = audio->find_cue("A_VO_SP00_CUE.Single.A_VO_SP00_Hint_5_1_Celeste_Cue");
        const auto id = audio->play_director_cue(cue, 1, 1);
        CHECK(id != 0);
        auto audible = [&] {
            for (int i = 0; i < 8; ++i) CHECK(bridge.pump(1.f / 30));
            audio->flush_output();
            std::vector<int16_t> pcm(12800 * 2);
            CHECK_EQ(ring.pop(pcm.data(), 12800), 12800u);
            return std::any_of(pcm.begin(), pcm.end(), [](int16_t x) { return x != 0; });
        };
        bridge.set_paused(true);
        CHECK(!audible());
        CHECK_EQ(audio->mixer().stats().voices_started, 0);
        bridge.set_paused(false);
        bridge.set_master_volume(0);
        CHECK(!audible());
        bridge.set_master_volume(1);
        bool played = false;
        for (int i = 0; i < 12 && !played; ++i) played = audible();
        CHECK(played && bridge.stats().active_voices > 0);
        // Force a low reserve during the same line. Silence must stay silent
        // while paused and the extra device frames must not age the voice.
        CHECK(bridge.start_live_output());
        const auto initial = audio->mixer().stats().frames;
        const auto submitted = bridge.stats().output.frames_submitted;
        for (bool paused : {true, false}) {
            bridge.set_paused(paused);
            for (int i = 0; i < 4; ++i) CHECK(bridge.pump(1.f / 30));
            audio->flush_output();
            const auto sent = ring.queued_frames();
            std::vector<int16_t> pcm(sent * 2);
            CHECK_EQ(ring.pop(pcm.data(), sent), sent);
            if (paused) CHECK(std::all_of(pcm.begin(), pcm.end(), [](int16_t v) { return v == 0; }));
            CHECK(bridge.stats().active_voices > 0);
        }
        const auto out = bridge.stats();
        CHECK(out.extra_frames > 0);
        CHECK_EQ(audio->mixer().stats().frames, initial + 12800);
        CHECK_EQ(out.output.frames_submitted, submitted + 12800 + out.extra_frames);
        audio->stop_director_cue(id);
        CHECK_EQ(bridge.stats().active_voices, 0);
        CHECK_EQ(bridge.stats().output.frames_dropped, 0u);
        CHECK_EQ(bridge.stats().output.underruns, 0u);
        CHECK_EQ(audio->stats().errors, 0);
    }
}

TEST(me_vita_glue_hud_clipped_uvs_survive_rotation) {
    MeHudGxm hud;
    CHECK(hud.init());
    MeHudSprite s;
    s.x = -16;
    s.y = 528;
    s.w = 64;
    s.h = 32;
    s.rotation_deg = 37;
    s.pivot_x = .25f;
    s.pivot_y = .75f;
    s.v0 = .25f;
    s.v1 = .5f;
    CHECK(hud.update_textured(&s, 1));
    CHECK_EQ(hud.batch_count(), 1u);
    const auto* v = hud.vertices();
    // Left edge is 1/4, bottom is 3/8 after clipping. Rotation only moves XY.
    constexpr uint16_t u[] = {0x3400, 0x3c00, 0x3c00, 0x3400};
    constexpr uint16_t t[] = {0x3400, 0x3400, 0x3600, 0x3600};
    for (int i = 0; i < 4; ++i) {
        CHECK_EQ(v[i].u, u[i]);
        CHECK_EQ(v[i].v, t[i]);
        CHECK(v[i].z == 0 && !v[i].nx && !v[i].ny && !v[i].nz && !v[i].reserved && !v[i].u2 && !v[i].v2);
    }
}
