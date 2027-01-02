#include <algorithm>
#include <chrono>
#include <thread>
#include <type_traits>
#include <fstream>
#include <set>
#include <sstream>
#include "temp_dir.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "../../tools/me_audio_channels.h"
#include "core/audio_limit.h"
#include "core/audio_data.h"
#include "core/audio_ring.h"
#include "core/audio_runtime.h"
#include "core/kismet.h"
#include "core/me_campaign.h"
#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/me_world.h"
#include "core/package.h"
#include "core/particle_source.h"
#include "core/props.h"
#include "core/world.h"
#include "core/zone_ambience.h"
#include "vita/me_audio_bridge.h"
#include "vita/me_sp01_vita.h"
#include "vita/scene_file.h"
#include "read_progress.h"
#include "test.h"
#ifdef __APPLE__
#include <libproc.h>
#include <unistd.h>
#endif

using namespace amr;

namespace {

// One synthetic v536/43 export. Include the two tag layouts that differ from
// the console cook, and use absolute logical offsets for all four bulks.
struct PcWave {
    std::vector<uint8_t> bytes;
    size_t tail, data;

    void word(uint32_t n) {
        for (int i = 0; i < 4; ++i) bytes.push_back(uint8_t(n >> (8 * i)));
    }
    void patch(size_t at, uint32_t n) {
        for (int i = 0; i < 4; ++i) bytes[at + i] = uint8_t(n >> (8 * i));
    }
    void bulk(uint32_t n) {
        word(0); word(n); word(n); word(bytes.size() + 4);
    }
    explicit PcWave(const char* class_name = nullptr) {
        word(kPackageTag); word(536 | (43 << 16)); word(0); word(0); word(8);
        const size_t tables = bytes.size();
        bytes.resize(tables + 28 + 16, 0);
        word(0); word(3716); word(60); word(0); word(0); word(0); word(0);
        patch(tables, 4); patch(tables + 4, bytes.size());
        for (std::string name : {"None", class_name ? class_name : "Probe", "BoolProperty", "ByteProperty"}) {
            word(name.size() + 1);
            bytes.insert(bytes.end(), name.begin(), name.end());
            bytes.push_back(0);
            word(0); word(0);
        }
        const size_t ex = bytes.size();
        patch(tables + 8, 1); patch(tables + 12, ex); patch(tables + 20, ex);
        bytes.resize(ex + 72, 0);
        const size_t body = bytes.size();
        patch(8, body); patch(ex + 12, 1); patch(ex + 36, body); patch(tables + 24, body);
        if (class_name) {
            // Empty v536 UClass. No script, functions, categories or CDO.
            constexpr size_t class_bytes = 36 + 26 + 17 + 20;
            patch(ex + 32, class_bytes);
            bytes.resize(body + class_bytes, 0);
            return;
        }
        word(0);
        word(1); word(0); word(2); word(0); word(0); word(0); word(1);
        word(1); word(0); word(3); word(0); word(1); word(0); bytes.push_back(7);
        word(0); word(0);
        tail = bytes.size();
        bulk(0); bulk(58);
        data = bytes.size();
        bytes.insert(bytes.end(), {'O','g','g','S',0,2});
        bytes.resize(data + 26, 0);
        bytes.insert(bytes.end(), {1,30,1,'v','o','r','b','i','s'});
        word(0); bytes.push_back(2); word(44100);
        bytes.resize(data + 58, 0);
        bulk(0); bulk(0);
        patch(ex + 32, bytes.size() - body);
    }

    bool read(AudioWaveInfo& wave) const {
        std::string error;
        auto pkg = Package::load("TestPC", bytes, &error);
        CHECK(pkg != nullptr);
        return pkg && audio_read_wave_payload(*pkg, 0, &wave, &error);
    }
};

}  // namespace

TEST(me_audio_pc_wave_uses_logical_bulk_offsets_and_vorbis_info) {
    PcWave pc;
    AudioWaveInfo wave;
    CHECK(pc.read(wave));
    CHECK(wave.codec == AudioCodec::OggVorbis);
    CHECK_EQ(wave.payload_offset, pc.data);
    CHECK_EQ(wave.payload_bytes, 58u);
    CHECK_EQ(wave.channels, 2);
    CHECK_EQ(wave.sample_rate, 44100);
}

TEST(me_audio_poll_only_skips_me_without_polled_classes) {
    amrtest::TempDir dir("me-poll-XXXXXX");
    AudioAsset wave{"Test", "Voice", "ima", {}, "sfx", 24000, 1, 512, 260};
    CHECK(audio_write_bank(dir.path + "/audio.vap", {wave}, {}, std::vector<uint8_t>(260)));
    auto check = [&](const char* class_name, bool expected) {
        Linker lk;
        std::string error;
        if (class_name) {
            auto pkg = Package::load("Engine", PcWave(class_name).bytes, &error);
            if (!pkg) throw std::runtime_error(error);
            lk.add_package(std::move(pkg));
            CHECK(lk.link());
            if (!lk.errors().empty()) throw std::runtime_error(lk.errors().front());
            CHECK(lk.find_class(std::string("Engine.") + class_name));
        }
        Vm vm(lk);
        World world(lk, vm);
        AudioRuntime audio(lk, world, vm);
        AudioRuntimeOptions opts;
        opts.asset_dir = dir.path;
        CHECK(audio.initialize(opts, &error));
        CHECK_EQ(audio.needs_kismet_poll(), expected);
    };
    check(nullptr, true);  // Default Alice profile
    check("UnrelatedAction", false);
    check("SeqAct_PlayMusicTrack", true);
    check("SeqAct_SetSoundMode", true);
}

TEST(me_audio_output_keeps_its_pcm_buffer_when_the_bridge_catches_up) {
    amrtest::TempDir dir("me-output-XXXXXX");
    AudioAsset wave{"Test", "Voice", "ima", {}, "sfx", 24000, 1, 512, 260};
    CHECK(audio_write_bank(dir.path + "/audio.vap", {wave}, {}, std::vector<uint8_t>(260)));
    Linker lk;
    std::string error;
    auto pkg = Package::load("Engine", PcWave("UnrelatedAction").bytes, &error);
    if (!pkg) throw std::runtime_error(error);
    lk.add_package(std::move(pkg));
    CHECK(lk.link());
    CHECK(lk.profile() == GameProfile::MirrorsEdge);
    Vm vm(lk);
    World world(lk, vm);
    AudioRuntime audio(lk, world, vm);
    AudioRuntimeOptions opts;
    opts.asset_dir = dir.path;
    opts.threaded = false;
    if (!audio.initialize(opts, &error)) throw std::runtime_error(error);
    uintptr_t first = 0;
    size_t calls = 0, frames = 0;
    audio.set_output_sink([&](const int16_t* pcm, size_t count) {
        const auto address = reinterpret_cast<uintptr_t>(pcm);
        if (!calls++) first = address;
        CHECK_EQ(address, first);
        frames = count;
    }, [&](uint32_t, uint32_t) { return calls ? 2400u : 0u; });
    audio.tick(1.f / 30.f);
    CHECK_EQ(frames, 1600u);
    audio.tick(1.f / 30.f);
    CHECK_EQ(frames, 4000u);
    audio.tick(1.f / 20.f);
    CHECK_EQ(frames, 4800u);
    CHECK_EQ(calls, 3u);
    CHECK(world.script_errors().empty());
    audio.shutdown_output();
}

TEST(me_audio_pc_wave_rejects_bad_extents_and_conflicting_tags) {
    for (size_t off : {0u, 12u, 16u, 20u, 24u, 28u, 90u, 118u}) {
        PcWave pc;
        pc.patch(pc.tail + off, UINT32_MAX);
        AudioWaveInfo wave;
        CHECK(!pc.read(wave));
        CHECK(!wave.problem.empty());
    }
    PcWave pc;
    AudioWaveInfo wave;
    wave.sample_rate = 22050;
    CHECK(!pc.read(wave));
    wave.sample_rate = 44100;
    pc.bytes[pc.data + 29] = 'X';
    CHECK(!pc.read(wave));
}

TEST(me_audio_pc_raw_pcm_skips_padded_riff_chunks) {
    PcWave pc;
    pc.bytes.resize(pc.tail);
    pc.bulk(58);
    const size_t riff = pc.bytes.size();
    pc.word(0x46464952); pc.word(50); pc.word(0x45564157);  // RIFF, WAVE
    pc.word(0x20746d66); pc.word(16);  // fmt
    pc.word(0x00010001); pc.word(22050); pc.word(44100); pc.word(0x00100002);
    pc.word(0x4b4e554a); pc.word(1); pc.bytes.insert(pc.bytes.end(), {42, 0});
    pc.word(0x61746164); pc.word(4); pc.word(0x80007fff);
    pc.bulk(0); pc.bulk(0); pc.bulk(0);
    AudioWaveInfo wave;
    CHECK(pc.read(wave));
    CHECK(wave.codec == AudioCodec::Pcm16);
    CHECK_EQ(wave.payload_offset, riff + 54);
    CHECK_EQ(wave.payload_bytes, 4u);
    CHECK_EQ(wave.channels, 1);
    CHECK_EQ(wave.sample_rate, 22050);
    pc.patch(riff + 50, 5);
    CHECK(!pc.read(wave));
}

TEST(me_audio_pc_cue_uses_sound_group_and_float_distributions) {
    std::string error;
    auto pkg = Package::load("TestPC", PcWave().bytes, &error);
    CHECK(pkg != nullptr);
    Class cue_type, node_type, uniform_type;
    cue_type.name = names().make("SoundCue");
    node_type.name = names().make("SoundNodeModulator");
    uniform_type.name = names().make("DistributionFloatUniform");
    Property first, group, pitch, distribution, low, high;
    first.name = names().make("FirstNode"); first.pk = PropKind::Object;
    group.name = names().make("SoundGroup"); group.pk = PropKind::Name; group.offset = sizeof(Object*);
    cue_type.own_props = {&first, &group};
    ScriptStruct raw;
    raw.kind = ObjKind::ScriptStruct;
    distribution.name = names().make("Distribution"); distribution.pk = PropKind::Object;
    raw.own_props = {&distribution};
    pitch.name = names().make("PitchModulation"); pitch.pk = PropKind::Struct; pitch.ref = &raw;
    node_type.own_props = {&pitch};
    low.name = names().make("Min"); low.pk = PropKind::Float;
    high.name = names().make("Max"); high.pk = PropKind::Float; high.offset = sizeof(float);
    uniform_type.own_props = {&low, &high};
    float range[] = {0.8f, 1.2f};
    Object uniform, node, cue;
    uniform.cls = &uniform_type; uniform.props = reinterpret_cast<uint8_t*>(range);
    Object* ref = &uniform;
    node.cls = &node_type; node.package = pkg.get(); node.props = reinterpret_cast<uint8_t*>(&ref);
    struct { Object* first; Name group; } values{&node, names().make("InGameMusic")};
    cue.cls = &cue_type; cue.package = pkg.get(); cue.props = reinterpret_cast<uint8_t*>(&values);
    AudioCueInfo captured;
    CHECK(audio_capture_cue(&cue, &captured));
    CHECK(captured.pc_audio);
    CHECK(captured.sound_group == "InGameMusic");
    CHECK(captured.sound_class == "Music");
    CHECK(captured.category == "music");
    CHECK_EQ(captured.nodes.size(), 1u);
    if (captured.nodes.empty()) return;
    CHECK_NEAR(captured.nodes[0].pitch_min, 0.8, 1e-5);
    CHECK_NEAR(captured.nodes[0].pitch_max, 1.2, 1e-5);
}

// A wave of this size plays from a stream. A game whose read thread did not start leaves it out rather than hold it whole.
TEST(me_audio_without_its_read_thread_a_long_song_stays_silent) {
    std::string error;
    auto pkg = Package::load("TestPC", PcWave().bytes, &error);
    CHECK(pkg != nullptr);
    Class cue_type, wave_type;
    cue_type.name = names().make("SoundCue");
    wave_type.name = names().make("SoundNodeWave");
    Property first;
    first.name = names().make("FirstNode"); first.pk = PropKind::Object;
    cue_type.own_props = {&first};
    Object wave, cue;
    wave.cls = &wave_type; wave.package = pkg.get(); wave.name = names().make("Song");
    Object* ref = &wave;
    cue.cls = &cue_type; cue.package = pkg.get(); cue.props = reinterpret_cast<uint8_t*>(&ref);
    AudioCueInfo captured;
    CHECK(audio_capture_cue(&cue, &captured) && captured.nodes.size() == 1);
    if (captured.nodes.size() != 1) return;
    for (const uint32_t blocks : {37973u, 700u})
        for (bool thread : {false, true}) {
            const bool song = blocks > 700;
            amrtest::TempDir dir("me-song-XXXXXX");
            const uint32_t bytes = 2 * blocks * 260;
            CHECK_EQ(bytes > (16u << 20), song);
            CHECK(audio_write_bank(dir.path + "/audio.vap", {{captured.nodes[0].wave_package, captured.nodes[0].wave_object, "ima", {},
                                   "music", 44100, 2, blocks * 512, bytes, 0, 0, 1.f, 1.f}}, {}, std::vector<uint8_t>(bytes)));
            Linker lk;
            Vm vm(lk);
            World world(lk, vm);
            AudioRuntimeOptions options;
            options.asset_dir = dir.path;
            options.threaded = thread;
            AudioRuntime runtime(lk, world, vm);
            CHECK(runtime.initialize(options, &error));
            CHECK_EQ(runtime.preload_cue(&cue), thread || !song);
            CHECK_EQ(runtime.stats().errors, !thread && song ? 1 : 0);
            CHECK_EQ(runtime.stats().game_thread_reads, !thread && !song ? 1 : 0);
            // With the thread: the first chunk of the song, and the same of the shorter one, which also streams.
            CHECK_EQ(runtime.mixer().encoded_bytes(), thread ? size_t(2 * 64 * 260) : song ? size_t(0) : size_t(bytes));
            runtime.shutdown_output();
        }
}

TEST(me_audio_pc_random_keeps_weights_aligned_across_empty_and_shared_slots) {
    std::string error;
    auto pkg = Package::load("TestPC", PcWave().bytes, &error);
    CHECK(pkg != nullptr);
    Class cue_type, random_type, wave_type;
    cue_type.name = names().make("SoundCue");
    random_type.name = names().make("SoundNodeRandom");
    wave_type.name = names().make("SoundNodeWave");
    Property first, children, weights, child, weight;
    first.name = names().make("FirstNode"); first.pk = PropKind::Object;
    cue_type.own_props = {&first};
    child.kind = weight.kind = ObjKind::Property;
    child.pk = PropKind::Object; weight.pk = PropKind::Float;
    children.name = names().make("ChildNodes"); children.pk = PropKind::Array; children.ref = &child;
    weights.name = names().make("Weights"); weights.pk = PropKind::Array; weights.ref = &weight;
    weights.offset = sizeof(ScriptArray);
    random_type.own_props = {&children, &weights};
    Object wave, random, cue;
    wave.cls = &wave_type; wave.package = pkg.get();
    Object* inputs[] = {&wave, nullptr, &wave};
    float gains[] = {1.f, 100.f, 3.f};
    ScriptArray values[] = {{inputs, 3, 3}, {gains, 3, 3}};
    random.cls = &random_type; random.package = pkg.get(); random.props = reinterpret_cast<uint8_t*>(values);
    Object* ref = &random;
    cue.cls = &cue_type; cue.package = pkg.get(); cue.props = reinterpret_cast<uint8_t*>(&ref);
    AudioCueInfo captured;
    CHECK(audio_capture_cue(&cue, &captured));
    CHECK(!captured.nodes.empty());
    if (captured.nodes.empty()) return;
    // 00B7F0EF: the empty slot keeps its place and its weight. When it is picked, nothing plays.
    CHECK_EQ(captured.nodes[0].children.size(), 3u);
    CHECK(captured.nodes[0].children[0] > 0 && captured.nodes[0].children[1] == -1 && captured.nodes[0].children[2] > 0);
    CHECK(captured.nodes[0].weights == std::vector<float>({1.f, 100.f, 3.f}));
}

