// Waves that are read while they play: the same samples as from memory, and a
// game clock that never waits for the card.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "core/audio_runtime.h"
#include "core/linker.h"
#include "core/world.h"
#include "read_progress.h"
#include "temp_dir.h"
#include "test.h"

using namespace amr;

namespace {
// ME_SOUND_INLINE=1 runs every case with the trial switch.
[[maybe_unused]] const bool inline_reads = sound_inline = std::getenv("ME_SOUND_INLINE") != nullptr;

struct Wave {
    AudioAsset asset;
    std::vector<uint8_t> bytes;
};

Wave make_wave(const std::string& name, uint32_t frames, int channels, uint32_t loop_begin = 0, uint32_t loop_length = 0) {
    std::vector<int16_t> pcm(size_t(frames) * channels);
    for (uint32_t i = 0; i < frames; ++i)
        for (int c = 0; c < channels; ++c)
            pcm[size_t(i) * channels + c] = int16_t(9000 * std::sin(i * (.011 + .004 * c)) + 4000 * std::sin(i * .00037));
    Wave w;
    CHECK(ima_encode(pcm.data(), frames, channels, &w.bytes));
    w.asset = {"Test", name, "ima", {}, "music", 48000, channels, frames, uint32_t(w.bytes.size()), loop_begin, loop_length};
    return w;
}

std::shared_ptr<AudioBank> make_bank(const std::string& path, std::vector<Wave>& waves) {
    std::vector<AudioAsset> rows;
    std::vector<uint8_t> data;
    std::vector<AudioCueInfo> cues;
    for (auto& w : waves) {
        w.asset.offset = uint32_t(data.size());
        data.insert(data.end(), w.bytes.begin(), w.bytes.end());
        AudioCueInfo cue;
        cue.package = "Test";
        cue.path = "Cue" + w.asset.object;
        cue.waves = {int(rows.size())};
        cues.push_back(cue);
        rows.push_back(w.asset);
    }
    CHECK(audio_write_bank(path, rows, cues, data));
    std::string error;
    auto bank = AudioBank::open(path, error);
    CHECK(bank && error.empty());
    return bank;
}

AudioPlan plan_of(const Wave& w, uint32_t loops, float pitch) {
    AudioPlan plan;
    auto& leaf = plan.leaves.emplace_back();
    leaf.asset_key = w.asset.key();
    leaf.loop_count = loops;
    leaf.pitch = pitch;
    leaf.spatial = leaf.attenuate = false;
    return plan;
}

struct Events {
    std::vector<std::pair<int, int>> rows;  // tick, kind
    int tick = 0;
    void listen(AudioMixer& mixer) {
        mixer.set_event_sink([this](const AudioMixer::Event& e) { rows.push_back({tick, int(e.kind)}); });
    }
};
}  // namespace

