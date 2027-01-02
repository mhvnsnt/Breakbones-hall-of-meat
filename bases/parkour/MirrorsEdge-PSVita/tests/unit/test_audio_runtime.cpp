// Unit tests for the audio runtime: cue plan evaluation (random, mixer,
// concatenator, looping, delay, modulator), deterministic random, the IMA
// mixer and the WAV writer. Synthetic buffers only; no game data.
#include <atomic>
#include <chrono>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "core/audio_data.h"
#include "core/audio_pcm.h"
#include "core/audio_ring.h"
#include "core/objects.h"
#include "core/audio_runtime.h"
#include "test.h"

using namespace amr;

namespace {

constexpr double kPi = 3.14159265358979323846;

AudioAsset make_asset(const std::string& pkg, const std::string& obj, int rate, int ch,
                      uint32_t frames, const std::string& codec = "ima") {
    AudioAsset a;
    a.package = pkg;
    a.object = obj;
    a.codec = codec;
    a.sample_rate = rate;
    a.channels = ch;
    a.frames = frames;
    a.loop_begin = 0;
    a.loop_length = frames;
    return a;
}

std::vector<int16_t> tone(int rate, uint32_t frames, int channels, double hz, int amp) {
    std::vector<int16_t> pcm(size_t(frames) * size_t(channels));
    for (uint32_t i = 0; i < frames; ++i) {
        const int16_t v = int16_t(amp * std::sin(2.0 * kPi * hz * double(i) / double(rate)));
        for (int c = 0; c < channels; ++c) pcm[size_t(i) * size_t(channels) + size_t(c)] = v;
    }
    return pcm;
}

// Per-block constant PCM. The IMA block header stores the first target sample
// verbatim, so each block starts at exactly the value given here.
std::vector<int16_t> block_constants(const std::vector<int>& per_block, int channels) {
    const size_t blocks = per_block.size();
    std::vector<int16_t> pcm(blocks * 512 * size_t(channels));
    for (size_t b = 0; b < blocks; ++b)
        for (size_t i = 0; i < 512; ++i)
            for (int c = 0; c < channels; ++c)
                pcm[(b * 512 + i) * size_t(channels) + size_t(c)] = int16_t(per_block[b]);
    return pcm;
}

AudioLeaf leaf_for(const AudioAsset& asset) {
    AudioLeaf leaf;
    leaf.asset_key = asset.key();
    return leaf;
}

double rms_of(const std::vector<int16_t>& pcm, size_t begin, size_t count) {
    double sum = 0;
    size_t n = 0;
    for (size_t i = begin; i < begin + count && i < pcm.size(); ++i) {
        sum += double(pcm[i]) * double(pcm[i]);
        ++n;
    }
    return n ? std::sqrt(sum / double(n)) : 0.0;
}

AudioNodeInfo node(const std::string& cls) {
    AudioNodeInfo n;
    n.cls = cls;
    return n;
}

AudioCueInfo cue_with(const std::vector<AudioNodeInfo>& nodes, int first = 0) {
    AudioCueInfo c;
    c.nodes = nodes;
    c.first_node = first;
    c.volume_multiplier = 1.0f;
    c.pitch_multiplier = 1.0f;
    c.sound_class = "Ambient";
    return c;
}

AudioAssetLookup lookup_of(const std::map<std::string, AudioAsset>& assets) {
    return [&assets](const std::string& pkg, const std::string& obj) -> const AudioAsset* {
        auto it = assets.find(pkg + "|" + obj);
        return it == assets.end() ? nullptr : &it->second;
    };
}

}  // namespace

TEST(audio_random_is_deterministic) {
    AudioRandom a(1234), b(1234);
    for (int i = 0; i < 32; ++i) CHECK_EQ(a.next(), b.next());
    AudioRandom c(1234);
    for (int i = 0; i < 1000; ++i) {
        const float v = c.uniform();
        CHECK(v >= 0.0f);
        CHECK(v < 1.0f);
    }
    CHECK(c.range(2.0f, 2.0f) == 2.0f);
    CHECK(c.range(3.0f, 1.0f) == 3.0f);
}

TEST(audio_random_weighted_picks_the_weighted_child) {
    AudioRandom rng(7);
    std::vector<float> w{0.0f, 5.0f, 0.0f};
    for (int i = 0; i < 20; ++i) CHECK_EQ(rng.weighted(w, nullptr, nullptr), 1);
    std::vector<float> zero{0, 0, 0};
    const int pick = rng.weighted(zero, nullptr, nullptr);
    CHECK(pick >= 0 && pick < 3);
    // Without replacement: every child once before a reset.
    std::vector<uint8_t> used;
    std::vector<float> uniform{1, 1, 1};
    int seen[3] = {0, 0, 0};
    for (int i = 0; i < 3; ++i) {
        const int p = rng.weighted(uniform, &used, &used);
        CHECK(p >= 0 && p < 3);
        ++seen[p];
    }
    CHECK_EQ(seen[0], 1);
    CHECK_EQ(seen[1], 1);
    CHECK_EQ(seen[2], 1);
}

TEST(audio_plan_random_and_modulator) {
    std::vector<AudioNodeInfo> nodes;
    nodes.push_back(node("SoundNodeModulator"));   // 0
    nodes.push_back(node("SoundNodeRandom"));      // 1
    nodes.push_back(node("SoundNodeWave"));        // 2
    nodes.push_back(node("SoundNodeWave"));        // 3
    nodes[0].children = {1};
    nodes[0].volume_min = 0.5f;
    nodes[0].volume_max = 0.5f;
    nodes[0].pitch_min = 1.0f;
    nodes[0].pitch_max = 1.0f;
    nodes[1].children = {2, 3};
    nodes[1].weights = {0.0f, 1.0f};
    nodes[2].wave_package = "P";
    nodes[2].wave_object = "a";
    nodes[3].wave_package = "P";
    nodes[3].wave_object = "b";
    AudioCueInfo cue = cue_with(nodes);
    std::map<std::string, AudioAsset> assets;
    assets["P|a"] = make_asset("P", "a", 22050, 1, 2205);
    assets["P|b"] = make_asset("P", "b", 22050, 1, 4410);
    AudioRandom rng(3);
    AudioPlan plan;
    std::string why;
    CHECK(audio_plan_build(cue, lookup_of(assets), &rng, nullptr, &plan, &why));
    CHECK_EQ(int(plan.leaves.size()), 1);
    CHECK(plan.leaves[0].asset_key == "P|b");
    CHECK(std::fabs(double(plan.leaves[0].volume) - 0.5) < 1e-5);
    CHECK(std::fabs(double(plan.duration) - 0.2) < 1e-3);
}

TEST(audio_plan_mixer_and_concatenator) {
    std::vector<AudioNodeInfo> nodes;
    nodes.push_back(node("SoundNodeMixer"));       // 0, children 1 and 2
    nodes.push_back(node("SoundNodeWave"));        // 1
    nodes.push_back(node("SoundNodeConcatenator"));// 2, children 3 then 4
    nodes.push_back(node("SoundNodeWave"));        // 3
    nodes.push_back(node("SoundNodeWave"));        // 4
    nodes[0].children = {1, 2};
    nodes[0].input_volume = {0.5f, 1.0f};
    nodes[1].wave_package = "P";
    nodes[1].wave_object = "a";
    nodes[2].children = {3, 4};
    nodes[3].wave_package = "P";
    nodes[3].wave_object = "b";
    nodes[4].wave_package = "P";
    nodes[4].wave_object = "c";
    AudioCueInfo cue = cue_with(nodes);
    std::map<std::string, AudioAsset> assets;
    assets["P|a"] = make_asset("P", "a", 22050, 1, 2205);   // 0.1 s
    assets["P|b"] = make_asset("P", "b", 22050, 1, 4410);   // 0.2 s
    assets["P|c"] = make_asset("P", "c", 22050, 1, 2205);   // 0.1 s
    AudioRandom rng(4);
    AudioPlan plan;
    CHECK(audio_plan_build(cue, lookup_of(assets), &rng, nullptr, &plan, nullptr));
    CHECK_EQ(int(plan.leaves.size()), 3);
    // Mixer child 1 at t=0 with 0.5; concatenator child b at t=0, c at 0.2.
    CHECK(plan.leaves[0].asset_key == "P|a");
    CHECK(std::fabs(double(plan.leaves[0].volume) - 0.5) < 1e-5);
    CHECK(plan.leaves[1].asset_key == "P|b");
    CHECK(std::fabs(double(plan.leaves[1].delay) - 0.0) < 1e-5);
    CHECK(plan.leaves[2].asset_key == "P|c");
    CHECK(std::fabs(double(plan.leaves[2].delay) - 0.2) < 1e-3);
    CHECK(std::fabs(double(plan.duration) - 0.3) < 1e-3);
}

TEST(audio_plan_looping_and_delay) {
    std::vector<AudioNodeInfo> nodes;
    nodes.push_back(node("SoundNodeLooping"));  // 0
    nodes.push_back(node("SoundNodeDelay"));    // 1
    nodes.push_back(node("SoundNodeWave"));     // 2
    nodes[0].children = {1};
    nodes[0].loop_indefinitely = true;
    nodes[1].children = {2};
    nodes[1].delay_min = 0.05f;
    nodes[1].delay_max = 0.05f;
    nodes[2].wave_package = "P";
    nodes[2].wave_object = "a";
    AudioCueInfo cue = cue_with(nodes);
    std::map<std::string, AudioAsset> assets;
    assets["P|a"] = make_asset("P", "a", 22050, 1, 2205);
    AudioRandom rng(5);
    AudioPlan plan;
    CHECK(audio_plan_build(cue, lookup_of(assets), &rng, nullptr, &plan, nullptr));
    CHECK_EQ(int(plan.leaves.size()), 1);
    CHECK_EQ(int(plan.leaves[0].loop_count), 0);
    CHECK_EQ(plan.leaves[0].ambient_cycle, 1);
    CHECK(std::fabs(double(plan.leaves[0].delay) - 0.05) < 1e-5);
}