TEST(me_audio_ambient_nonloop_reads_cooked_slots_and_distributions) {
    std::string error;
    auto pkg = Package::load("TestPC", PcWave().bytes, &error);
    CHECK(pkg != nullptr);
    Class cue_type, ambient_type, wave_type, dist_type;
    cue_type.name = names().make("SoundCue");
    ambient_type.name = names().make("SoundNodeAmbientNonLoop");
    wave_type.name = names().make("SoundNodeWave");
    dist_type.name = names().make("DistributionFloatUniform");
    struct Slot { Object* wave; float pitch, volume, weight; };
    struct Values { ScriptArray slots; Object *delay, *radius; };
    auto property = [](Property& p, const char* name, PropKind pk, int offset) {
        p.name = names().make(name);
        p.kind = ObjKind::Property;
        p.pk = pk;
        p.offset = offset;
    };
    Property first, slots, inner, wave, pitch, volume, weight, delay, radius, dist, low, high;
    property(first, "FirstNode", PropKind::Object, 0);
    property(slots, "SoundSlots", PropKind::Array, 0);
    property(inner, "Slot", PropKind::Struct, 0);
    property(wave, "Wave", PropKind::Object, 0);
    property(pitch, "PitchScale", PropKind::Float, offsetof(Slot, pitch));
    property(volume, "VolumeScale", PropKind::Float, offsetof(Slot, volume));
    property(weight, "Weight", PropKind::Float, offsetof(Slot, weight));
    property(delay, "DelayTime", PropKind::Struct, offsetof(Values, delay));
    property(radius, "MaxRadius", PropKind::Struct, offsetof(Values, radius));
    property(dist, "Distribution", PropKind::Object, 0);
    property(low, "Min", PropKind::Float, 0);
    property(high, "Max", PropKind::Float, sizeof(float));
    ScriptStruct slot_type, raw;
    slot_type.kind = raw.kind = ObjKind::ScriptStruct;
    slot_type.props_size = sizeof(Slot);
    slot_type.own_props = {&wave, &pitch, &volume, &weight};
    raw.own_props = {&dist};
    slots.ref = &inner;
    inner.ref = &slot_type;
    delay.ref = radius.ref = &raw;
    cue_type.own_props = {&first};
    ambient_type.own_props = {&slots, &delay, &radius};
    dist_type.own_props = {&low, &high};
    Object a, b, d, r, node, cue;
    a.cls = b.cls = &wave_type;
    a.package = b.package = node.package = cue.package = pkg.get();
    float times[] = {7, 15}, radii[] = {22500, 22500};
    d.cls = r.cls = &dist_type;
    d.props = reinterpret_cast<uint8_t*>(times);
    r.props = reinterpret_cast<uint8_t*>(radii);
    Slot data[] = {{&a, .5f, 1.f, 2.f}, {nullptr, 1, 1, 100}, {&b, 1.f, .75f, 3.f}};
    Values values{{data, 3, 3}, &d, &r};
    node.cls = &ambient_type;
    node.props = reinterpret_cast<uint8_t*>(&values);
    Object* ref = &node;
    cue.cls = &cue_type;
    cue.props = reinterpret_cast<uint8_t*>(&ref);
    AudioCueInfo captured;
    CHECK(audio_capture_cue(&cue, &captured));
    CHECK_EQ(captured.nodes.size(), 3u);
    if (captured.nodes.empty()) return;
    const auto& n = captured.nodes.front();
    CHECK(n.delay_min == 7 && n.delay_max == 15 && n.radius_max == 22500);
    CHECK(n.weights == std::vector<float>({2, 3}));
    CHECK(n.input_volume == std::vector<float>({1, .75f}));
    CHECK(n.slot_pitch == std::vector<float>({.5f, 1}));
}

TEST(me_audio_retail_localized_playback_without_streaming_loc_packages) {
    const char* root = std::getenv("ME_AUDIO_DATA_ROOT");
    const char* banks = std::getenv("ME_AUDIO_BANKS");
    if (!root || !banks) {
        amrtest::skip("ME_AUDIO_DATA_ROOT or ME_AUDIO_BANKS unset");
        return;
    }
    std::vector<int16_t> french;
    for (const std::string lang : {"FRA", "INT"}) {
        MeRuntime runtime;
        const bool booted = runtime.boot(root, lang, [](const auto& s) {
            if (s.rfind("ERROR", 0) == 0) std::puts(s.c_str());
        });
        CHECK(booted);
        if (!booted) return;
        {
            World world(runtime.linker, *runtime.vm);
            const auto saved = audio_options();
            AudioRuntimeOptions options;
            options.asset_dir = std::string(banks) + "/" + lang;
            options.capture = true;
            audio_set_options(options);
            register_audio_natives(*runtime.vm, world);
            audio_set_options(saved);
            auto* audio = audio_instance(*runtime.vm);
            CHECK(audio && audio->ready());
            if (!audio || !audio->ready()) return;
            auto* cue = audio->find_cue("A_VO_SP00_CUE.Single.A_VO_SP00_Hint_5_1_Celeste_Cue");
            CHECK(audio->play_director_cue(cue, 1, 1) != 0);
            for (int i = 0; i < 540; ++i) audio->tick(1.f / 60);
            audio->flush_output();
            const auto& pcm = audio->mixer().captured();
            CHECK_EQ(pcm.size(), 9u * 48000 * 2);
            CHECK(std::any_of(pcm.begin(), pcm.end(), [](int16_t v) { return v != 0; }));
            CHECK_EQ(audio->stats().errors, 0);
            CHECK(!audio->stats().output_failed);
            if (lang == "FRA") french = pcm;
            else CHECK(pcm != french);
        }
        CHECK(audio_instance() == nullptr);
    }
}

static bool audible_music(const AudioRuntime& audio, const std::string& key) {
    for (const auto& line : audio.trace_lines()) {
        if (line.find("level voice ") != 0 || line.find("asset=" + key + " ") == line.npos) continue;
        const auto rms = line.find("rms_l=");
        if (rms != line.npos && std::atof(line.c_str() + rms + 6) > 1.) return true;
    }
    return false;
}

TEST(me_audio_limit_of_one_sound) {
    CueVoices voices;
    // A cry of Faith: one at a time, and one of the last 0.8 s goes on unless two are too many.
    CHECK_EQ(voices.play(1, 0.f, 1, .8f, 1), 0u);
    CHECK_EQ(voices.play(2, .1f, 1, .8f, 1), 1u);
    voices.end(1);
    // The new one takes the slot of the first, so it is the one that stops.
    CHECK_EQ(voices.play(3, 2.f, 1, .8f, 1), 3u);
    voices.end(3);
    voices.end(2);
    CHECK_EQ(voices.playing(), 0);
    // Limit 1 and at most 3: the first stops only after its time.
    CHECK_EQ(voices.play(4, 3.f, 1, .5f, 3), 0u);
    CHECK_EQ(voices.play(5, 3.2f, 1, .5f, 3), 0u);
    CHECK_EQ(voices.play(4, 3.3f, 1, .5f, 3), 0u);  // the same component again: its time starts anew
    CHECK_EQ(voices.playing(), 2);
    CHECK_EQ(voices.play(6, 3.75f, 1, .5f, 3), voices.slot(0));
}

TEST(me_audio_sp00_first_course_has_no_cold_wave_variants) {
    const char* pack = std::getenv("ME_SIM_PERF_PACK");
    const char* alc = std::getenv("ME_SIM_PERF_ALC");
    const char* banks = std::getenv("ME_AUDIO_BANKS");
    if (!pack || !alc || !banks) {
        amrtest::skip("SP00 packages, collision or audio banks unset");
        return;
    }
    for (const std::string lang : {"FRA", "INT"}) {
        MeRuntime runtime;
        const bool booted = runtime.boot(pack, lang, [](const auto&) {}, MeRuntime::Use::PrepareWorld);
        CHECK(booted);
        if (!booted) return;
        MeWorld session(runtime);
        const auto saved = audio_options();
        AudioRuntimeOptions options;
        options.asset_dir = std::string(banks) + "/" + lang;
        // The levels need every sample, so the trace turns the reader of the console off. One run has the reader.
        const bool reader = lang == "INT";
        options.threaded = options.trace = true;
        options.level_trace = !reader;
        audio_set_options(options);
        std::string why;
        const bool prepared = session.prepare(alc, why);
        audio_set_options(saved);
        CHECK(prepared);
        if (!prepared) {
            std::puts(why.c_str());
            return;
        }
        auto* audio = audio_instance(*runtime.vm);
        CHECK(audio && audio->ready());
        if (!audio || !audio->ready()) return;
        CHECK(amrtest::wait_for_reads([&] { return audio->mixer().prefetch_finished(); }));
        const auto resident = audio->mixer().encoded_bytes();
        CHECK(resident > 8u << 20 && resident <= AudioPrefetch::kMaxBankWarm);
        CHECK_EQ(audio->stats().requests, 0);
        CHECK_EQ(audio->mixer().stats().voices_started, 0);
        // Use the owning packages observed on the course. Several packages
        // export identically named cues. Revisit all random leaves, including
        // those a single scripted run would miss.
        if (reader) for (const char* label : {"Tutorial_LW.A_Ambience_Animals.Dogs.Bark_Distance_02",
                                  "Tutorial_Spt.A_Ambience_Animals.Pigeons.Pigeons",
                                  "Tutorial_LW.A_Ambience_Construction.JackHammer.JackHammer_03",
                                  "Tutorial_p.A_Prop_AC.A_Prop_ACSmallRattle",
                                  "Tutorial_p.A_Prop_AC.A_Prop_ACFridgeLiteQuiet",
                                  "Tutorial_p.A_Prop_AC.A_Prop_ACAiry",
                                  "Tutorial_Art.A_Prop_ElecHum.A_Prop_ElecHum",
                                  "TdGame.A_Material_Footstep.Concrete._11_Female_FootStepSlide",
                                  "Tutorial_Art.A_Prop_AirValve.A_Prop_AirValve",
                                  "Tutorial_p.A_Prop_Cistern.A_Prop_Cistern",
                                  "Tutorial_p.A_Prop_Vend.A_Prop_Vend",
                                  "Tutorial_p.A_Prop_AC.A_Prop_FanLarge200",
                                  "Tutorial_p.A_VO_SP00_CUE.Single.A_VO_SP00_Hint_4_1_Celeste_Cue",
                                  "Tutorial_p.A_VO_SP00_CUE.Single.A_VO_SP00_Hint_4_2_Merc_Cue",
                                  "Tutorial_p.A_VO_SP00_CUE.Single.A_VO_SP00_Hint_5_1_Celeste_Cue",
                                  "Tutorial_p.A_SP00.Celeste.Animation01",
                                  "Tutorial_p.A_SP00.Celeste.Animation02"}) {
            auto* cue = audio->find_cue(label);
            CHECK(cue && audio->preload_cue(cue));
            if (!audio->cold_waves().empty()) throw std::runtime_error(std::string("not in the plan: ") + label);
        }
        CHECK(session.start().error.empty());
        PadSample pad{};
        pad.dt = 1.f / 30;
        for (int i = 0; i < 900; ++i) session.tick_pad(pad);
        // The level places the hard wind 24 times. Above 20 at once the sound in the first slot stops (00B7DA60): the first
        // wind, and then each new one, which gets the slot that is free.
        std::vector<std::string> stopped;
        for (const auto& line : audio->trace_lines())
            if (const auto at = line.find(" limit of cue="); at != line.npos) {
                stopped.push_back(line.substr(at + 14));
                std::puts(line.c_str());
            }
        CHECK_EQ(stopped.size(), 4u);
        CHECK_EQ(audio->stats().limited, 4);
        for (size_t i = 0; i < stopped.size(); ++i)
            CHECK(stopped[i] == std::string("Tutorial_Aud.A_Ambience_Wind.Wind.WindHard playing=21 ") + (i ? "new" : "first"));
        if (reader) {
            audio->flush_output();
            // As in the Edge: while long sounds play, their rest takes the room of the end of the plan, the ambience.
            for (const auto& key : audio->cold_waves()) {
                AudioAsset late;
                if (!audio->mixer().bank()->find(key, &late) || late.category != "ambience")
                    throw std::runtime_error("read late: " + key);
                std::printf("    read late: %s\n", key.c_str());
            }
            CHECK_EQ(audio->stats().game_thread_reads, 0);
            continue;
        }
        int radio = 0;
        for (const auto& line : audio->trace_lines()) {
            if (line.find("level cue name=") != 0 || line.find("_Merc_Cue ") == line.npos) continue;
            CHECK(line.find("A_VO_SP00_Opening_1_1_Merc_Cue ") != line.npos);
            ++radio;
        }
        CHECK_EQ(radio, 1);
        // No level of the training has a music cue or a music action.
        CHECK(!audible_music(*audio, "A_M_Menu|RAW.A_M_Menu"));
        CHECK(audio->checkpoint_music().empty());
        if (lang == "FRA") {
            // Move outside every placed emitter, then back to one of the
            // overlapping VehiclePack radii. Use mixer time, independent of
            // the training prompts and the player's movement.
            auto* actor = runtime.linker.find("Tutorial_Aud.TheWorld.PersistentLevel.AmbientSound_97");
            CHECK(actor);
            if (!actor) return;
            int tick = 0, last_end = 0, starts = 0;
            bool active = false;
            std::set<std::string> waves;
            audio->set_voice_observer([&](const AudioMixer::Event& e) {
                if (e.cue.find(".VehiclePacks.") == std::string::npos) return;
                if (e.kind == AudioMixer::Event::Kind::Start) {
                    CHECK(!active);
                    CHECK(tick - last_end >= 70);
                    active = true;
                    waves.insert(e.wave);
                    ++starts;
                } else if (e.kind == AudioMixer::Event::Kind::Finish && e.leaf < 0) {
                    last_end = tick;
                    active = false;
                }
            });
            audio->set_listener({1.e6f, 1.e6f, 1.e6f}, 0, 0);
            for (int i = 0; i < 160; ++i) audio->tick(.1f);
            CHECK_EQ(starts, 0);
            audio->set_listener(session.world.get_vec(actor, "Location"), 0, 0);
            for (tick = 1; tick <= 480; ++tick) audio->tick(.1f);
            audio->set_voice_observer({});
            CHECK(starts >= 2 && waves.size() >= 2);
            CHECK(audio->checkpoint_music().empty());
        }
        CHECK_EQ(audio->mixer().stats().voice_steals, 0);
        CHECK_EQ(audio->stats().errors, 0);
    }
}

TEST(me_audio_sp01_edge_start_stereo_score_and_radio) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) {
        amrtest::skip("SP01 packages and stage unset");
        return;
    }
    const std::string root(stage);
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    for (const std::string lang : {"FRA", "INT"}) {
        AudioRing<4096> ring;
        MeRuntime runtime;
        sp01::boot(runtime, data, root + "/plain", levels, lang);
        sp01::Session story(runtime);
        const auto saved = audio_options();
        AudioRuntimeOptions options;
        options.asset_dir = root + "/audio/" + lang;
        options.threaded = options.trace = options.level_trace = true;
        audio_set_options(options);
        story.prepare(levels, root);
        audio_set_options(saved);
        auto* audio = audio_instance(*runtime.vm);
        CHECK(audio && audio->ready());
        if (!audio || !audio->ready()) return;
        CHECK(story.start().error.empty());
        CHECK(story.active_checkpoint() == "Edge_Start");
        audio->set_output_sink([&](const int16_t* pcm, size_t frames) { ring.push(pcm, frames); });
        PadSample idle{};
        idle.dt = 1.f / 30;
        int first = -1, second = -1, last = -1, audible = 0, radio = 0;
        int16_t block[1600 * 2];
        for (int frame = 0; frame < 2420; ++frame) {
            CHECK(story.tick(idle));
            // Level tracing flushes the output worker at each tick.
            ring.pop(block, 1600);
            bool stereo = false;
            for (const auto& line : audio->trace_lines()) {
                if (line.find("level cue name=Edge_Pt1_CS.A_SP01A_Intro.Intro.Intro_Part_01 ") == 0) {
                    CHECK_EQ(first, -1);
                    first = frame;
                }
                if (line.find("level cue name=Edge_Pt1_CS.A_SP01A_Intro.Intro.Intro_Part_02 ") == 0) {
                    CHECK_EQ(second, -1);
                    second = frame;
                }
                if (line.find("level cue name=") == 0 && line.find("_Merc_Cue ") != line.npos) {
                    CHECK(line.find("_1_1_1_Merc_Cue ") != line.npos);
                    CHECK_EQ(frame, 1878);
                    ++radio;
                }
                if (line.find("level voice ") != 0 ||
                    line.find("asset=Edge_Pt1_CS|A_SP01A_Intro.Intro_RAW.") == line.npos) continue;
                const bool part1 = line.find(".Intro_1st_Part_05 ") != line.npos;
                CHECK(part1 || line.find(".Intro_2nd_Part_03 ") != line.npos);
                CHECK(line.find(part1 ? "graph=0.5625 " : "graph=0.75 ") != line.npos);
                CHECK(line.find("spatial=0 ") != line.npos);
                const auto l = line.find("rms_l="), r = line.find("rms_r=");
                stereo |= l != line.npos && r != line.npos && std::atof(line.c_str() + l + 6) > 0 &&
                          std::atof(line.c_str() + r + 6) > 0;
                last = frame;
            }
            if (stereo) {
                bool left = false, right = false;
                for (int i = 0; i < 1600; ++i) {
                    left |= block[2 * i] != 0;
                    right |= block[2 * i + 1] != 0;
                }
                CHECK(left && right);
                ++audible;
            }
            audio->clear_trace();
        }
        audio->flush_output();
        audio->set_output_sink({});
        // SeqAct_Interp_8 go, Aud_part2 and Completed (Stop on both actions).
        // The film starts in the first tick, and gives its end one tick after it stops.
        CHECK_EQ(first, 0);
        CHECK_EQ(second, 1395);
        CHECK_EQ(last, 1894);
        CHECK_EQ(audible, 1895);
        CHECK_EQ(radio, 1);
        CHECK(story.active_checkpoint() == "After_Intro");
        CHECK_EQ(ring.stats().underrun_grains, 0u);
        CHECK_EQ(ring.stats().dropped_frames, 0u);
        CHECK_EQ(audio->mixer().stats().voice_steals, 0);
        CHECK_EQ(audio->stats().errors, 0);
        CHECK(audio->stats().output_threaded && !audio->stats().output_failed);
    }
}