// The song at the end of Mirror's Edge: 440 s in stereo, 19.7 MB.
TEST(audio_stream_plays_a_song_longer_than_the_room_for_sounds) {
    amrtest::TempDir dir("audio-song-XXXXXX");
    constexpr uint32_t frames = 19441928, blocks = (frames + 511) / 512;
    std::vector<Wave> waves{make_wave("Song", 512 * 700, 2)};
    auto& song = waves[0];
    // A block stands alone, so the song repeats those of a short wave, channel by channel.
    const auto part = std::move(song.bytes);
    song.bytes.clear();
    for (uint32_t c = 0; c < 2; ++c)
        for (uint32_t i = 0; i < blocks; ++i) {
            const auto from = part.begin() + (c * 700 + i % 700) * 260;
            song.bytes.insert(song.bytes.end(), from, from + 260);
        }
    song.asset.sample_rate = 44100;
    song.asset.frames = frames;
    song.asset.bytes = uint32_t(song.bytes.size());
    CHECK_EQ(song.asset.bytes, 19745960u);
    CHECK(song.asset.bytes > AudioFeed::kMaxBytes);
    const auto path = dir.path + "/audio.vap";
    auto bank = make_bank(path, waves);
    if (!bank) return;
    std::vector<int16_t> sound[2];
    for (int streamed = 0; streamed < 2; ++streamed) {
        AudioMixer mixer;
        mixer.set_bank(bank);
        CHECK(mixer.configure_output(true, {}));
        mixer.set_capture(true);
        if (streamed) {
            CHECK(mixer.start_feed(true));
            AudioAsset asset;
            CHECK(bank->find(song.asset.key(), &asset));
            asset.head = AudioStream::head_bytes(asset);
            CHECK(AudioStream::streams(asset));
            bool warm = true;
            const auto wave = mixer.feed()->take(asset, warm);
            mixer.add_asset(asset, wave, asset.resident());
            CHECK(mixer.play(plan_of(song, 1, 1.f), "Cue", "Music", nullptr) != 0);
            for (int i = 0; i < 600; ++i) mixer.tick(1.f / 30);
            mixer.flush_output();
            // 20 s later: one chunk with the wave, and nothing of the rest.
            CHECK_EQ(mixer.encoded_bytes(), 2u * 64 * 260);
            CHECK(wave->bytes.size() == 2 * 64 * 260 && wave->whole.empty());
            CHECK_EQ(mixer.feed()->failures(), 0u);
        } else {
            mixer.add_asset(song.asset, song.bytes);
            CHECK(mixer.play(plan_of(song, 1, 1.f), "Cue", "Music", nullptr) != 0);
            for (int i = 0; i < 600; ++i) mixer.tick(1.f / 30);
            mixer.flush_output();
        }
        sound[streamed] = mixer.captured();
        mixer.shutdown_output();
    }
    CHECK_EQ(sound[0].size(), size_t(600) * 1600 * 2);
    CHECK(sound[0] == sound[1]);
    CHECK(std::any_of(sound[0].end() - 3200, sound[0].end(), [](int16_t s) { return s != 0; }));
    // The end of the song comes from its place in the file, channel by channel.
    AudioAsset asset;
    CHECK(bank->find(song.asset.key(), &asset));
    const uint32_t last = (blocks - 1) / 64, first = last * 64, count = blocks - first;
    std::vector<uint8_t> chunk(2 * 64 * 260);
    CHECK(bank->read_chunk(asset, last, chunk.data()));
    for (uint32_t c = 0; c < 2; ++c)
        CHECK(std::equal(chunk.begin() + c * 64 * 260, chunk.begin() + (c * 64 + count) * 260,
                         song.bytes.begin() + (size_t(c) * blocks + first) * 260));
    // With a loop too short for the ring it would sit whole in memory: refused.
    std::string error;
    auto row = song.asset;
    row.loop_length = 512 * 70;
    CHECK(audio_write_bank(path, {row}, {}, song.bytes));
    CHECK(!AudioBank::open(path, error) && !error.empty());
    // So is a wave over 32 MiB.
    row.loop_length = 0;
    row.channels = 1;
    row.bytes = (32 << 20) / 260 * 260 + 260;
    row.frames = row.bytes / 260 * 512;
    song.bytes.resize(row.bytes);
    CHECK(audio_write_bank(path, {row}, {}, song.bytes));
    CHECK(!AudioBank::open(path, error) && !error.empty());
}