TEST(audio_runtime_nonloop_selects_one_weighted_slot_with_delay_and_radius) {
    auto cue = cue_with({node("SoundNodeAmbientNonLoop"), node("SoundNodeWave"),
                         node("SoundNodeWave"), node("SoundNodeWave")});
    auto& n = cue.nodes[0];
    n.delay_min = 7; n.delay_max = 15;
    n.children = {1, 2, 3};
    n.weights = {1, 2, 0};
    n.slot_pitch = {.5f, 2.f, 1.f};
    n.input_volume = {.25f, .75f, 1.f};
    n.radius_min = 300; n.radius_max = 900;
    n.spatialize = false;
    std::map<std::string, AudioAsset> assets;
    for (int i = 1; i <= 3; ++i) {
        auto& wave = cue.nodes[i];
        wave.wave_package = "P";
        wave.wave_object = std::to_string(i);
        assets["P|" + wave.wave_object] = make_asset("P", wave.wave_object, 48000, 1, 512);
    }
    AudioRandom rng(12);
    int first = 0;
    double previous = 0;
    for (int i = 0; i < 80; ++i) {
        AudioPlan plan;
        CHECK(audio_plan_build(cue, lookup_of(assets), &rng, nullptr, &plan, nullptr));
        CHECK_EQ(plan.leaves.size(), 1u);
        if (plan.leaves.empty()) return;
        const auto& leaf = plan.leaves.front();
        CHECK_EQ(leaf.ambient_cycle, 0);
        CHECK_EQ(leaf.loop_count, 1u);
        CHECK(leaf.delay >= 7 && leaf.delay < 15 && leaf.delay != previous);
        previous = leaf.delay;
        CHECK(!leaf.spatial && leaf.attenuate);
        CHECK(leaf.radius_min == 300 && leaf.radius_max == 900);
        CHECK(leaf.asset_key == "P|1" || leaf.asset_key == "P|2");
        const bool a = leaf.asset_key == "P|1";
        first += a;
        CHECK(leaf.pitch == (a ? .5f : 2.f));
        CHECK(leaf.volume == (a ? .25f : .75f));
    }
    CHECK(first > 0 && first < 80);
}

TEST(audio_runtime_priority_protects_music_dialogue_and_menu_under_pressure) {
    const auto asset = make_asset("P", "bed", 48000, 1, 1024);
    auto pcm = tone(48000, 1024, 1, 440., 8000);
    std::vector<uint8_t> encoded;
    CHECK(ima_encode(pcm.data(), asset.frames, 1, &encoded));
    AudioPlan plan;
    plan.leaves.push_back(leaf_for(asset));
    plan.leaves[0].loop_count = 0;
    for (bool threaded : {false, true}) {
        AudioMixer mixer;
        mixer.set_max_voices(3);
        mixer.add_asset(asset, encoded);
        if (threaded) CHECK(mixer.configure_output(true, {}));
        mixer.set_capture(true);
        const auto music = mixer.play(plan, "score", "Music", nullptr);
        const auto dialogue = mixer.play(plan, "voice", "VO", nullptr);
        const auto ambient = mixer.play(plan, "city", "SFX", nullptr, 1, 1, false, true);
        const auto menu = mixer.play(plan, "menu", "UI", nullptr, 1, 1, true);
        const auto fx = mixer.play(plan, "hit", "SFX", nullptr);
        CHECK(!mixer.playing(ambient) && mixer.playing(fx));
        CHECK_EQ(mixer.play(plan, "horn", "Ambient", nullptr), 0u);
        CHECK_EQ(mixer.stats().voice_steals, 1);
        for (int i = 0; i < 40; ++i) {
            CHECK(mixer.play(plan, "hit", "SFX", nullptr));
            mixer.tick(1.f / 30);
        }
        CHECK(mixer.playing(music) && mixer.playing(dialogue) && mixer.playing(menu));
        mixer.stop(dialogue);
        mixer.stop(menu);
        mixer.tick(1.f / 30);
        mixer.flush_output();
        CHECK(rms_of(mixer.captured(), 0, mixer.captured().size()) > 0.);
    }
}

TEST(audio_mixer_plays_and_finishes) {
    const int rate = 22050;
    const uint32_t frames = 2205;  // 0.1 s
    std::vector<int16_t> pcm = tone(rate, frames, 1, 440.0, 12000);
    std::vector<uint8_t> enc;
    CHECK(ima_encode(pcm.data(), frames, 1, &enc));
    AudioAsset asset = make_asset("P", "tone", rate, 1, frames);
    AudioMixer mixer;
    mixer.set_output_rate(48000);
    mixer.add_asset(asset, enc);
    std::vector<AudioMixer::Event> events;
    mixer.set_event_sink([&](const AudioMixer::Event& e) { events.push_back(e); });
    AudioPlan plan;
    AudioLeaf leaf;
    leaf.asset_key = asset.key();
    plan.leaves.push_back(leaf);
    const uint32_t id = mixer.play(plan, "cue", "Ambient", nullptr, 1.0f, 1.0f);
    CHECK(id != 0);
    CHECK(mixer.playing(id));
    mixer.tick(0.2f);
    CHECK(!mixer.playing(id));
    bool started = false, finished = false;
    for (const auto& e : events) {
        if (e.kind == AudioMixer::Event::Kind::Start) started = true;
        if (e.kind == AudioMixer::Event::Kind::Finish && e.leaf < 0) finished = true;
    }
    CHECK(started);
    CHECK(finished);
    double rms = 0;
    for (int16_t s : mixer.block()) rms += double(s) * double(s);
    rms = std::sqrt(rms / double(mixer.block().size())) / 32768.0;
    CHECK(rms > 0.01);
    CHECK_EQ(int(mixer.block().size()), int(0.2 * 48000 * 2));
}

TEST(audio_mixer_fade_and_stop) {
    const uint32_t frames = 4410;
    std::vector<int16_t> pcm = tone(22050, frames, 1, 220.0, 8000);
    std::vector<uint8_t> enc;
    CHECK(ima_encode(pcm.data(), frames, 1, &enc));
    AudioAsset asset = make_asset("P", "tone", 22050, 1, frames);
    AudioMixer mixer;
    mixer.add_asset(asset, enc);
    int stops = 0, finishes = 0;
    mixer.set_event_sink([&](const AudioMixer::Event& e) {
        if (e.kind == AudioMixer::Event::Kind::Stop) ++stops;
        if (e.kind == AudioMixer::Event::Kind::Finish && e.leaf < 0) ++finishes;
    });
    AudioPlan plan;
    plan.leaves.push_back(AudioLeaf{asset.key()});
    const uint32_t id = mixer.play(plan, "cue", "Default", nullptr, 1.0f, 1.0f);
    mixer.tick(0.02f);
    mixer.fade(id, 0.02f, 0.0f);
    mixer.tick(0.05f);
    CHECK(!mixer.playing(id));
    CHECK(finishes >= 1);
    const uint32_t id2 = mixer.play(plan, "cue2", "Default", nullptr, 1.0f, 1.0f);
    mixer.stop(id2);
    CHECK(stops >= 1);
    CHECK(!mixer.playing(id2));
}

TEST(audio_wav_roundtrip) {
    std::vector<int16_t> pcm(4800 * 2);
    for (size_t i = 0; i < pcm.size(); ++i) pcm[i] = int16_t((int(i) * 37) % 20000 - 10000);
    const std::string path = "audio-test.wav";
    CHECK(audio_write_wav_samples(path, pcm.data(), 4800, 48000, 2));
    std::vector<int16_t> back;
    int rate = 0, channels = 0;
    std::string error;
    CHECK(audio_read_wav(path, &back, &rate, &channels, &error));
    CHECK_EQ(rate, 48000);
    CHECK_EQ(channels, 2);
    CHECK_EQ(int(back.size()), int(pcm.size()));
    for (size_t i = 0; i < pcm.size(); ++i) CHECK_EQ(int(back[i]), int(pcm[i]));
    std::remove(path.c_str());
}

TEST(audio_music_fade_in_starts_at_zero_and_retains_target_after_fade) {
    std::vector<int16_t> pcm(96000,8000);
    std::vector<uint8_t> encoded;
    CHECK(ima_encode(pcm.data(),96000,1,&encoded));
    const auto asset = make_asset("P","fade",48000,1,96000);
    AudioMixer mixer;
    mixer.add_asset(asset,encoded);
    AudioPlan plan;
    plan.leaves.push_back(leaf_for(asset));
    const auto id = mixer.play(plan,"cue","Default",nullptr);
    mixer.fade_in(id,1.f,1.f);
    mixer.tick(1.f);
    CHECK(mixer.playing(id));
    const auto& block = mixer.block();
    CHECK(block[0] < 2);
    CHECK_NEAR(block[24000*2],2828,10);
    CHECK_NEAR(block[47999*2],5657,10);
    mixer.fade_in(id,0.f,.5f);
    mixer.tick(.01f);
    CHECK_NEAR(mixer.block()[0],2828,10);
}