TEST(me_audio_sp01_radio_delays_parkour_and_door) {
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
    const auto saved = audio_options();
    AudioRuntimeOptions options;
    options.asset_dir = root + "/audio/FRA";
    options.trace = options.level_trace = true;
    audio_set_options(options);
    story.prepare(levels, root);
    audio_set_options(saved);
    auto* audio = audio_instance(*runtime.vm);
    CHECK(audio && audio->ready());
    if (!audio || !audio->ready()) return;
    CHECK(audio->preload_zone(0));
    auto& w = story.scene.world;
    auto& lk = runtime.linker;
    const auto warm = audio->mixer().encoded_bytes();
    CHECK(audio->preload_cue(audio->find_cue("Edge_Pt1_CS.A_SP01A_Intro.Intro.Intro_Part_01")));
    CHECK(audio->preload_cue(audio->find_cue("Edge_Pt1_CS.A_VO_CS01_CUE.Single.A_VO_CS01B_Faith_Cue")));
    CHECK_EQ(audio->mixer().encoded_bytes(), warm);
    auto game = story.start();
    std::string why;
    CHECK(game.error.empty() && story.advance_to_playable_start(why));
    PadSample pad{};
    pad.dt = 1.f / 30;
    for (int i = 0; i < 120; ++i) CHECK(story.tick(pad));
    for (const auto& line : audio->trace_lines())
        CHECK(line.find("level cue name=") != 0 || line.find("_Merc_Cue ") == line.npos);
    auto* delay = lk.find("Edge_Pt1_Spt.TheWorld.PersistentLevel.Main_Sequence.SeqAct_Delay_11");
    auto* next = lk.find("Edge_Pt1_Spt.TheWorld.PersistentLevel.Main_Sequence.SeqAct_Delay_12");
    CHECK(delay && next);
    if (!delay || !next) return;
    CHECK(w.get_float(delay, "Duration") >= 50 && w.get_float(delay, "Duration") <= 55);
    CHECK(w.get_bool(delay, "bDelayActive"));
    const float left = w.get_float(delay, "RemainingTime");
    CHECK(w.kismet()->activate_input(delay, 2));
    CHECK(story.tick(pad));
    CHECK(!w.get_bool(delay, "bDelayActive") && w.get_bool(delay, "bActive"));
    CHECK_EQ(w.get_float(delay, "RemainingTime"), left);
    CHECK(w.kismet()->activate_input(delay, 1));
    CHECK(w.kismet()->activate_input(delay, 0));
    CHECK(story.tick(pad));
    CHECK(w.get_bool(delay, "bDelayActive"));
    CHECK_NEAR(w.get_float(delay, "RemainingTime"), left - pad.dt, 1.e-4);
    CHECK(w.kismet()->activate_input(delay, 1));
    CHECK(w.kismet()->activate_input(next, 0));
    CHECK(story.tick(pad));
    CHECK(!w.get_bool(delay, "bDelayActive"));
    CHECK(!apt::property(delay, "OutputLinks").element(1).field("bHasImpulse").flag());
    // A Pause starts a delay that does not run (00e06be0), and its update leaves it waiting with its whole time (00e088d4).
    CHECK(w.kismet()->activate_input(delay, 2));
    CHECK(story.tick(pad));
    CHECK(w.get_bool(delay, "bActive") && !w.get_bool(delay, "bDelayActive"));
    CHECK_EQ(w.get_float(delay, "RemainingTime"), w.get_float(delay, "Duration"));
    CHECK(w.get_float(next, "Duration") >= 80 && w.get_float(next, "Duration") <= 85);

    auto* pawn = w.get_object(game.player_controller, "Pawn");
    auto* mesh = w.get_object(pawn, "Mesh");
    CHECK(pawn && mesh);
    auto mark = [&](const char* name, const char* cue) {
        const std::string path = std::string("AS_C1P_OneHanded_Common.AS_C1P_OneHanded_Common.") + name;
        auto* notify = lk.find(path);
        CHECK(notify);
        audio->clear_trace();
        CHECK(audio_anim_notify(w, pawn, mesh, notify, nullptr));
        CHECK(std::any_of(audio->trace_lines().begin(), audio->trace_lines().end(), [&](const auto& line) {
            return line.find("level cue name=") == 0 && line.find(cue) != line.npos;
        }));
    };
    mark("AnimSequence_128.AnimNotify_Footstep_60", "A_Character_Female_01.Body.Roll");
    mark("AnimSequence_128.AnimNotify_Footstep_65", "_02_Female_FootStepWalk");
    mark("AnimSequence_163.AnimNotify_Sound_2", "A_Character_Effects.Movement.Vault");
    // The breath of the clips has already used the pair, any number of times.
    w.set_bool(pawn, "bCharacterInhaling", false);
    mark("AnimSequence_128.TdAnimNotify_CharacterSound_48", "Breath_Medium_Short_Out");
    mark("AnimSequence_128.TdAnimNotify_CharacterSound_48", "Breath_Medium_Short_In");
    mark("AnimSequence_128.TdAnimNotify_CharacterSound_49", "A_Character_Female_01.Cloth.Run");
    CHECK(!audio_anim_notify(w, pawn, mesh, delay, nullptr));

    const std::string markers = "AS_C1P_OneHanded_Common.AS_C1P_OneHanded_Common.";
    auto* breath = lk.find(markers + "AnimSequence_128.TdAnimNotify_CharacterSound_48");
    auto* vault = lk.find(markers + "AnimSequence_163.AnimNotify_Sound_2");
    auto* roll = lk.find(markers + "AnimSequence_128.AnimNotify_Footstep_60");
    auto* ai = lk.find_class("Engine.AIController");
    CHECK(ai && ai->cdo);
    if (!ai || !ai->cdo) return;
    auto* controller = w.get_object(pawn, "Controller");
    const bool inhaling = w.get_bool(pawn, "bCharacterInhaling");
    const auto requests = audio->stats().requests;
    w.set_object(pawn, "Controller", ai->cdo);
    CHECK(audio_anim_notify(w, pawn, mesh, breath, nullptr));
    CHECK_EQ(w.get_bool(pawn, "bCharacterInhaling"), inhaling);
    CHECK_EQ(audio->stats().requests, requests);
    w.set_object(pawn, "Controller", controller);
    w.set_bool(pawn, "bDeleteMe", true);
    CHECK(audio_anim_notify(w, pawn, mesh, breath, nullptr));
    CHECK(audio_anim_notify(w, pawn, mesh, roll, nullptr));
    CHECK(audio_anim_notify(w, pawn, mesh, vault, nullptr));
    CHECK(audio_anim_notify(w, nullptr, mesh, vault, nullptr));
    w.set_bool(pawn, "bDeleteMe", false);
    CHECK_EQ(w.get_bool(pawn, "bCharacterInhaling"), inhaling);
    CHECK_EQ(audio->stats().requests, requests);

    const std::string door = "Edge_Pt1-Pt2_Slc.TheWorld.PersistentLevel.Main_Sequence.Prefabs.SPT_OnewayDoor_Seq.";
    auto* actor = lk.find("Edge_Pt1-Pt2_Slc.TheWorld.PersistentLevel.InterpActor_2");
    CHECK(actor);
    audio->set_listener(w.get_vec(actor, "Location"), 0, 0);
    CHECK(w.kismet()->activate_input(lk.find(door + "SeqAct_PlaySound_0"), 0));
    CHECK(w.kismet()->activate_input(lk.find(door + "SeqAct_Interp_1"), 0));
    for (int i = 0; i < 16; ++i) CHECK(story.tick(pad));
    for (const char* cue : {"Doors.Door_Barge", "Doors.Door_Hit", "hatch.Squek"})
        CHECK(std::any_of(audio->trace_lines().begin(), audio->trace_lines().end(), [&](const auto& line) {
            return line.find("level cue name=") == 0 && line.find(cue) != line.npos;
        }));
    // The sound track of the door has a curve of half the volume (0x00e4ed20).
    for (const char* cue : {"Doors.Door_Hit", "hatch.Squek"})
        CHECK(std::any_of(audio->trace_lines().begin(), audio->trace_lines().end(), [&](const auto& line) {
            return line.find("level cue name=") == 0 && line.find(cue) != line.npos && line.find(" instance=0.5 ") != line.npos;
        }));
    CHECK_EQ(audio->mixer().stats().voice_steals, 0);
    CHECK_EQ(audio->stats().errors, 0);
}

TEST(me_audio_sp01_sound_interrupts_and_moving_sources) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) {
        amrtest::skip("SP01 packages and stage unset");
        return;
    }
    const std::string root(stage);
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime runtime;
    sp01::boot(runtime, data, root + "/plain", levels, "INT");
    sp01::Session story(runtime);
    const auto saved = audio_options();
    AudioRuntimeOptions options;
    options.asset_dir = root + "/audio/INT";
    options.threaded = options.trace = options.level_trace = true;
    audio_set_options(options);
    story.prepare(levels, root);
    audio_set_options(saved);
    auto* audio = audio_instance(*runtime.vm);
    auto game = story.start();
    auto& w = story.scene.world;
    auto* k = w.kismet();
    auto* op = runtime.linker.find("Edge_Pt1-Pt2_Slc.TheWorld.PersistentLevel.Main_Sequence.Prefabs."
                                   "SPT_OnewayDoor_Seq.SeqAct_PlaySound_0");
    auto* random = runtime.linker.find("Edge_Pt2_Spt.TheWorld.PersistentLevel.Main_Sequence.SeqAct_TdPlaySoundOnRandomAI_1");
    CHECK(game.pawn && audio && audio->ready() && op && random);
    if (!game.pawn || !audio || !audio->ready() || !op || !random) return;
    std::string why;
    CHECK(story.advance_to_playable_start(why));
    const auto duration = longest_wave(w.get_object(op, "PlaySound"));
    CHECK(duration > 0.f);
    w.set_float(op, "ExtraDelay", .5f);
    w.set_float(w.world_info(), "TimeDilation", .5f);
    const float full = (duration + .5f) * .5f;
    auto remaining = [&] { return w.get_float(op, "SoundDuration"); };
    auto count = [&] { return apt::property(op, "ActivateCount").as<int>(PropKind::Int); };
    // An output is sent in the tick of its action, so the impulse is gone after it.
    k->set_trace(true);
    size_t read = k->trace_lines().size();
    auto stopped = [&] {
        bool sent = false;
        for (const auto& lines = k->trace_lines(); read < lines.size(); ++read)
            sent |= lines[read].second.find(" out ") != std::string::npos &&
                    lines[read].second.find("SPT_OnewayDoor_Seq") != std::string::npos &&
                    lines[read].second.find("SeqAct_PlaySound_0 ") != std::string::npos &&
                    lines[read].second.find("] [2] ") != std::string::npos;
        return sent;
    };
    CHECK(k->activate_input(op, 0));
    CHECK_NEAR(remaining(), full, 1.e-4);
    k->tick(.25f);
    CHECK_NEAR(remaining(), full - .25f, 1.e-4);
    const auto plays = audio->stats().requests;
    CHECK(k->activate_input(op, 0));
    CHECK_EQ(audio->stats().requests, plays + 1);
    CHECK_NEAR(remaining(), full, 1.e-4);
    CHECK(k->activate_input(op, 1));
    CHECK_EQ(remaining(), 0.f);
    CHECK(k->activate_input(op, 0));
    CHECK(!w.get_bool(op, "bStopped"));
    CHECK_NEAR(remaining(), full, 1.e-4);
    k->tick(.25f);
    CHECK(!stopped());
    CHECK(k->activate_input(op, 1));
    k->tick(.25f);
    CHECK(stopped());
    k->tick(.25f);
    CHECK(!stopped());
    const auto activations = count();
    CHECK(k->activate_input(op, 1));
    k->tick(.25f);
    CHECK(stopped() && !w.get_bool(op, "bActive"));  // 0x00e27ea0: a Stop starts an action that has ended
    CHECK_EQ(count(), activations + 1);
    CHECK(k->activate_input(op, 0));
    CHECK_NEAR(remaining(), full, 1.e-4);
    CHECK(k->activate_input(op, 1));
    w.set_float(w.world_info(), "TimeDilation", 1.f);

    // Supply two speakers directly, bypassing only the map's AI variable links. Play and Stop must both go through
    // the real Kismet action. The linked actors only say that the sound has a place: a guard near the player speaks
    // (01259A60), and none is there.
    auto* targets = w.prop_of(random, "Targets");
    auto* links = w.prop_of(random, "VariableLinks");
    CHECK(targets && links && targets->pk == PropKind::Array && links->pk == PropKind::Array);
    if (!targets || !links || targets->pk != PropKind::Array || links->pk != PropKind::Array) return;
    auto& list = *reinterpret_cast<ScriptArray*>(random->props + targets->offset);
    auto& variables = *reinterpret_cast<ScriptArray*>(random->props + links->offset);
    const auto original = list;
    const auto variable_count = variables.num;
    variables.num = 0;
    auto* pawn = w.get_object(game.player_controller, "Pawn");
    Object* speakers[] = {pawn, game.player_controller};
    list = {speakers, 2, 2};
    w.set_float(random, "FadeInTime", .5f);
    w.set_float(random, "FadeOutTime", 0.f);
    const auto before = audio->stats();
    CHECK(k->activate_input(random, 0));
    list = original;
    variables.num = variable_count;
    CHECK_EQ(audio->stats().requests, before.requests);

    // Any other action plays on each of its targets. A controller stands for his pawn.
    {
        auto* wheels = runtime.linker.find("Edge_Pt1-Pt2_Slc.TheWorld.PersistentLevel.Main_Sequence.Prefabs."
                                           "SPT_OnewayDoor_Seq.SeqAct_PlaySound_0");
        auto& on = *reinterpret_cast<ScriptArray*>(wheels->props + w.prop_of(wheels, "Targets")->offset);
        auto& vars = *reinterpret_cast<ScriptArray*>(wheels->props + w.prop_of(wheels, "VariableLinks")->offset);
        const auto kept = on;
        const auto kept_vars = vars.num;
        vars.num = 0;
        on = {speakers, 2, 2};
        const auto start = audio->stats().requests;
        CHECK(k->activate_input(wheels, 0));
        CHECK_EQ(audio->stats().requests, start + 2);
        on = kept;
        vars.num = kept_vars;
        CHECK(k->activate_input(wheels, 1));
    }
    // 0125C300: once at each linked offset. A stop ends the oldest sound of its cue on the target, and no other.
    Object* speech = nullptr;
    for (int i = 0; i < 80 && !speech; ++i) {
        auto* o = runtime.linker.find("Edge_Pt2_Spt.TheWorld.PersistentLevel.Main_Sequence.SeqAct_TdPlaySound_" + std::to_string(i));
        auto* cue = o ? w.get_object(o, "PlaySound") : nullptr;
        if (cue && names().str(cue->name).find("_Merc_Cue") != std::string::npos) speech = o;
    }
    CHECK(speech);
    if (!speech) return;
    {
        auto& on = *reinterpret_cast<ScriptArray*>(speech->props + w.prop_of(speech, "Targets")->offset);
        auto& vars = *reinterpret_cast<ScriptArray*>(speech->props + w.prop_of(speech, "VariableLinks")->offset);
        const auto kept = on;
        const auto kept_vars = vars.num;
        vars.num = 0;
        on = {speakers, 1, 1};
        w.set_float(speech, "FadeOutTime", 0.f);
        const auto now = audio->stats();
        audio->kismet_play_sound(speech, {Vec3{0, 0, 64}, Vec3{0, 0, -64}});
        CHECK_EQ(audio->stats().requests, now.requests + 2);
        for (int i = 1; i < 4; ++i) {
            CHECK(k->activate_input(speech, 1));
            CHECK_EQ(audio->stats().stops, now.stops + std::min(i, 2));
        }
        on = kept;
        vars.num = kept_vars;
    }
    // While someone speaks, the other sounds are lower: sound mode 2 for the length of the line and 0.3 s more.
    CHECK_EQ(int(w.get_byte(game.player_controller, "CurrentSoundMode")), 2);
    // Behind a wall the sound goes down to the level of the action in its fade time, and comes back.
    {
        auto& list = *reinterpret_cast<ScriptArray*>(speech->props + w.prop_of(speech, "Targets")->offset);
        auto& variables = *reinterpret_cast<ScriptArray*>(speech->props + w.prop_of(speech, "VariableLinks")->offset);
        const auto original = list;
        const auto variable_count = variables.num;
        list = {speakers, 1, 1};
        variables.num = 0;
        w.set_float(speech, "FadeInTime", 0.f);
        w.set_float(speech, "OcclusionCheckInterval", .01f);
        w.set_float(speech, "OcclusionVolumeDuckLevel", .3f);
        w.set_float(speech, "OcclusionFadeTime", .1f);
        const auto here = w.get_vec(pawn, "Location");
        const auto heard = [&](Vec3 at) {
            audio->set_listener(at, 0, 0);
            CHECK(k->activate_input(speech, 0));
            audio->clear_trace();
            for (int i = 0; i < 8; ++i) {
                w.tick(1.f / 30);
                audio->tick(1.f / 30);
            }
            audio->flush_output();
            float gain = -1.f, own = 1.f;
            unsigned long newest = 0;
            for (const auto& line : audio->trace_lines()) {
                if (line.find("level voice ") != 0 || line.find("|A_VO_") == line.npos) continue;
                const auto number = [&](const char* key) { return line.c_str() + line.find(key) + std::strlen(key); };
                const auto id = std::strtoul(number(" id="), nullptr, 10);
                if (id < newest) continue;
                // The cue draws its own volume at each play: compare with the first tick, before the ramp.
                const float base = std::strtof(number(" base="), nullptr);
                if (id > newest) own = base;
                newest = id;
                gain = base / own;
            }
            CHECK(k->activate_input(speech, 1));
            return gain;
        };
        const float open = heard({here.x, here.y, here.z + 20.f}), wall = heard({here.x, here.y, here.z - 400.f});
        std::printf("    in the open %.3f, under the floor %.3f\n", open, wall);
        CHECK_NEAR(open, 1.f, 1e-5f);
        CHECK_NEAR(wall, .3f, 1e-5f);
        list = original;
        variables.num = variable_count;
    }

    auto* vault = runtime.linker.find("AS_C1P_OneHanded_Common.AS_C1P_OneHanded_Common."
                                      "AnimSequence_163.AnimNotify_Sound_2");
    auto position = w.get_vec(pawn, "Location");
    audio->clear_trace();
    auto* mesh = w.get_object(pawn, "Mesh");
    CHECK(w.get_bool(vault, "bFollowActor"));
    // The authored bone overrides bFollowActor. Compare the same cue with
    // and without a bone while moving farther than its 500-unit range.
    CHECK(!w.get_name(vault, "BoneName").none());
    CHECK(audio_anim_notify(w, pawn, mesh, vault, nullptr));
    w.set_name(vault, "BoneName", Name{});
    CHECK(audio_anim_notify(w, pawn, mesh, vault, nullptr));
    position.x += 1200.f;
    w.set_vec(pawn, "Location", position);
    audio->set_listener(position, 0, 0);
    audio->tick(1.f / 30);
    audio->flush_output();
    bool fixed = false, following = false;
    for (const auto& line : audio->trace_lines()) {
        if (line.find("level voice ") != 0 || line.find("Foley_Vault_") == line.npos) continue;
        fixed |= line.find(" attenuation=0 ") != line.npos;
        following |= line.find(" distance=0 attenuation=1 ") != line.npos;
    }
    CHECK(fixed && following);

    // PlaySound of the scripts: the place of the actor, or zero, stands for him and the sound
    // goes with him. Any other place is where the sound stays. His next 1,200 units tell them apart.
    auto* cue = w.get_object(vault, "SoundCue");
    const auto says = [&](Vec3 from) {
        audio->stop_group(Name{}, 0.f);
        audio->tick(1.f / 30);
        audio->flush_output();
        audio->clear_trace();
        CHECK(w.event_parms(pawn, "PlaySound", [&](Function* fn, uint8_t* args) {
            std::memcpy(args + fn->find_prop(names().make("InSoundCue"))->offset, &cue, sizeof cue);
            std::memcpy(args + fn->find_prop(names().make("SoundLocation"))->offset, &from, sizeof from);
        }));
        position.x += 1200.f;
        w.set_vec(pawn, "Location", position);
        audio->set_listener(position, 0, 0);
        audio->tick(1.f / 30);
        audio->flush_output();
        std::string where = "silent";
        for (const auto& line : audio->trace_lines()) {
            if (line.find("level voice ") != 0 || line.find("Foley_Vault_") == line.npos) continue;
            where = line.find(" distance=0 attenuation=1 ") != line.npos ? "with him" : "behind";
        }
        return where;
    };
    CHECK(says(position) == "with him");
    CHECK(says({position.x + 1, position.y, position.z}) == "behind");
    // A zero that the script gives is asked for its reach as it is: only a place left out is his own (0x00EF8799, 0x00EF44CF).
    CHECK(says({0, 0, 0}) == "silent");
    position = {100, 0, 0};
    w.set_vec(pawn, "Location", position);
    audio->set_listener(position, 0, 0);
    CHECK(says({0, 0, 0}) == "with him");
    CHECK_EQ(audio->stats().errors, 0);
}