TEST(audio_stream_plays_the_samples_of_a_wave_in_memory) {
    amrtest::TempDir dir("audio-stream-XXXXXX");
    std::vector<Wave> waves{make_wave("Once", 512 * 700 + 77, 1), make_wave("Loop", 512 * 900 + 300, 2, 512 * 70 + 5, 512 * 64 * 10),
                            make_wave("Whole", 512 * 640, 2), make_wave("Short", 5000, 1),
                            make_wave("Middle", 512 * 290 + 9, 2), make_wave("ShortLoop", 512 * 700, 1, 512 * 3 + 9, 512 * 70)};
    auto bank = make_bank(dir.path + "/audio.vap", waves);
    if (!bank) return;
    CHECK(AudioStream::head_bytes(waves[0].asset) == 64 * 260 && AudioStream::head_bytes(waves[1].asset) == 2 * 64 * 260);
    CHECK_EQ(AudioStream::head_bytes(waves[3].asset), 0u);
    for (size_t i = 0; i < waves.size(); ++i) {
        AudioAsset asset = waves[i].asset;
        asset.head = AudioStream::head_bytes(asset);
        CHECK_EQ(AudioStream::streams(asset), i < 3);
        CHECK_EQ(asset.head != 0, i != 3);
    }
    struct Case { int wave; uint32_t loops; float pitch; int ticks; };
    for (const auto& c : {Case{0, 1, 1.f, 240}, Case{1, 0, 1.f, 900}, Case{1, 3, 1.31f, 700}, Case{2, 0, .8f, 700}, Case{3, 1, 1.f, 8},
                          Case{4, 1, 1.f, 100}, Case{4, 4, 1.13f, 360}, Case{5, 0, .9f, 400}}) {
        std::vector<int16_t> sound[3];
        Events events[3];
        for (int streamed = 0; streamed < 3; ++streamed) {
            AudioMixer mixer;
            mixer.set_bank(bank);
            mixer.set_capture(true);
            CHECK(mixer.configure_output(true, {}));
            mixer.set_capture(true);
            events[streamed].listen(mixer);
            const auto& w = waves[c.wave];
            if (streamed) {
                CHECK(mixer.start_feed(true));
                AudioAsset asset;
                CHECK(bank->find(w.asset.key(), &asset));
                asset.head = AudioStream::head_bytes(asset);
                // A long wave always has a ring. The rest of a shorter one is read whole, or has a ring in a loop that draws again.
                const bool whole = streamed == 1 && asset.head && !AudioStream::streams(asset);
                const size_t held = whole ? asset.bytes : asset.resident();
                bool warm = true;
                mixer.add_asset(asset, mixer.feed()->take(asset, warm, nullptr, whole), held);
                CHECK(!warm);
                CHECK_EQ(mixer.encoded_bytes(), held);
            } else {
                mixer.add_asset(w.asset, w.bytes);
            }
            CHECK(mixer.play(plan_of(w, c.loops, c.pitch), "Cue", "Music", nullptr) != 0);
            for (int i = 0; i < c.ticks; ++i) {
                events[streamed].tick = i;
                mixer.tick(1.f / 30);
            }
            mixer.flush_output();
            sound[streamed] = mixer.captured();
            CHECK_EQ(mixer.stats().late_frames, 0u);
            if (streamed) CHECK_EQ(mixer.feed()->failures(), 0u);
            mixer.shutdown_output();
        }
        CHECK_EQ(sound[0].size(), size_t(c.ticks) * 1600 * 2);
        CHECK(sound[0] == sound[1] && sound[0] == sound[2]);
        CHECK(events[0].rows == events[1].rows && events[0].rows == events[2].rows);
    }
}