TEST(audio_capture_and_instance_volume) {
    const uint32_t frames = 2205;
    std::vector<int16_t> pcm = tone(22050, frames, 1, 300.0, 9000);
    std::vector<uint8_t> enc;
    CHECK(ima_encode(pcm.data(), frames, 1, &enc));
    AudioAsset asset = make_asset("P", "tone", 22050, 1, frames);
    AudioMixer mixer;
    mixer.add_asset(asset, enc);
    mixer.set_capture(true);
    AudioPlan plan;
    plan.leaves.push_back(AudioLeaf{asset.key()});
    const uint32_t id = mixer.play(plan, "cue", "Default", nullptr, 0.8f, 1.0f);
    mixer.tick(0.05f);
    CHECK_EQ(int(mixer.captured().size()), int(mixer.block().size()));
    CHECK(std::fabs(double(mixer.instance_volume(id)) - 0.8) < 1e-5);
    mixer.adjust_volume(id, 0.0f, 0.4f);
    CHECK(std::fabs(double(mixer.instance_volume(id)) - 0.4) < 1e-5);
}

// A muffled voice keeps the asked part of a tone of 5 kHz (AL_LOWPASS_GAINHF, 010D724F) and nearly all of a low one.
TEST(audio_mixer_muffled_voice_loses_its_high_tones) {
    const auto left = [](double hz, float high) {
        const uint32_t frames = 48000;
        std::vector<uint8_t> enc;
        ima_encode(tone(48000, frames, 1, hz, 9000).data(), frames, 1, &enc);
        AudioAsset asset = make_asset("P", "tone", 48000, 1, frames);
        AudioMixer mixer;
        mixer.add_asset(asset, enc);
        mixer.set_capture(true);
        AudioPlan plan;
        plan.pc_audio = true;
        plan.leaves.push_back(AudioLeaf{asset.key()});
        const uint32_t id = mixer.play(plan, "cue", "Default", nullptr, 1.f, 1.f);
        mixer.modulate(id, 0, .5f, 1.f, high);
        for (int i = 0; i < 20; ++i) mixer.tick(1.f / 60.f);
        return rms_of(mixer.captured(), 4000, 20000);
    };
    for (float high : {.1f, .3f, .7f}) CHECK(std::fabs(left(5000., high) / left(5000., 1.f) - high) < .01);
    CHECK(left(300., .3f) / left(300., 1.f) > .95);
    CHECK(left(300., 1.f) > 1000.);
}

// 00B7DD60: between two distances the high tones fall in a straight line, also in a sound that keeps its level. A second node
// over the wave multiplies, and so does the mix group. The library never gets less than a hundredth (010D71B0).
TEST(audio_mixer_a_distant_sound_loses_its_high_tones) {
    const auto left = [](float away, float group, bool two) {
        const uint32_t frames = 48000;
        std::vector<uint8_t> enc;
        ima_encode(tone(48000, frames, 1, 5000., 9000).data(), frames, 1, &enc);
        AudioAsset asset = make_asset("P", "tone", 48000, 1, frames);
        AudioMixer mixer;
        mixer.add_asset(asset, enc);
        mixer.set_capture(true);
        AudioPlan plan;
        plan.pc_audio = true;
        AudioLeaf leaf{asset.key()};
        leaf.spatial = leaf.attenuate = false;
        leaf.low_pass = true;
        leaf.lpf_radius_min = 400.f;
        leaf.lpf_radius_max = 4000.f;
        if (two) leaf.outer.push_back(leaf.falloff());
        plan.leaves.push_back(leaf);
        mixer.set_listener({100.f, 200.f, 300.f}, 0.f, 0.f);
        const Vec3 source{100.f + away, 200.f, 300.f};
        const uint32_t id = mixer.play(plan, "cue", "Default", &source, 1.f, 1.f);
        mixer.modulate(id, 0, 1.f, 1.f, group);
        for (int i = 0; i < 20; ++i) mixer.tick(1.f / 60.f);
        return rms_of(mixer.captured(), 4000, 20000);
    };
    const double near = left(300.f, 1.f, false);
    CHECK(near > 1000.);
    CHECK_NEAR(left(1300.f, 1.f, false) / near, .75, .01);
    CHECK_NEAR(left(3100.f, 1.f, false) / near, .25, .01);
    CHECK_NEAR(left(1300.f, .4f, false) / near, .3, .01);
    CHECK_NEAR(left(2200.f, 1.f, true) / near, .25, .01);
    CHECK_NEAR(left(9000.f, 1.f, false) / near, .01, .003);
    sound_far_tones_stay = true;
    CHECK_NEAR(left(3100.f, 1.f, false) / near, 1., 1e-6);
    sound_far_tones_stay = false;
}

// The mixer thread can be a few ticks behind the game: the next turn of a loop is heard in full, and so is the end of the last.
TEST(audio_mixer_next_turn_of_a_loop_is_heard) {
    for (bool threaded : {false, true}) {
        const uint32_t frames = 4800;
        std::vector<uint8_t> enc;
        ima_encode(tone(48000, frames, 1, 1000., 9000).data(), frames, 1, &enc);
        AudioAsset asset = make_asset("P", "tone", 48000, 1, frames);
        AudioMixer mixer;
        size_t heard = 0;
        const auto sink = [&](const int16_t* pcm, size_t n) {
            for (size_t i = 0; i < n; ++i) heard += pcm[2 * i] || pcm[2 * i + 1];
        };
        CHECK(mixer.configure_output(threaded, sink));
        mixer.add_asset(asset, enc);
        int ended = 0;
        mixer.set_event_sink([&](const AudioMixer::Event& e) { ended += e.kind == AudioMixer::Event::Kind::Finish && e.leaf >= 0; });
        AudioPlan plan;
        plan.pc_audio = true;
        AudioLeaf leaf{asset.key()};
        leaf.spatial = leaf.attenuate = false;
        plan.leaves.push_back(leaf);
        plan.rounds.push_back({0, leaf});
        const uint32_t id = mixer.play(plan, "cue", "Default", nullptr, 1.f, 1.f);
        mixer.hold_output(true);
        for (int turn = 1, i = 0; i < 200; ++i) {
            mixer.tick(1.f / 60.f);
            if (i == 20) mixer.hold_output(false);
            if (ended == turn && turn < 10) {
                CHECK(mixer.add(id, plan, {0}));
                ++turn;
            }
        }
        mixer.flush_output();
        CHECK_EQ(ended, 10);
        CHECK(mixer.playing(id));
        CHECK(heard > 9 * frames && heard < 10 * frames + 100);
        mixer.fade(id, .05f, 0.f);  // in the silence between two turns
        CHECK(mixer.add(id, plan, {0}));
        for (int i = 0; i < 12; ++i) mixer.tick(1.f / 60.f);
        mixer.flush_output();
        CHECK(!mixer.playing(id));
    }
}

// 0x00b70200, 0x00b6b340. The loudest waves have the channels. The wave of a SoundNodeAmbient waits for one and comes back, any
// other ends, also a loop, and bAlwaysPlay comes before every volume.
TEST(audio_mixer_the_loudest_waves_have_the_channels) {
    std::vector<int16_t> pcm[3];
    for (int way : {0, 1, 2}) {  // in the tick itself, by commands, by commands on a thread
        const uint32_t frames = 4800;
        std::vector<uint8_t> enc;
        ima_encode(tone(48000, frames, 1, 1000., 3000).data(), frames, 1, &enc);
        AudioAsset asset = make_asset("P", "tone", 48000, 1, frames);
        asset.loop_length = frames;
        AudioMixer mixer;
        const auto sink = [&](const int16_t* out, size_t n) { pcm[way].insert(pcm[way].end(), out, out + 2 * n); };
        if (way) CHECK(mixer.configure_output(way == 2, sink));
        else mixer.set_capture(true);
        mixer.add_asset(asset, enc);
        mixer.set_max_voices(128);
        mixer.set_channels(32);
        std::set<uint32_t> dropped, over;
        mixer.set_event_sink([&](const AudioMixer::Event& e) {
            if (e.kind != AudioMixer::Event::Kind::Finish) return;
            if (e.leaf >= 0) CHECK(e.dropped);
            (e.leaf >= 0 ? dropped : over).insert(e.instance);
        });
        // Rising volumes. Even ones wait, odd ones do not. The first always plays, the ninth is a loop that draws again.
        std::vector<uint32_t> ids;
        const auto play = [&](float volume, bool waits, bool always, bool draws) {
            AudioPlan plan;
            plan.pc_audio = true;
            plan.always = always;
            AudioLeaf leaf{asset.key()};
            leaf.spatial = leaf.attenuate = false;
            leaf.volume = volume;
            leaf.waits = waits;
            leaf.loop_count = draws ? 1 : 0;
            plan.leaves.push_back(leaf);
            if (draws) plan.rounds.push_back({0, leaf});
            ids.push_back(mixer.play(plan, "cue", "Default", nullptr, 1.f, 1.f));
        };
        const auto run = [&](int ticks) { for (int i = 0; i < ticks; ++i) mixer.tick(1.f / 60.f); };
        for (int i = 0; i < 32; ++i) play(.01f * float(i + 1), i % 2 == 0 && i != 8, i == 0, i == 8);
        run(2);
        CHECK(dropped.empty());
        CHECK_EQ(mixer.without_channel(), 0);
        for (int i = 0; i < 8; ++i) play(.9f, true, false, false);
        run(2);
        CHECK((dropped == std::set<uint32_t>{ids[1], ids[3], ids[5], ids[7], ids[8]}));
        CHECK_EQ(mixer.without_channel(), 3);
        CHECK(mixer.playing(ids[8]));  // until its owner says that the loop is over
        mixer.end_rounds(ids[8]);
        for (int i = 0; i < 8; ++i) CHECK_EQ(mixer.playing(ids[size_t(i)]), i % 2 == 0);
        CHECK(mixer.playing(ids[0]));
        CHECK(over.count(ids[1]) && !over.count(ids[2]));
        run(30);
        CHECK(over.count(ids[8]));
        for (int i : {2, 4, 6}) CHECK(mixer.playing(ids[size_t(i)]));
        for (size_t i = 32; i < 40; ++i) mixer.stop(ids[i]);
        run(2);
        CHECK_EQ(mixer.without_channel(), 0);
        for (int i : {2, 4, 6}) CHECK(mixer.playing(ids[size_t(i)]));
        run(10);
        mixer.flush_output();
        if (!way) pcm[0] = mixer.captured();
    }
    CHECK(rms_of(pcm[0], 4000, 20000) > 100);
    CHECK(pcm[0] == pcm[1]);
    CHECK(pcm[0] == pcm[2]);
}