// The sounds of some levels, from the packages of the PC, without a player.
namespace {
struct LevelSounds {
    MeRuntime rt;
    std::unique_ptr<Vm> vm;
    std::unique_ptr<World> world;
    AudioRuntime* audio = nullptr;
};
std::unique_ptr<LevelSounds> sounds_of(const std::vector<std::string>& packages, const campaign::Levels& levels, const std::string& banks,
                                       bool own, AudioHeardRing* heard = nullptr) {
    const std::string plain = std::getenv("ME_CAMPAIGN_PLAIN"), data = std::getenv("ME_SP01_DATA");
    auto out = std::make_unique<LevelSounds>();
    auto& rt = out->rt;
    std::string why;
    for (const auto& name : packages) {
        auto p = Package::load_file(plain + "/" + name + ".upk", Package::Mode::kStream, &why);
        if (!p) p = Package::load_file(data + "/plain/" + name + ".upk", Package::Mode::kStream, &why);
        if (!p) throw std::runtime_error(name + ": " + why);
        rt.linker.add_package(std::move(p));
    }
    rt.linker.link();
    if (!load_pc_config(data + "/game", "INT", &rt.config, &why)) throw std::runtime_error(why);
    instantiate_all(rt.linker, &rt.instances, [&] { rt.applied = apply_config(rt.linker, rt.config, rt.config); });
    (void)take_native_export_errors();
    out->vm = std::make_unique<Vm>(rt.linker);
    out->world = std::make_unique<World>(rt.linker, *out->vm);
    if (own) instance_me_meshes(*out->world, rt.linker.objects());
    if (!out->world->adopt_levels(levels, &why)) throw std::runtime_error(why);
    const auto saved = audio_options();
    AudioRuntimeOptions options;
    options.asset_dir = banks + (std::ifstream(banks + "/INT/audio.vap") ? "/INT" : "/FRA");
    options.threaded = std::getenv("ME_AMBIENT_COST");
    options.heard = heard;
    audio_set_options(options);
    register_audio_natives(*out->vm, *out->world);
    audio_set_options(saved);
    auto* audio = audio_instance(*out->vm);
    CHECK(audio && audio->ready());
    if (audio && audio->ready()) out->audio = audio;
    return out;
}
}  // namespace

// 0x011106a0: the PC gives each loaded actor its own copy of the components of its template, so each machine of a prefab
// is a sound of its own. The loudest 32 waves sound, and a loop that loses its channel is over for good (0x00b6b340).
// The worst place of each zone also prints what it costs. ME_AMBIENT_SHARED=1 shows the game without the switch.
TEST(me_audio_every_placed_sound_is_its_own) {
    const char *plain = std::getenv("ME_CAMPAIGN_PLAIN"), *data = std::getenv("ME_SP01_DATA"), *sp00 = std::getenv("ME_AUDIO_BANKS"),
               *edge = std::getenv("ME_SP01_STAGE"), *flight = std::getenv("ME_FLIGHT_AUDIO_BANKS");
    if (!plain || !data) {
        amrtest::skip("ME_CAMPAIGN_PLAIN or ME_SP01_DATA unset");
        return;
    }
    const bool shared = std::getenv("ME_AMBIENT_SHARED");
    struct Switch {
        bool before = own_sounds;
        ~Switch() { own_sounds = before; }
    } keep;
    own_sounds = !shared;
    struct Zone { std::string chapter; size_t zone; std::string banks; };
    std::vector<Zone> zones = {{"sp00", 0, sp00 ? sp00 : ""},
                               {"sp01a", 0, edge ? std::string(edge) + "/audio" : ""},
                               {"sp01a", 2, edge ? std::string(edge) + "/../sp01_z2/audio" : ""},
                               {"sp01b", 0, flight ? flight : ""}};
    // Zones of the later chapters: ME_OWN_SOUNDS_ZONES="sp03 0 sp05 2", with ME_STORY_TABLE and ME_STORY_STAGE. They run alone.
    const char *wish = std::getenv("ME_OWN_SOUNDS_ZONES"), *table = std::getenv("ME_STORY_TABLE"), *story = std::getenv("ME_STORY_STAGE");
    if (wish && table && story) {
        std::ifstream rows(table);
        campaign::add_chapters(rows);
        zones.clear();
        std::istringstream words(wish);
        for (Zone zone; words >> zone.chapter >> zone.zone;) {
            zone.banks = std::string(story) + "/" + zone.chapter + "/audio";
            zones.push_back(zone);
        }
    }
    for (const auto& zone : zones) {
        const auto* chapter = campaign::chapter_for_id(zone.chapter);
        if (zone.banks.empty()) {
            std::printf("    %s: no bank\n", zone.chapter.c_str());
            continue;
        }
        const campaign::Levels tutorial{"Tutorial_p", "Tutorial_Art", "Tutorial_LW", "Tutorial_Spt", "Tutorial_lgts", "Tutorial_Bac", "Tutorial_Aud"};
        const auto levels = chapter ? chapter->zones.at(zone.zone) : tutorial;
        auto packages = campaign::startup_packages();
        packages.insert(packages.end(), levels.begin(), levels.end());
        if (chapter) packages = campaign::chapter_packages(levels);
        const auto booted = sounds_of(packages, levels, zone.banks, !shared);
        auto& rt = booted->rt;
        auto& w = *booted->world;
        auto* audio = booted->audio;
        if (!audio) return;
        const bool threaded = std::getenv("ME_AMBIENT_COST");

        // What the PC plays: each actor in order counts for the limit of its cue, then its distance decides.
        struct Emitter { Object *actor, *sound, *cue; Vec3 at; float reach, spread; bool limited, pauses; };
        std::vector<Emitter> all;
        std::set<Object*> sounds;
        std::map<Object*, std::pair<CueVoices, AudioCueInfo>> cues;
        for (size_t next = 0; auto* actor = w.next_actor_of_class(rt.linker.find_class("Engine.AmbientSound"), &next);) {
            auto* sound = w.get_object(actor, "AudioComponent");
            auto* cue = sound ? w.get_object(sound, "SoundCue") : nullptr;
            if (!cue || !w.get_bool(actor, "bAutoPlay")) continue;
            auto [it, fresh] = cues.try_emplace(cue);
            auto& info = it->second.second;
            if (fresh) audio_capture_cue(cue, &info);
            float reach = 0, spread = 0;  // the PC draws the reach at each start (0x00B7DD60)
            bool pauses = false;  // it sounds now and then
            for (const auto& n : info.nodes) {
                if (n.attenuate && n.radius_max > reach) reach = n.radius_max, spread = n.radius_spread[1];
                pauses |= n.delay_max > 0;
            }
            all.push_back({actor, sound, cue, w.get_vec(actor, "Location"), reach, spread, false, pauses});
            sounds.insert(sound);
            if (const auto over = it->second.first.play(all.size(), 0, info.max_concurrent, info.time_to_live, info.never_above)) {
                it->second.first.end(over);
                all[over - 1].limited = true;
            }
        }
        const auto near = [&](const Emitter& e, const Vec3& p, float draw = 0) {  // draw -1 to 1: the smallest and the largest reach
            const float x = e.at.x - p.x, y = e.at.y - p.y, z = e.at.z - p.z;
            const float reach = e.reach + draw * e.spread;
            return !e.limited && e.reach > 0 && x * x + y * y + z * z < reach * reach;
        };
        std::vector<std::pair<int, size_t>> places;
        for (size_t i = 0; i < all.size(); ++i)
            places.push_back({int(std::count_if(all.begin(), all.end(), [&](const auto& e) { return near(e, all[i].at); })), i});
        std::sort(places.rbegin(), places.rend());
        int limited = 0;
        for (const auto& e : all) limited += e.limited;
        std::printf("    %s zone %zu: %zu placed sounds, %zu of their own, %d stopped by the limit, at most %d in reach\n", zone.chapter.c_str(),
                    zone.zone, all.size(), sounds.size(), limited, places.empty() ? 0 : places[0].first);
        if (all.empty()) continue;
        if (!shared) CHECK_EQ(sounds.size(), all.size());
        for (const size_t rank : {size_t(0), places.size() / 4, places.size() / 2}) {
            const auto here = all[places[rank].second].at;
            audio->set_listener(here, 0, 0);
            for (int i = 0; i < 30; ++i) audio->tick(1.f / 30);
            std::map<std::string, std::pair<int, int>> heard;  // on the PC, here
            for (const auto& e : all) {
                auto& row = heard[(e.pauses ? "(now and then) " : "") + e.cue->path()];
                row.first += near(e, here);
                row.second += !shared && audio->component_is_playing(e.sound);
            }
            const auto instructions = [] {
#ifdef __APPLE__
                rusage_info_v4 use{};
                proc_pid_rusage(getpid(), RUSAGE_INFO_V4, reinterpret_cast<rusage_info_t*>(&use));
                return use.ri_instructions;
#else
                return uint64_t(0);
#endif
            };
            if (threaded) {
                uint64_t game = 0, mix = 0;
                for (int round = 0; round < 10; ++round) {
                    audio->flush_output();
                    audio->hold_output(true);
                    const auto a = instructions();
                    for (int i = 0; i < 30; ++i) audio->tick(1.f / 30);
                    const auto b = instructions();
                    audio->flush_output();
                    game += b - a;
                    mix += instructions() - b;
                }
                std::printf("    COST %s zone %zu place %zu: game %.0f instructions a tick, mix %.0f\n", zone.chapter.c_str(), zone.zone, rank,
                            double(game) / 300, double(mix) / 300);
            }
            const auto before = audio->mixer().stats();
            const auto start = std::chrono::steady_clock::now();
            for (int i = 0; i < 300; ++i) audio->tick(1.f / 30);
            const auto& s = audio->mixer().stats();
            std::printf("    %s zone %zu place %zu (%.0f %.0f %.0f): tick %.1f us, mix cpu %.1f us, voice frames %llu, most voices %d, "
                        "without a channel %d, steals %d, waves %zu bytes, errors %d\n", zone.chapter.c_str(), zone.zone, rank, here.x, here.y, here.z,
                        std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count() / 300,
                        (s.mix_cpu_ms - before.mix_cpu_ms) * 1000 / 300, (unsigned long long)(s.voice_frames - before.voice_frames) / 300,
                        s.max_active, audio->mixer().without_channel(), s.voice_steals, audio->mixer().encoded_bytes(), audio->stats().errors);
            for (const auto& [cue, n] : heard)
                if (n.first || n.second) std::printf("      %-70s PC %d here %d%s\n", cue.c_str(), n.first, n.second, n.first == n.second ? "" : "  <<");
            if (shared) continue;
            std::vector<Object*> lost;
            for (const auto& e : all) {
                if (e.pauses) continue;
                const bool playing = audio->component_is_playing(e.sound);
                CHECK(!playing || near(e, here, 1));
                const bool silent = !playing && near(e, here, -1);
                if (silent || (playing && !near(e, here, 1)))
                    std::printf("        %s %s: reach %.0f, give or take %.0f%s\n", playing ? "plays" : "silent", e.actor->path().c_str(),
                                e.reach, e.spread, e.limited ? ", stopped by the limit" : "");
                if (silent) lost.push_back(e.sound);
            }
            std::printf("      %zu loops over without a channel, %d waves in all\n", lost.size(), s.dropped);
            CHECK(int(lost.size()) <= s.dropped);
            CHECK(s.voice_steals == 0);
            for (const Vec3 at : {Vec3{here.x, here.y, here.z + 1e6f}, here}) {
                audio->set_listener(at, 0, 0);
                for (int i = 0; i < 5; ++i) audio->tick(1.f / 30);
            }
            for (auto* sound : lost) CHECK(!audio->component_is_playing(sound));
        }
        for (const auto& wave : audio->cold_waves()) std::printf("      cold %s\n", wave.c_str());
    }
}