// The card does not answer for three ticks. The game's events come at the same
// ticks as with the wave in memory. The sound starts late, and whole.
TEST(audio_stream_late_voice_keeps_the_game_clock_and_its_end) {
    amrtest::TempDir dir("audio-late-XXXXXX");
    std::vector<Wave> waves{make_wave("Long", 512 * 700, 1), make_wave("Short", 5000, 1)};
    auto bank = make_bank(dir.path + "/audio.vap", waves);
    if (!bank) return;
    for (const auto& w : waves) {
        const int ticks = w.asset.frames / 1600 + 12;
        std::vector<int16_t> sound[2];
        Events events[2];
        for (int late = 0; late < 2; ++late) {
            AudioMixer mixer;
            mixer.set_bank(bank);
            CHECK(mixer.configure_output(true, {}));
            mixer.set_capture(true);
            events[late].listen(mixer);
            AudioAsset asset = w.asset;
            auto wave = std::make_shared<AudioWave>(w.bytes);
            if (late) {
                CHECK(mixer.start_feed(false));
                CHECK(bank->find(w.asset.key(), &asset));
                asset.head = AudioStream::head_bytes(asset);
                mixer.feed()->pause(true);
                bool warm = true;
                wave = mixer.feed()->take(asset, warm);
            }
            mixer.add_asset(asset, wave, asset.resident());
            CHECK(mixer.play(plan_of(w, 1, 1.f), "Cue", "Music", nullptr) != 0);
            for (int i = 0; i < ticks; ++i) {
                if (late && i == 3) {
                    mixer.flush_output();
                    mixer.feed()->pause(false);
                    CHECK(amrtest::wait_for_reads([&] { return wave->state.load() != AudioWave::State::Pending; }));
                }
                events[late].tick = i;
                mixer.tick(1.f / 30);
                // Give the read-ahead its time. A real tick lasts 33 ms.
                if (late) mixer.flush_output();
                if (late && asset.head) std::this_thread::sleep_for(std::chrono::microseconds(300));
            }
            mixer.flush_output();
            sound[late] = mixer.captured();
            const auto told = mixer.take_late();
            CHECK_EQ(told.size(), size_t(late));
            if (late && !told.empty()) {
                CHECK(told[0].start && told[0].wave == w.asset.key());
                CHECK_EQ(told[0].frames, 4800u);
                CHECK_EQ(mixer.stats().late_frames, 4800u);
                CHECK_EQ(mixer.stats().late_voices, 1u);
            }
            mixer.shutdown_output();
        }
        CHECK(!events[0].rows.empty() && events[0].rows == events[1].rows);
        const size_t shift = 4800 * 2;
        bool same = sound[0].size() == sound[1].size();
        for (size_t i = 0; same && i < sound[1].size(); ++i)
            same = sound[1][i] == (i < shift ? 0 : sound[0][i - shift]);
        CHECK(same);
        // Nothing is left to say after the late end.
        CHECK(std::all_of(sound[1].end() - 3200, sound[1].end(), [](int16_t x) { return x == 0; }));
    }
}

TEST(audio_stream_game_thread_reads_no_wave) {
    amrtest::TempDir dir("audio-game-XXXXXX");
    std::vector<Wave> waves{make_wave("A", 512 * 700, 1), make_wave("B", 512 * 800, 1), make_wave("C", 5000, 1)};
    make_bank(dir.path + "/audio.vap", waves);
    Linker lk;
    Vm vm(lk);
    World world(lk, vm);
    AudioRuntime runtime(lk, world, vm);
    AudioRuntimeOptions opts;
    opts.asset_dir = dir.path;
    opts.threaded = true;
    std::string error;
    CHECK(runtime.initialize(opts, &error));
    // The first list starts the warm worker. The second one finds it busy or
    // full, which is where the game used to read for itself.
    runtime.preload_optional_cues({"Test.CueA"});
    runtime.preload_optional_cues({"Test.CueB", "Test.CueC"});
    CHECK_EQ(runtime.stats().bank_fallback_reads, 2);
    CHECK_EQ(runtime.stats().game_thread_reads, 0);
    CHECK_EQ(runtime.mixer().encoded_bytes(), size_t(2 * 64 * 260) + waves[2].bytes.size());
    CHECK_EQ(runtime.stats().errors, 0);
    runtime.shutdown_output();
}

TEST(audio_stream_zone_lookup_matches_the_readers_list) {
    amrtest::TempDir level("audio-zone-XXXXXX"), menus("audio-follow-XXXXXX");
    // Many logical keys, just one block per bank. The worker must still
    // expand the selected list in cooked order and recognise the aliases.
    const auto write = [](const std::string& dir, int zone, int count) {
        std::vector<AudioAsset> rows;
        AudioCueInfo plan;
        plan.package = "@warm";
        plan.path = std::to_string(zone);
        for (int i = 0; i < count; ++i) {
            rows.push_back({plan.path, std::to_string(i), "ima", {}, "sfx", 24000, 1, 512, 260});
            plan.waves.push_back(count - 1 - i);
        }
        CHECK(audio_write_bank(dir + "/audio.vap", rows, {plan}, std::vector<uint8_t>(260)));
    };
    write(level.path, 7, 3072);
    write(menus.path, 8, 1);
    Linker lk;
    Vm vm(lk);
    World world(lk, vm);
    AudioRuntime runtime(lk, world, vm);
    AudioRuntimeOptions opts;
    opts.asset_dir = level.path;
    opts.menus = menus.path;
    opts.threaded = true;
    std::string error;
    CHECK(runtime.initialize(opts, &error));
    const auto* bank = runtime.mixer().bank();
    CHECK(bank);
    if (!bank) return;
    for (unsigned zone : {6u, 7u, 8u, 9u}) {
        const auto label = "@warm." + std::to_string(zone);
        std::vector<std::string_view> keys;
        const bool present = bank->cue(label, keys);
        CHECK(bank->has_cue(label) == present);
        CHECK_EQ(keys.size(), zone == 7 ? 3072u : zone == 8 ? 1u : 0u);
        for (size_t i = 0; i < keys.size(); ++i)
            CHECK(keys[i] == std::to_string(zone) + "|" + std::to_string(keys.size() - i - 1));
        if (sound_inline) continue;
        auto* feed = runtime.mixer().feed();
        CHECK(feed);
        if (!feed) return;
        CHECK(runtime.preload_zone(zone) == present);
        CHECK(amrtest::wait_for_reads([&] { return !feed->warming(); }));
        // The previous zone stays cached while both blocks fit.
        CHECK_EQ(feed->warm_bytes(), zone == 6 ? 0u : zone == 7 ? 260u : 520u);
        CHECK_EQ(feed->failures(), 0u);
    }
    CHECK_EQ(runtime.stats().game_thread_reads, 0);
    runtime.shutdown_output();
}