TEST(audio_mixer_ima_block_boundary_interpolates_next_predictor) {
    // Cursor 511.5 must interpolate +8000 and -8000 to zero.
    std::vector<int16_t> pcm = block_constants({8000, -8000}, 1);
    std::vector<uint8_t> enc;
    CHECK(ima_encode(pcm.data(), 1024, 1, &enc));
    AudioAsset asset = make_asset("P", "boundary", 24000, 1, 1024);
    AudioMixer mixer;
    mixer.set_output_rate(48000);
    mixer.add_asset(asset, enc);
    AudioPlan plan;
    plan.leaves.push_back(leaf_for(asset));
    const uint32_t id = mixer.play(plan, "cue", "Default", nullptr, 1.0f, 1.0f);
    CHECK(id != 0);
    mixer.tick(0.05f);
    const std::vector<int16_t>& out = mixer.block();
    CHECK(out.size() >= size_t(1026) * 2);
    CHECK_EQ(out[size_t(1023) * 2], 0);
    CHECK(out[size_t(1024) * 2] < 0);
    CHECK(out[size_t(1025) * 2] < 0);
    CHECK(!mixer.playing(id));
}

TEST(audio_mixer_ima_partial_and_truncated_blocks_finish_cleanly) {
    // A partial last block must not read past its frames, and a truncated
    // encoded asset must end the voice when the next block cannot be decoded.
    std::vector<int16_t> pcm = block_constants({8000, -8000}, 1);
    std::vector<uint8_t> enc;
    CHECK(ima_encode(pcm.data(), 513, 1, &enc));
    AudioAsset asset = make_asset("P", "partial", 24000, 1, 513);
    {
        AudioMixer mixer;
        mixer.add_asset(asset, enc);
        int finishes = 0;
        mixer.set_event_sink([&](const AudioMixer::Event& e) {
            if (e.kind == AudioMixer::Event::Kind::Finish && e.leaf < 0) ++finishes;
        });
        AudioPlan plan;
        plan.leaves.push_back(leaf_for(asset));
        const uint32_t id = mixer.play(plan, "cue", "Default", nullptr, 1.0f, 1.0f);
        mixer.tick(0.05f);
        CHECK(!mixer.playing(id));
        CHECK_EQ(finishes, 1);
        const std::vector<int16_t>& out = mixer.block();
        CHECK(out.size() > size_t(1025) * 2);
        CHECK_EQ(out[size_t(1023) * 2], 0); // blend into final partial block
        CHECK(out[size_t(1024) * 2] < 0);   // block 1 first sample
        CHECK(out[size_t(1025) * 2] < 0);   // block 1 has no second frame
    }
    {
        std::vector<uint8_t> truncated(enc.begin(), enc.begin() + 300);  // one block and change
        AudioMixer mixer;
        mixer.add_asset(asset, std::move(truncated));
        int finishes = 0;
        mixer.set_event_sink([&](const AudioMixer::Event& e) {
            if (e.kind == AudioMixer::Event::Kind::Finish && e.leaf < 0) ++finishes;
        });
        AudioPlan plan;
        plan.leaves.push_back(leaf_for(asset));
        const uint32_t id = mixer.play(plan, "cue", "Default", nullptr, 1.0f, 1.0f);
        mixer.tick(0.05f);
        CHECK(!mixer.playing(id));
        CHECK_EQ(finishes, 1);
        const std::vector<int16_t>& out = mixer.block();
        CHECK(out.size() > size_t(1025) * 2);
        CHECK(out[size_t(1023) * 2] > 0);
        CHECK_EQ(int(out[size_t(1024) * 2]), 0);
    }
}