// The group of a cue says which waves come first and which are never ended, whatever the component says (0x00b6fc54, 0x00b6fc66).
// Forty loud loops around her have more waves than the PC has channels: a line of the story is still heard to its end.
TEST(me_audio_no_loop_cuts_a_line_of_dialogue) {
    const char *plain = std::getenv("ME_CAMPAIGN_PLAIN"), *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_SP01_STAGE");
    if (!plain || !data || !stage) {
        amrtest::skip("ME_CAMPAIGN_PLAIN, ME_SP01_DATA or ME_SP01_STAGE unset");
        return;
    }
    struct Switch {
        bool before = own_sounds;
        ~Switch() { own_sounds = before; }
    } keep;
    own_sounds = true;
    const auto levels = campaign::chapter_for_id("sp01a")->zones.at(0);
    AudioHeardRing ring;
    const auto booted = sounds_of(campaign::chapter_packages(levels), levels, std::string(stage) + "/audio", true, &ring);
    auto* audio = booted->audio;
    if (!audio) return;
    auto& w = *booted->world;
    auto& lk = booted->rt.linker;
    const auto& groups = audio->groups();
    std::string first, both;
    const auto rows = apt::property(lk.find_class("Engine.AudioDevice")->cdo, "SoundGroups");
    for (int i = 0; i < rows.array().num; ++i) {
        const auto name = names().str(rows.element(i).field("GroupName").as<Name>(PropKind::Name)) + " ";
        if (groups.endless >> (i + 1) & 1) {
            both += name;
            CHECK(groups.always >> (i + 1) & 1);
        } else if (groups.always >> (i + 1) & 1) first += name;
    }
    std::printf("    first: %s\n    first and never ended: %s\n", first.c_str(), both.c_str());
    CHECK(!first.empty() && !both.empty());

    // Two cues with one loop each that nothing limits, and the lines that the bank of the level has.
    std::vector<std::pair<Object*, float>> loops;  // and the volume of the wave
    float loudest = 0;
    struct Line { Object* cue; double seconds; int waves; };
    std::map<std::string, Line> lines;
    for (auto* cue : lk.objects()) {
        if (!cue || !cue->cls || names().str(cue->cls->name) != "SoundCue" || !cue->props) continue;
        AudioCueInfo info;
        audio_capture_cue(cue, &info, [&](AudioNodeInfo& n) {  // the voices are in the bank only, as in the game
            AudioAsset asset;
            const bool found = audio->mixer().bank()->find(n.wave_package + "|" + n.wave_object, &asset);
            n.wave_volume = asset.volume;
            return found;
        });
        double seconds = 0;
        float level = 0;  // of its loudest wave
        int waves = 0;
        bool simple = true, turns = false, chain = false;
        for (const auto& n : info.nodes) {
            AudioAsset asset;
            if (!n.wave_object.empty()) {
                ++waves;
                level = std::max(level, n.wave_volume * info.volume_multiplier);
                simple &= audio->mixer().bank()->find(n.wave_package + "|" + n.wave_object, &asset);
                if (simple) seconds += double(asset.frames) / asset.sample_rate;
            } else {
                turns |= n.cls == "SoundNodeLooping";
                chain |= n.cls == "SoundNodeConcatenator";
                simple &= n.cls == "SoundNodeLooping" || n.cls == "SoundNodeConcatenator" || n.cls == "SoundNodeAttenuation" || n.cls == "TdSoundNodeMixGroup";
            }
        }
        if (!simple || !waves) continue;
        const auto group = groups.index(w.get_name(cue, "SoundGroup"));
        if (turns && waves == 1 && !(groups.always >> group & 1) && loops.size() < 2 && level > 0) loops.push_back({cue, level / info.volume_multiplier});
        // A line of the radio is the voice, then the click of the radio.
        if (!turns && (chain || waves == 1) && groups.endless >> group & 1 && seconds > 1 && seconds < 8)
            if (lines.try_emplace(names().str(w.get_name(cue, "SoundGroup")), Line{cue, seconds, waves}).second) loudest = std::max(loudest, level);
    }
    CHECK_EQ(loops.size(), 2u);
    CHECK(!lines.empty());
    if (loops.size() != 2 || lines.empty()) return;
    const int32_t many = 1000;
    // Louder than every line, by less than the 1 that a wave which comes first gets. The second one is in a group that comes first too, but may be ended.
    for (const auto& [cue, volume] : loops) {
        w.set_float(cue, "VolumeMultiplier", (loudest + .5f) / volume);
        for (const char* limit : {"MaxConcurrentPlayCount", "AbsoluteMaxConcurrentPlayCount"})
            if (auto* p = w.prop_of(cue, limit)) std::memcpy(cue->props + p->offset, &many, 4);
    }
    w.set_name(loops[1].first, "SoundGroup", names().make(first.substr(0, first.find(' '))));

    const Vec3 here{0, 0, 1e6f};  // far from the sounds of the level
    audio->set_listener(here, 0, 0);
    struct End { int tick = 0, waves = 0; bool cut = false; };
    std::map<std::string, End> ended;
    int tick = 0, cut_loops = 0;
    audio->set_voice_observer([&](const AudioMixer::Event& e) {
        if (e.kind != AudioMixer::Event::Kind::Finish || e.leaf < 0) return;
        auto& end = ended[e.cue];
        end.tick = tick;
        ++end.waves;
        end.cut |= e.dropped;
        cut_loops += e.dropped;
    });
    const auto run = [&](int n) { for (int i = 0; i < n; ++i, ++tick) audio->tick(1.f / 30); };
    const auto around = [&](Object* cue, int count, bool always) {
        std::vector<Object*> out;
        for (int i = 0; i < count; ++i) {
            out.push_back(audio->create_component(nullptr, cue, false, true, &here));
            w.set_bool(out.back(), "bAlwaysPlay", always);
            audio->component_play(out.back());
        }
        return out;
    };
    const auto playing = [&](const std::vector<Object*>& all) {
        return int(std::count_if(all.begin(), all.end(), [&](auto* c) { return audio->component_is_playing(c); }));
    };
    for (const bool ranked : {false, true}) {
        // The bit of the component counts for nothing: with it these loops would come before the line.
        const auto noise = around(loops[ranked].first, 40, true);
        run(5);
        CHECK(cut_loops >= 8);
        for (const auto& [group, line] : lines) {
            std::set<std::string> heard;
            const auto listen = [&] { audio->take_heard([&](const std::string& cue, const std::string&, float) { heard.insert(cue); }); };
            listen();
            heard.clear();
            ended.clear();
            const int start = tick;
            bool started = false;
            audio->actor_play_sound(nullptr, line.cue, nullptr, false, &started);
            CHECK(started);
            run(int(line.seconds * 30) + 90);
            listen();
            const auto end = std::find_if(ended.begin(), ended.end(), [&](const auto& e) { return e.first.find(names().str(line.cue->name)) != std::string::npos; });
            CHECK(end != ended.end());
            if (end == ended.end()) continue;
            std::printf("    %s %s: %.2f s, ended after %.2f s%s, %s\n", ranked ? "among sounds that come first," : "among loops,", group.c_str(), line.seconds,
                        double(end->second.tick - start) / 30, end->second.cut ? ", CUT" : "", heard.count(end->first) ? "heard" : "not heard");
            CHECK(!end->second.cut);
            CHECK_EQ(end->second.waves, line.waves);
            CHECK_NEAR(double(end->second.tick - start) / 30, line.seconds, .1);
            if (!ranked) CHECK(heard.count(end->first));
        }
        CHECK(playing(noise) > 0);
        for (auto* c : noise) audio->component_stop(c);
        run(5);
        cut_loops = 0;
    }
    CHECK_EQ(audio->stats().errors, 0);
}

// Every cue of the Office, played from its bank through the short loop and the old one: the sounds near and far, some that fade,
// the music. The third run repeats the second, to show that the run itself always gives the same samples.
TEST(me_audio_office_short_loop_gives_the_same_bits) {
    const char *plain = std::getenv("ME_CAMPAIGN_PLAIN"), *data = std::getenv("ME_SP01_DATA"), *flight = std::getenv("ME_FLIGHT_AUDIO_BANKS");
    if (!plain || !data || !flight) {
        amrtest::skip("ME_CAMPAIGN_PLAIN, ME_SP01_DATA or ME_FLIGHT_AUDIO_BANKS unset");
        return;
    }
    const auto& levels = campaign::chapter_for_id("sp01b")->zones.at(2);
    const auto play = [&](bool slow, std::vector<int16_t>& out) {
        mixer_slow = slow;
        MeRuntime rt;
        std::string why;
        for (const auto& name : campaign::chapter_packages(levels)) {
            auto p = Package::load_file(std::string(plain) + "/" + name + ".upk", Package::Mode::kStream, &why);
            if (!p) p = Package::load_file(std::string(data) + "/plain/" + name + ".upk", Package::Mode::kStream, &why);
            if (!p) throw std::runtime_error(name + ": " + why);
            rt.linker.add_package(std::move(p));
        }
        rt.linker.link();
        if (!load_pc_config(std::string(data) + "/game", "INT", &rt.config, &why)) throw std::runtime_error(why);
        instantiate_all(rt.linker, &rt.instances, [&] { rt.applied = apply_config(rt.linker, rt.config, rt.config); });
        (void)take_native_export_errors();
        Vm vm(rt.linker);
        World w(rt.linker, vm);
        if (!w.adopt_levels(levels, &why)) throw std::runtime_error(why);
        const auto saved = audio_options();
        AudioRuntimeOptions options;
        options.asset_dir = std::string(flight) + "/INT";
        options.capture = true;
        audio_set_options(options);
        register_audio_natives(vm, w);
        audio_set_options(saved);
        auto* audio = audio_instance(vm);
        CHECK(audio && audio->ready());
        if (!audio || !audio->ready()) return;
        size_t next = 0;
        auto* actor = w.next_actor_of_class(rt.linker.find_class("Engine.AmbientSound"), &next);
        std::vector<std::pair<std::string, Object*>> cues;
        for (auto* o : rt.linker.objects())
            if (o && apt::is_a(o, "SoundCue")) cues.push_back({o->path(), o});
        // Many cues come with several packages under one name. They stay in the order of the linker: by address, each run would
        // play them in another order.
        std::stable_sort(cues.begin(), cues.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        const auto here = w.get_vec(actor, "Location");
        std::fill(std::begin(AudioMixer::frames_by_loop), std::end(AudioMixer::frames_by_loop), 0);
        std::vector<Object*> started;
        for (size_t i = 0; i < cues.size() + 120; ++i) {
            audio->set_listener({here.x + 10.f * float(i % 64), here.y, here.z}, float(i) * .01f, 0);
            if (i < cues.size()) {
                AudioCueInfo info;
                audio_capture_cue(cues[i].second, &info);
                float reach = 1000;
                for (const auto& n : info.nodes)
                    if (n.attenuate) reach = n.radius_max;
                const Vec3 at{here.x + reach * .1f * float(i % 11), here.y + 100, here.z};
                auto* sound = audio->create_component(actor, cues[i].second, i % 4 != 0, true, &at);
                if (sound && i % 4 == 0) audio->component_fade_in(sound, .5f, .8f);
                started.push_back(sound);
            }
            if (i >= 20 && i - 20 < started.size() && i % 3 == 0 && started[i - 20]) audio->component_fade_out(started[i - 20], .4f, 0);
            if (i >= 60 && i - 60 < started.size() && started[i - 60]) audio->component_stop(started[i - 60]);
            audio->tick(1.f / 30);
        }
        audio->flush_output();
        out = audio->mixer().captured();
        const auto& s = audio->mixer().stats();
        const auto* f = AudioMixer::frames_by_loop;
        std::printf("    %s: %zu cues, %zu samples, at most %d voices, %d voices started, voice frames: usual %llu, vorbis %llu, fading %llu, "
                    "muffled %llu; silent %llu; mixer %.0f ms; errors %d\n", slow ? "old loop" : "short loop", cues.size(), out.size(), s.max_active, s.voices_started,
                    (unsigned long long)f[0], (unsigned long long)f[1], (unsigned long long)f[2], (unsigned long long)f[3],
                    (unsigned long long)s.silent_frames, s.mix_cpu_ms, audio->stats().errors);
    };
    std::vector<int16_t> quick, old, again;
    play(false, quick);
    play(true, old);
    play(true, again);
    mixer_slow = false;
    CHECK(quick.size() == old.size() && old == again);
    size_t heard = 0, different = 0;
    for (size_t i = 0; i < old.size() && i < quick.size(); ++i) heard += old[i] != 0, different += old[i] != quick[i];
    std::printf("    %zu samples not zero, %zu different\n", heard, different);
    CHECK(heard > old.size() / 2);
    CHECK_EQ(different, size_t(0));
}

// 012C3E60. Every place has its background; from a room the sounds of the street go down to 15 % in 0.6 s.
TEST(me_audio_sp01_each_place_has_its_background) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) {
        amrtest::skip("SP01 packages and stage unset");
        return;
    }
    const std::string root(stage);
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime runtime;
    sp01::boot(runtime, data, root + "/plain", levels, "INT");
    sp01::Session story(runtime);
    const auto saved = audio_options();
    AudioRuntimeOptions options;
    options.asset_dir = root + "/audio/INT";
    audio_set_options(options);
    story.prepare(levels, root);
    audio_set_options(saved);
    auto* audio = audio_instance(*runtime.vm);
    auto game = story.start();
    auto& w = story.scene.world;
    CHECK(game.pawn && audio && audio->ready());
    if (!game.pawn || !audio || !audio->ready()) return;
    // The intro hangs her on a helicopter in the first tick (0x00d1d770). This test is about the roof.
    for (auto* seq : w.kismet()->sequences())
        for (auto* op : w.kismet()->sequence_objects(seq))
            if (op && apt::is_a(op, "SeqEvent_RemoteEvent") && w.get_name(op, "EventName") == names().make("IntroCS")) w.set_bool(op, "bEnabled", false);
    std::string why;
    CHECK(story.advance_to_playable_start(why));
    auto* pawn = game.pawn;
    const auto current = [&] { return w.get_object(pawn, "CurrentReverbVolume"); };
    const auto sound = [&](Object* zone) { return zone ? w.get_object(zone, "AmbientSoundComponent") : nullptr; };
    const auto run = [&](float seconds) {
        for (float t = 0; t < seconds; t += 1.f / 30) {
            me_tick_zone(w, pawn, 1.f / 30, audio);
            audio->tick(1.f / 30);
        }
    };
    PadSample pad{};
    pad.dt = 1.f / 30;
    for (int i = 0; i < 30; ++i) CHECK(story.tick(pad));
    auto* street = current();
    CHECK(street);  // the level gives this roof the type of a room
    if (!street) return;
    CHECK(sound(street) && sound(street)->outer == street && audio->component_is_playing(sound(street)));
    CHECK(sound(street) != w.get_object(street->cls->cdo, "AmbientSoundComponent"));
    // The next part of the chapter has a bank of its own: a new mixer in the same world. The PC has one sound device, so
    // the volumes of the player, the level of the rooms and the background of the place are what they were.
    {
        for (const auto& [group, gain] : {std::pair("Master", .3f), std::pair("Music", .6f), std::pair("VO", .8f)}) audio->set_group_volume(group, gain);
        for (int i = 0; i < 60; ++i) CHECK(story.tick(pad));  // the fade of the start is over
        const auto state = audio->device_state();
        const auto gain = [&](const SoundDeviceState& of, const char* group) { return of.gains[of.groups.index(names().make(group))]; };
        CHECK_NEAR(gain(state, "Master"), .3f, 1e-6);
        CHECK_NEAR(gain(state, "IndoorAmbient") / gain(state, "OutdoorAmbient"), .15f, 1e-6);  // she is outside
        release_world_audio(w);
        audio_set_options(options);
        register_audio_runtime(*runtime.vm, w);
        audio_set_options(saved);
        audio = audio_instance(*runtime.vm);
        CHECK(audio && audio->ready());
        if (!audio || !audio->ready()) return;
        audio->continue_from(state);
        me_zone_in_new_mixer(w, pawn, *audio);
        for (int i = 0; i < 60; ++i) CHECK(story.tick(pad));
        const auto now = audio->device_state();
        int other = 0;
        for (size_t i = 0; i < now.gains.size(); ++i) other += std::fabs(now.gains[i] - state.gains[i]) > 1e-6f;
        CHECK_EQ(other, 0);
        CHECK(current() == street && audio->component_is_playing(sound(street)));
    }
    const auto errors = audio->stats().errors;
    // From here the player does not move by herself: her place is set and the rule runs alone.
    std::vector<Object*> rooms;
    for (size_t next = 0; auto* zone = w.next_actor_of_class(runtime.linker.find_class("TdGame.TdReverbVolume"), &next);)
        if (zone != street && audio->zone_at(w.get_vec(zone, "Location")) == zone) rooms.push_back(zone);
    CHECK(rooms.size() >= 5);
    if (rooms.size() < 2) return;
    const auto home = w.get_vec(pawn, "Location");
    auto* before = street;
    for (auto* room : rooms) {
        w.set_vec(pawn, "Location", w.get_vec(room, "Location"));
        run(.5f);
        CHECK(current() == room && audio->component_is_playing(sound(room)));
        run(2.2f);  // FadeOutTime 2
        CHECK(!audio->component_is_playing(sound(before)));
        before = room;
    }
    run(12.f);  // longer than any of these waves: they turn in a loop
    CHECK(audio->component_is_playing(sound(before)));
    std::printf("    %d places, most voices at once %d\n", int(rooms.size()), audio->mixer().stats().max_active);
    // The echo is that of the place of the view, not of her: half a second behind a door it is on its way there, and
    // after FadeTime it is all there (01029CA0). Two places of one type share it.
    {
        std::set<int> types;
        int last = audio->echo_type();
        for (auto* room : rooms) {
            const auto settings = apt::property(room, "Settings");
            const int type = settings.field("ReverbType").as<uint8_t>(PropKind::Byte);
            const float level = 2.f * settings.field("Volume").as<float>(PropKind::Float);
            const float seconds = settings.field("FadeTime").as<float>(PropKind::Float);
            const float from = audio->mixer().place().level;
            audio->set_listener(w.get_vec(room, "Location"), 0, 0);
            for (int i = 0; i < 15; ++i) audio->tick(1.f / 30);
            CHECK_EQ(audio->echo_type(), type);
            if (type != last && type && level != from) {
                const float now = audio->mixer().place().level;
                CHECK(now > std::min(from, level) && now < std::max(from, level));
            }
            for (float t = 0; t < seconds; t += 1.f / 30) audio->tick(1.f / 30);
            if (type != last) {
                CHECK_NEAR(audio->mixer().place().level, type ? level : 0.f, 1e-6f);
                CHECK_EQ(audio->mixer().place().decay, echo_preset(type).decay);
            }
            types.insert(last = type);
        }
        std::printf("    %d kinds of echo\n", int(types.size()));
        CHECK(types.size() >= 2);
        // Out of all of them the level has its own, DefaultReverbSettings.
        audio->set_listener({home.x, home.y, home.z + 500000.f}, 0, 0);
        for (int i = 0; i < 70; ++i) audio->tick(1.f / 30);
        CHECK_EQ(audio->echo_type(), int(apt::property(w.world_info(), "DefaultReverbSettings").field("ReverbType").as<uint8_t>(PropKind::Byte)));
        // The groups that the PC keeps dry.
        const auto& groups = audio->groups();
        std::string dry;
        const auto rows = apt::property(runtime.linker.find_class("Engine.AudioDevice")->cdo, "SoundGroups");
        for (int i = 0; i < rows.array().num; ++i)
            if (groups.dry >> (i + 1) & 1) dry += names().str(rows.element(i).field("GroupName").as<Name>(PropKind::Name)) + " ";
        std::printf("    dry: %s\n", dry.c_str());
    }
    // Nowhere, then back within the fade: the PC leaves that place silent.
    w.set_vec(pawn, "Location", {home.x, home.y, home.z + 500000.f});
    run(.5f);
    CHECK(!current());
    w.set_vec(pawn, "Location", w.get_vec(before, "Location"));
    run(2.5f);
    CHECK(current() == before && !audio->component_is_playing(sound(before)));
    CHECK_EQ(audio->mixer().stats().voice_steals, 0);
    CHECK_EQ(audio->stats().errors, errors);

    AudioGroups groups;
    auto* device = runtime.linker.find_class("Engine.AudioDevice")->cdo;
    groups.load(device);
    auto gains = groups.volume;
    const auto gain = [&](const char* name) { return gains[groups.index(names().make(name))]; };
    const float effects = gain("InGameSFX");
    groups.set_places(1.f, .15f, 10., .6f, gains);
    groups.update(device, 10.3, gains);
    CHECK_NEAR(gain("OutdoorAmbient"), .575f, 1e-4);
    groups.update(device, 10.7, gains);
    for (const char* name : {"OutdoorAmbient", "OutdoorAmbientProps", "Helicopter"}) CHECK_NEAR(gain(name), .15f, 1e-5);
    CHECK_NEAR(gain("IndoorAmbient"), 1.f, 1e-5);
    CHECK_EQ(gain("InGameSFX"), effects);
    groups.set_places(1.f, 1.f, 20., .6f, gains);
    groups.update(device, 21., gains);
    CHECK_NEAR(gain("OutdoorAmbientProps"), 1.f, 1e-5);
}