// What is read ahead stays inside the budget with what the game holds. A new
// list takes the room of the one before it, from its end.
TEST(audio_stream_reads_a_zone_ahead_inside_its_budget) {
    amrtest::TempDir dir("audio-warm-XXXXXX");
    std::vector<AudioAsset> rows;
    const uint32_t blocks = 126, bytes = blocks * 260 * 2;  // two chunks: whole
    for (int i = 0; i < 400; ++i)
        rows.push_back({"Test", std::to_string(i), "ima", {}, "sfx", 24000, 2, blocks * 512, bytes, 0, 0, 1.f, 1.f,
                        uint32_t(i) * 4});  // the payloads overlap, only their place counts
    rows.push_back({"Test", "400", "ima", {}, "music", 24000, 1, 700 * 512, 700 * 260, 0, 0, 1.f, 1.f, 2});
    rows.push_back({"Test", "401", "ima", {}, "ambience", 24000, 2, blocks * 512, bytes, 0, 0, 1.f, 1.f, 1604});
    AudioCueInfo first, second, long_last;
    first.package = second.package = long_last.package = "@warm";
    long_last.path = "2";
    first.path = "0";
    second.path = "1";
    for (int i = 0; i < 300; ++i) first.waves.push_back(i);
    long_last.waves = first.waves;
    long_last.waves.insert(long_last.waves.begin(), 401);
    long_last.waves.push_back(400);
    for (int i = 0; i < 150; ++i) second.waves.push_back(250 + (i * 7) % 150);
    CHECK(audio_write_bank(dir.path + "/audio.vap", rows, {first, second, long_last}, std::vector<uint8_t>(701 * 260)));
    std::string error;
    auto bank = AudioBank::open(dir.path + "/audio.vap", error);
    CHECK(bank);
    if (!bank) return;
    const auto feed = AudioFeed::start(bank);
    // The reader stands still between two steps. Two waves that the test takes make room for a ring, and the reader
    // would start on the next waves between two checks.
    const auto wait = [&] {
        feed->pause(false);
        CHECK(amrtest::wait_for_reads([&] { return !feed->warming(); }));
        feed->pause(true);
    };
    const auto warm_is = [&](size_t least, size_t most) {
        feed->pause(false);
        return amrtest::wait_for_reads([&] { return feed->warm_bytes() >= least && feed->warm_bytes() <= most; });
    };
    const size_t fits = AudioFeed::kMaxBytes / bytes;
    CHECK(fits > 200 && fits < 300);
    feed->warm("@warm.0");
    wait();
    CHECK_EQ(feed->warm_bytes(), fits * bytes);
    const auto ready = [&](int i) {
        bool warm = false;
        AudioAsset asset;
        CHECK(bank->find("Test|" + std::to_string(i), &asset));
        asset.head = AudioStream::head_bytes(asset);
        const auto wave = feed->take(asset, warm);
        if (warm) CHECK(wave->state == AudioWave::State::Ready && wave->bytes.size() == (i == 400 ? 64 * 260u : bytes));
        return warm;
    };
    // An approaching sound cannot evict a scheduled voice from a full bank.
    feed->approach("Test|401");
    wait();
    CHECK(ready(0) && ready(int(fits) - 1) && !ready(int(fits)) && !ready(299));
    CHECK_EQ(feed->warm_bytes(), (fits - 2) * bytes);
    // The room of the two is for the next two of the list.
    CHECK(warm_is(fits * bytes, fits * bytes));
    // The game holds more. The end of the list makes room.
    feed->set_held(AudioFeed::kMaxBytes / 2);
    feed->warm("@warm.1");
    wait();
    CHECK(feed->warm_bytes() <= AudioFeed::kMaxBytes / 2);
    CHECK_EQ(feed->warm_bytes(), AudioFeed::kMaxBytes / 2 / bytes * bytes);
    CHECK(ready(second.waves[0]) && ready(second.waves[100]) && !ready(second.waves[149]) && !ready(150));
    // A wave that the game let go is read ahead again.
    feed->set_held(0);
    AudioAsset gone;
    CHECK(bank->find("Test|0", &gone));
    feed->warm("@warm.0");
    wait();
    feed->forget(gone);
    wait();
    CHECK(ready(0) && ready(1) && ready(151));
    // The game holds much for a while. What had to go comes back with the room.
    feed->set_held(AudioFeed::kMaxBytes / 2);
    CHECK(warm_is(0, AudioFeed::kMaxBytes / 2));
    feed->set_held(0);
    CHECK(warm_is(fits * bytes, fits * bytes));
    // Only the first chunk of a long wave, but before the short ones. The
    // ambience comes last, wherever the list has it.
    feed->warm("@warm.2");
    wait();
    CHECK(ready(400) && ready(2) && !ready(299) && !ready(401));
    CHECK_EQ(feed->failures(), 0u);
}

