#include "core/audio_runtime.h"
#include "core/engine_events.h"
#include "core/kismet.h"
#include "core/matinee.h"
#include "core/props.h"
#include "core/vm.h"
#include "core/me_campaign.h"
#include "core/me_hud.h"
#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/package.h"
#include "core/world.h"
#include "temp_dir.h"
#include "test.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <limits>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <thread>

#ifdef ME_TEST_COOK_AUDIO
#include <spawn.h>
#include <sys/wait.h>
extern char** environ;
#endif

using namespace amr;

#ifdef ME_COUNT_MIX_ALLOCATIONS
// Standalone Linux target only. Count C++ allocations on the actual output
// worker between two sink callbacks, after its PCM and decoder scratch warm up.
static thread_local bool counting = false;
static std::atomic<unsigned> allocations{0};
extern "C" void* __real__Znwm(size_t);
extern "C" void* __real__Znam(size_t);
extern "C" void* __wrap__Znwm(size_t n) {
    if (counting) ++allocations;
    return __real__Znwm(n);
}
extern "C" void* __wrap__Znam(size_t n) {
    if (counting) ++allocations;
    return __real__Znam(n);
}
#endif

namespace {
uint32_t play(AudioMixer& mixer, const std::string& key, AudioSubtitlePolicy policy = {},
              float pitch = 1.f) {
    AudioPlan plan;
    plan.leaves.emplace_back().asset_key = key;
    return mixer.play(plan, "Dialogue", "Voice", nullptr, 1, pitch, false, false, policy);
}

TEST(me_captions_policy_cursor_priority_clear_and_generation) {
#ifdef ME_COUNT_MIX_ALLOCATIONS
    allocations = 0;
#endif
    amrtest::TempDir dir("me-captions-XXXXXX");
    const auto path = dir.path + "/audio.vst";
    AudioWaveInfo a;
    a.package = "One_LOC";
    a.path = "Group.Nested.Voice";
    a.manual_wrap = a.single_line = a.mature = true;
    a.subtitles = {{"Caf\xe9", 0}, {" ", .25f}, {"suite", .5f}};
    auto b = a;
    b.package = "Two_LOC";
    b.subtitles = {{"other", 0}};
    auto c = b;
    c.suppress_subtitles = true;
    c.path = "Radio";
    CHECK(audio_write_captions(path, "FRA", {b, a, c}));
    AudioMixer mixer;
    CHECK(!mixer.load_captions(dir.path + "/missing"));
    CHECK(mixer.load_captions(path));
    const auto first = a.package + "|" + a.path, second = b.package + "|" + b.path;
    CHECK_EQ(mixer.captions().find(first).flags(), 14u);
    std::vector<uint8_t> bytes;
    const std::vector<int16_t> pcm(96000, 50);
    CHECK(ima_encode(pcm.data(), pcm.size(), 1, &bytes));
    for (auto wave : {a, b, c}) {
        AudioAsset asset;
        asset.package = wave.package;
        asset.object = wave.path;
        asset.codec = "ima";
        asset.sample_rate = 48000;
        asset.channels = 1;
        asset.frames = pcm.size();
        mixer.add_asset(asset, bytes);
    }
    CHECK(!mixer.load_captions(path));
    const auto game = std::this_thread::get_id();
    std::atomic<unsigned> renders{0};
    CHECK(mixer.configure_output(true, [&](const int16_t*, size_t) {
        if (std::this_thread::get_id() != game) ++renders;
#ifdef ME_COUNT_MIX_ALLOCATIONS
        counting = renders < 64;
#endif
    }));
    ConfigDb db;
    MeProfile profile;
    MeHud hud(db, MeHudLanguage::FRA);
    hud.bind_profile(&profile);
    auto step = [&](bool paused = false) {
        mixer.tick(1.f / 64, paused);
        hud.sync_captions(mixer, nullptr);
    };
    const auto owner = play(mixer, first, {5, false}, 2.f);
    CHECK(play(mixer, second, {3, false}));
    CHECK(play(mixer, second, {9, true}));
    CHECK(play(mixer, "Two_LOC|Radio", {10, false}));
    step();
    CHECK(hud.state().subtitle == "Café");
    CHECK_EQ(mixer.caption().instance, owner);
    CHECK(mixer.caption().key == first);
    for (int i = 0; i < 32; ++i) step(true);
    CHECK_NEAR(mixer.caption().position, .03125, .0001);
    for (int i = 0; i < 7; ++i) step();
    CHECK(hud.state().subtitle == "other");
    for (int i = 0; i < 8; ++i) step();
    CHECK(hud.state().subtitle == "suite");
    profile.subtitles_enabled = false;
    step();
    CHECK(hud.state().subtitle.empty());
    profile.subtitles_enabled = true;
    profile.language = MeHudLanguage::INT;
    hud.bind_profile(&profile);
    step();
    CHECK(hud.state().subtitle.empty());
    profile.language = MeHudLanguage::FRA;
    hud.bind_profile(&profile);
    for (int i = 0; i < 14; ++i) step();
    mixer.flush_output();
    CHECK_EQ(renders.load(), 64u);
#ifdef ME_COUNT_MIX_ALLOCATIONS
    CHECK_EQ(allocations.load(), 0u);
#endif
    CHECK(hud.state().subtitle == "suite");
    mixer.stop(owner);
    step();
    CHECK(hud.state().subtitle == "other");
    mixer.invalidate_captions();
    step();
    CHECK(hud.state().subtitle.empty());
    CHECK(play(mixer, first) != owner);
    step();
    CHECK(hud.state().subtitle == "Café");
    // Advance on the game thread while the output mixer owns decoding.
    mixer.invalidate_captions();
    AudioPlan loop;
    loop.leaves.emplace_back().asset_key = first;
    loop.leaves.front().loop_count = 0;
    CHECK(mixer.play(loop, "Loop", "Voice", nullptr));
    CHECK(play(mixer, second, {std::numeric_limits<float>::quiet_NaN(), false}));
    for (int i = 0; i < 129; ++i) step();
    CHECK_NEAR(mixer.caption().position, 1.f / 64, .0001f);
    CHECK(hud.state().subtitle == "Café");
    mixer.shutdown_output();
    AudioCaptions bad;
    std::filesystem::resize_file(path, 15);
    CHECK(!bad.load(path) && !bad.size());
}

std::vector<uint8_t> file_bytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

TEST(me_captions_reject_malformed_sidecars) {
    amrtest::TempDir tmp("me-vst-XXXXXX");
    const auto path = tmp.path + "/audio.vst";
    AudioWaveInfo a;
    a.package = "A";
    a.path = "W";
    a.subtitles = {{"X", 1}, {"Y", 2}};
    auto b = a;
    b.package = "B";
    CHECK(audio_write_captions(path, "INT", {a,b}));
    const auto good = file_bytes(path);
    // Two indexes, two 32-byte records. The first timeline starts at 28.
    CHECK_EQ(good.size(), 84u);
    if (good.size() != 84) return;
    auto reject = [&](size_t i, uint8_t value) {
        auto bytes = good;
        if (i == 39 && value == 0x7f) bytes[38] = 0xc0; // NaN
        if (i == bytes.size()) bytes.push_back(value);
        else bytes[i] = value;
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        AudioCaptions check;
        CHECK(!check.load(path) && !check.size());
    };
    reject(0, 'X'); reject(4, 'i'); reject(5, 0); reject(7, 1);
    reject(12, 0xff); reject(16, 20); reject(24, 0xff); reject(32, 0xff);
    reject(44, '|'); reject(46, 0); reject(45, 'X');
    reject(76, 'A'); reject(44, 'C');
    reject(31, 0xbf); reject(31, 0x7f); reject(39, 0x7f); reject(39, 0);
    reject(83, 'x'); reject(84, 0);
    CHECK(!audio_write_captions(path, std::string("I\0T", 3), {a}));
    for (auto* field : {&a.package, &a.path, &a.subtitles[0].text}) {
        field->push_back('\0');
        CHECK(!audio_write_captions(path, "INT", {a}));
        field->pop_back();
    }
}

TEST(me_captions_missing_sidecar_preserves_legacy_and_scene) {
    ConfigDb db;
    std::string why;
    CHECK(merge_pc_config("A_VO_SP00.int", "[Legacy SoundNodeWave]\n"
        "Subtitles[0]=(Text=\"Caf\xe9\", Time=0)\n[Empty SoundNodeWave]\nSpokenText=\"unused\"\n", &db, &why));
    CHECK(merge_pc_config("Subtitles.int", "[Subtitles]\nScene01[0]=\"Scene!\"\n", &db, &why));
    MeHud hud(db, MeHudLanguage::INT);
    AudioMixer mixer;
    CHECK(hud.voice("Legacy", 1000));
    CHECK(!hud.voice("unknown", 500));
    CHECK(!hud.voice("Empty", 500));
    hud.sync_captions(mixer, nullptr);
    CHECK(hud.state().subtitle == "Café");
    CHECK(hud.caption("Scene01[0]", 1000));
    CHECK(!hud.caption("missing", 10));
    mixer.invalidate_captions();
    hud.sync_captions(mixer, nullptr);
    CHECK(hud.state().subtitle == "Scene!");
    hud.tick(999);
    CHECK(hud.state().subtitle == "Scene!");
    hud.tick(1);
    CHECK(hud.state().subtitle.empty());
}

// Minimal little-endian v536 package with empty UClasses, an AudioComponent
// CDO, and two real wave exports. Field layouts are attached before instance
// parsing, so constructor defaults, native bulk parsing and playback all run
// without retail files.
enum class FixturePackage { Classes, Engine, CookEngine, Overlay };
std::vector<uint8_t> caption_bytes(std::vector<std::string> classes, FixturePackage kind) {
    std::vector<uint8_t> bytes;
    auto word = [&](uint32_t x) {
        for (int i = 0; i < 4; ++i) bytes.push_back(uint8_t(x >> (8*i)));
    };
    auto patch = [&](size_t at, uint32_t x) {
        for (int i = 0; i < 4; ++i) bytes[at+i] = uint8_t(x >> (8*i));
    };
    const size_t types = classes.size();
    const bool engine = kind == FixturePackage::Engine;
    const bool cook_engine = kind == FixturePackage::CookEngine;
    const bool overlay = kind == FixturePackage::Overlay;
    if (engine) classes.insert(classes.end(), {"Default__AudioComponent", "Voice", "A_VO_SP00.Legacy"});
    if (cook_engine) classes.emplace_back("bSuppressSubtitles");
    if (overlay) classes.emplace_back("Radio");
    word(kPackageTag); word(536 | (43 << 16)); word(0); word(0); word(8);
    const auto tables = bytes.size();
    bytes.resize(tables + 44);
    word(0); word(3716); word(60); word(0); word(0); word(0); word(0);
    patch(tables, classes.size()+1); patch(tables+4, bytes.size());
    auto name = [&](const std::string& s) {
        word(s.size()+1);
        bytes.insert(bytes.end(), s.begin(), s.end());
        bytes.push_back(0);
        word(0); word(0);
    };
    name("None");
    for (const auto& c : classes) name(c);
    if (cook_engine || overlay) {
        // A real BoolProperty import for the engine, SoundNodeWave for
        // the overlay. Their class references use the second import.
        const int base = classes.size()+1;
        for (auto s : {"Core", "Package", "Class", "Engine", "SoundNodeWave",
                       "BoolProperty", "bSuppressSubtitles"}) name(s);
        patch(tables, base+7);
        patch(tables+16, 2);
        patch(tables+20, bytes.size());
        auto ref = [&](int i) { word(base+i); word(0); };
        ref(0); ref(1); word(0); ref(overlay ? 3 : 0);
        ref(0); ref(2); word(-1); ref(overlay ? 4 : 5);
    }
    const auto table = bytes.size();
    patch(tables+8, classes.size()); patch(tables+12, table);
    if (!cook_engine && !overlay) patch(tables+20, table);
    bytes.resize(table + classes.size()*72);
    patch(8, bytes.size()); patch(tables+24, bytes.size());
    for (size_t i = 0; i < classes.size(); ++i) {
        const auto ex = table+i*72, start = bytes.size();
        patch(ex+12, i+1); patch(ex+36, start);
        if (i < types) {
            bytes.resize(start+99);
            if (engine && !i) patch(start+95, types+1);
            if (cook_engine && !i) patch(start+16, types+1);
        } else if (cook_engine) {
            patch(ex, -2);
            patch(ex+8, 1);
            bytes.resize(start+44);
            patch(start+20, 1); // ArrayDim
        } else if (overlay) {
            patch(ex, -2);
            word(0); word(8); word(0); word(7); word(0); // NetIndex, property, type
            word(0); word(0); word(1); word(0); word(0); // size, index, true, None
            auto bulk = [&](int n) { word(0); word(n); word(n); word(bytes.size()+4); };
            bulk(48);
            word(0x46464952); word(40); word(0x45564157); // RIFF, WAVE
            word(0x20746d66); word(16); word(0x00010001); word(24000);
            word(48000); word(0x00100002); word(0x61746164); word(4); word(0x7fff);
            bulk(0); bulk(0); bulk(0);
        } else {
            patch(ex, i == types ? 1 : 2);
            word(0); word(0); word(0); // NetIndex, None
            if (i == types) patch(ex+24, RF_ClassDefaultObject);
            else {
                auto bulk = [&](int n) { word(0); word(n); word(n); word(bytes.size()+4); };
                bulk(0); bulk(58);
                const auto data = bytes.size();
                bytes.insert(bytes.end(), {'O','g','g','S',0,2});
                bytes.resize(data+26);
                bytes.insert(bytes.end(), {1,30,1,'v','o','r','b','i','s'});
                word(0); bytes.push_back(2); word(44100);
                bytes.resize(data+58);
                bulk(0); bulk(0);
            }
        }
        patch(ex+32, bytes.size()-start);
    }
    return bytes;
}

std::unique_ptr<Package> caption_package(const std::string& package, std::vector<std::string> classes) {
    const auto kind = package == "Engine" ? FixturePackage::Engine : FixturePackage::Classes;
    std::string why;
    auto result = Package::load(package, caption_bytes(std::move(classes), kind), &why);
    if (!result) throw std::runtime_error(why);
    return result;
}

TEST(me_captions_component_action_arbitration_stop_skip_and_corrupt_fallback) {
    std::deque<Property> fields;
    ScriptStruct line;
    line.kind = ObjKind::ScriptStruct;
    Linker lk;
    lk.add_package(caption_package("Engine", {"AudioComponent", "SoundNodeWave", "SoundNodeRandom", "SoundCue",
        "SeqAct_PlaySound", "InterpTrackSound", "Sequence", "GameEngine", "SeqAct_Interp", "InterpData"}));
    lk.add_package(caption_package("TdGame", {"SeqAct_TdTriggerSubtitle"}));
    if (!lk.link() || !lk.errors().empty()) throw std::runtime_error("caption fixture link failed");
    auto type = [&](const char* path) {
        auto* c = lk.find_class(path);
        if (!c) throw std::runtime_error(path);
        return c;
    };
    auto field = [&](Struct* cls, const char* name, PropKind pk, Object* ref = nullptr) {
        auto& p = fields.emplace_back();
        p.name = names().make(name);
        p.kind = ObjKind::Property;
        p.pk = pk;
        p.ref = ref;
        p.bool_mask = 1;
        p.elem_size = prop_element_stride(&p);
        if (cls) {
            p.offset = cls->props_size;
            cls->props_size += (p.elem_size + 7) & ~7;
            cls->own_props.push_back(&p);
            cls->all_props.push_back(&p);
        }
        return &p;
    };
    using P = PropKind;
    auto* ac = type("Engine.AudioComponent");
    field(ac, "SoundCue", P::Object);
    field(ac, "SubtitlePriority", P::Float);
    field(ac, "bSuppressSubtitles", P::Bool);
    auto* wc = type("Engine.SoundNodeWave");
    auto* primary = field(wc, "Subtitles", P::Array, field(nullptr, "BadInner", P::Int));
    auto* first_node = field(type("Engine.SoundCue"), "FirstNode", P::Object);
    auto* slots = field(type("Engine.SoundNodeRandom"), "ChildNodes", P::Array, field(nullptr, "Child", P::Object));
    auto* most = field(type("Engine.SoundCue"), "MaxConcurrentPlayCount", P::Int);
    auto* never_above = field(type("Engine.SoundCue"), "AbsoluteMaxConcurrentPlayCount", P::Int);
    field(type("Engine.SoundCue"), "timeToLive", P::Float);
    auto* op_class = type("Engine.SeqAct_PlaySound");
    field(op_class, "PlaySound", P::Object);
    field(op_class, "bSuppressSubtitles", P::Bool);
    field(type("Engine.InterpTrackSound"), "bSuppressSubtitles", P::Bool);
    field(type("Engine.GameEngine"), "bSubtitlesForcedOff", P::Bool);
    field(type("Engine.GameEngine"), "bSubtitlesEnabled", P::Bool);
    field(type("Engine.SeqAct_Interp"), "InterpData", P::Object);
    field(type("Engine.SeqAct_Interp"), "bIsSkippable", P::Bool);
    field(type("Engine.InterpData"), "InterpLength", P::Float);
    field(&line, "Text", P::Str);
    field(&line, "Time", P::Float);
    auto* localized = field(wc, "LocalizedSubtitles", P::Array, field(nullptr, "Localized", P::Struct, &line));
    auto* action_class = type("TdGame.SeqAct_TdTriggerSubtitle");
    field(action_class, "Subtitles", P::Array, field(nullptr, "Cue", P::Struct, &line));
    field(action_class, "Duration", P::Float);
    field(action_class, "Priority", P::Float);
    InstanceStats instances;
    CHECK(instantiate_all(lk, &instances));
    auto* voice = lk.find("Engine.Voice");
    auto* legacy = lk.find("Engine.A_VO_SP00.Legacy");
    if (!voice || !legacy || !voice->props) throw std::runtime_error("missing fixture wave");
    auto& malformed = *reinterpret_cast<ScriptArray*>(voice->props);
    array_resize(malformed, 1, 4);
    AudioInventory inv;
    std::string why;
    CHECK(audio_build_inventory(lk, {"Engine"}, &inv, &why));
    CHECK_EQ(inv.wave_problems, 1);
    CHECK(inv.waves.size() == 2 && inv.waves[0].problem == "unsupported subtitle array layout");
    array_free(malformed);
    auto& local = *reinterpret_cast<ScriptArray*>(voice->props + localized->offset);
    array_resize(local, 1, line.props_size);
    str_set(*static_cast<ScriptArray*>(local.data), "Local");
    CHECK(audio_build_inventory(lk, {"Engine"}, &inv, &why));
    CHECK(!inv.wave_problems && inv.waves[0].subtitles.size() == 1 &&
          inv.waves[0].subtitles.front().text == "Local");
    primary->ref = localized->ref;
    array_resize(malformed, 1, line.props_size);
    str_set(*static_cast<ScriptArray*>(malformed.data), "Primary");
    CHECK(audio_build_inventory(lk, {"Engine"}, &inv, &why));
    CHECK(!inv.wave_problems && inv.waves[0].subtitle_count == 1 &&
          inv.waves[0].subtitles.size() == 1 && inv.waves[0].subtitles.front().text == "Primary");

    // An empty slot of a random choice is silent on the PC. The cook must count it apart: a missing sound stops the cook.
    {
        Object *inputs[] = {voice, nullptr, voice}, *cue = ac->cdo;
        const Object was_node = *legacy, was_cue = *cue;
        std::vector<uint8_t> node_props(type("Engine.SoundNodeRandom")->props_size), cue_props(type("Engine.SoundCue")->props_size);
        const ScriptArray children{inputs, 3, 3};
        std::memcpy(node_props.data() + slots->offset, &children, sizeof children);
        std::memcpy(cue_props.data() + first_node->offset, &legacy, sizeof legacy);
        legacy->cls = type("Engine.SoundNodeRandom"); legacy->props = node_props.data();
        cue->cls = type("Engine.SoundCue"); cue->props = cue_props.data();
        AudioInventory choice;
        CHECK(audio_build_inventory(lk, {"Engine"}, &choice, &why));
        legacy->cls = was_node.cls; legacy->props = was_node.props;
        cue->cls = was_cue.cls; cue->props = was_cue.props;
        CHECK_EQ(choice.graph_missing, 0);
        CHECK_EQ(choice.empty_slots, 1);
        CHECK(choice.cues.size() == 1 && !choice.cues[0].nodes.empty() && choice.cues[0].nodes[0].children.size() == 3u &&
              choice.cues[0].nodes[0].children[1] == -1);
    }

    amrtest::TempDir tmp("me-caption-bindings-XXXXXX");
    const auto path = tmp.path + "/audio.vst";
    AudioWaveInfo w;
    w.package = "Engine";
    w.path = "Voice";
    w.subtitles = {{"Story", 0}};
    CHECK(audio_write_captions(path, "INT", {w}));
    std::vector<uint8_t> bytes;
    std::vector<int16_t> pcm(48000, 50);
    CHECK(ima_encode(pcm.data(), pcm.size(), 1, &bytes));
    AudioAsset asset{"Engine", "Voice", "ima", {}, "dialogue", 48000, 1, 48000, uint32_t(bytes.size())};
    auto old = asset;
    old.object = "A_VO_SP00.Legacy";
    CHECK(audio_write_bank(tmp.path + "/audio.vap", {asset, old}, {}, bytes));
    Vm vm(lk);
    World world(lk, vm);
    register_kismet_natives(vm, world, false);
    auto& k = *world.kismet();
    ConfigDb db;
    CHECK(merge_pc_config("A_VO_SP00.int", "[Legacy SoundNodeWave]\n"
        "Subtitles[0]=(Text=\"Legacy\", Time=0)\n", &db, &why));
    MeHud hud(db, MeHudLanguage::INT);
    const auto saved = audio_options();
    AudioRuntimeOptions opts;
    opts.asset_dir = tmp.path;
    audio_set_options(opts);
    register_audio_runtime(vm, world);
    audio_set_options(saved);
    auto& audio = *audio_instance(vm);
    CHECK(audio.ready());
    hud.observe_captions(audio);
    auto make = [&](const char* path, Object* outer = nullptr) {
        return vm.new_object(type(path), outer, names().make("Test"));
    };
    auto* cue = make("Engine.SoundCue");
    auto* old_cue = make("Engine.SoundCue");
    world.set_object(cue, "FirstNode", voice);
    world.set_object(old_cue, "FirstNode", legacy);
    for (auto* c : {cue, old_cue}) {  // the defaults of the class in the game
        *reinterpret_cast<int32_t*>(c->props + most->offset) = 16;
        *reinterpret_cast<int32_t*>(c->props + never_above->offset) = 20;
        world.set_float(c, "timeToLive", .5f);
    }
    auto* component = audio.create_component(nullptr, cue, false, false, nullptr);
    CHECK_EQ(world.get_float(component, "SubtitlePriority"), 1.f);
    CHECK_EQ(world.get_float(ac->cdo, "SubtitlePriority"), 1.f);
    auto tick = [&] { audio.tick(.02f); };
    auto& text = hud.state().subtitle;
    audio.component_play(component);
    tick();
    CHECK(text == "Story" && audio.mixer().caption().priority == 1.f);
    audio.component_stop(component);
    CHECK(text.empty());
    world.set_float(component, "SubtitlePriority", 0);
    audio.component_play(component);
    tick();
    CHECK(text.empty() && audio.component_is_playing(component));
    audio.component_stop(component);
    auto* track = make("Engine.InterpTrackSound");
    world.set_bool(track, "bSuppressSubtitles", true);
    auto id = audio.play_director_cue(cue, 1, 1, nullptr, track);
    tick();
    CHECK(id && text.empty());
    audio.stop_director_cue(id);
    id = audio.play_director_cue(cue, 1, 1);
    tick();
    CHECK(text == "Story" && audio.mixer().caption().priority == 10000.f);
    audio.stop_director_cue(id);
    CHECK(text.empty());
    auto* op = make("Engine.SeqAct_PlaySound");
    world.set_object(op, "PlaySound", cue);
    world.set_bool(op, "bSuppressSubtitles", true);
    audio.kismet_play_sound(op);
    tick();
    CHECK(text.empty());
    audio.kismet_stop_sound(op);
    world.set_bool(op, "bSuppressSubtitles", false);
    auto* engine = world.game_engine();
    world.set_bool(engine, "bSubtitlesEnabled", true);
    auto* trigger = make("TdGame.SeqAct_TdTriggerSubtitle", make("Engine.Sequence"));
    world.set_float(trigger, "Duration", 3);
    world.set_float(trigger, "Priority", .2f);
    auto& entries = *reinterpret_cast<ScriptArray*>(trigger->props);
    array_resize(entries, 1, line.props_size);
    auto& prompt = *static_cast<ScriptArray*>(entries.data);
    str_set(prompt, "Look");
    CHECK(k.activate_input(trigger, 0));
    tick();
    CHECK(text == "Look");
    audio.kismet_play_sound(op);
    tick();
    CHECK(text == "Story" && audio.mixer().caption().priority == 10000.f);
    const auto story = audio.mixer().caption().instance;
    audio.actor_play_sound(nullptr, cue, nullptr, false, nullptr);
    tick();
    CHECK(audio.mixer().caption().instance == story);
    audio.kismet_stop_sound(op);
    CHECK(text == "Story" && audio.mixer().caption().priority == 1.f);
    // PC 00D08330: a sound of a clip has the priority of a story line, and takes the screen from a plain sound.
    audio.actor_play_sound(nullptr, cue, nullptr, false, nullptr, SoundTie::Part, me_notify_subtitle_priority);
    tick();
    CHECK(text == "Story" && audio.mixer().caption().priority == 10000.f);
    audio.stop_group({}, 0);
    CHECK(text == "Look");
    str_set(prompt, " \t");
    CHECK(k.activate_input(trigger, 0));
    tick();
    CHECK(text.empty());
    audio.kismet_play_sound(op);
    tick();
    CHECK(text == "Story");
    CHECK(k.activate_input(trigger, 0));
    tick();
    CHECK(text == "Story" && !k.subtitle());
    world.set_bool(engine, "bSubtitlesForcedOff", true);
    tick();
    CHECK(text.empty());
    world.set_bool(engine, "bSubtitlesForcedOff", false);
    tick();
    CHECK(text == "Story");
    audio.kismet_stop_sound(op);
    CHECK(text.empty());
    // PC 0125F060: in another language than English a sign keeps its translation with the subtitles off, a voice does not.
    ConfigDb french;
    CHECK(merge_pc_config("TdGame.fra", "[Signs]\nExit=Sortie\n", &french, &why));
    world.set_bool(engine, "bSubtitlesEnabled", false);
    world.set_bool(engine, "bSubtitlesForcedOff", true);
    str_set(prompt, "Sign");
    CHECK(k.activate_input(trigger, 0) && !k.subtitle());
    tick();
    CHECK(text.empty());
    world.set_game_config(french);
    CHECK(k.activate_input(trigger, 0));
    audio.kismet_play_sound(op);
    tick();
    CHECK(text == "Sign");
    // Two signs of the same priority: the first keeps the screen, also when it is asked again.
    auto* second = make("TdGame.SeqAct_TdTriggerSubtitle", make("Engine.Sequence"));
    world.set_float(second, "Duration", 5);
    world.set_float(second, "Priority", .2f);
    auto& other = *reinterpret_cast<ScriptArray*>(second->props);
    array_resize(other, 1, line.props_size);
    str_set(*static_cast<ScriptArray*>(other.data), "Second");
    CHECK(k.activate_input(second, 0));
    CHECK(k.activate_input(trigger, 0));
    tick();
    CHECK(text == "Sign");
    k.clear_subtitles();
    tick();
    CHECK(text.empty());
    audio.kismet_stop_sound(op);
    world.set_game_config(db);
    world.set_bool(engine, "bSubtitlesEnabled", true);
    world.set_bool(engine, "bSubtitlesForcedOff", false);
    str_set(prompt, "Invalid");
    world.set_float(trigger, "Priority", std::numeric_limits<float>::quiet_NaN());
    CHECK(k.activate_input(trigger, 0) && !k.subtitle());
    world.set_float(trigger, "Priority", 1.f);
    world.set_float(trigger, "Duration", std::numeric_limits<float>::infinity());
    CHECK(k.activate_input(trigger, 0) && !k.subtitle());
    CHECK(audio.play_director_cue(cue, 1, 1));
    tick();
    CHECK(text == "Story");
    audio.remove_level({cue});
    CHECK(text.empty());

    const auto covered = audio.play_director_cue(old_cue, 1, 1);
    tick();
    CHECK(text == "Legacy");
    const auto covering = audio.play_director_cue(cue, 1, 1);
    tick();
    CHECK(text == "Story");
    audio.stop_director_cue(covered);
    CHECK(text == "Story");
    audio.stop_director_cue(covering);
    CHECK(text.empty());

    auto* interp = make("Engine.SeqAct_Interp");
    auto* data = make("Engine.InterpData");
    world.set_float(data, "InterpLength", 5);
    world.set_bool(interp, "bIsSkippable", true);
    world.set_object(interp, "InterpData", data);
    for (auto* source : {cue, old_cue}) {
        const std::string line = source == cue ? "Story" : "Legacy";
        k.matinee()->activate(interp, 0);
        CHECK(audio.play_director_cue(source, 1, 1));
        tick();
        CHECK(text == line);
        CHECK(k.matinee()->skippable_cutscenes(false));
        // The seek cuts no voice by itself, and a second skip has nothing to move. Only a film that moved is told.
        struct : EngineEvents {
            std::string seen;
            void event(const char* marker, Object* object) override {
                seen += std::string(marker) + (object ? ":" + names().str(object->name) : "") + " ";
            }
        } events;
        engine_events = &events;
        bool seeked = false;
        k.matinee()->skippable_cutscenes(false);
        CHECK(events.seen.empty());
        k.matinee()->skippable_cutscenes(true, &seeked);
        CHECK(seeked && text == line);
        CHECK(events.seen == "skip_input matinee_seek:Test ");
        k.matinee()->skippable_cutscenes(true, &seeked);
        CHECK(!seeked);
        CHECK(events.seen == "skip_input matinee_seek:Test skip_input ");
        engine_events = nullptr;
        k.matinee()->detach(interp);
        audio.stop_group({}, 0);
    }
    // StopSounds of the controller: a Kismet voice without a target is on it. Its line stays for
    // the fade. The voices of other actors and of the Matinee go on.
    auto* controller = make("Engine.Sequence");
    auto* policeman = make("Engine.Sequence");
    for (int fade = 0; fade < 2; ++fade) {
        audio.kismet_play_sound(op);
        auto* mine = audio.create_component(controller, old_cue, true, false, nullptr);
        auto* theirs = audio.create_component(policeman, old_cue, true, false, nullptr);
        const auto director = audio.play_director_cue(old_cue, 1, 1);
        tick();
        CHECK(text == "Story" && audio.component_is_playing(mine) && audio.component_is_playing(theirs));
        audio.stop_controller_sounds(controller, names().make("Weapon"), 0);
        tick();
        CHECK(text == "Story" && audio.component_is_playing(mine));
        audio.stop_controller_sounds(controller, {}, .5f * fade);
        if (fade) {
            for (int i = 0; i < 20; ++i) tick();
            CHECK(text == "Story" && audio.component_is_playing(mine));
            for (int i = 0; i < 7; ++i) tick();
        }
        CHECK(!audio.component_is_playing(mine) && audio.component_is_playing(theirs));
        CHECK(text == "Legacy" && audio.mixer().playing(director));
        audio.stop_group({}, 0);
        CHECK(text.empty());
    }
    audio.stop_group({}, 0);
    std::filesystem::resize_file(path, 8);
    AudioRuntime fallback(lk, world, vm);
    CHECK(fallback.initialize(opts, &why) && fallback.mixer().captions().size() == 0);
    hud.observe_captions(fallback);
    CHECK(fallback.play_director_cue(old_cue, 1, 1));
    fallback.tick(.02f);
    CHECK(text == "Legacy");
    fallback.invalidate_captions();
    CHECK(text.empty());
}

const char* opening = "Edge_Pt1_CS_LOC|A_VO_CS01.Single.A_VO_CS01B_Faith_";
const char* celeste = "Edge_Pt2_Spt_LOC|A_VO_SP01_1.Single.A_VO_SP01_1_IGE1_1_Celeste_";
const char* intro = "Escape_Intro_Spt_LOC|A_VO_SP01_2.Single.A_VO_SP01_2_1_1_Faith_";
const char* kate = "Escape_Off_CS_LOC|A_VO_CS03.Single.A_VO_CS03_Kate_";
const char* office = "Escape_Off_Spt_LOC|A_VO_SP01_3.Single.A_VO_SP01_3_2_4_Faith_";

void timeline(const AudioCaptions& bank, const char* key, std::initializer_list<float> times) {
    const auto row = bank.find(key);
    CHECK_EQ(row.count(), times.size());
    unsigned i = 0;
    for (float t : times) {
        CHECK_EQ(row.time(i), t);
        ++i;
    }
}

// ME_CAPTION_BANKS contains edge (--levels zone0.levels), flight (--chapter
// sp01b --sets all) and sp00 (loose), each containing FRA and INT cook output.
void check_banks(const std::string& root) {
    for (std::string lang : {"FRA", "INT"}) {
        for (std::string name : {"edge", "flight", "sp00"}) {
            const auto dir = std::string(root) + "/" + name + "/" + lang;
            AudioCaptions bank;
            CHECK(bank.load(dir + "/audio.vst"));
            CHECK(bank.language() == lang);
            unsigned count = 0;
            for (unsigned i = 0; i < bank.size(); ++i) count += bank.at(i).count();
            if (name == "edge") {
                CHECK_EQ(count, 146u);
                timeline(bank, opening, {0, 1, 10, 14});
                timeline(bank, celeste, {0, 1.7f, 3.5f, 5.9f});
                CHECK(bank.find(std::string(celeste) + "Radio_").flags() & AudioCaptions::Suppress);
            } else if (name == "flight") {
                CHECK_EQ(count, 190u);
                timeline(bank, intro, {0, 1.5f, 6.3f, 7.7f});
                timeline(bank, office, {0});
                timeline(bank, kate, {0, 2.9f, 4.3f, 5.5f, 6.8f, 9.4f, 10.9f, 13.6f, 15.4f,
                    18.5f, 23.2f, 26.1f, 28.1f, 30.4f, 35, 36.3f, 39, 43.7f, 50.5f, 56.5f,
                    59.5f, 61.8f, 66, 69.5f, 72.6f, 77.5f, 80.3f, 84.5f, 89.9f, 93.6f, 99.7f, 102.9f});
                CHECK(bank.find(kate).text(0) == " ");
                CHECK(bank.find(kate).text(1) == (lang == "FRA" ? "Kate..." : "Kate."));
                if (lang == "FRA") CHECK(bank.find(kate).text(8).find("appelé") != std::string_view::npos);
            } else CHECK_EQ(count, lang == "FRA" ? 22u : 24u);
        }
    }
}

TEST(me_captions_retail_roundtrip) {
    if (const auto* root = std::getenv("ME_CAPTION_BANKS")) check_banks(root);
    else amrtest::skip("ME_CAPTION_BANKS unset");
}

#ifdef ME_TEST_COOK_AUDIO
bool run_cooker(std::vector<std::string> args) {
    std::vector<char*> argv;
    for (auto& arg : args) argv.push_back(arg.data());
    argv.push_back(nullptr);
    pid_t pid;
    if (posix_spawn(&pid, argv.front(), nullptr, nullptr, argv.data(), environ)) return false;
    int result = 0;
    return waitpid(pid, &result, 0) == pid && WIFEXITED(result) && !WEXITSTATUS(result);
}

TEST(me_captions_synthetic_vst_matches_chapter) {
    namespace fs = std::filesystem;
    amrtest::TempDir tmp("me-vst-cook-XXXXXX");
    const auto plain = tmp.path + "/plain";
    fs::create_directory(plain);
    auto write = [&](const std::string& name, const std::vector<uint8_t>& bytes) {
        std::ofstream(plain + "/" + name + ".upk", std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    };
    const auto* chapter = campaign::chapter_for_id("sp01b");
    const auto empty = caption_bytes({"Placeholder"}, FixturePackage::Classes);
    for (const auto& pkg : campaign::startup_packages()) write(pkg, empty);
    write("Engine", caption_bytes({"SoundNodeWave", "SoundCue"}, FixturePackage::CookEngine));
    for (const auto& asset : chapter->assets) write(asset, empty);
    write("A_VO_SP_Static", empty);
    write("A_VO_SP_TVspot", empty);
    write(chapter->persistent, empty);
    for (const auto& map : chapter->sublevels) write(map, empty);
    const auto levels = tmp.path + "/levels";
    std::ofstream(levels) << "Escape_p\nEscape_Off_CS\n";
    const auto radio = caption_bytes({}, FixturePackage::Overlay);
    write("escape_off_cs_loc_Int", radio);
    auto cook = [&](std::string mode, std::vector<std::string> flags) {
        std::vector<std::string> args{ME_TEST_COOK_AUDIO, tmp.path, tmp.path + "/" + mode, "--lang", "INT"};
        args.insert(args.end(), flags.begin(), flags.end());
        return run_cooker(std::move(args));
    };
    const std::vector<std::string> flags{"--format", "vst", "--levels", levels};
    CHECK(cook("chapter", {"--chapter", "sp01b", "--sets", "all"}));
    CHECK(cook("vst", flags));
    const auto expected = file_bytes(tmp.path + "/chapter/INT/audio.vst");
    AudioCaptions check;
    CHECK(check.load(tmp.path + "/vst/INT/audio.vst"));
    CHECK(check.find("Escape_Off_CS_LOC|Radio").flags() & AudioCaptions::Suppress);
    CHECK(file_bytes(tmp.path + "/vst/INT/audio.vst") == expected);
    fs::rename(plain + "/escape_off_cs_loc_Int.upk", plain + "/ESCAPE_OFF_cs_LOC_INT.upk");
    CHECK(cook("repeat", flags));
    CHECK(file_bytes(tmp.path + "/repeat/INT/audio.vst") == expected);

    // Retail SP04 ships Subway_Tunnel_Spt_LOC_FRA without an INT overlay, while
    // genuinely missing INT overlays for other levels must still fail.
    write("Subway_Tunnel_Spt_LOC_FRA", radio);
    const auto subway_levels = tmp.path + "/subway-levels";
    std::ofstream(subway_levels) << "Escape_p\nEscape_Off_CS\nSubway_Tunnel_Spt\n";
    const auto chapter_plain = tmp.path + "/chapter-plain";
    fs::create_directory(chapter_plain);
    CHECK(cook("subway-int", {"--format", "vst", "--levels", subway_levels,
                              "--plain", chapter_plain, "--loc", plain}));
    CHECK(file_bytes(tmp.path + "/subway-int/INT/audio.vst") == expected);
    write("Escape_Off_Spt_LOC_FRA", radio);
    const auto missing_levels = tmp.path + "/missing-levels";
    std::ofstream(missing_levels) << "Escape_p\nEscape_Off_CS\nEscape_Off_Spt\n";
    CHECK(!cook("missing-int", {"--format", "vst", "--levels", missing_levels,
                                "--plain", chapter_plain, "--loc", plain}));
}

// Opt in to fresh retail cooks with the expanded overlay directory. No
// shell command interpolation or writes to any source package directory.
TEST(me_captions_cooker_both_modes) {
    namespace fs = std::filesystem;
    const auto* loc = std::getenv("ME_CAPTION_COOK_LOC");
    if (!loc) { amrtest::skip("ME_CAPTION_COOK_LOC unset"); return; }
    const auto* data = std::getenv("ME_DATA_ROOT");
    const auto* edge = std::getenv("ME_SP01_STAGE");
    const auto* plain = std::getenv("ME_CAMPAIGN_PLAIN");
    CHECK(data && edge && plain);
    if (!data || !edge || !plain) return;
    amrtest::TempDir tmp("me-caption-cook-XXXXXX");
    auto cook = [&](const char* name, std::vector<std::string> flags) {
        std::vector<std::string> args{ME_TEST_COOK_AUDIO, data, tmp.path + "/" + name, "--loc", loc};
        args.insert(args.end(), flags.begin(), flags.end());
        return run_cooker(std::move(args));
    };
    CHECK(cook("edge", {"--levels", std::string(edge) + "/zone0.levels",
                        "--plain", std::string(edge) + "/plain", "--format", "vap"}));
    CHECK(cook("flight", {"--chapter", "sp01b", "--sets", "all", "--plain", plain}));
    CHECK(cook("sp00", {"--format", "loose"}));
    check_banks(tmp.path);

    // Vary both directory order and filename spelling. Logical keys must
    // use the chapter manifest and include shared TdGame / TVspot waves.
    const auto* chapter = campaign::chapter_for_id("sp01b");
    const auto levels = tmp.path + "/flight.levels";
    std::ofstream manifest(levels);
    manifest << chapter->persistent << '\n';
    for (const auto& map : chapter->sublevels) manifest << map << '\n';
    manifest.close();
    const auto mixed = tmp.path + "/mixed";
    fs::create_directory(mixed);
    for (const auto& f : fs::directory_iterator(loc)) {
        const auto file = NameTable::lower(f.path().filename().string());
        if (file.find("escape_") == 0 && file.find("_loc_") != file.npos)
            fs::create_symlink(fs::absolute(f.path()), fs::path(mixed) / file);
    }
    const std::vector<std::string> flags{"--format", "vst", "--levels", levels, "--plain", plain};
    CHECK(cook("vst", flags));
    auto other = flags;
    other.insert(other.end(), {"--loc", mixed});
    CHECK(cook("mixed-vst", other));
    for (std::string lang : {"FRA", "INT"}) {
        const auto suffix = "/" + lang + "/audio.vst";
        const auto bytes = file_bytes(tmp.path + "/flight" + suffix);
        CHECK(!bytes.empty());
        CHECK(file_bytes(tmp.path + "/vst" + suffix) == bytes);
        CHECK(file_bytes(tmp.path + "/mixed-vst" + suffix) == bytes);
    }
    const auto lower = mixed + "/escape_off_cs_loc_fra.upk";
    fs::create_symlink(lower, mixed + "/Escape_Off_CS_LOC_FRA.upk");
    CHECK(!cook("ambiguous", other));
    fs::remove(lower);
    fs::remove(mixed + "/Escape_Off_CS_LOC_FRA.upk");
    CHECK(!cook("missing", other));
    CHECK(!fs::exists(tmp.path + "/missing/FRA"));
}
#endif

Object* action(World& w, const char* package, int id) {
    for (auto* o : w.linker().objects())
        if (o && o->package && o->package->name() == package && o->export_index + 1 == id)
            return o;
    throw std::runtime_error(std::string(package) + " missing action " + std::to_string(id));
}

TEST(me_captions_retail_kismet_to_hud) {
    const auto* banks = std::getenv("ME_CAPTION_BANKS");
    const auto* data = std::getenv("ME_SP01_DATA");
    const auto* edge = std::getenv("ME_SP01_STAGE");
    const auto* flight = std::getenv("ME_FLIGHT_STAGE");
    if (!banks || !data || !edge || !flight) { amrtest::skip("retail stages unset"); return; }
    namespace fs = std::filesystem;
    for (std::string lang : {"FRA", "INT"}) for (int zone : {-1, 0, 2}) {
        const auto stage = zone < 0 ? fs::path(edge) : fs::path(flight) / ("E" + std::to_string(zone));
        const auto levels = sp01::read_levels((stage / (zone < 0 ? "zone0.levels" : "zone.levels")).string());
        amrtest::TempDir tmp("me-caption-stage-XXXXXX");
        fs::create_directory_symlink(fs::absolute(stage) / (zone < 0 ? "zone0" : "collision"), tmp.path + "/zone0");
        fs::create_directory_symlink(fs::absolute(stage) / "plain", tmp.path + "/plain");
        fs::copy_file(stage / "alc3.sources", tmp.path + "/alc3.sources");
        MeRuntime rt;
        sp01::boot(rt, data, (stage / "plain").string(), levels, lang);
        sp01::Session story(rt);
        const auto saved = audio_options();
        AudioRuntimeOptions options;
        options.asset_dir = std::string(banks) + (zone < 0 ? "/edge/" : "/flight/") + lang;
        audio_set_options(options);
        story.prepare(levels, tmp.path);
        audio_set_options(saved);
        auto& hud = story.enable_hud(lang == "FRA" ? MeHudLanguage::FRA : MeHudLanguage::INT);
        CHECK(story.start().error.empty());
        auto& world = story.scene.world;
        auto& k = *world.kismet();
        auto& audio = *audio_instance(*rt.vm);
        CHECK(audio.ready());
        if (zone < 0) {
            auto* op = action(world, "Edge_Pt1_CS", 183);
            auto* ac = audio.create_component(nullptr, world.get_object(op, "PlaySound"), false, false, nullptr);
            CHECK(ac && world.get_float(ac, "SubtitlePriority") == 1.f);
        }
        auto check = [&](const char* package, std::initializer_list<int> ids, const char* key) {
            audio.invalidate_captions();
            bool started = false, suppressed = false;
            std::vector<std::string> voices;
            audio.set_voice_observer([&](const AudioMixer::Event& e) {
                if (e.kind != AudioMixer::Event::Kind::Start || e.wave.find("A_VO") == e.wave.npos) return;
                voices.push_back(e.package + "|" + e.wave);
                if (voices.back() == key) started = true;
                if (voices.back() == std::string(celeste) + "Radio_") suppressed = e.subtitle.suppressed;
            });
            for (int id : ids) CHECK(k.activate_input(action(world, package, id), 0));
            if (key == intro) {
                auto* merc = audio.find_cue("Escape_Intro_Spt.A_VO_SP01_2_CUE.Single.A_VO_SP01_2_1_2_Merc_Cue");
                CHECK(merc && audio.play_director_cue(merc, 1, 1));
            }
            const auto row = audio.mixer().captions().find(key);
            CHECK(row.count());
            // Some graphs start with radio noise or delay the dialogue leaf.
            // Sample within one frame of each key relative to the leaf start.
            for (int f = 0; !started && f < 120; ++f) audio.tick(1.f / 120);
            CHECK(started);
            float clock = 0;
            for (unsigned i = 0; i < row.count(); ++i) {
                const float target = row.time(i) + .01f;
                while (clock < target) {
                    const float dt = std::min(target - clock, 1.f / 30);
                    audio.tick(dt);
                    clock += dt;
                }
                const auto line = row.text(i);
                if (line.find_first_not_of(" \t\r\n") == line.npos) CHECK(hud.state().subtitle.empty());
                else {
                    CHECK(audio.mixer().caption().key == key);
                    CHECK_NEAR(audio.mixer().caption().position, row.time(i), 1.f / 30);
                    CHECK(hud.state().subtitle == line);
                }
            }
            audio.set_voice_observer({});
            auto saw = [&](std::string_view suffix) {
                return std::any_of(voices.begin(), voices.end(), [&](const auto& voice) {
                    return voice.find(suffix) != voice.npos && !audio.mixer().captions().find(voice).count();
                });
            };
            if (key == celeste) CHECK(suppressed && saw("IGE1_2_Faith_"));
            if (key == intro) CHECK(saw("SP01_2_1_2_Merc_"));
            if (key == kate) CHECK(saw("CS03_Faith_") && saw("CS03_Merc_"));
        };
        if (zone < 0) {
            check("Edge_Pt1_CS", {183}, opening);
            check("Edge_Pt2_Spt", {8224, 8223, 8221}, celeste);
        } else {
            if (zone == 0) check("Escape_Intro_Spt", {1985}, intro);
            else {
                check("Escape_Off_CS", {382, 383, 381}, kate);
                check("Escape_Off_Spt", {10841}, office);
            }
            audio.invalidate_captions();
            auto* engine = world.game_engine();
            world.set_bool(engine, "bSubtitlesEnabled", true);
            world.set_bool(engine, "bSubtitlesForcedOff", false);
            for (int id : {1996, 10863, 10864}) {
                if ((id == 1996) != (zone == 0)) continue;
                CHECK(k.activate_input(action(world, zone ? "Escape_Off_Spt" : "Escape_Intro_Spt", id), 0));
                audio.tick(.01f);
                if (id == 10863 && std::string_view(lang) == "FRA") {
                    CHECK(!k.subtitle());
                    CHECK(hud.state().subtitle.empty());
                    continue;
                }
                CHECK(k.subtitle() && k.subtitle()->text.find_first_not_of(" \t\r\n") != std::string::npos);
                if (k.subtitle()) {
                    CHECK(hud.state().subtitle == k.subtitle()->text);
                    CHECK(hud.state().subtitle.find("<Strings:") == std::string::npos);
                }
                audio.invalidate_captions();
                CHECK(hud.state().subtitle.empty());
            }
        }
    }
}
}  // namespace