TEST(me_audio_sp01_rooftop_uses_resident_waves_after_intro) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) {
        amrtest::skip("SP01 packages and stage unset");
        return;
    }
    CHECK(data && stage);
    if (!data || !stage) return;
    const std::string root(stage);
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    for (const std::string lang : {"FRA", "INT"}) {
        MeRuntime runtime;
        sp01::boot(runtime, data, root + "/plain", levels, lang);
        sp01::Session story(runtime);
        const auto saved = audio_options();
        AudioRuntimeOptions options;
        options.asset_dir = root + "/audio/" + lang;
        // The levels need every sample, so the trace turns the reader of the console off. One run has the reader.
        const bool reader = lang == "FRA";
        options.threaded = options.trace = true;
        options.level_trace = !reader;
        audio_set_options(options);
        story.prepare(levels, root);
        audio_set_options(saved);
        auto* audio = audio_instance(*runtime.vm);
        CHECK(audio && audio->ready());
        if (!audio || !audio->ready()) return;
        CHECK(audio->preload_zone(0));
        CHECK(amrtest::wait_for_reads([&] { return audio->mixer().prefetch_finished(); }));
        CHECK_EQ(audio->stats().requests, 0);
        CHECK_EQ(audio->mixer().stats().voices_started, 0);
        const auto game = story.start();
        CHECK(game.error.empty() && game.pawn);
        if (!game.error.empty() || !game.pawn) return;
        std::string why;
        const bool playable = story.advance_to_playable_start(why);
        CHECK(playable);
        if (!playable) {
            std::puts(why.c_str());
            return;
        }
        const auto planned = [&] { return audio->mixer().encoded_bytes() - audio->mixer().stats().rest_bytes; };
        const auto resident = planned();
        const auto requests = audio->stats().requests;
        // Include the music at the third tick and approach the first gap
        // from opposite sides, varying the steering during the jump.
        const int side = lang == "FRA" ? -1 : 1;
        for (int i = -15; i < 145; ++i) {
            PadSample pad{};
            pad.dt = 1.f / 30;
            if (i >= 0) pad.ly = 0;
            if (i >= 0 && i < 24) pad.lx = 128 + side * 48;
            if (i >= 24 && i < 61) pad.lx = 128 + side * 64;
            if (i >= 24 && i < 27) pad.buttons = MeL1;
            if (i >= 62 && i < 70) pad.buttons = MeL2;
            CHECK(story.tick(pad));
        }
        audio->flush_output();
        CHECK(audio->stats().requests > requests);
        // Without the reader whole waves do not all fit. With it every sound was resident. The rest of the long waves
        // that play takes room, and the reader frees it from the end of its list, the ambience: only that comes late,
        // and never from the game thread.
        if (reader) {
            for (const auto& key : audio->cold_waves()) {
                AudioAsset late;
                if (!audio->mixer().bank()->find(key, &late) || late.category != "ambience")
                    throw std::runtime_error("read late: " + key);
                std::printf("    read late: %s\n", key.c_str());
            }
            CHECK_EQ(audio->stats().game_thread_reads, 0);
            CHECK(planned() <= resident);
        }
        if (!reader) CHECK(audible_music(*audio, "Edge_SB01_Mus_|A_M_SP01A.RAW.ambience_01"));
        bool ramp = false;
        for (const auto& line : audio->trace_lines()) {
            if (line.find("asset=Edge_SB01_Mus_|A_M_SP01A.RAW.ambience_01 ") == line.npos) continue;
            const auto at = line.find("fade_max=");
            if (at == line.npos) continue;
            const double level = std::atof(line.c_str() + at + 9);
            if (level > 0.1 && level < 0.9) ramp = true;
        }
        CHECK(ramp || reader);
        CHECK(audio->checkpoint_music().find("ambience_01") != std::string::npos);
        CHECK_EQ(audio->mixer().stats().voice_steals, 0);
        // Some sounds are delayed past the listener's exit from their
        // radius. Also exercise both exports sharing an object path.
        for (const char* label : {"Edge_Pt1_Aud.A_Ambience_Vehicles.TruckReverse.TruckReverse_01",
                                  "Edge_Pt1_Aud.A_Ambience_Construction.JackHammer.JackHammer_01",
                                  "Edge_Pt1_Aud.A_Prop_AC.A_Prop_ACLargeRattle",
                                  "Edge_Pt1.A_Prop_AC.A_Prop_ACLargeRattle"}) {
            CHECK(audio->preload_cue(audio->find_cue(label)));
        }
        CHECK_EQ(audio->stats().errors, 0);
    }
}

TEST(me_audio_sp01_rooftop_registers_foley_without_inline_wave_reads) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) {
        amrtest::skip("SP01 packages and stage unset");
        return;
    }
    vita::Sp01VitaSession session;
    vita::Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why) ||
        !session.resume_checkpoint("Rooftop_Action", why)) throw std::runtime_error(why);
    constexpr auto zone = vita::Sp01RenderZone::Zone2;
    vita::SceneData scene;
    if (!vita::load_scene_file(session.zone_scene_path(zone), &scene, &why) ||
        !session.commit_zone_swap(zone, SceneBindingPlan(scene.bindings), why))
        throw std::runtime_error(why);
    auto* audio = audio_instance(*session.runtime().vm);
    CHECK(audio && audio->ready());
    if (!audio || !audio->ready()) return;
    CHECK(!audio->needs_kismet_poll());
    CHECK(audio->stats().output_threaded);
    CHECK_EQ(audio->stats().requests, 0);
    CHECK_EQ(audio->stats().bank_fallback_reads, 0);
    CHECK_EQ(audio->mixer().stats().encoded_bytes, 0u);
    CHECK(amrtest::wait_for_reads([&] { return audio->mixer().prefetch_finished(); }));
    const size_t reserved = audio->mixer().encoded_bytes();
    CHECK(reserved > 0 && reserved <= AudioPrefetch::kMaxBankWarm);

    // Play immediately from the completed plan, then check every remaining
    // random variant of the same cues without relying on the RNG sequence.
    const char* labels[] = {
        "TdGame.A_Character_Female_01.Body.Roll",
        "TdGame.A_Material_Footstep.Concrete._02_Female_FootStepWalk",
        "TdGame.A_Character_Effects.Movement.Vault",
        "TdGame.A_Character_Female_01.Breath_Medium.Breath_Medium_Short_In",
        "TdGame.A_Character_Female_01.Breath_Medium.Breath_Medium_Short_Out",
        "TdGame.A_Character_Female_01.Cloth.Run",
    };
    std::set<std::string> started;
    audio->set_voice_observer([&](const AudioMixer::Event& e) {
        if (e.kind == AudioMixer::Event::Kind::Start && e.volume > 0) started.insert(e.cue);
    });
    audio->set_capture(true);
    for (const char* label : labels) CHECK(audio->play_director_cue(audio->find_cue(label), 1.f, 1.f));
    audio->tick(1.f / 30);
    audio->flush_output();
    audio->set_voice_observer({});
    const auto& pcm = audio->mixer().captured();
    CHECK(std::any_of(pcm.begin(), pcm.end(), [](int16_t sample) { return sample != 0; }));
    for (const char* label : labels) {
        CHECK(started.count(label));
        CHECK(audio->preload_cue(audio->find_cue(label)));
    }
    CHECK_EQ(audio->stats().bank_fallback_reads, 0);
    CHECK_EQ(audio->mixer().encoded_bytes(), reserved);
    CHECK_EQ(audio->mixer().stats().voice_steals, 0);
    CHECK_EQ(audio->stats().errors, 0);
    CHECK(!audio->stats().output_failed);
    CHECK_EQ(session.audio().stats().output.underruns, 0u);
}

TEST(me_audio_pc_velocity_filters_and_curves) {
    // TdGame.A_Character_Effects.Movement.RunWind.TdSoundNodeVelocity_2
    AudioVelocity v;
    v.min_speed = 400;
    v.max_speed = 700;
    v.rise = v.fall = 1;
    v.min_volume = 0;
    v.max_pitch = 1.2f;
    v.curve = 2;
    float gain = 1, pitch = 1;
    v.apply(120, 1.f / 30, gain, pitch);
    CHECK_EQ(gain, 0.f);
    CHECK_EQ(pitch, 1.f);
    gain = pitch = 1;
    v.apply(900, .5f, gain, pitch);
    CHECK_EQ(gain, .25f);
    CHECK_NEAR(pitch, 1.05f, .00001);
    gain = pitch = 1;
    v.apply(0, .25f, gain, pitch);
    CHECK_EQ(gain, .0625f);
    // Initial speed seeds the filter. Nested nodes multiply the input.
    for (uint8_t curve = 0; curve < 4; ++curve) {
        v.previous = -1;
        v.curve = curve;
        gain = .5f;
        pitch = 1;
        v.apply(550, 0, gain, pitch);
        const float expected[] = {.5f, .35f, .25f, .75f};
        CHECK_NEAR(gain, .5f * expected[curve], .00001);
        CHECK_NEAR(pitch, 1.f + .2f * expected[curve], .00001);
    }
}

TEST(me_audio_pc_stereo_buffer_gain_and_clamp) {
    std::vector<int16_t> pcm(2048, 8000);
    std::vector<uint8_t> bytes;
    CHECK(ima_encode(pcm.data(), 1024, 2, &bytes));
    AudioAsset wave{"Test", "Stereo", "ima", {}, "sfx", 48000, 2, 1024, uint32_t(bytes.size())};
    AudioContactRing ring;
    AudioMixer mixer;
    mixer.set_contacts(&ring);
    mixer.add_asset(wave, bytes);
    mixer.set_listener({}, 0, 0);
    AudioPlan plan;
    plan.pc_audio = true;
    auto& leaf = plan.leaves.emplace_back();
    leaf.asset_key = wave.key();
    leaf.attenuate = false;
    const Vec3 right{0, 100, 0};
    for (float volume : {.4f, 1.f}) {
        leaf.volume = volume;
        mixer.play(plan, "Stereo", "SFX", &right);
        mixer.tick(1.f / 30);
        AudioContact row{};
        CHECK(ring.pop(row));
        CHECK_EQ(row.pan, 0);
        CHECK_EQ(row.gain, volume == 1.f ? 32768 : 16384);
        CHECK_EQ(row.peak[0], row.peak[1]);
        CHECK_NEAR(row.peak[0], volume == 1.f ? 8000 : 4000, 2);
    }
}

TEST(me_audio_tells_only_the_voices_that_can_be_heard) {
    std::vector<int16_t> pcm(48000, 8000);
    std::vector<uint8_t> bytes;
    CHECK(ima_encode(pcm.data(), pcm.size(), 1, &bytes));
    AudioAsset wave{"Test", "Line", "ima", {}, "dialogue", 48000, 1, 48000, uint32_t(bytes.size())};
    AudioHeardRing ring;
    AudioMixer mixer;
    mixer.set_heard(&ring);
    mixer.add_asset(wave, bytes);
    mixer.set_listener({}, 0, 0);
    AudioPlan plan;
    plan.pc_audio = true;
    auto& leaf = plan.leaves.emplace_back();
    leaf.asset_key = wave.key();
    leaf.radius_min = 100;
    leaf.radius_max = 700;
    leaf.distance_model = 2;
    const auto play = [&](Vec3 source, float volume) {
        leaf.volume = volume;
        const auto id = mixer.play(plan, "Line", "SFX", &source);
        for (int i = 0; i < 3; ++i) mixer.tick(1.f / 30);
        return id;
    };
    AudioHeard row{};
    play({90, 0, 0}, 0.f);
    CHECK(!ring.pop(row));  // the cue plays, at gain zero
    const auto distant = play({9000, 0, 0}, 1.f);
    CHECK(!ring.pop(row));  // too far
    const auto id = play({90, 0, 0}, 1.f);
    CHECK(ring.pop(row));
    CHECK_EQ(row.instance, id);
    CHECK(row.energy > 1000.f && row.energy < 8000.f);
    CHECK(!ring.pop(row));  // once for each voice
    // The far voice is heard from the moment that the player comes near.
    mixer.set_listener({8910, 0, 0}, 0, 0);
    for (int i = 0; i < 3; ++i) mixer.tick(1.f / 30);
    CHECK(ring.pop(row));
    CHECK_EQ(row.instance, distant);
    CHECK(!ring.pop(row));
}

TEST(me_audio_contact_ring_wrap_and_backpressure) {
    AudioContactRing ring;
    AudioContact row{};
    CHECK(!ring.pop(row));
    for (unsigned pass = 0; pass < 4; ++pass) {
        for (unsigned i = 0; i < ring.capacity; ++i) {
            row.instance = pass * ring.capacity + i;
            ring.push(row);
        }
        ring.push({});
        CHECK_EQ(ring.dropped(), pass + 1);
        for (unsigned i = 0; i < ring.capacity; ++i) {
            CHECK(ring.pop(row));
            CHECK_EQ(row.instance, pass * ring.capacity + i);
        }
        CHECK(!ring.pop(row));
    }
}