// Several packages embed the same sound. The bank stores its payload once and
// memory holds it once. The name says nothing: equal names with other bytes
// stay two sounds.
TEST(audio_stream_holds_a_payload_once_whatever_its_names) {
    amrtest::TempDir dir("audio-payload-XXXXXX");
    std::vector<Wave> waves{make_wave("Shot", 9000, 1), make_wave("Shot", 9000, 1), make_wave("Long", 512 * 290, 1)};
    waves[1].asset.package = "Other";
    for (auto& b : waves[1].bytes) b ^= 0x11;
    CHECK_EQ(waves[0].bytes.size(), waves[1].bytes.size());
    std::vector<AudioAsset> rows;
    std::vector<uint8_t> data;
    AudioCueInfo list;
    list.package = "@warm";
    list.path = "0";
    for (auto& w : waves) {
        w.asset.offset = uint32_t(data.size());
        data.insert(data.end(), w.bytes.begin(), w.bytes.end());
        for (const char* package : {"", "Room", "Hall"}) {
            rows.push_back(w.asset);
            rows.back().package += package;
            list.waves.push_back(int(rows.size()) - 1);
        }
    }
    CHECK(audio_write_bank(dir.path + "/audio.vap", rows, {list}, data));
    std::string error;
    auto bank = AudioBank::open(dir.path + "/audio.vap", error);
    CHECK(bank);
    if (!bank) return;
    AudioMixer mixer;
    mixer.set_bank(bank);
    CHECK(mixer.configure_output(true, {}));
    CHECK(mixer.start_feed(true));
    const auto feed = mixer.feed();
    feed->warm("@warm.0");
    CHECK(amrtest::wait_for_reads([&] { return !feed->warming(); }));
    const size_t shot = waves[0].bytes.size(), long_head = 64 * 260, long_whole = waves[2].bytes.size() - long_head;
    CHECK_EQ(feed->warm_bytes(), 2 * shot + long_head);
    std::map<std::string, std::shared_ptr<AudioWave>> got;
    const auto take = [&](const std::string& key) {
        AudioAsset asset;
        CHECK(bank->find(key, &asset));
        asset.head = AudioStream::head_bytes(asset);
        bool warm = false;
        auto wave = feed->take(asset, warm);
        CHECK(warm);
        got[key] = wave;
        mixer.add_asset(asset, wave, asset.bytes);
    };
    for (const auto& a : rows) take(a.key());
    CHECK_EQ(feed->warm_bytes(), 0u);
    CHECK_EQ(feed->failures(), 0u);
    CHECK(got["Test|Shot"] == got["TestRoom|Shot"] && got["Test|Shot"] == got["TestHall|Shot"]);
    CHECK(got["Other|Shot"] == got["OtherRoom|Shot"] && got["Other|Shot"] != got["Test|Shot"]);
    CHECK(got["Test|Shot"]->bytes == waves[0].bytes && got["Other|Shot"]->bytes == waves[1].bytes);
    CHECK_EQ(mixer.encoded_bytes(), 2 * shot + long_head + long_whole);
    CHECK_EQ(mixer.stats().rest_bytes, long_whole);
    // The rest of the long one is read once for its three keys.
    const auto& whole = got["Test|Long"];
    CHECK(amrtest::wait_for_reads([&] { return whole->whole_state.load() != AudioWave::State::Pending; }));
    auto all = whole->bytes;  // the rest does not hold the first part a second time
    all.insert(all.end(), whole->whole.begin(), whole->whole.end());
    CHECK(all == waves[2].bytes);
    // It leaves with the last package that has it, and can be read ahead again.
    const auto leave = [&](const std::string& package) {
        return mixer.release_assets([&](const AudioAsset& a) { return a.package != package; }, [](const std::string&) {});
    };
    got.clear();
    CHECK_EQ(leave("Test") + leave("TestRoom"), 0u);
    CHECK_EQ(mixer.encoded_bytes(), 2 * shot + long_head + long_whole);
    CHECK_EQ(leave("TestHall"), shot + long_head + long_whole);
    // The feed reads ahead again at once: count only what the mixer holds.
    CHECK_EQ(mixer.stats().encoded_bytes, shot);
    CHECK_EQ(mixer.stats().rest_bytes, 0u);
    feed->warm("@warm.0");
    CHECK(amrtest::wait_for_reads([&] { return !feed->warming(); }));
    CHECK_EQ(feed->warm_bytes(), shot + long_head);
    mixer.shutdown_output();
}