TEST(audio_ima_decode_is_the_plain_algorithm) {
    static const int kSteps[89] = {
        7,    8,    9,    10,   11,   12,   13,   14,   16,   17,   19,   21,    23,    25,    28,    31,    34,    37,
        41,   45,   50,   55,   60,   66,   73,   80,   88,   97,   107,  118,   130,   143,   157,   173,   190,   209,
        230,  253,  279,  307,  337,  371,  408,  449,  494,  544,  598,  658,   724,   796,   876,   963,   1060,  1166,
        1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660,  4026,  4428,  4871,  5358,  5894,  6484,
        7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
    std::mt19937 dice(1);
    std::vector<int16_t> got(3000, 99);  // decode writes over what an earlier wave left
    int wrong = 0;
    for (int round = 0; round < 600; ++round) {
        const int channels = 1 + round % 6;
        const uint32_t frames = round < 60 ? 1 + round / 6 : 1 + dice() % 1600;
        const size_t blocks = (frames + 511) / 512;
        std::vector<uint8_t> data(blocks * 260 * size_t(channels));
        for (auto& byte : data) byte = uint8_t(dice());
        for (size_t at = 0; at < data.size(); at += 260) data[at + 2] = uint8_t(dice() % 89);
        std::vector<int16_t> want(size_t(frames) * channels);
        for (uint32_t f = 0; f < frames; ++f)
            for (int c = 0; c < channels; ++c) {
                static int value[6], index[6];
                const uint8_t* block = &data[(size_t(c) * blocks + f / 512) * 260];
                if (f % 512 == 0) {
                    value[c] = int16_t(block[0] | block[1] << 8);
                    index[c] = block[2];
                } else {
                    const int nibble = (block[4 + (f % 512 - 1) / 2] >> ((f % 512 - 1) % 2 * 4)) & 15, step = kSteps[index[c]];
                    const int diff = step / 8 + (nibble & 1 ? step / 4 : 0) + (nibble & 2 ? step / 2 : 0) + (nibble & 4 ? step : 0);
                    value[c] = std::clamp(value[c] + (nibble & 8 ? -diff : diff), -32768, 32767);
                    index[c] = std::clamp(index[c] + (nibble & 4 ? 2 + (nibble & 3) * 2 : -1), 0, 88);
                }
                want[size_t(f) * channels + c] = int16_t(value[c]);
            }
        wrong += !ima_decode(data.data(), data.size(), channels, frames, &got) || got != want;
    }
    CHECK_EQ(wrong, 0);
}

#ifdef AMR_TEST_SWITCHES
TEST(audio_completed_fade_releases_the_per_sample_envelope) {
    std::mt19937 dice(2738);
    for (int round = 0; round < 128; ++round) {
        const auto asset = make_asset("P", "loop", round % 2 ? 24000 : 44100, 1, 1543);
        const auto pcm = tone(asset.sample_rate, asset.frames, 1, 100 + dice() % 1000, 17000);
        std::vector<uint8_t> encoded;
        CHECK(ima_encode(pcm.data(), asset.frames, 1, &encoded));
        AudioPlan plan;
        plan.pc_audio = true;
        auto leaf = leaf_for(asset);
        leaf.loop_count = 0;
        leaf.pitch = .45f + float(dice() % 1400) / 1000.f;
        plan.leaves.push_back(leaf);
        AudioMixer mixers[2];
        uint32_t ids[2];
        const float high = .01f + float(dice() % 980) / 1000.f;
        for (int k = 0; k < 2; ++k) {
            mixers[k].add_asset(asset, encoded);
            ids[k] = mixers[k].play(plan, "cue", "Default", nullptr, .8f, 1.f);
            mixers[k].fade_in(ids[k], .007f, .73f);
        }
        for (int tick = 0; tick < 10; ++tick) {
            const float dt = tick ? float(1 + dice() % 2400) / 48000.f : .02f;
            for (int k = 0; k < 2; ++k) {
                if (tick == 1 || tick == 6) mixers[k].modulate(ids[k], 0, 1.f, 1.f, high);
                if (tick == 4) mixers[k].modulate(ids[k], 0, 1.f, 1.f, 1.f);
                if (tick == 7) mixers[k].fade(ids[k], .012f, 0.f);
                mixer_slow = k == 0;
                const auto before = AudioMixer::frames_by_loop[2];
                mixers[k].tick(dt);
                if (k && tick > 0 && tick < 7) CHECK_EQ(AudioMixer::frames_by_loop[2], before);
            }
            mixer_slow = false;
            CHECK(mixers[0].block() == mixers[1].block());
            CHECK(mixers[0].playing(ids[0]) == mixers[1].playing(ids[1]));
            for (bool right : {false, true}) CHECK(mixers[0].mixed(right) == mixers[1].mixed(right));
        }
    }
}

TEST(audio_mixer_short_loop_gives_the_same_bits) {
    std::mt19937 dice(7);
    const auto pick = [&](std::initializer_list<int> of) { return of.begin()[dice() % of.size()]; };
    const auto between = [&](float low, float high) { return low + (high - low) * float(dice() % 10001) / 10000.f; };
    uint64_t compared = 0, heard = 0, other = 0;
    int looped = 0, ended = 0;
    for (int round = 0; round < 3000; ++round) {
        const int channels = pick({1, 1, 1, 2, 2, 2, 3, 4});
        const uint32_t frames = pick({0, 0, 1}) ? 1 + dice() % 6000 : uint32_t(pick({1, 2, 3, 511, 512, 513, 514, 1023, 1024, 1025, 1536, 4097}));
        const int rate = pick({8000, 11025, 22050, 24000, 32000, 44100, 48000, 96000});
        std::vector<int16_t> pcm(size_t(frames) * channels);
        int walk = 0;
        for (auto& sample : pcm) sample = int16_t(walk = std::clamp(walk + int(dice() % 8001) - 4000, -32768, 32767));
        std::vector<uint8_t> encoded;
        CHECK(ima_encode(pcm.data(), frames, channels, &encoded));
        AudioAsset asset = make_asset("P", "wave", rate, channels, frames);
        if (dice() % 2) {
            asset.loop_begin = dice() % frames;
            asset.loop_length = 1 + dice() % (frames - asset.loop_begin);
        }
        AudioPlan plan;
        AudioLeaf leaf = leaf_for(asset);
        leaf.loop_count = uint32_t(pick({0, 1, 1, 2, 3, 40}));
        leaf.pitch = pick({0, 1}) ? between(.4f, 2.f) : 1.f;
        leaf.delay = pick({0, 0, 1}) ? between(0, .05f) : 0.;
        leaf.radius_max = 3000;
        plan.leaves.push_back(leaf);
        const Vec3 place{between(-3500, 3500), between(-500, 500), 0};
        const bool flat = dice() % 4 == 0;
        AudioMixer mixer[2];
        uint32_t id[2];
        for (int k = 0; k < 2; ++k) {
            mixer[k].add_asset(asset, encoded);
            mixer[k].set_listener({0, 0, 0}, 0, 0);
            id[k] = mixer[k].play(plan, "cue", "Default", flat ? nullptr : &place, 1.f, 1.f);
        }
        for (int tick = 0; tick < 8; ++tick) {
            const int change = int(dice() % 12);
            const float x = between(0, 1.5f), y = between(.4f, 2.f), dt = pick({0, 1}) ? between(.001f, .07f) : 1.f / 30;
            const Vec3 ear{between(-3000, 3000), 0, 0};
            for (int k = 0; k < 2; ++k) {
                if (change == 0) mixer[k].adjust_volume(id[k], x * .05f, x);
                if (change == 1) mixer[k].modulate(id[k], 0, x, y);
                if (change == 2) mixer[k].modulate(id[k], 0, 1.f, y, x);
                if (change == 3) mixer[k].fade(id[k], x * .1f, 0);
                if (change == 4) mixer[k].set_listener(ear, x, 0);
                mixer_slow = k == 0;
                mixer[k].tick(dt);
            }
            mixer_slow = false;
            for (const bool right : {false, true}) {
                const auto &a = mixer[0].mixed(right), &b = mixer[1].mixed(right);
                CHECK_EQ(a.size(), b.size());
                for (size_t i = 0; i < a.size(); ++i) {
                    other += std::memcmp(&a[i], &b[i], 4) != 0;
                    heard += a[i] != 0;
                }
                compared += a.size();
            }
            other += mixer[0].block() != mixer[1].block() || mixer[0].playing(id[0]) != mixer[1].playing(id[1]);
        }
        looped += leaf.loop_count != 1;
        ended += !mixer[0].playing(id[0]);
    }
    std::printf("  %llu samples compared, %llu not zero, %llu different; %d waves with a loop, %d ended\n",
                (unsigned long long)compared, (unsigned long long)heard, (unsigned long long)other, looped, ended);
    CHECK_EQ(other, 0u);
    CHECK(heard > compared / 10);
}
#endif

TEST(audio_mixer_ima_loop_wrap_reloads_the_earlier_block) {
    // 48 kHz source: step 1, integer cursors. The loop starts at block 1, so a
    // wrap must switch the cached block back from block 2 to block 1.
    std::vector<int16_t> pcm = block_constants({8000, -8000, 0}, 1);
    std::vector<uint8_t> enc;
    CHECK(ima_encode(pcm.data(), 1536, 1, &enc));
    AudioAsset asset = make_asset("P", "loop", 48000, 1, 1536);
    asset.loop_begin = 512;
    asset.loop_length = 512;
    AudioMixer mixer;
    mixer.add_asset(asset, enc);
    int finishes = 0;
    mixer.set_event_sink([&](const AudioMixer::Event& e) {
        if (e.kind == AudioMixer::Event::Kind::Finish && e.leaf < 0) ++finishes;
    });
    AudioPlan plan;
    AudioLeaf leaf = leaf_for(asset);
    leaf.loop_count = 3;
    plan.leaves.push_back(leaf);
    const uint32_t id = mixer.play(plan, "cue", "Default", nullptr, 1.0f, 1.0f);
    mixer.tick(0.06f);
    CHECK(!mixer.playing(id));
    CHECK_EQ(finishes, 1);
    const std::vector<int16_t>& out = mixer.block();
    CHECK(out.size() >= size_t(2049) * 2);
    CHECK(out[size_t(100) * 2] > 0);    // block 0
    CHECK(out[size_t(600) * 2] < 0);    // block 1, first pass
    for (size_t i = 0; i < 512; ++i) {
        CHECK_EQ(int(out[(size_t(512) + i) * 2]), int(out[(size_t(1024) + i) * 2]));
        CHECK_EQ(int(out[(size_t(512) + i) * 2]), int(out[(size_t(1536) + i) * 2]));
    }
    CHECK_EQ(int(out[size_t(2048) * 2]), 0);  // finished loop is silent
}

TEST(audio_mixer_delay_offsets_pcm_without_changing_it) {
    // Delay only postpones the first rendered frame; the cursor, interpolation
    // and gain sequence from that frame on must match an undelayed run.
    const uint32_t frames = 4000;
    std::vector<int16_t> pcm = tone(22050, frames, 1, 300.0, 9000);
    std::vector<uint8_t> enc;
    CHECK(ima_encode(pcm.data(), frames, 1, &enc));
    AudioAsset asset = make_asset("P", "delayed", 22050, 1, frames);
    auto run = [&](double delay, std::vector<int16_t>* captured) {
        AudioMixer mixer;
        mixer.set_output_rate(48000);
        mixer.add_asset(asset, enc);
        mixer.set_capture(true);
        AudioPlan plan;
        AudioLeaf leaf = leaf_for(asset);
        leaf.delay = delay;
        plan.leaves.push_back(leaf);
        CHECK(mixer.play(plan, "cue", "Default", nullptr, 1.0f, 1.0f) != 0);
        for (int i = 0; i < 6; ++i) mixer.tick(0.01f);
        *captured = mixer.captured();
    };
    std::vector<int16_t> delayed, plain;
    run(0.001, &delayed);
    run(0.0, &plain);
    const size_t skip = 48 * 2;  // 0.001 s at 48 kHz, stereo interleaved
    CHECK(delayed.size() > skip);
    CHECK_EQ(int(plain.size()), int(delayed.size()));
    for (size_t i = 0; i < skip; ++i) CHECK_EQ(int(delayed[i]), 0);
    for (size_t i = 0; i + skip < plain.size(); ++i)
        CHECK_EQ(int(delayed[skip + i]), int(plain[i]));
}

TEST(audio_mixer_ima_stereo_and_quad_channel_paths) {
    // Stereo keeps the two channels independent; four channels add the rear
    // pair at 0.7071 into left and right.
    {
        std::vector<int16_t> pcm(512 * 2);
        for (size_t i = 0; i < 512; ++i) {
            pcm[i * 2] = 8000;
            pcm[i * 2 + 1] = -8000;
        }
        std::vector<uint8_t> enc;
        CHECK(ima_encode(pcm.data(), 512, 2, &enc));
        AudioAsset asset = make_asset("P", "stereo", 48000, 2, 512);
        AudioMixer mixer;
        mixer.add_asset(asset, enc);
        AudioPlan plan;
        plan.leaves.push_back(leaf_for(asset));
        CHECK(mixer.play(plan, "cue", "Default", nullptr, 1.0f, 1.0f) != 0);
        mixer.tick(0.05f);
        const std::vector<int16_t>& out = mixer.block();
        CHECK(out.size() >= size_t(512) * 2);
        for (size_t i = 0; i < 512; ++i) {
            CHECK(out[i * 2] > 0);
            CHECK(out[i * 2 + 1] < 0);
        }
    }
    {
        std::vector<int16_t> pcm(512 * 4);
        for (size_t i = 0; i < 512; ++i) {
            pcm[i * 4] = 8000;
            pcm[i * 4 + 1] = -8000;
            pcm[i * 4 + 2] = 4000;
            pcm[i * 4 + 3] = -4000;
        }
        std::vector<uint8_t> enc;
        CHECK(ima_encode(pcm.data(), 512, 4, &enc));
        AudioAsset asset = make_asset("P", "quad", 48000, 4, 512);
        AudioMixer mixer;
        mixer.add_asset(asset, enc);
        AudioPlan plan;
        plan.leaves.push_back(leaf_for(asset));
        CHECK(mixer.play(plan, "cue", "Default", nullptr, 1.0f, 1.0f) != 0);
        mixer.tick(0.05f);
        const std::vector<int16_t>& out = mixer.block();
        CHECK(out.size() >= size_t(512) * 2);
        for (size_t i = 0; i < 480; ++i) {
            CHECK(out[i * 2] > 0);
            CHECK(out[i * 2 + 1] < 0);
        }
    }
}

TEST(audio_mixer_spatial_attenuation_and_pan) {
    const uint32_t frames = 4800;
    std::vector<int16_t> pcm = tone(48000, frames, 1, 200.0, 12000);
    std::vector<uint8_t> enc;
    CHECK(ima_encode(pcm.data(), frames, 1, &enc));
    AudioAsset asset = make_asset("P", "spatial", 48000, 1, frames);
    auto render = [&](int distance_model, const Vec3& source, std::vector<int16_t>* out) {
        AudioMixer mixer;
        mixer.set_output_rate(48000);
        mixer.add_asset(asset, enc);
        mixer.set_listener(Vec3{0, 0, 0}, 0.0f, 0.0f);
        AudioPlan plan;
        AudioLeaf leaf = leaf_for(asset);
        leaf.spatial = true;
        leaf.attenuate = true;
        leaf.radius_min = 100.0f;
        leaf.radius_max = 2000.0f;
        leaf.db_at_max = -20.0f;
        leaf.distance_model = distance_model;
        plan.leaves.push_back(leaf);
        CHECK(mixer.play(plan, "cue", "Ambient", &source, 1.0f, 1.0f) != 0);
        mixer.tick(0.05f);
        *out = mixer.block();
    };
    std::vector<int16_t> near_out, far0, far1, far2;
    render(0, Vec3{-50, 0, 0}, &near_out);
    render(0, Vec3{-1500, 0, 0}, &far0);
    render(1, Vec3{-1500, 0, 0}, &far1);
    render(2, Vec3{-1500, 0, 0}, &far2);
    double nl = 0, nr = 0;
    for (size_t i = 0; i < near_out.size() / 2; ++i) {
        nl += double(near_out[i * 2]) * double(near_out[i * 2]);
        nr += double(near_out[i * 2 + 1]) * double(near_out[i * 2 + 1]);
    }
    nl = std::sqrt(nl);
    nr = std::sqrt(nr);
    CHECK(nl > nr * 2.0);  // source to the left of the listener
    CHECK(rms_of(near_out, 0, near_out.size()) > rms_of(far0, 0, far0.size()) * 2.0);
    CHECK(rms_of(far1, 0, far1.size()) < rms_of(near_out, 0, near_out.size()));
    CHECK(rms_of(far2, 0, far2.size()) < rms_of(near_out, 0, near_out.size()));
    CHECK(rms_of(far0, 0, far0.size()) > 0.0);
    CHECK(rms_of(far1, 0, far1.size()) > 0.0);
    CHECK(rms_of(far2, 0, far2.size()) > 0.0);
}

TEST(audio_mixer_multiblock_channel_major_matches_full_decoder) {
    for (int channels : {1, 2, 4}) {
        const uint32_t frames = 1100;
        auto pcm = tone(48000, frames, channels, 1000, 6000);
        for (size_t i = 0; i < frames; ++i)
            for (int c = 0; c < channels; ++c)
                pcm[i * channels + c] = int16_t(pcm[i * channels + c] + c * 1500);
        std::vector<uint8_t> enc;
        std::vector<int16_t> decoded;
        CHECK(ima_encode(pcm.data(), frames, channels, &enc));
        CHECK(ima_decode(enc.data(), enc.size(), channels, frames, &decoded));
        AudioAsset asset = make_asset("P", "multiblock", 48000, channels, frames);
        AudioMixer mixer;
        mixer.add_asset(asset, enc);
        AudioPlan plan;
        plan.leaves.push_back(leaf_for(asset));
        mixer.play(plan, "cue", "Default", nullptr, 1.0f, 0.5f);
        mixer.tick(0.05f);
        const auto& out = mixer.block();
        // Compare independent full-file decode/resample to runtime block cache,
        // including both block boundaries and the final partial block.
        for (size_t i = 0; i < frames * 2; ++i) {
            const size_t f = i / 2;
            const float frac = (i & 1) ? 0.5f : 0.0f;
            auto sample = [&](int c) {
                const float x = float(decoded[f * channels + c]) / 32768.0f;
                const float y = f + 1 < frames ? float(decoded[(f+1) * channels + c]) / 32768.0f : 0.0f;
                return x + (y-x)*frac;
            };
            float l = sample(0), r = sample(channels >= 2 ? 1 : 0);
            if (channels == 4) { l += 0.7071f * sample(2); r += 0.7071f * sample(3); }
            const float gain = std::sin(float(kPi)*0.25f);
            CHECK_NEAR(out[i*2], audio_float_to_s16(l*gain), 1);
            CHECK_NEAR(out[i*2+1], audio_float_to_s16(r*gain), 1);
        }
    }
}

TEST(audio_vita_conversion_tone_bytes_ring_wrap_and_partial_grain) {
    // 1 kHz quarter-cycle oracle, LE s16. Both channels, peak 8192.
    const uint8_t expected[] = {0,0,0,0, 45,4,45,4, 72,8,72,8};
    std::vector<int16_t> tone_pcm(2400*2);
    audio_test_tone(tone_pcm.data(), 2400, 0);
    CHECK(std::memcmp(audio_pcm16le(tone_pcm.data(), 3*2).data(), expected, sizeof expected) == 0);
    std::vector<int16_t> split_pcm(2400*2);
    audio_test_tone(split_pcm.data(), 1024, 0);
    audio_test_tone(split_pcm.data()+2048, 1376, 1024);
    CHECK(split_pcm == tone_pcm);
    CHECK_EQ(tone_pcm[12*2], 8192);
    CHECK_EQ(tone_pcm[36*2], -8192);
    CHECK_EQ(audio_float_to_s16(2.0f), 32767);
    CHECK_EQ(audio_float_to_s16(-2.0f), -32767);
    AudioRing<2048> ring;
    int16_t grain[2048];
    CHECK_EQ(ring.push(tone_pcm.data(), 1600), size_t(1600));
    CHECK_EQ(ring.pop(grain, 1024), size_t(1024));
    CHECK(std::memcmp(grain, tone_pcm.data(), sizeof grain) == 0);
    CHECK_EQ(ring.push(tone_pcm.data()+3200, 800), size_t(800));
    CHECK_EQ(ring.pop(grain, 1024), size_t(1024));
    CHECK(std::memcmp(grain, tone_pcm.data()+2048, sizeof grain) == 0);
    size_t padded = 0;
    CHECK_EQ(ring.pop(grain, 1024, &padded), size_t(352));
    CHECK_EQ(padded, size_t(672));
    CHECK(std::memcmp(grain, tone_pcm.data()+4096, 352*4) == 0);
    for (size_t i = 352*2; i < 2048; ++i) CHECK_EQ(grain[i], 0);
}

TEST(audio_mixer_fractional_pitch_has_no_ima_boundary_dip) {
    auto pcm = block_constants({8000, 8000, 8000}, 1);
    std::vector<uint8_t> enc;
    CHECK(ima_encode(pcm.data(), 1536, 1, &enc));
    AudioAsset asset = make_asset("P", "constant", 48000, 1, 1536);
    AudioMixer mixer;
    mixer.add_asset(asset, enc);
    AudioPlan plan;
    plan.leaves.push_back(leaf_for(asset));
    mixer.play(plan, "cue", "Default", nullptr, 1.0f, 0.5f);
    mixer.tick(0.06f);
    const auto& out = mixer.block();
    CHECK_EQ(out[1022*2], out[1023*2]);
    CHECK_EQ(out[1023*2], out[1024*2]);
    CHECK_EQ(out[2046*2], out[2047*2]);
    CHECK_EQ(out[2047*2], out[2048*2]);
}

TEST(audio_plan_applies_cue_wave_and_modulator_gains_once) {
    auto a = make_asset("P", "gain", 48000, 1, 512);
    std::map<std::string, AudioAsset> assets{{a.key(), a}};
    auto mod = node("SoundNodeModulator");
    mod.volume_min = mod.volume_max = 0.5f;
    mod.pitch_min = mod.pitch_max = 0.8f;
    mod.children = {1};
    auto wave = node("SoundNodeWave");
    wave.wave_package = "P"; wave.wave_object = "gain";
    wave.wave_volume = 0.75f; wave.wave_pitch = 1.25f;
    auto cue = cue_with({mod, wave});
    cue.volume_multiplier = 0.45f; cue.pitch_multiplier = 1.1f;
    AudioRandom rng;
    AudioPlan plan;
    CHECK(audio_plan_build(cue, lookup_of(assets), &rng, nullptr, &plan, nullptr));
    CHECK_EQ(plan.leaves.size(), size_t(1));
    CHECK_NEAR(plan.leaves[0].volume, 0.45f * 0.5f * 0.75f, 1e-6f);
    CHECK_NEAR(plan.leaves[0].pitch, 1.1f * 0.8f * 1.25f, 1e-6f);
}

TEST(audio_linear_attenuation_matches_authored_range_without_db_floor) {
    auto pcm = block_constants({8000}, 1);
    std::vector<uint8_t> encoded;
    CHECK(ima_encode(pcm.data(), 512, 1, &encoded));
    const auto asset = make_asset("P", "attenuation", 48000, 1, 512);
    auto render = [&](float distance, float inner, float outer, int curve) {
        AudioMixer mixer;
        mixer.add_asset(asset, encoded);
        mixer.set_listener(Vec3{0,0,0}, 0, 0);
        auto leaf = leaf_for(asset);
        leaf.spatial = false; leaf.radius_min = inner; leaf.radius_max = outer;
        leaf.db_at_max = -60; leaf.distance_model = curve;
        AudioPlan plan; plan.leaves.push_back(leaf);
        const Vec3 source{distance,0,0};
        mixer.play(plan,"cue","Default",&source,1,1);
        mixer.tick(0.005f);
        return mixer.block()[0];
    };
    const auto near = render(50,100,200,0);
    CHECK_NEAR(render(150,100,200,0), near*0.5, 1);
    CHECK_EQ(render(200,100,200,0), 0);
    CHECK_EQ(render(1000,100,200,0), 0);
    CHECK_EQ(render(99,100,100,0), near);
    CHECK_EQ(render(100,100,100,0), 0);
    // dBAtMax belongs to NaturalSound, not the linear curve.
    CHECK_NEAR(render(150,100,200,4), near*std::pow(10.,-30./20.), 1);
    CHECK_NEAR(render(150,100,200,1), near*std::log(0.75)/std::log(0.5), 1);
    CHECK_NEAR(render(150,100,200,2), near*(0.02*2/0.75), 1);
}

TEST(audio_capture_reads_active_byte_algorithm_not_deprecated_model) {
    Class cue_class, node_class;
    cue_class.name = names().make("SoundCue");
    node_class.name = names().make("SoundNodeAttenuation");
    Property first, active, deprecated;
    first.name = names().make("FirstNode"); first.pk = PropKind::Object;
    active.name = names().make("DistanceAlgorithm"); active.pk = PropKind::Byte; active.offset = 0;
    deprecated.name = names().make("DistanceModel"); deprecated.pk = PropKind::Byte; deprecated.offset = 1;
    cue_class.own_props = {&first}; node_class.own_props = {&active, &deprecated};
    uint8_t values[2] = {2,4};
    Object node_object; node_object.cls = &node_class; node_object.props = values;
    Object* root = &node_object;
    Object cue_object; cue_object.cls = &cue_class; cue_object.props = reinterpret_cast<uint8_t*>(&root);
    AudioCueInfo captured;
    CHECK(audio_capture_cue(&cue_object,&captured));
    CHECK_EQ(captured.nodes.size(),size_t(1));
    if (captured.nodes.empty()) return;
    CHECK_EQ(captured.nodes[0].distance_algorithm,2);
    CHECK_EQ(captured.nodes[0].distance_model,2);
}

TEST(audio_component_2d_suppression_differs_from_nonspatial_node) {
    AudioPlan located;
    AudioLeaf leaf; leaf.spatial = false; leaf.attenuate = true;
    located.leaves.push_back(leaf);
    audio_plan_allow_spatialization(&located, true);
    CHECK(!located.leaves[0].spatial);
    CHECK(located.leaves[0].attenuate); // local 2D bed may still have a range
    audio_plan_allow_spatialization(&located, false);
    CHECK(!located.leaves[0].spatial);
    CHECK(!located.leaves[0].attenuate); // no-target/component-level 2D request
    auto pcm = block_constants({8000},1);
    std::vector<uint8_t> encoded;
    CHECK(ima_encode(pcm.data(),512,1,&encoded));
    const auto asset = make_asset("P","2d",48000,1,512);
    auto render = [&](bool component_allows_spatialization) {
        AudioMixer mixer; mixer.add_asset(asset,encoded);
        mixer.set_listener(Vec3{0,0,0},0,0);
        auto l = leaf_for(asset); l.spatial = false; l.radius_min = 50; l.radius_max = 1500;
        AudioPlan plan; plan.leaves.push_back(l);
        audio_plan_allow_spatialization(&plan,component_allows_spatialization);
        const Vec3 source{300000,0,0};
        mixer.play(plan,"cue","Default",&source,1,1);
        mixer.tick(0.005f);
        return mixer.block()[0];
    };
    CHECK_EQ(render(true),0);  // non-panned, located sound remains out of range
    CHECK(render(false)>5000); // explicit component-level 2D suppression is audible
}

TEST(audio_tick_commands_match_legacy_pcm_and_events) {
    constexpr uint32_t frames = 8003;
    const auto pcm = tone(44100, frames, 1, 242.0, 9000);
    std::vector<uint8_t> encoded;
    CHECK(ima_encode(pcm.data(), frames, 1, &encoded));
    auto asset = make_asset("P", "clock", 44100, 1, frames);
    asset.loop_begin = 131;
    asset.loop_length = 7003;

    struct Run {
        std::vector<int16_t> pcm;
        std::vector<std::string> events;
    };
    auto run = [&](int mode) {
        Run result;
        std::atomic<bool> release_output{false};
        AudioMixer mixer;
        int tick = 0;
        const auto game = std::this_thread::get_id();
        mixer.set_max_voices(3);
        mixer.add_asset(asset, encoded);
        mixer.set_event_sink([&](const AudioMixer::Event& event) {
            CHECK(std::this_thread::get_id() == game);
            result.events.push_back(std::to_string(tick) + "/" +
                std::to_string(int(event.kind)) + "/" + std::to_string(event.instance) + "/" +
                std::to_string(event.leaf) + "/" + std::to_string(event.duration));
        });
        if (mode == 0) CHECK(mixer.configure_output(false, {}));
        if (mode == 1 && !mixer.configure_output(true, [&](const int16_t*, size_t) {
                while (!release_output.load())
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
            })) {
            CHECK(false);
            return result;
        }
        mixer.set_capture(true);
        AudioPlan plan;
        auto leaf = leaf_for(asset);
        leaf.loop_count = 3;
        leaf.delay = 0.029;
        leaf.pitch = 1.13f;
        plan.leaves.push_back(leaf);
        leaf.loop_count = 1;
        leaf.delay = 0.084;
        leaf.pitch = 0.99f;
        plan.leaves.push_back(leaf);
        const Vec3 position{10, 0, 0};

        const auto stolen = mixer.play(plan, "stolen", "Default", &position);
        const auto natural = mixer.play(plan, "natural", "Default", &position);
        const auto faded = mixer.play(plan, "faded", "Default", nullptr);
        for (; tick < 93; ++tick) {
            if (tick == 1) {
                mixer.play(plan, "last", "Default", &position);
                CHECK(!mixer.playing(stolen));
            }
            if (tick == 3) mixer.adjust_volume(faded, 0.021f, 0.25f);
            if (tick == 5) mixer.fade(faded, 0.075f, 0);
            if (tick == 60) {
                // In threaded mode output is still parked on its first packet.
                CHECK(!mixer.playing(natural));
                CHECK(!mixer.playing(faded));
                release_output.store(true);
            }
            mixer.set_listener({0, 2, 0}, float(tick) / 10.0f, 0);
            mixer.tick(tick % 5 == 0 ? 1.f / 60.f : 1.f / 120.f);
        }
        CHECK(!mixer.playing(natural));
        CHECK(!mixer.playing(faded));
        mixer.flush_output();
        result.pcm = mixer.captured();
        return result;
    };

    const auto legacy = run(-1);
    for (int mode : {0, 1}) {
        const auto actual = run(mode);
        CHECK(actual.events == legacy.events);
        CHECK(actual.pcm == legacy.pcm);
    }
}

TEST(audio_thread_preroll_covers_stalled_game_ticks) {
    AudioRing<kAudioOutputRingFrames> ring;
    AudioMixer mixer;
    const auto game = std::this_thread::get_id();
    bool output_on_worker = false;
    CHECK(mixer.configure_output(true, [&](const int16_t* pcm, size_t frames) {
        output_on_worker = std::this_thread::get_id() != game;
        ring.push(pcm, frames);
    }));

    constexpr size_t grain = kAudioOutputGrainFrames;
    constexpr size_t prefill = kAudioThreadPrerollFrames;
    const float tick_dt = std::nextafter(float(grain) / 48000.f, 1.0f);
    int16_t pcm[grain * 2];
    for (size_t i = 0; i < prefill / grain; ++i) mixer.tick(tick_dt);
    mixer.flush_output();
    CHECK(output_on_worker);
    CHECK(ring.queued_frames() >= prefill);

    // Advance a simulated 48 kHz device by 6 grains (128 ms) during each
    // game-thread stall. Game ticks then catch up until the next stall.
    for (int stall = 0; stall < 12; ++stall) {
        for (int i = 0; i < 6; ++i) {
            CHECK_EQ(ring.pop(pcm, grain), grain);
        }
        for (int i = 0; i < 6; ++i) mixer.tick(tick_dt);
        mixer.flush_output();
        CHECK(ring.queued_frames() >= prefill);
    }
    mixer.shutdown_output();
    CHECK_EQ(ring.stats().underrun_grains, uint64_t(0));
    CHECK_EQ(ring.stats().dropped_frames, uint64_t(0));
}

TEST(audio_pause_keeps_menu_pcm_and_freezes_gameplay_in_both_mixers) {
    constexpr int rate = 32768;
    constexpr float block = 1.f / 64;
    const auto pcm = block_constants({12000, 12000}, 1);
    const auto asset = make_asset("P", "pause", rate, 1, uint32_t(pcm.size()));
    std::vector<uint8_t> encoded;
    CHECK(ima_encode(pcm.data(), asset.frames, 1, &encoded));
    AudioPlan plan;
    plan.leaves.push_back(leaf_for(asset));
    for (bool threaded : {false, true}) {
        AudioMixer mixer;
        std::vector<int16_t> output;
        mixer.set_output_rate(rate);
        mixer.set_max_voices(1);
        mixer.add_asset(asset, encoded);
        if (threaded) {
            CHECK(mixer.configure_output(true, [&](const int16_t* samples, size_t frames) {
                output.insert(output.end(), samples, samples + frames * 2);
            }));
        } else {
            mixer.set_capture(true);
        }
        const auto game = mixer.play(plan, "game", "", nullptr);
        mixer.tick(block);
        const auto ui = mixer.play(plan, "menu", "", nullptr, .25f, 1.f, true);
        for (int i = 0; i < 3; ++i) mixer.tick(block, true);
        CHECK(mixer.playing(game));
        CHECK(!mixer.playing(ui));
        mixer.tick(block);
        mixer.tick(block);
        CHECK(!mixer.playing(game));
        mixer.flush_output();
        const auto& samples = threaded ? output : mixer.captured();
        constexpr size_t stereo_block = 1024;
        CHECK_EQ(samples.size(), size_t(6 * stereo_block));
        if (samples.size() == 6 * stereo_block) {
            CHECK(samples[0] > 0);
            CHECK(samples[stereo_block] > 0);
            CHECK(samples[stereo_block] < samples[0]);
            CHECK_EQ(samples[3 * stereo_block], 0);
            CHECK_EQ(samples[4 * stereo_block], samples[0]);
        }
    }
}

TEST(audio_runtime_mono_ima_equal_power_pan_exact_samples) {
    auto asset = make_asset("Test", "Pan", 24000, 1, 512);
    std::vector<int16_t> pcm(512, 16384);
    std::vector<uint8_t> encoded;
    CHECK(ima_encode(pcm.data(), pcm.size(), 1, &encoded));
    for (int side : {-1, 0, 1}) {
        AudioMixer mixer;
        mixer.add_asset(asset, encoded);
        mixer.set_listener({}, 0, 0);
        AudioPlan plan;
        auto leaf = leaf_for(asset);
        leaf.spatial = true;
        leaf.attenuate = false;
        plan.leaves.push_back(leaf);
        Vec3 position{float(side), 0, 0};
        CHECK(mixer.play(plan, "cue", "Default", &position));
        mixer.tick(.01f);
        const float angle = (1.f + .8f * side) * float(kPi) * .25f;
        CHECK_EQ(mixer.block()[0], audio_float_to_s16(.5f * std::cos(angle)));
        CHECK_EQ(mixer.block()[1], audio_float_to_s16(.5f * std::sin(angle)));
    }
}

TEST(audio_runtime_held_output_keeps_its_ticks_and_loses_none) {
    // How the held output is let go: by the game, by a flush, or because nobody did for half a queue.
    for (const int way : {0, 1, 2}) {
        std::atomic<uint32_t> heard{0}, asked{0};
        AudioMixer mixer;
        CHECK(mixer.configure_output(true, {}));
        mixer.set_output_sink([&](const int16_t*, size_t frames) { heard += uint32_t(frames); },
                              [&](uint32_t frames, uint32_t) { return frames ? 0u : (++asked, 0u); });
        mixer.hold_output(true);
        mixer.tick(1.f/30);
        mixer.tick(1.f/30);
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        CHECK_EQ(heard.load(), 0u);
        CHECK_EQ(asked.load(), 0u);  // nor does it fill the silence by itself
        int ticks = 2;
        if (way == 0) mixer.hold_output(false);
        if (way == 1) mixer.flush_output();
        if (way == 2) for (; ticks < 40; ++ticks) mixer.tick(1.f/30);
        const auto start = std::chrono::steady_clock::now();
        const uint32_t least = way == 2 ? 1600 : 3200;
        while (heard < least && std::chrono::steady_clock::now() - start < std::chrono::seconds(20))
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        CHECK(heard >= least);
        mixer.flush_output();
        CHECK_EQ(heard.load(), uint32_t(ticks) * 1600);
        mixer.shutdown_output();
    }
}

TEST(audio_runtime_reserve_is_told_of_the_ticks_that_wait) {
    AudioMixer mixer;
    std::vector<uint32_t> waiting;  // mixer thread, read after the flush
    CHECK(mixer.configure_output(true, {}));
    mixer.set_output_sink([](const int16_t*, size_t) {}, [&](uint32_t frames, uint32_t later) {
        if (frames) waiting.push_back(later);
        return 0u;
    });
    mixer.hold_output(true);
    for (int i = 0; i < 5; ++i) mixer.tick(1.f/30);
    mixer.flush_output();
    const std::vector<uint32_t> all{6400, 4800, 3200, 1600, 0};
    CHECK(waiting == all);
    mixer.shutdown_output();
}

TEST(audio_runtime_live_reserve_repeated_50ms_frames) {
    // Replay advances at 30 Hz even if every other presentation takes 50 ms.
    for (bool compensate : {false, true}) {
        AudioRing<kAudioOutputRingFrames> ring;
        AudioMixer mixer;
        CHECK(mixer.configure_output(true, {}));
        mixer.set_output_sink([&](const int16_t* data, size_t frames) {
            ring.push(data, frames);
        }, [&](uint32_t frames, uint32_t) {
            return compensate && ring.stats().consumed_frames
                ? audio_reserve_frames(ring.queued_frames(), frames) : 0u;
        });
        int16_t grain[kAudioOutputGrainFrames*2];
        uint32_t elapsed = 0;
        bool playing = false;
        for (int i = 0; i < 900; ++i) {
            if (playing) {
                elapsed += i % 2 ? 2400 : 1600;
                while (elapsed >= kAudioOutputGrainFrames) {
                    ring.pop(grain, kAudioOutputGrainFrames);
                    elapsed -= kAudioOutputGrainFrames;
                }
            }
            mixer.tick(1.f/30);
            mixer.flush_output();
            if (ring.queued_frames() >= kAudioThreadPrerollFrames) playing = true;
        }
        CHECK_EQ(mixer.stats().frames, 1440000u);
        CHECK_EQ(ring.stats().dropped_frames, 0u);
        CHECK((ring.stats().underrun_grains == 0) == compensate);
        mixer.shutdown_output();
    }
}

TEST(audio_runtime_idle_refill_advances_only_renderer_and_flush_quiesces) {
    AudioMixer mixer;
    std::atomic<size_t> emitted{0}, nonzero{0};
    CHECK(mixer.configure_output(true, {}));
    mixer.set_output_sink([&](const int16_t* block, size_t frames) {
        if (block[0]) ++nonzero;
        emitted += frames;
    }, [&](uint32_t frames, uint32_t) {
        return frames ? 0u : audio_reserve_frames(emitted.load(), 0);
    });
    auto asset = make_asset("Test", "Loop", 48000, 1, 512);
    std::vector<uint8_t> bytes;
    const std::vector<int16_t> pcm(512, 12000);
    CHECK(ima_encode(pcm.data(), pcm.size(), 1, &bytes));
    mixer.add_asset(asset, std::move(bytes));
    AudioPlan plan;
    plan.leaves.push_back(leaf_for(asset));
    plan.leaves[0].loop_count = 0;
    CHECK(mixer.play(plan, "cue", "Default", nullptr));
    mixer.tick(1.f/30);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (emitted < 4096 && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    mixer.flush_output();
    CHECK_EQ(emitted.load(), 1600u + 3u*1024);
    CHECK_EQ(nonzero.load(), 4u);
    CHECK_EQ(mixer.stats().frames, 1600u);
    emitted = 0;
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    CHECK_EQ(emitted.load(), 0u);
    mixer.tick(1.f/30, true);
    mixer.flush_output();
    CHECK_EQ(nonzero.load(), 4u);
    CHECK_EQ(mixer.stats().frames, 3200u);
    mixer.shutdown_output();
}

TEST(audio_runtime_mono_24khz_ima_interpolates_across_blocks_and_repeats_loop) {
    const auto pcm = block_constants({12000, -8000, 4000}, 1);
    auto asset = make_asset("Test", "Loop", 24000, 1, 1536);
    asset.loop_begin = 512;
    asset.loop_length = 1024;
    std::vector<uint8_t> bytes;
    CHECK(ima_encode(pcm.data(), asset.frames, 1, &bytes));
    AudioMixer mixer;
    mixer.add_asset(asset, std::move(bytes));
    AudioPlan plan;
    plan.leaves.push_back(leaf_for(asset));
    plan.leaves[0].loop_count = 2;
    const auto id = mixer.play(plan, "loop", "Default", nullptr);
    CHECK(id != 0);
    mixer.tick(.11f);
    CHECK(!mixer.playing(id));
    const auto& out = mixer.block();
    CHECK(out.size() >= 5121 * 2);
    if (out.size() < 5121 * 2) return;
    for (int channel : {0, 1}) {
        auto expected = [&](int sample) {
            const float angle = float(kPi) * .25f;
            return audio_float_to_s16((sample / 32768.f) * (channel ? std::sin(angle) : std::cos(angle)));
        };
        CHECK_EQ(out[2 * 1023 + channel], expected(2000));
        CHECK_EQ(out[2 * 1024 + channel], expected(-8000));
        CHECK_EQ(out[2 * 2047 + channel], expected(-2000));
        CHECK_EQ(out[2 * 2048 + channel], expected(4000));
        CHECK_EQ(out[2 * 5120 + channel], 0);
    }
    CHECK(std::equal(out.begin() + 2 * 1024, out.begin() + 2 * 3072, out.begin() + 2 * 3072));
}

// UEngine::Init (0x00b101ad, 0x00b101c1) seeds the random numbers from the performance counter of the PC.
TEST(audio_and_script_draw_other_numbers_at_each_start_of_the_game) {
    const auto start = [](uint32_t counter) {
        core_start_random(counter);
        std::vector<uint32_t> out;
        for (int i = 0; i < 4; ++i) out.push_back(core_natives_crt_rand()), out.push_back(core_natives_random_draw());
        for (int level = 0; level < 2; ++level) out.push_back(AudioRuntimeOptions{}.seed);
        return out;
    };
    const auto fixed = AudioRuntimeOptions{}.seed;
    CHECK_EQ(fixed, AudioRuntimeOptions{}.seed);  // tests and routes: every level the same
    const auto a = start(1000), b = start(1001);
    CHECK(start(1000) == a);
    for (size_t i = 1; i < a.size(); ++i) CHECK(a[i] != b[i]);
    CHECK(a[8] != a[9]);  // two levels of one start
    AudioRuntimeOptions::start_seed.reset();
    core_natives_seed(0x12345678u);
}