TEST(me_audio_pc_spatial_contacts_and_lateral_bots) {
    std::vector<int16_t> pcm(1024, 8000);
    std::vector<uint8_t> bytes;
    CHECK(ima_encode(pcm.data(), pcm.size(), 1, &bytes));
    AudioAsset wave{"Test", "Foot", "ima", {}, "sfx", 48000, 1, 1024, uint32_t(bytes.size())};
    for (bool threaded : {false, true}) {
        AudioContactRing ring;
        AudioMixer mixer;
        mixer.set_contacts(&ring, []() -> uint64_t { return 0; });
        mixer.add_asset(wave, bytes);
        CHECK(mixer.configure_output(threaded, {}));
        AudioPlan plan;
        plan.pc_audio = true;
        plan.marker = {11, 12, 3};
        auto& leaf = plan.leaves.emplace_back();
        leaf.asset_key = wave.key();
        leaf.radius_min = 100;
        leaf.radius_max = 700;
        leaf.distance_model = 2;
        auto at = [&](Vec3 source, float yaw = 0, float roll = 0) {
            mixer.set_listener({}, yaw, 0, roll);
            const auto id = mixer.play(plan, "Step", "SFX", &source);
            mixer.tick(1.f / 30);
            mixer.flush_output();
            AudioContact row{};
            CHECK(ring.pop(row));
            CHECK_EQ(row.instance, id);
            CHECK_EQ(row.sequence, 11u);
            CHECK_EQ(row.bone, 12u);
            CHECK_EQ(row.key, 3);
            CHECK_EQ(row.leaf, 0);
            CHECK_EQ(row.underruns + row.steals, 0);
            CHECK(!ring.pop(row));
            return row;
        };
        auto front = at({90, 0, -120});
        CHECK_EQ(front.distance16, 2400);
        CHECK_EQ(front.pan, 0);
        CHECK(front.rms[0] == front.rms[1] && front.rms[0] > 0);
        CHECK_NEAR(front.attenuation / 32768.f, 98.f / 150, .00002);
        CHECK_EQ(front.gain, front.attenuation);
        auto right = at({0, 100, 0}), left = at({0, -100, 0});
        CHECK(right.pan == 32767 && !right.peak[0] && right.peak[1]);
        CHECK(left.pan == -32767 && left.peak[0] && !left.peak[1]);
        CHECK_EQ(at({100, 0, 0}, 1.57079633f).pan, -32767);
        CHECK_EQ(at({0, 0, -100}, 0, 1.57079633f).pan, 32767);
        CHECK_NEAR(at({0, 90, -120}).pan / 32767.f, .6, .00002);
        CHECK_EQ(at({}).pan, 0);
        CHECK_EQ(at({0, 0, 700}).gain, 0);
        plan.group_max_distance = 100;
        CHECK_EQ(at({0, 100, 0}).gain, 32768);
        CHECK_EQ(at({0, 101, 0}).gain, 0);
    }
}

TEST(me_audio_vap_roundtrip_lazy_preload_and_loose_fallback) {
    amrtest::TempDir dir("me-vap-XXXXXX");
    const auto path = dir.path + "/audio.vap";
    std::string error;
    Linker lk;
    Vm vm(lk);
    World world(lk, vm);
    AudioRuntimeOptions opts;
    opts.asset_dir = dir.path;
    std::ofstream(dir.path + "/audio-manifest.txt")
        << "wave\tTest\tLoose\tima\t48000\t1\t512\t260\tunused.ima\tsfx\t0\t0\t1\t1\n";
    {
        AudioRuntime loose(lk, world, vm);
        CHECK(loose.initialize(opts, &error));
        CHECK(loose.mixer().has_asset("Test|Loose"));
    }
    std::vector<uint8_t> data;
    std::vector<int16_t> pcm(513, 4000);
    CHECK(ima_encode(pcm.data(), pcm.size(), 1, &data));
    AudioAsset wave{"Test", "Voice", "ima", {}, "dialogue", 24000, 1, 513,
                    uint32_t(data.size()), 12, 501, .5f, 1.25f};
    auto alias = wave;
    alias.object = "Alias";
    AudioCueInfo cue;
    cue.package = "Test";
    cue.path = "Spoken";
    cue.waves = {0};
    static_assert(!std::is_copy_constructible_v<AudioBank> && !std::is_move_constructible_v<AudioBank>);
    CHECK(!audio_write_bank(path, {}, {}, data));
    CHECK(audio_write_bank(path, {wave, alias}, {cue}, data));
    {
        auto bank = AudioBank::open(path, error);
        CHECK(bank && error.empty());
        if (!bank) return;
        AudioAsset loaded;
        loaded.file = "stale.ima";
        CHECK(bank->find(wave.key(), &loaded));
        CHECK(loaded.file.empty());
        CHECK_EQ(loaded.channels, 1);
        CHECK_EQ(loaded.sample_rate, 24000);
        CHECK_EQ(loaded.frames, 513u);
        CHECK_EQ(loaded.loop_begin, 12u);
        CHECK_EQ(loaded.loop_length, 501u);
        CHECK_EQ(loaded.volume, .5f);
        CHECK_EQ(loaded.pitch, 1.25f);
        CHECK(loaded.category == "dialogue");
        std::vector<std::string> keys;
        CHECK(bank->cue("Test.Spoken", keys));
        CHECK(keys.size() == 1 && keys.front() == wave.key());
        std::vector<uint8_t> copy;
        CHECK(bank->read(loaded, copy) && copy == data);
        for (bool threaded : {false, true}) {
            opts.threaded = threaded;
            AudioRuntime runtime(lk, world, vm);
            CHECK(runtime.initialize(opts, &error));
            CHECK_EQ(runtime.stats().assets, 2);
            CHECK(!runtime.mixer().has_asset("Test|Loose"));
            CHECK(runtime.mixer().has_asset(alias.key()));
            CHECK_EQ(runtime.mixer().encoded_bytes(), 0u);
            runtime.preload_optional_cues({"Test.Spoken"});
            CHECK_EQ(runtime.mixer().encoded_bytes(), data.size());
            runtime.preload_optional_cues({"Test.Spoken"});
            CHECK_EQ(runtime.mixer().encoded_bytes(), data.size());
            CHECK_EQ(runtime.stats().errors, 0);
        }
    }
    auto flip = [&](size_t at) {
        std::fstream f(path, std::ios::in | std::ios::out | std::ios::binary);
        f.seekg(at);
        const int c = f.get();
        CHECK(c != EOF);
        f.seekp(at);
        f.put(char(c ^ 1));
    };
    flip(std::filesystem::file_size(path) - 1);
    opts.threaded = false;
    {
        AudioRuntime corrupt(lk, world, vm);
        CHECK(corrupt.initialize(opts, &error));
        corrupt.preload_optional_cues({"Test.Spoken"});
        CHECK_EQ(corrupt.stats().errors, 1);
        CHECK_EQ(corrupt.mixer().encoded_bytes(), 0u);
    }
    for (size_t pos : {0, 4, 8, 12, 16, 24}) {
        flip(pos);
        AudioRuntime corrupt(lk, world, vm);
        CHECK(!corrupt.initialize(opts, &error));
        CHECK(!error.empty());
        flip(pos);
    }
    wave.loop_length = 502;
    CHECK(audio_write_bank(path, {wave}, {cue}, data));
    CHECK(!AudioBank::open(path, error));
    std::filesystem::resize_file(path, 8);
    CHECK(!AudioBank::open(path, error));
}

TEST(me_audio_mono_dialogue_and_sfx_keep_stereo_beds) {
    const std::vector<int16_t> stereo{32767,32767, -32768,-32768, 200,-100, -90,90};
    for (std::string category : {"sfx", "dialogue", "music", "ambience"}) {
        AudioWaveInfo w;
        w.channels = 2;
        w.category = category;
        auto pcm = stereo;
        audio_cook_channels(w, pcm);
        if (category == "sfx" || category == "dialogue") {
            CHECK_EQ(w.channels, 1);
            CHECK(pcm == std::vector<int16_t>({32767, -32768, 50, 0}));
        } else {
            CHECK_EQ(w.channels, 2);
            CHECK(pcm == stereo);
        }
    }
}

TEST(me_audio_cook_original_mono_and_stereo_are_bit_exact) {
    for (int channels : {1, 2}) {
        for (auto category : {"sfx", "ambience"}) {
            AudioWaveInfo w;
            w.codec = AudioCodec::OggVorbis;
            w.channels = channels;
            w.sample_rate = 44100;
            w.category = category;
            std::vector<int16_t> pcm = {-32768, 32767, 1, -3, 10, 11, -29, -30};
            auto old = w;
            auto expected = pcm;
            old.pcm_frames = uint32_t(expected.size() / channels);
            audio_cook_channels(old, expected);
            std::vector<float> surround;
            CHECK(me_cook::prepare_channels(w, pcm, surround));
            CHECK_EQ(w.channels, old.channels);
            CHECK_EQ(w.pcm_frames, old.pcm_frames);
            CHECK(pcm == expected);
        }
    }
}

namespace {
void check_surround(const std::string& layout) {
    AudioWaveInfo w;
    w.category = "sfx";
    w.sample_rate = 44100;
    w.codec = AudioCodec::OggVorbis;
    w.channels = int(layout.size());
    const size_t n = layout.size();
    // One isolated pulse per speaker. B denotes a channel shared by both ears.
    std::vector<float> input(n * n);
    for (size_t i = 0; i < n; ++i) input[i * n + i] = 0.5f;
    std::vector<int16_t> pcm;
    CHECK(me_cook::prepare_channels(w, pcm, input));
    resample_mono(w, pcm);
    CHECK_EQ(w.channels, 2);
    CHECK_EQ(w.pcm_frames, n);
    CHECK_EQ(w.sample_rate, 44100);
    CHECK_EQ(pcm.size(), 2 * n);
    if (pcm.size() != 2 * n) return;
    for (size_t i = 0; i < n; ++i) {
        const double left = pcm[2*i], right = pcm[2*i+1];
        CHECK((left > 0) == (layout[i] != 'R'));
        CHECK((right > 0) == (layout[i] != 'L'));
        if (layout[i] == 'B') CHECK_EQ(left, right);
        CHECK(std::abs((left*left + right*right) / (16384.*16384.) - 1.) < 0.0002);
    }
}
}

TEST(me_audio_cook_quad_vorbis) { check_surround("LRLR"); }
TEST(me_audio_cook_51_vorbis) { check_surround("LBRLRB"); }
TEST(me_audio_cook_remaining_vorbis_layouts) {
    for (auto layout : {"LBR", "LBRLR", "LBRLRBB", "LBRLRLRB"}) check_surround(layout);
}

TEST(me_audio_cook_surround_shares_peak_gain_across_time_and_sides) {
    for (int n = 3; n <= 8; ++n) {
        AudioWaveInfo w;
        w.codec = AudioCodec::OggVorbis;
        w.channels = n;
        std::vector<float> input(n * 4);
        for (int i = 0; i < n; ++i) {
            input[n + i] = 1.25f;
            input[2*n + i] = -1.25f;
            input[3*n + i] = 0.625f;
        }
        input[0] = 0.25f;
        std::vector<int16_t> pcm;
        CHECK(me_cook::prepare_channels(w, pcm, input));
        CHECK_EQ(pcm.size(), 8u);
        if (pcm.size() != 8) return;
        CHECK(pcm[0] > 0 && pcm[0] < 8192);
        CHECK_EQ(pcm[1], 0);
        for (int side : {0, 1}) {
            CHECK_EQ(pcm[2 + side], 32767);
            CHECK_EQ(pcm[4 + side], -32767);
            CHECK(std::abs(pcm[6 + side] - 16384) <= 1);
        }
    }
}

TEST(me_audio_cook_rejects_unknown_speaker_orders_and_malformed_frames) {
    AudioWaveInfo w;
    std::vector<int16_t> pcm;
    std::vector<float> input(4);
    w.channels = 4;
    w.codec = AudioCodec::Pcm16;
    CHECK(!me_cook::supported_layout(w));
    w.codec = AudioCodec::OggVorbis;
    for (int n : {0, 9}) {
        w.channels = n;
        CHECK(!me_cook::supported_layout(w));
    }
    w.channels = 6;
    CHECK(!me_cook::prepare_channels(w, pcm, input));
    w.channels = 4;
    input[1] = std::numeric_limits<float>::quiet_NaN();
    CHECK(!me_cook::prepare_channels(w, pcm, input));
    CHECK(pcm.empty());
}

TEST(me_audio_cook_native_rates_and_forced_exports) {
    for (const char* category : {"sfx", "dialogue"}) {
        for (int rate : {8000, 22050, 24000, 32000, 44100, 48000}) {
            AudioWaveInfo w;
            w.channels = 1;
            w.category = category;
            w.sample_rate = rate;
            w.pcm_frames = rate;
            w.xma.loop_begin = rate / 4;
            w.xma.loop_length = rate / 2;
            std::vector<int16_t> pcm(rate, -1234);
            resample_mono(w, pcm);
            const auto target = std::min(rate, 24000);
            CHECK_EQ(w.sample_rate, target);
            CHECK_EQ(w.pcm_frames, unsigned(target));
            CHECK_EQ(w.xma.loop_begin, unsigned(target / 4));
            CHECK_EQ(w.xma.loop_length, unsigned(target / 2));
            CHECK(pcm == std::vector<int16_t>(target, -1234));
        }
    }
    for (const char* path : {"A_Ambience_Wind.Gust", "A_M_Menu.Loop", "Track.Music.Intro"}) {
        for (int channels : {1, 2}) {
            AudioWaveInfo w;
            w.category = "sfx";
            w.path = path;
            w.channels = channels;
            w.sample_rate = 48000;
            w.pcm_frames = 256;
            std::vector<int16_t> pcm(256 * channels, 123);
            audio_cook_channels(w, pcm);
            resample_mono(w, pcm);
            CHECK_EQ(w.channels, channels);
            CHECK_EQ(w.sample_rate, 48000);
            CHECK_EQ(w.pcm_frames, 256u);
            CHECK(pcm == std::vector<int16_t>(256 * channels, 123));
        }
    }
}

// The bank of the menus beside the one of a level: what the level has stays its own, what it lacks comes from the other
// file, by every way of reading, and two waves at the same place of the two files are not taken for one.
TEST(me_audio_bank_of_the_menus_beside_a_level) {
    amrtest::TempDir level_dir("me-bank-XXXXXX"), menus_dir("me-bank-XXXXXX");
    constexpr uint32_t blocks = 200, size = 260 * blocks;
    const auto write = [&](const std::string& dir, const char* own, uint8_t fill) {
        const AudioAsset shared{"A_HUD", "Shared", "ima", {}, "sfx", 24000, 1, 512 * blocks, size};
        AudioAsset mine = shared;
        mine.object = own;
        AudioCueInfo cue;
        cue.package = "A_HUD", cue.path = std::string("Cue") + own, cue.waves = {0};
        CHECK(audio_write_bank(dir + "/audio.vap", {mine, shared}, {cue}, std::vector<uint8_t>(size, fill)));
    };
    write(level_dir.path, "Level", 1);
    write(menus_dir.path, "Menus", 2);
    std::string error;
    auto level = AudioBank::open(level_dir.path + "/audio.vap", error), menus = AudioBank::open(menus_dir.path + "/audio.vap", error);
    CHECK(level && menus);
    if (!level || !menus) return;
    AudioAsset own, other, shared;
    CHECK(!level->find("A_HUD|Menus"));
    level->follow(menus);
    CHECK(level->find("A_HUD|Level", &own) && level->find("A_HUD|Menus", &other) && level->find("A_HUD|Shared", &shared));
    CHECK(!level->find("A_HUD|Nobody") && !menus->find("A_HUD|Level"));
    CHECK_EQ(own.offset, other.offset);
    CHECK(own.payload() != other.payload());
    CHECK_EQ(own.payload(), shared.payload());
    std::vector<std::string> keys;
    CHECK(level->cue("A_HUD.CueMenus", keys) && keys == std::vector<std::string>{"A_HUD|Menus"});
    const auto all = [&](const AudioAsset& a, uint8_t value) {
        std::vector<uint8_t> data;
        CHECK(level->read(a, data) && data == std::vector<uint8_t>(size, value));
        std::vector<uint8_t> more;
        uint32_t crc = 0, at = 0;
        while (more.size() < a.bytes) CHECK(level->read_more(a, more, crc));
        CHECK(more == data);
        std::vector<uint8_t> chunk(260 * AudioBank::kChunkBlocks);
        CHECK(level->read_chunk(a, 1, chunk.data()) && chunk == std::vector<uint8_t>(chunk.size(), value));
        auto cut = a;
        cut.head = 260 * AudioBank::kChunkBlocks;
        std::vector<uint8_t> rest;
        crc = 0;
        while (at < a.bytes) CHECK(level->read_rest(cut, rest, at, crc));
        CHECK(rest == std::vector<uint8_t>(size - cut.head, value));
    };
    all(own, 1), all(shared, 1), all(other, 2);
}