TEST(audio_stream_approach_reads_one_head_before_the_card_stalls) {
    amrtest::TempDir dir("audio-approach-XXXXXX");
    std::vector<Wave> waves{make_wave("Far", 512 * 700, 1), make_wave("Close", 50000, 1)};
    auto bank = make_bank(dir.path + "/audio.vap", waves);
    if (!bank) return;
    for (bool approach : {false, true}) {
        AudioMixer mixer;
        mixer.set_bank(bank);
        CHECK(mixer.configure_output(true, {}));
        CHECK(mixer.start_feed(false));
        const auto feed = mixer.feed();
        AudioAsset asset;
        for (const auto& w : waves) {
            CHECK(bank->find(w.asset.key(), &asset));
            asset.head = AudioStream::head_bytes(asset);
            if (!approach) continue;
            feed->approach(w.asset.key());
            CHECK(amrtest::wait_for_reads([&] { return !feed->warming(); }));
            CHECK_EQ(feed->warm_bytes(), asset.resident());
        }
        feed->pause(true);
        bool warm = false;
        auto wave = feed->take(asset, warm);
        CHECK_EQ(warm, approach);
        CHECK_EQ(wave->state.load() == AudioWave::State::Ready, approach);
        CHECK_EQ(feed->warm_bytes(), 0u);
        mixer.add_asset(asset, wave, asset.resident());
        CHECK(mixer.play(plan_of(waves.back(), 1, 1.f), "Cue", "Ambient", nullptr) != 0);
        for (int i = 0; i < 3; ++i) {
            mixer.tick(1.f / 30);
            mixer.flush_output();
        }
        CHECK_EQ(mixer.stats().late_frames, approach ? 0u : 4800u);
        feed->pause(false);
        mixer.shutdown_output();
    }
}