TEST(me_audio_vap_chunk_cancellation_and_prefetch_accounting) {
    amrtest::TempDir dir("me-warm-XXXXXX");
    const auto path = dir.path + "/audio.vap";
    constexpr uint32_t size = 260 * 30000;
    AudioAsset wave{"Test", "Voice", "ima", {}, "dialogue", 24000, 1, 512 * 30000, size};
    auto next = wave;
    next.object = "Next";
    std::vector<uint8_t> data(size);
    CHECK(audio_write_bank(path, {wave, next}, {}, data));
    std::string error;
    auto bank = AudioBank::open(path, error);
    CHECK(bank);
    if (!bank) return;
    CHECK(bank->find("Test|Voice", &wave));
    CHECK(bank->find("Test|Next", &next));
    std::vector<uint8_t> copy{42};
    int calls = 0;
    CHECK(!bank->read(wave, copy, [&] { return ++calls == 3; }));
    CHECK_EQ(calls, 3);
    CHECK(copy.empty());
    CHECK(bank->read(wave, copy) && copy == data);
    auto invalid = wave;
    invalid.crc ^= 1;
    CHECK(!bank->read(invalid, copy));
    CHECK(copy.empty());
    auto empty = wave;
    empty.bytes = 0;
    CHECK(!AudioPrefetch::start_bank(bank, {empty}));
    CHECK(!AudioPrefetch::start_bank(bank, {wave, wave}));

    auto finish = [](const auto& warm) {
        CHECK(amrtest::wait_for_reads([&] { return warm->finished(); }));
    };
    // Closing a later slot while the worker is busy must release exactly
    // that reservation. If the worker won the race, retry the pending case.
    bool missed = false;
    for (int attempt = 0; attempt < 4 && !missed; ++attempt) {
        auto warm = AudioPrefetch::start_bank(bank, {wave, next});
        CHECK(warm);
        if (!warm) return;
        CHECK_EQ(warm->reserved(), 2 * size);
        missed = !warm->take(next.key(), size, copy);
        CHECK(!warm->contains(next.key()));
        CHECK_EQ(warm->reserved(), size);
        CHECK(!warm->take(next.key(), size, copy));
        CHECK_EQ(warm->reserved(), size);
        finish(warm);
        CHECK(warm->take(wave.key(), size, copy) && copy == data);
        CHECK_EQ(warm->reserved(), 0u);
    }
    CHECK(missed);
    auto warm = AudioPrefetch::start_bank(bank, {invalid, next});
    CHECK(warm);
    if (!warm) return;
    finish(warm);
    CHECK_EQ(warm->reserved(), size);
    CHECK(!warm->take(invalid.key(), size, copy));
    CHECK_EQ(warm->reserved(), size);
    warm->discard();
    warm->discard();
    CHECK_EQ(warm->reserved(), 0u);
    warm = AudioPrefetch::start_bank(bank, {wave, next});
    CHECK(warm);
    if (!warm) return;
    warm->discard();
    finish(warm);
    CHECK_EQ(warm->reserved(), 0u);
}

TEST(me_audio_prefetch_reads_a_payload_once_for_all_its_names) {
    // The lamp hum of SP01 is an export of two levels with the same bytes.
    amrtest::TempDir dir("me-share-XXXXXX");
    const auto path = dir.path + "/audio.vap";
    constexpr uint32_t size = 260 * 100;
    AudioAsset lamp{"Slc", "Hum", "ima", {}, "ambience", 24000, 1, 512 * 100, size};
    auto twin = lamp;
    twin.package = "Art";
    const std::vector<uint8_t> data(size, 7);
    CHECK(audio_write_bank(path, {lamp, twin}, {}, data));
    std::string error;
    auto bank = AudioBank::open(path, error);
    if (!bank) throw std::runtime_error(error);
    CHECK(bank->find("Slc|Hum", &lamp) && bank->find("Art|Hum", &twin));
    CHECK_EQ(lamp.payload(), twin.payload());

    // Room for one copy: the plan of the feed takes both names.
    for (bool share : {false, true}) {
        std::vector<AudioAsset> plan{lamp, twin};
        AudioPrefetch::plan_bank(plan, {}, AudioPrefetch::kMaxBankWarm - size, share);
        CHECK_EQ(plan.size(), share ? 2u : 1u);
    }
    std::vector<uint8_t> copy;
    const auto start = [&](bool share) {
        auto warm = AudioPrefetch::start_bank(bank, {lamp, twin}, share);
        if (!warm) throw std::runtime_error("no preload");
        CHECK(amrtest::wait_for_reads([&] { return warm->finished(); }));
        return warm;
    };
    CHECK_EQ(start(false)->reserved(), 2 * size);
    auto warm = start(true);
    CHECK_EQ(warm->reserved(), size);
    CHECK(warm->contains(lamp.key()) && warm->contains(twin.key()));
    CHECK(warm->take(twin.key(), size, copy) && copy == data);
    CHECK_EQ(warm->reserved(), 0u);
    CHECK(!warm->contains(lamp.key()));
    // It stays as long as one of the levels does.
    warm = start(true);
    CHECK_EQ(warm->release([](const AudioAsset& a) { return a.package == "Art"; }), 0u);
    CHECK_EQ(warm->release([](const AudioAsset&) { return false; }), size_t(size));
    CHECK_EQ(warm->reserved(), 0u);
}

TEST(me_audio_priority_reserves_music_before_small_ambient_variants) {
    constexpr size_t mb = 1024 * 1024;
    AudioAsset film{"Music", "CS03", "ima", {}, "music", 44100, 2, 13490 * 512, 13490 * 520};
    AudioAsset voice{"Intro_LOC", "Faith", "ima", {}, "dialogue", 24000, 1, 512, 260};
    std::vector<AudioAsset> plan;
    for (int i = 0; i < 80; ++i)
        plan.push_back({"Air", std::to_string(i), "ima", {}, "ambience", 24000, 1, 512000, 260000});
    plan.insert(plan.end(), {voice, film, voice, film});
    const std::set<std::string> required{film.key(), voice.key()};
    CHECK(AudioPrefetch::plan_bank(plan, required, mb));
    CHECK(plan.size() > 2);
    if (plan.size() <= 2) return;
    CHECK((std::set<std::string>{plan[0].key(), plan[1].key()} == required));
    size_t bytes = mb;
    std::set<std::string> keys;
    for (const auto& a : plan) {
        CHECK(keys.insert(a.key()).second);
        bytes += a.bytes;
    }
    CHECK(bytes <= AudioPrefetch::kMaxBankWarm && bytes + 260000 > AudioPrefetch::kMaxBankWarm);
    const size_t exact = AudioPrefetch::kMaxBankWarm - film.bytes - voice.bytes;
    CHECK(AudioPrefetch::plan_bank(plan, required, exact));
    CHECK_EQ(plan.size(), 2u);
    CHECK(!AudioPrefetch::plan_bank(plan, required, exact + 1));
    CHECK(plan.empty());
}

TEST(me_audio_flight_start_elevator_office_share_one_packed_bank) {
    const char* plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const char* banks = std::getenv("ME_FLIGHT_AUDIO_BANKS");
    if (!plain || !banks) {
        amrtest::skip("ME_CAMPAIGN_PLAIN or ME_FLIGHT_AUDIO_BANKS unset");
        return;
    }
    // Link the two authored sets without LOC packages. A cue must resolve
    // synthesized imports through the selected bank, just as on the device.
    const auto& chapter = *campaign::chapter_for_id("sp01b");
    MeRuntime rt;
    auto packages = campaign::chapter_packages(chapter.zones.at(0));
    packages.emplace_back("A_VO_SP_Static");
    for (const auto& name : chapter.zones.at(2))
        if (std::find(packages.begin(), packages.end(), name) == packages.end()) packages.push_back(name);
    std::string error;
    for (const auto& name : packages) {
        auto pkg = Package::load_file(std::string(plain) + "/" + name + ".upk", Package::Mode::kStream, &error);
        if (!pkg) throw std::runtime_error(error);
        rt.linker.add_package(std::move(pkg));
    }
    if (!rt.linker.link() || !rt.linker.errors().empty() || !instantiate_all(rt.linker, &rt.instances))
        throw std::runtime_error("Flight E0/E2 link or instantiate failed");
    for (const auto& pkg : rt.linker.packages()) pkg->release_bytes();
    const std::string bed = "Edge_SB01_Mus.A_M_SP01B.Music.ambience_01";
    const std::string film = "Edge_SB01_Mus.A_M_SP01B.Music.CS03";
    const std::string intro = "Escape_Intro_Spt.A_VO_SP01_2_CUE.Single.A_VO_SP01_2_1_1_Faith_Cue";
    const std::string button = "Escape_Intro-Off_Spt.A_Props_Interactive.Elevator.Elevator_Button";
    const std::string motor = "Escape_Intro-Off_Spt.A_Props_Interactive.Elevator.Elevator_Move";
    const std::string kate = "Escape_Off_CS.A_VO_CS03_CUE.Single.A_VO_CS03_Kate_Cue";
    const std::string foot = "TdGame.A_Material_Footstep.Concrete._02_Female_FootStepWalk";
    const std::string tv = "A_VO_SP_Static.Single.A_VO_TVspot_Faith_Cue";
    uint64_t previous = 0;
    for (const char* lang : {"INT", "FRA"}) {
        AudioRing<kAudioOutputRingFrames> ring;
        Vm vm(rt.linker);
        World world(rt.linker, vm);
        vita::MeAudioBridge bridge;
        if (!bridge.init(std::string(banks) + "/" + lang)) throw std::runtime_error("Flight port init");
        register_audio_natives(vm, world);
        if (!bridge.bind(vita::MeAudioBridge::Output::Deferred)) throw std::runtime_error("Flight audio bind");
        auto& audio = *audio_instance(vm);
        // Drain the production SPSC ring at a controlled host clock.
        audio.set_output_sink([&](const int16_t* pcm, size_t frames) { ring.push(pcm, frames); });
        CHECK_EQ(audio.stats().bank_opens, 1);
        CHECK(!audio.preload_priority_cues({"Flight.Missing"}, {foot}));
        CHECK_EQ(audio.mixer().encoded_bytes(), 0u);
        auto wait = [&] {
            CHECK(amrtest::wait_for_reads([&] { return audio.mixer().prefetch_finished(); }));
            CHECK(audio.mixer().encoded_bytes() <= AudioPrefetch::kMaxBankWarm);
            CHECK_EQ(audio.stats().bank_fallback_reads, 0);
        };
        CHECK(audio.preload_priority_cues({bed, intro}, {foot, intro}));
        wait();
        const auto start = audio.mixer().encoded_bytes();
        CHECK(audio.preload_priority_cues({foot}, {}, true));
        wait();
        CHECK(audio.mixer().encoded_bytes() < start);
        CHECK(audio.preload_priority_cues({bed, intro}, {foot}, true));
        wait();
        CHECK_EQ(audio.mixer().encoded_bytes(), start);
        CHECK(audio.preload_priority_cues({film, kate, bed}, {button, motor, foot, intro, tv}));
        wait();
        const auto reserved = audio.mixer().encoded_bytes();
        // Megabytes with whole waves, first chunks with the read thread.
        const size_t least = sound_inline ? 2 * 1024 * 1024 : 64 * 1024;
        CHECK(start > least && reserved > start + least);
        CHECK_EQ(audio.mixer().stats().encoded_bytes, 0u);
        CHECK_EQ(audio.stats().requests, 0);
        // The loose TV spot is imported by the static VO package, not a
        // map overlay. Its resolved fallback key must be in the same plan.
        auto* spot = audio.find_cue(tv);
        AudioCueInfo captured;
        CHECK(audio_capture_cue(spot, &captured, [&](AudioNodeInfo& n) {
            return audio.mixer().has_asset(n.wave_package + "|" + n.wave_object);
        }));
        CHECK(std::any_of(captured.nodes.begin(), captured.nodes.end(), [](const auto& n) {
            return n.wave_package == "A_VO_SP_TVspot" && n.path == n.wave_object &&
                   n.path == "Single.A_VO_TVspot_Faith_";
        }));
        CHECK(audio.preload_cue(spot));
        CHECK_EQ(audio.stats().bank_fallback_reads, 0);
        for (const auto& label : {bed, intro, foot, button, motor, film, kate}) {
            auto* cue = audio.find_cue(label);
            const auto id = audio.play_director_cue(cue, 1.f, 1.f);
            if (!id) throw std::runtime_error("Flight cue did not start: " + label);
            size_t audible = 0;
            uint64_t hash = 14695981039346656037ULL;
            // Kate's CS03 stem starts with silence while Faith speaks.
            const int ticks = label == kate ? 300 : 90;
            for (int tick = 0; tick < ticks; ++tick) {
                audio.tick(1.f / 30);
                audio.flush_output();
                int16_t pcm[3200];
                CHECK_EQ(ring.pop(pcm, 1600), 1600u);
                for (auto sample : pcm) {
                    audible += sample != 0;
                    hash = (hash ^ uint16_t(sample)) * 1099511628211ULL;
                }
            }
            if (!audible) throw std::runtime_error("silent Flight cue: " + label);
            if (label == intro) {
                CHECK(hash != previous);
                previous = hash;
            }
            audio.stop_director_cue(id);
            CHECK(audio.preload_cue(cue));  // Every branch, independent of RNG
            CHECK_EQ(audio.stats().bank_fallback_reads, 0);
            CHECK_EQ(audio.mixer().encoded_bytes() - audio.mixer().stats().rest_bytes, reserved);
        }
        CHECK_EQ(audio.stats().bank_opens, 1);
        CHECK_EQ(audio.mixer().stats().voice_steals, 0);
        CHECK_EQ(audio.stats().errors, 0);
        CHECK(audio.stats().output_threaded && !audio.stats().output_failed);
        CHECK_EQ(ring.stats().underrun_grains, 0u);
        CHECK_EQ(ring.stats().dropped_frames, 0u);
        std::printf("    Flight %s start=%zu office=%zu frames=%llu\n", lang, start, reserved,
                    static_cast<unsigned long long>(ring.stats().consumed_frames));
    }
}

TEST(me_audio_vap_warm_budget_applies_to_inline_worker_and_checkpoint_reloads) {
    // Whole waves. A streamed wave counts with its first chunk only.
    struct Inline {
        const bool before = std::exchange(sound_inline, true);
        ~Inline() { sound_inline = before; }
    } whole;
    amrtest::TempDir dir("me-budget-XXXXXX");
    const auto path = dir.path + "/audio.vap";
    // The logical waves share a zero-filled payload. The mixer caches by
    // object key, so all four would allocate 24,960,000 bytes together.
    std::vector<AudioAsset> assets;
    for (uint32_t blocks : {36000u, 24000u, 16000u, 20000u})
        assets.push_back({"Test", std::to_string(blocks), "ima", {}, "sfx", 24000, 1,
                          blocks * 512, blocks * 260});
    AudioCueInfo first, second;
    first.package = second.package = "Test";
    first.path = "First";
    first.waves = {0, 1, 2};
    second.path = "Second";
    second.waves = {0, 2, 3};
    AudioCueInfo zone;
    zone.package = "@warm";
    zone.path = "7";
    zone.waves = {0, 2, 1, 3};
    CHECK(audio_write_bank(path, assets, {first, second, zone}, std::vector<uint8_t>(assets[0].bytes)));
    Linker lk;
    Vm vm(lk);
    World world(lk, vm);
    for (bool threaded : {false, true}) {
        AudioRuntime runtime(lk, world, vm);
        AudioRuntimeOptions opts;
        opts.asset_dir = dir.path;
        opts.threaded = threaded;
        std::string error;
        CHECK(runtime.initialize(opts, &error));
        // Preserve the cooked order even when smaller alternatives would fit.
        CHECK(runtime.preload_zone(7));
        const size_t ordered = assets[0].bytes + assets[2].bytes;
        CHECK_EQ(runtime.mixer().encoded_bytes(), ordered);
        CHECK(!runtime.preload_zone(8));
        CHECK_EQ(runtime.mixer().encoded_bytes(), ordered);
        CHECK(runtime.preload_zone(7));
        CHECK_EQ(runtime.mixer().encoded_bytes(), ordered);
        runtime.shutdown_output();
        CHECK_EQ(runtime.stats().errors, 0);
    }
    for (bool threaded : {false, true}) {
        AudioRuntime runtime(lk, world, vm);
        AudioRuntimeOptions opts;
        opts.asset_dir = dir.path;
        opts.threaded = threaded;
        std::string error;
        CHECK(runtime.initialize(opts, &error));
        runtime.preload_optional_cues({"Test.First"});
        const size_t initial = assets[1].bytes + assets[2].bytes;
        CHECK_EQ(runtime.mixer().encoded_bytes(), initial);
        for (int i = 0; i < 3; ++i) {
            runtime.preload_optional_cues({"Test.First", "Test.Second"});
            CHECK_EQ(runtime.mixer().encoded_bytes(), initial + assets[3].bytes);
            CHECK(runtime.mixer().encoded_bytes() <= AudioPrefetch::kMaxBankWarm);
        }
        runtime.shutdown_output();
        CHECK_EQ(runtime.mixer().encoded_bytes(), threaded ? assets[3].bytes : initial + assets[3].bytes);
        CHECK_EQ(runtime.stats().errors, 0);
    }
}
