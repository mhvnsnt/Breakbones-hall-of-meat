#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

#include "me_audio_channels.h"
#include "core/props.h"

#include "core/audio_data.h"
#include "core/audio_prefetch.h"
#include "core/audio_runtime.h"
#include "core/audio_stream.h"
#include "core/me_audio_start.h"
#include "core/me_campaign.h"
#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/streaming.h"
#include "core/world.h"

#define STB_VORBIS_HEADER_ONLY
#include "../third_party/stb_vorbis.c"

namespace fs = std::filesystem;
using namespace amr;

namespace {

struct Options {
    fs::path root, output, loc, levels, plain;
    bool packed = true, native_rate = false, captions_only = false, sample = false, menus = false;
    const campaign::ChapterSpec* chapter = nullptr;
    std::string sets;
    std::vector<std::string> languages;
};

void require(bool ok, const std::string& reason) {
    if (!ok) throw std::runtime_error(reason);
}

std::vector<uint8_t> read_bytes(const fs::path& path) {
    const auto size = fs::file_size(path);
    require(size && size <= INT32_MAX, "invalid file size: " + path.string());
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    std::ifstream file(path, std::ios::binary);
    require(bool(file.read(reinterpret_cast<char*>(bytes.data()), bytes.size())), "read " + path.string());
    return bytes;
}

void write_bytes(const fs::path& path, const void* data, size_t size) {
    std::ofstream file(path, std::ios::binary);
    file.write(static_cast<const char*>(data), size);
    file.close();
    require(bool(file), "write " + path.string());
}

std::vector<int16_t> decode(const Package& pkg, AudioWaveInfo& wave) {
    const std::string label = wave.package + "." + wave.path;
    require(wave.payload_bytes && wave.payload_bytes <= INT32_MAX && me_cook::supported_layout(wave) &&
            wave.sample_rate > 0, label + ": invalid format");
    std::vector<uint8_t> bytes(wave.payload_bytes);
    require(pkg.read_range(wave.payload_offset, bytes.data(), bytes.size()), label + ": short payload");
    std::vector<int16_t> pcm;
    std::vector<float> surround;
    if (wave.codec == AudioCodec::Pcm16) {
        pcm.resize(bytes.size() / 2);
        for (size_t i = 0; i < pcm.size(); ++i)
            pcm[i] = int16_t(bytes[2 * i] | (uint16_t(bytes[2 * i + 1]) << 8));
    } else {
        require(wave.codec == AudioCodec::OggVorbis, label + ": unknown codec");
        int error = 0;
        std::unique_ptr<stb_vorbis, decltype(&stb_vorbis_close)> stream(
            stb_vorbis_open_memory(bytes.data(), int(bytes.size()), &error, nullptr), stb_vorbis_close);
        require(bool(stream), label + ": Vorbis open error " + std::to_string(error));
        const auto info = stb_vorbis_get_info(stream.get());
        const auto frames = stb_vorbis_stream_length_in_samples(stream.get());
        require(info.channels == wave.channels && info.sample_rate == unsigned(wave.sample_rate) &&
                frames && frames <= unsigned(INT32_MAX / wave.channels) &&
                (!wave.raw_pcm_bytes || uint64_t(frames) * wave.channels * 2 == unsigned(wave.raw_pcm_bytes)),
                label + ": Vorbis/tag mismatch");
        const int samples = int(frames) * wave.channels;
        int got;
        if (wave.channels <= 2) {
            pcm.resize(samples);
            got = stb_vorbis_get_samples_short_interleaved(stream.get(), wave.channels, pcm.data(), samples);
        } else {
            surround.resize(samples);
            got = stb_vorbis_get_samples_float_interleaved(stream.get(), wave.channels, surround.data(), samples);
        }
        require(got == int(frames) && !stb_vorbis_get_error(stream.get()),
                label + ": decoded " + std::to_string(got) + "/" + std::to_string(frames));
    }
    require(me_cook::prepare_channels(wave, pcm, surround), label + ": no complete frames");
    return pcm;
}

struct Totals {
    uint64_t bytes = 0, resident = 0, largest = 0;
    size_t files = 0, subtitles = 0, spoken = 0;
    double seconds = 0, sp00_seconds = 0;
    std::map<std::pair<int, int>, int> formats;
};

// The inventory already expands every random branch into logical wave IDs.
// Count placements separately from imports through notifies, materials,
// weapons and impact tables. Script-selected exports remain candidates too.
// A bank can hold a part of a chapter only: it gets the zones it holds whole.
void add_zone_plans(const Linker& lk, const campaign::ChapterSpec& chapter, const std::set<std::string>& held,
                    AudioInventory& inv, const std::vector<AudioAsset>& rows, std::ostream& report) {
    const size_t count = inv.cues.size();
    std::map<std::string, size_t> by_path;
    std::vector<size_t> sizes(count);
    for (size_t i = 0; i < count; ++i) {
        const auto& cue = inv.cues[i];
        by_path.emplace(cue.package + "." + cue.path, i);
        for (int wave : cue.waves) sizes[i] += rows.at(wave).bytes;
    }
    std::map<const Object*, size_t> ids;
    const auto* sound = lk.find_class("Engine.SoundCue");
    for (auto* object : lk.objects()) {
        if (!object || !object->package || !object->is_a(sound)) continue;
        auto label = object->path();
        const auto prefix = object->package->name() + ".";
        if (label.rfind(prefix, 0) != 0) label = prefix + label;
        const auto it = by_path.find(label);
        if (it != by_path.end()) ids.emplace(object, it->second);
    }
    using Uses = std::map<std::string, std::map<size_t, int>>;
    Uses references, placements, lines;
    // What plays a sound of a level: its actors with their components (a machine,
    // the background of a place), and the actions of its scripts.
    const Class* players[] = {lk.find_class("Engine.Actor"), lk.find_class("Engine.ActorComponent"),
                              lk.find_class("Engine.SequenceObject")};
    const auto* level_class = lk.find_class("Engine.Level");
    // The lines a guard draws from while he plays, and the radio of the police.
    const auto* voices = lk.find_class("TdGame.TdAIVoiceOverData");
    const auto plays = [&](const Object* owner) {
        if (std::none_of(std::begin(players), std::end(players), [&](auto* c) { return c && owner->is_a(c); }))
            return false;
        for (auto* o = owner->outer; o; o = o->outer)
            if (o->is_a(level_class)) return true;
        return false;
    };
    for (auto* owner : lk.objects()) {
        if (!owner || !owner->package || !owner->props || !owner->cls || owner->is_field()) continue;
        const bool placed = plays(owner), speaks = voices && owner->is_a(voices);
        // The property walker descends into structs and dynamic arrays.
        // Returning the original pointer leaves the linked world untouched.
        struct_remap_objects(owner->cls, owner->props, [&](Object* object) {
            if (object) {
                const auto it = ids.find(object);
                if (it != ids.end()) {
                    ++references[owner->package->name()][it->second];
                    if (placed) ++placements[owner->package->name()][it->second];
                    if (speaks) ++lines[owner->package->name()][it->second];
                }
            }
            return object;
        });
    }

    campaign::OpeningAudio opening(chapter);
    for (const auto& cue : inv.cues) opening.collect(cue.package, cue.path);
    const auto startup = campaign::startup_packages();
    std::set<std::string> shared(startup.begin(), startup.end());
    shared.insert(chapter.assets.begin(), chapter.assets.end());
    for (size_t zone = 0; zone < chapter.zones.size(); ++zone) {
        const auto& levels = chapter.zones[zone];
        if (levels.empty() || !std::all_of(levels.begin(), levels.end(), [&](const auto& l) { return held.count(l); }))
            continue;
        auto resident = shared;
        resident.insert(levels.begin(), levels.end());
        for (const auto& pkg : shared) resident.insert(pkg + "_LOC");
        for (const auto& level : levels) resident.insert(level + "_LOC");
        std::vector<int> placed(count), linked(count), spoken(count);
        for (const auto& pkg : resident) {
            for (auto [i, n] : placements[pkg]) placed[i] += n;
            for (auto [i, n] : references[pkg]) linked[i] += n;
            for (auto [i, n] : lines[pkg]) spoken[i] += n;
        }
        auto ends = [](const std::string& s, const std::string& suffix) {
            return s.size() >= suffix.size() && !s.compare(s.size() - suffix.size(), suffix.size(), suffix);
        };
        const bool film = std::any_of(levels.begin(), levels.end(),
                                      [&](const auto& pkg) { return ends(pkg, "_CS"); });
        std::vector<std::tuple<int, int, size_t, size_t>> order;
        for (size_t i = 0; i < count; ++i) {
            const auto& cue = inv.cues[i];
            const auto& pkg = cue.package;
            const auto& path = cue.path;
            const bool bed = !zone && opening.bed(pkg, path);
            const bool transition = !zone && opening.incoming_script(pkg) && placements[pkg].count(i) &&
                                    sizes[i] <= 100 * 1024;
            if (!sizes[i] || (!resident.count(pkg) && !placed[i] && !linked[i] && !transition && !bed))
                continue;
            // The player registers movement and fall sounds before the
            // first tick, even when no fall has occurred. Keep the whole
            // group ahead of incidental footsteps and prop variants.
            const bool player = shared.count(pkg);
            const bool continuous = player && (path.find(".Movement.") != path.npos ||
                                                path.find("A_Bodyfalls.") == 0);
            // Her breath comes after her steps and the main music of the zone.
            const bool breath = player && path.find("A_Character_Female_01.Breath_") == 0;
            const bool impact = path.find("A_Effects_Bullet_") == 0;
            // The steps and hands of the player on what the levels are made of (wood, grating, glass...). Each level has its
            // own copy, which only its physical materials name.
            const bool surface = linked[i] && path.find("_Female_") != path.npos &&
                                 (path.find("A_Material_Footstep.") == 0 || path.find("A_Material_Handstep.") == 0);
            const bool combat = player && (impact || path.find(".Oral_Impact.") != path.npos ||
                                path.find(".Body.") != path.npos || path.find("A_Character_Melee.") == 0);
            // Packed music and exterior beds use whole IMA buffers. Prefer
            // the primary tracks to alternate mixes, and active emitters to
            // the many forced copies of background prop loops.
            int tier = 9;
            if (continuous || bed || transition ||
                (film && (ends(pkg, "_CS") || path.find(".Music.CS") != path.npos))) tier = 0;
            else if ((player && (path.find(".Cloth.") != path.npos || path.find("A_Material_Footstep.") == 0)) ||
                     (path.find("A_Props_Interactive.") == 0 && sizes[i] < 64 * 1024) || surface) tier = 1;
            else if (cue.category == "music") tier = !film && ends(path, "_01") ? 2 : 8;
            else if (breath) tier = 2;
            else if (spoken[i]) tier = 3;
            else if (placed[i]) {
                if (cue.sound_group == "OutdoorAmbientProps") tier = 7;
                else if (cue.sound_group == "OutdoorAmbient") tier = 4;
                else if (sizes[i] > 220 * 1024 && cue.category == "sfx") tier = 6;
                else tier = 3;
            } else if ((zone && !film && combat) || (impact && linked[i])) tier = 3;
            else if (impact && resident.count(pkg + "_Aud") && sizes[i] < 96 * 1024) tier = 5;
            else if (linked[i]) tier = 8;
            order.emplace_back(tier, breath ? 1 : -placed[i] - linked[i], sizes[i], i);
        }
        std::sort(order.begin(), order.end());
        // Reserved VAP1 rows reuse the wave table's sizes, offsets and CRCs.
        // No payload copies or separate files to keep in sync with a locale.
        AudioCueInfo plan;
        plan.package = "@warm";
        plan.path = std::to_string(zone);
        std::vector<bool> seen(rows.size());
        // The memory of the plan, by the rule of the reader: a payload once, the head alone of a long wave.
        std::set<uint32_t> payloads;
        uint64_t bytes = 0, cut = 0;
        std::map<int, uint64_t> tiers;
        for (const auto& rank : order) {
            for (int wave : inv.cues[std::get<3>(rank)].waves) {
                if (!seen[wave]) plan.waves.push_back(wave);
                seen[wave] = true;
                auto row = rows[wave];
                if (!payloads.insert(row.offset).second) continue;
                row.head = AudioStream::head_bytes(row);
                if (bytes + row.resident() > AudioPrefetch::kMaxBankWarm) cut += row.resident();
                else bytes += row.resident(), tiers[std::get<0>(rank)] += row.resident();
            }
        }
        report << "zone " << zone << " plan waves=" << plan.waves.size() << " payloads=" << payloads.size()
               << " bytes=" << bytes << " cut=" << cut << " tiers";
        for (const auto& [tier, n] : tiers) report << ' ' << tier << '=' << n;
        report << '\n';
        inv.cues.push_back(std::move(plan));
    }
}

// `levels`: the maps of the story in this bank, the persistent one first. Without one no zone has a plan.
Totals convert(const fs::path& dir, const Linker& lk, AudioInventory& inv, const Options& options,
               const std::string& lang, const campaign::Levels& levels, std::ostream& report) {
    fs::create_directories(dir);
    std::vector<AudioAsset> rows;
    std::vector<uint8_t> payload;
    std::map<std::string, uint32_t> offsets;
    std::map<std::string, const Package*> sources;
    for (const auto& p : lk.packages()) sources.emplace(p->name(), p.get());
    // The same forced export can be embedded in several sublevels. Share
    // identical ADPCM on disk but keep every package/object key in the index.
    std::map<std::vector<uint8_t>, std::string> files;
    std::string manifest = audio_manifest_header();
    Totals total;
    for (auto& w : inv.waves) {
        auto pcm = decode(*sources.at(w.package), w);
        if (!options.native_rate) resample_mono(w, pcm);
        require(w.subtitles.size() == size_t(w.subtitle_count), w.path + ": missing subtitle data");
        std::vector<uint8_t> encoded;
        require(ima_encode(pcm.data(), w.pcm_frames, w.channels, &encoded) &&
                encoded.size() == ima_encoded_size(w.pcm_frames, w.channels), w.path + ": IMA encode");
        total.subtitles += w.subtitles.size();
        total.spoken += !w.spoken_text.empty();
        const double seconds = double(w.pcm_frames) / w.sample_rate;
        total.seconds += seconds;
        if (w.package != "A_M_Menu") total.sp00_seconds += seconds;
        ++total.formats[{w.sample_rate, w.channels}];
        total.resident += encoded.size();
        total.largest = std::max(total.largest, uint64_t(encoded.size()));
        auto [it, added] = files.try_emplace(std::move(encoded));
        const auto& data = it->first;
        auto& file = it->second;
        if (added) {
            const size_t id = total.files++;
            char relative[64];
            std::snprintf(relative, sizeof relative, "files/%03zu/%03zu.ima", id / 128, id % 128);
            file = relative;
            if (options.packed) {
                require(payload.size() <= INT32_MAX && data.size() <= INT32_MAX - payload.size(),
                        "VAP1 payload exceeds 2 GiB limit");
                offsets[file] = uint32_t(payload.size());
                payload.insert(payload.end(), data.begin(), data.end());
            } else {
                if (id % 128 == 0) fs::create_directories((dir / file).parent_path());
                write_bytes(dir / file, data.data(), data.size());
                require(read_bytes(dir / file) == data, file + ": IMA readback failed");
            }
            total.bytes += data.size();
        }
        if (options.packed) {
            rows.push_back({w.package, w.path, "ima", {}, w.category, w.sample_rate, w.channels,
                            w.pcm_frames, uint32_t(data.size()), w.xma.loop_begin, w.xma.loop_length,
                            w.volume, w.pitch, offsets.at(file)});
            continue;
        }
        const auto line = audio_manifest_line(w, "ima", w.category, file, uint32_t(data.size()));
        require(!line.empty() && line.back() == '\n', w.path + ": truncated manifest line");
        manifest += line;
    }
    if (options.packed) {
        const auto path = (dir / "audio.vap").string();
        const auto* chapter = levels.empty() ? nullptr : campaign::chapter_for_map(levels.front());
        // The tutorial is not in the table of the campaign: one zone with all its levels.
        // Its score is the loop of the menu, in a package of its own.
        campaign::ChapterSpec single;
        single.zones.push_back(levels);
        single.assets.push_back("A_M_Menu");
        if (!levels.empty()) add_zone_plans(lk, chapter ? *chapter : single, {levels.begin(), levels.end()}, inv, rows, report);
        require(audio_write_bank(path, rows, inv.cues, payload), "cannot write " + path);
        std::string error;
        auto bank = AudioBank::open(path, error);
        require(bank && bank->size() == rows.size() && fs::file_size(path) <= INT32_MAX,
                "bank readback: " + error);
        std::vector<int16_t> decoded;
        for (const auto& row : rows) {
            AudioAsset asset;
            std::vector<uint8_t> data;
            require(bank->find(row.key(), &asset) && asset.offset == row.offset &&
                    asset.sample_rate == row.sample_rate && asset.channels == row.channels &&
                    asset.frames == row.frames && asset.loop_begin == row.loop_begin &&
                    asset.loop_length == row.loop_length && asset.category == row.category &&
                    asset.volume == row.volume && asset.pitch == row.pitch && bank->read(asset, data) &&
                    data.size() == row.bytes && std::equal(data.begin(), data.end(), payload.begin()+row.offset),
                    "bad VAP1 wave " + row.key());
            if (options.chapter)
                require(ima_decode(data.data(), data.size(), asset.channels, asset.frames, &decoded),
                        "bad VAP1 IMA blocks " + row.key());
        }
        for (const auto& cue : inv.cues) {
            if (cue.waves.empty()) continue;
            const auto label = cue.package + "." + cue.path;
            std::vector<std::string> keys;
            require(bank->cue(label, keys) && keys.size() == cue.waves.size(), "bad VAP1 cue " + label);
            for (size_t i = 0; i < keys.size(); ++i)
                require(keys[i] == rows.at(cue.waves[i]).key(), "bad VAP1 variant " + label);
        }
        total.bytes = fs::file_size(path);
        // Existing SP01 scene switching checks this path before opening the bank.
        manifest = "# VAP1 audio.vap\n";
        if (options.chapter) {
            // VAP1 v1 has no text fields. Keep captions keyed by logical
            // wave, even when two dialogue exports share an IMA payload.
            std::ostringstream text;
            text << "# " << options.chapter->id << ' ' << options.sets << ' ' << lang
                 << " rate=" << (options.native_rate ? "native" : "24000") << '\n' << std::setprecision(9);
            for (const auto& pkg : lk.packages())
                text << "# package " << pkg->name() << '\n';
            for (const auto& w : inv.waves) {
                const auto key = w.package + "|" + w.path;
                if (!w.spoken_text.empty())
                    text << "spoken\t" << key << '\t' << std::quoted(audio_caption_utf8(w.spoken_text)) << '\n';
                for (const auto& sub : w.subtitles)
                    text << "subtitle\t" << key << '\t' << sub.time << '\t'
                         << std::quoted(audio_caption_utf8(sub.text)) << '\n';
            }
            manifest += text.str();
        }
    }
    write_bytes(dir / "audio-manifest.txt", manifest.data(), manifest.size());
    if (options.chapter) {
        const auto bytes = read_bytes(dir / "audio-manifest.txt");
        require(std::string(bytes.begin(), bytes.end()) == manifest, "manifest readback failed");
    }
    const auto captions = (dir / "audio.vst").string();
    AudioCaptions check;
    require(audio_write_captions(captions, lang, inv.waves) && check.load(captions) &&
            check.language() == lang, "VST1 readback failed");
    size_t keys = 0;
    for (uint32_t i = 0; i < check.size(); ++i) keys += check.at(i).count();
    require(keys == total.subtitles, "incomplete VST1 index");
    total.bytes += manifest.size() + check.bytes();
    return total;
}

// Hint 4 is byte-identical in FRA and INT. Hint 5 discriminates them.
constexpr const char* kSpoken = "A_VO_SP00_CUE.Single.A_VO_SP00_Hint_5_1_Celeste_Cue";

// --sample: one spoken line and nothing else, to prove the way from a language of the PC to the mixer.
void keep_sample(AudioInventory& inv) {
    AudioCueInfo cue;
    for (const auto& one : inv.cues)
        if (std::string(kSpoken).find(one.path) != std::string::npos && !one.waves.empty()) cue = one;
    require(!cue.waves.empty(), "no sample cue");
    std::vector<AudioWaveInfo> waves;
    for (auto& index : cue.waves) {
        waves.push_back(inv.waves.at(size_t(index)));
        index = int(waves.size()) - 1;
    }
    inv.waves = std::move(waves);
    inv.cues = {cue};
    inv.ambients.clear();
    inv.seq_ops.clear();
    inv.wave_objects = int(inv.waves.size());
    inv.cue_objects = 1;
}

uint64_t verify(const fs::path& dir, MeRuntime& runtime, World& world,
                const AudioInventory& inv, std::ostream& report, bool sample) {
    auto& lk = runtime.linker;
    for (const auto& pkg : lk.packages()) pkg->release_bytes();
    size_t samples = 0, nonzero = 0;
    int peak = 0;
    uint64_t fingerprint = 0;
    AudioRuntime audio(lk, world, *runtime.vm);
    audio.set_output_sink([&](const int16_t* pcm, size_t frames) {
        samples += 2 * frames;
        for (size_t i = 0; i < 2 * frames; ++i) {
            nonzero += pcm[i] != 0;
            peak = std::max(peak, std::abs(int(pcm[i])));
            fingerprint = (fingerprint ^ uint16_t(pcm[i])) * 1099511628211ULL;
        }
    });
    AudioRuntimeOptions opts;
    opts.asset_dir = dir.string();
    std::string error;
    if (!audio.initialize(opts, &error)) throw std::runtime_error(error);
    require(audio.ready() && audio.stats().assets == inv.wave_objects &&
            audio.stats().assets_resident == inv.wave_objects, "manifest count/key mismatch");
    for (const auto& wave : inv.waves)
        require(audio.mixer().has_asset(wave.package + "|" + wave.path), "missing asset " + wave.path);

    // Live capture uses the original synthesized imports, not Linker::find
    // on the streamed LOC packages. Check every branch, not just RNG picks.
    const auto has_wave = [&](const AudioNodeInfo& n) {
        return audio.mixer().has_asset(n.wave_package + "|" + n.wave_object);
    };
    const Class* type = lk.find_class("Engine.SoundCue");
    int checked = 0;
    for (Object* o : lk.objects()) {
        if (sample) break;
        if (!o || !o->package || !inv.cues_per_package.count(o->package->name()) || !o->is_a(type)) continue;
        AudioCueInfo live;
        require(audio_capture_cue(o, &live, has_wave), "cannot capture " + o->path());
        const auto* expected = inv.cue_by_path(live.package, live.path);
        require(expected && live.nodes.size() == expected->nodes.size(), "incomplete cue " + o->path());
        for (size_t i = 0; i < live.nodes.size(); ++i) {
            const auto& n = live.nodes[i];
            const auto& ref = expected->nodes[i];
            require(n.cls == ref.cls && n.children == ref.children, "different graph: " + o->path());
            if (n.cls == "SoundNodeWave")
                require(n.wave_package == ref.wave_package && n.wave_object == ref.wave_object && has_wave(n),
                        "unmapped " + n.path);
        }
        ++checked;
    }
    require(sample || checked == inv.cue_objects, "incomplete live cue census");
    report << "AudioRuntime ready=1 live_cues=" << checked << " assets=" << audio.stats().assets << '\n';
    auto play = [&](const std::string& name, int seconds = 3) {
        auto* cue = audio.find_cue(name);
        require(cue != nullptr, "cue not found: " + name);
        const auto id = audio.play_director_cue(cue, 1.f, 1.f);
        require(id != 0, "cue did not start: " + name);
        samples = nonzero = peak = 0;
        fingerprint = 14695981039346656037ULL;
        for (int i = 0; i < seconds * 60; ++i) audio.tick(1.f / 60);
        audio.flush_output();
        require(samples == size_t(seconds) * 96000 && nonzero && !audio.stats().errors &&
                !audio.stats().output_failed, "silent/error: " + name);
        const uint64_t signature = fingerprint;
        report << "PCM " << name << " nonzero=" << nonzero << '/' << samples << " peak=" << peak
               << " fingerprint=" << std::hex << signature << std::dec << '\n';
        audio.stop_director_cue(id);
        nonzero = 0;
        audio.tick(1.f / 60);
        audio.flush_output();
        require(!audio.mixer().playing(id) && !nonzero, "cue did not drain: " + name);
        return signature;
    };
    if (sample) {
        const uint64_t voice = play(kSpoken, 9);
        audio.shutdown_output();
        return voice;
    }
    play("A_Material_Footstep.MetalGantry._02_Female_FootStepWalk");
    play("A_Character_Effects.Movement.Vault");
    play("A_Ambience_Wind.Wind.WindHard");
    play("A_VO_SP00_CUE.Single.A_VO_SP00_Opening_1_1_Merc_Cue");
    const std::string celeste = kSpoken;
    const uint64_t voice = play(celeste, 9);
    const auto before = audio.stats().encoded_bytes;
    require(play(celeste, 9) == voice, "voice replay changed the PCM");
    require(audio.stats().encoded_bytes == before, "voice replay grew the cache");
    play("A_M_Menu.Menu.Menu");
    require(audio.stats().ima_blocks && !audio.stats().errors && !audio.stats().output_failed, "IMA mix failed");
    report << "mix_rate=48000 channels=2 ima_blocks=" << audio.stats().ima_blocks
           << " probe_cached_ima_bytes=" << audio.stats().encoded_bytes
           << " replay_cache_growth=0 errors=0 failures=0\n";
    audio.shutdown_output();
    return voice;
}

campaign::Levels chapter_maps(const campaign::ChapterSpec& chapter, const std::string& sets) {
    std::set<std::string> selected;
    if (sets == "all") {
        // Live streaming can visit sublevels absent from every checkpoint restore set.
        selected.insert(chapter.sublevels.begin(), chapter.sublevels.end());
    } else {
        require(!sets.empty() && sets.back() != ',', "expected --sets E0,E2, J0,J1 or all");
        std::istringstream input(sets);
        for (std::string token; std::getline(input, token, ',');) {
            size_t i = 0;
            while (i < chapter.provider_count() && token != chapter.provider_dir(i) &&
                   !(chapter.id == "SP02" && i < chapter.zones.size() && token == "J" + std::to_string(i))) ++i;
            require(i < chapter.provider_count(), "invalid " + chapter.id + " set: " + token);
            const auto& levels = chapter.providers(i);
            selected.insert(levels.begin(), levels.end());
        }
    }
    campaign::Levels maps{chapter.persistent};
    for (const auto& name : chapter.sublevels)
        if (selected.count(name)) maps.push_back(name);
    return maps;
}

// Disk spelling varies by release and platform. Keep logical names from
// the level manifest and use folded names only for finding physical files.
using OverlayIndex = std::map<std::string, fs::path>;

OverlayIndex overlay_index(const fs::path& dir) {
    OverlayIndex index;
    for (const auto& file : fs::directory_iterator(dir)) {
        const auto key = NameTable::lower(file.path().filename().string());
        if (key.find("_loc_") != key.npos && file.is_regular_file())
            require(index.emplace(key, file.path()).second, "ambiguous overlay: " + key);
    }
    return index;
}

fs::path overlay_path(const OverlayIndex& index, const std::string& name, const std::string& lang) {
    const auto lower = NameTable::lower(name);
    const auto prefix = lower + "_";
    const auto lower_lang = NameTable::lower(lang);
    auto it = index.find(prefix + lower_lang + ".upk");
    if (it != index.end()) return it->second;
    // Retail SP04 ships Subway_Tunnel_Spt_LOC only for DEU/ESN/FRA/ITA/POL/RUS
    // (a single bSuppressSubtitles grunt), with no INT or JPN overlay.
    if (lower == "subway_tunnel_spt_loc" && (lower_lang == "int" || lower_lang == "jpn"))
        return {};
    require(!index.count(prefix + "int.upk") && !index.count(prefix + "fra.upk"),
            "missing " + lang + " overlay for " + name);
    return {};
}

void add_tvspot(const Options& options, const std::string& lang, Linker& lk, campaign::Levels& sources) {
    // The static VO graph also imports a loose localized wave. Unlike
    // map overlays the INT package has no suffix, and neither is compressed.
    const std::string tv = "A_VO_SP_TVspot";
    const auto filename = tv + (lang == "INT" ? "" : "_" + lang) + ".upk";
    auto path = options.loc / filename;
    if (!fs::exists(path))
        path = options.root / "game/TdGame/CookedPC/Audio" / (lang == "INT" ? "int" : lang) / filename;
    std::string error;
    auto voice = Package::load(tv, read_bytes(path), &error);
    require(voice && voice->summary().is_me(), path.string() + ": " + error);
    lk.add_package(std::move(voice));
    sources.push_back(tv);
}

void cook_chapter(const Options& options, const std::string& lang, const fs::path& dir, std::ostream& report) {
    // A union is not a valid single-zone boot. Link all field-bearing maps
    // together, once, in ChapterSpec order, before resolving cue imports.
    const auto& chapter = *options.chapter;
    const auto maps = chapter_maps(chapter, options.sets);
    auto packages = campaign::startup_packages();
    auto assets = chapter.assets;
    if (std::find(assets.begin(), assets.end(), "A_VO_SP_Static") == assets.end())
        assets.emplace_back("A_VO_SP_Static");
    packages.insert(packages.end(), assets.begin(), assets.end());
    packages.insert(packages.end(), maps.begin(), maps.end());
    MeRuntime runtime;
    auto& lk = runtime.linker;
    std::string error;
    for (const auto& name : packages) {
        auto path = options.plain / (name + ".upk");
        if (!fs::exists(path)) path = options.root / "plain" / (name + ".upk");
        auto pkg = Package::load_file(path.string(), Package::Mode::kStream, &error);
        require(pkg && pkg->summary().is_me(), path.string() + ": " + error);
        lk.add_package(std::move(pkg));
    }
    auto sources = maps;
    sources.emplace_back("TdGame");
    sources.insert(sources.end(), assets.begin(), assets.end());
    const auto overlays = overlay_index(options.loc);
    const size_t base = sources.size();
    for (size_t i = 0; i < base; ++i) {
        const auto name = sources[i] + "_LOC";
        const auto path = overlay_path(overlays, name, lang);
        if (path.empty()) continue;
        auto pkg = Package::load(name, read_bytes(path), &error);
        require(pkg && pkg->summary().is_me(), path.string() + ": " + error);
        lk.add_package(std::move(pkg));
        sources.push_back(name);
    }
    const size_t overlay_count = sources.size() - base;
    require(overlay_count, "missing chapter LOC overlays");
    add_tvspot(options, lang, lk, sources);
    const bool linked = lk.link();
    require(linked && lk.errors().empty() && !lk.stats().imports_unresolved,
            lk.errors().empty() ? "incomplete chapter link" : lk.errors().front());
    auto& st = runtime.instances;
    const bool built = instantiate_all(lk, &st);
    require(built && st.errors.empty() && !st.tags_failed && !st.failures,
            st.errors.empty() ? "chapter instance failures" : st.errors.front());
    AudioInventory inv;
    if (!audio_build_inventory(lk, sources, &inv, &error)) throw std::runtime_error(error);
    require(!inv.graph_missing && !inv.wave_problems, "graph_missing=" + std::to_string(inv.graph_missing) +
            " wave_problems=" + std::to_string(inv.wave_problems));
    // Keep an incomplete bank out of the selected locale until every
    // header, payload, cue index and caption has survived readback.
    const auto staging = options.output / (lang + ".pending");
    require(fs::create_directories(staging), "expected a new staging directory: " + staging.string());
    const auto total = convert(staging, lk, inv, options, lang, maps, report);
    fs::rename(staging, dir);
    report << chapter.id << ' ' << lang << " sets=" << options.sets << " maps=" << maps.size()
           << " overlays=" << overlay_count << " cues=" << inv.cue_objects
           << " waves=" << inv.wave_objects << " unique=" << total.files
           << " dedup=" << inv.waves.size() - total.files << " subtitles=" << total.subtitles
           << " vap_bytes=" << fs::file_size(dir / "audio.vap")
           << " graph_missing=0 wave_problems=0 decode_errors=0 readback=ok\n";
}

// The bank of the menus: the sounds of the buttons and the songs of the maps TdMainMenu_Audio0 to 20. No language has its
// own. The game opens it at the title and beside the bank of every level.
void cook_menus(const Options& options, const std::string& lang, const fs::path& dir, std::ostream& report) {
    MeRuntime runtime;
    auto& lk = runtime.linker;
    std::string error;
    campaign::Levels sources{"A_HUD"};
    for (int i = 0; i <= 20; ++i) sources.push_back("TdMainMenu_Audio" + std::to_string(i));
    auto packages = campaign::startup_packages();
    packages.insert(packages.end(), sources.begin(), sources.end());
    for (const auto& name : packages) {
        const auto path = options.plain / (name + ".upk");
        auto pkg = Package::load_file(path.string(), Package::Mode::kStream, &error);
        require(pkg && pkg->summary().is_me(), path.string() + ": " + error);
        lk.add_package(std::move(pkg));
    }
    require(lk.link() && lk.errors().empty(), lk.errors().empty() ? "incomplete link of the menus" : lk.errors().front());
    require(instantiate_all(lk, &runtime.instances) && !runtime.instances.failures, "instances of the menus");
    AudioInventory inv;
    if (!audio_build_inventory(lk, sources, &inv, &error)) throw std::runtime_error(error);
    require(!inv.graph_missing && !inv.wave_problems, "incomplete sounds of the menus");
    for (const auto& name : sources) require(inv.cues_per_package[name] > 0, name + ": no sound");
    const auto total = convert(dir, lk, inv, options, lang, {}, report);
    report << "menus cues=" << inv.cue_objects << " waves=" << inv.wave_objects << " seconds=" << total.seconds
           << " vap_bytes=" << fs::file_size(dir / "audio.vap") << '\n';
}

// A zone can be captioned before its gameplay boot is implemented. Link
// only its localized exports under the same language-neutral package names.
// The --levels manifest supplies disk stems, never paths to arbitrary files.
void cook_overlay_captions(const Options& options, const std::string& lang, const fs::path& dir,
                           std::ostream& report) {
    std::ifstream input(options.levels);
    require(bool(input), "cannot open levels manifest");
    std::map<std::string, std::string> levels;
    for (std::string stem; input >> stem;) {
        require(stem.find_first_of("/\\:") == stem.npos && stem != "." && stem != "..",
                "expected a package stem: " + stem);
        require(levels.emplace(NameTable::lower(stem), stem).second, "duplicate level " + stem);
    }
    require(input.eof() && !levels.empty(), "invalid levels manifest");
    MeRuntime runtime;
    auto& lk = runtime.linker;
    std::string error;
    auto add = [&](const std::string& name, const fs::path& path) {
        auto pkg = Package::load(name, read_bytes(path), &error);
        require(pkg && pkg->summary().is_me(), path.string() + ": " + error);
        lk.add_package(std::move(pkg));
    };
    for (const auto& name : campaign::startup_packages()) {
        auto path = options.plain / (name + ".upk");
        if (!fs::exists(path)) path = options.root / "plain" / (name + ".upk");
        add(name, path);
    }
    const auto overlays = overlay_index(options.loc);
    campaign::Levels sources{"TdGame"};
    size_t overlay_count = 0;
    bool static_vo = levels.count("a_vo_sp_static") != 0;
    // Base packages can own suppression-only records. When an expanded
    // chapter is available, link its dependencies just as the VAP cook does.
    std::set<std::string> assets;
    for (const auto& level : levels) {
        const auto* chapter = campaign::chapter_for_map(level.second);
        if (!chapter) continue;
        const bool chapter_vo = chapter->id == "SP01b" || chapter->id == "SP02";
        static_vo |= chapter_vo;
        if (fs::exists(options.plain / (level.second + ".upk"))) {
            assets.insert(chapter->assets.begin(), chapter->assets.end());
            if (chapter_vo) assets.insert("A_VO_SP_Static");
        }
    }
    auto base_package = [&](const std::string& name) {
        auto path = options.plain / (name + ".upk");
        if (!fs::exists(path)) path = options.root / "plain" / (name + ".upk");
        auto pkg = Package::load_file(path.string(), Package::Mode::kStream, &error);
        require(pkg && pkg->summary().is_me(), path.string() + ": " + error);
        lk.add_package(std::move(pkg));
        sources.push_back(name);
    };
    for (const auto& asset : assets)
        if (!levels.count(NameTable::lower(asset))) base_package(asset);
    for (const auto& level : levels)
        if (fs::exists(options.plain / (level.second + ".upk"))) base_package(level.second);
    for (const auto& level : levels) {
        const auto name = level.second + "_LOC";
        const auto path = overlay_path(overlays, name, lang);
        if (path.empty()) continue;
        add(name, path);
        sources.push_back(name);
        ++overlay_count;
    }
    if (static_vo) add_tvspot(options, lang, lk, sources);
    const bool linked = overlay_count && lk.link();
    require(linked && lk.errors().empty(),
            lk.errors().empty() ? "missing or unlinked localized overlays" : lk.errors().front());
    require(instantiate_all(lk, &runtime.instances) && !runtime.instances.tags_failed && !runtime.instances.failures,
            "localized export instance failure");
    AudioInventory inv;
    if (!audio_build_inventory(lk, sources, &inv, &error)) throw std::runtime_error(error);
    require(!inv.wave_problems, "wave_problems=" + std::to_string(inv.wave_problems));
    size_t keys = 0, tracks = 0;
    for (const auto& w : inv.waves) {
        require(w.subtitles.size() == size_t(w.subtitle_count), w.path + ": missing subtitle data");
        keys += w.subtitles.size();
        tracks += !w.subtitles.empty();
    }
    const auto staging = options.output / (lang + ".pending");
    require(fs::create_directories(staging), "expected a new staging directory: " + staging.string());
    const auto path = (staging / "audio.vst").string();
    AudioCaptions check;
    require(audio_write_captions(path, lang, inv.waves) && check.load(path) &&
            check.language() == lang, "VST1 readback failed");
    size_t readback = 0;
    for (uint32_t i = 0; i < check.size(); ++i) readback += check.at(i).count();
    require(readback == keys, "incomplete VST1 index");
    fs::rename(staging, dir);
    report << lang << " overlays=" << overlay_count << " tracks=" << tracks << " keys=" << keys
           << " vst_bytes=" << check.bytes() << '\n';
}

uint64_t cook(const Options& options, const std::string& lang, std::ostream& report) {
    const auto dir = options.output / lang;
    require(!fs::exists(dir), "expected a new language directory: " + dir.string());
    if (options.captions_only) {
        cook_overlay_captions(options, lang, dir, report);
        return 0;
    }
    if (options.menus) {
        cook_menus(options, lang, dir, report);
        return 0;
    }
    if (options.chapter) {
        cook_chapter(options, lang, dir, report);
        return 0;
    }
    MeRuntime runtime;
    if (!options.levels.empty()) {
        auto levels = sp01::read_levels(options.levels.string());
        sp01::boot(runtime, options.root.string(), options.plain.string(), levels, lang);
        auto& lk = runtime.linker;
        World world(lk, *runtime.vm);
        Streaming assets(lk, *runtime.vm, world);
        const auto overlays = overlay_index(options.loc);
        auto localized = [&](const std::string& name) { return overlay_path(overlays, name, lang); };
        assets.set_loader([&](const std::string& name, std::string* error) {
            return Package::load(name, read_bytes(localized(name)), error);
        });
        auto sources = levels;
        sources.emplace_back("TdGame");
        for (const auto& level : levels) {
            const auto name = level + "_LOC";
            if (localized(name).empty()) continue;
            require(assets.load_asset_package(name), "cannot stream " + name);
            sources.push_back(name);
        }
        require(!assets.stats().tags_failed && sources.size() > levels.size()+1, "missing SP01 LOC");
        AudioInventory inv;
        std::string error;
        if (!audio_build_inventory(lk, sources, &inv, &error)) throw std::runtime_error(error);
        require(!inv.graph_missing && !inv.wave_problems, "incomplete SP01 audio graph");
        const auto total = convert(dir, lk, inv, options, lang, levels, report);
        report << lang << " waves=" << inv.wave_objects << " files=" << total.files
               << " disk_bytes=" << total.bytes << '\n';
        return 0;
    }
    require(runtime.boot(options.root.string(), lang, [](const auto& s) { std::puts(s.c_str()); },
                         MeRuntime::Use::OfflineCook), "SP00 boot failed");
    auto& lk = runtime.linker;
    World world(lk, *runtime.vm);
    Streaming assets(lk, *runtime.vm, world);
    const auto music = options.root / "game/TdGame/CookedPC/Audio/A_M_Menu.upk";
    assets.set_loader([&](const std::string& name, std::string* error) {
        // Use a language-neutral package name: the runtime imports only know
        // the originating map and forced-export path, not the chosen locale.
        auto path = name == "A_M_Menu" ? music : options.loc / (name + "_" + lang + ".upk");
        if (name != "A_M_Menu" && lang == "INT" && !fs::exists(path))
            path = options.loc / (name + "_int.upk");
        auto pkg = Package::load(name, read_bytes(path), error);
        require(bool(pkg), path.string() + ": " + *error);
        return pkg;
    });
    std::vector<std::string> levels{"TdGame"};
    for (const auto& pkg : lk.packages())
        if (!pkg->name().compare(0, 9, "Tutorial_")) levels.push_back(pkg->name());
    const campaign::Levels maps(levels.begin() + 1, levels.end());
    // No music group is exported by SP00. Use the game's real menu loop as
    // a separate music probe rather than assigning a track to the tutorial.
    for (const std::string name : {"Tutorial_p_LOC", "Tutorial_Aud_LOC", "A_M_Menu"}) {
        require(assets.load_asset_package(name), "cannot stream " + name);
        levels.push_back(name);
    }
    require(!assets.stats().tags_failed, "streamed audio tag failures");
    AudioInventory inv;
    std::string error;
    if (!audio_build_inventory(lk, levels, &inv, &error)) throw std::runtime_error(error);
    for (const auto& w : inv.waves) require(w.problem.empty(), w.package + "." + w.path + ": " + w.problem);
    require(!inv.graph_missing, "unresolved graph edges: " + std::to_string(inv.graph_missing));
    for (const auto& pkg : lk.packages()) {
        if (std::find(levels.begin(), levels.end(), pkg->name()) == levels.end()) continue;
        int waves = 0, cues = 0;
        for (size_t i = 0; i < pkg->exports().size(); ++i) {
            const auto cls = pkg->class_name_of_export(i);
            waves += cls == "SoundNodeWave";
            cues += cls == "SoundCue";
        }
        require(inv.waves_per_package[pkg->name()] == waves && inv.cues_per_package[pkg->name()] == cues,
                pkg->name() + ": incomplete export census");
    }
    if (options.sample) keep_sample(inv);
    report << "\n[" << lang << "]\n";
    for (const auto& name : levels)
        report << name << " cues=" << inv.cues_per_package[name] << " waves=" << inv.waves_per_package[name] << '\n';
    for (const auto& item : inv.cue_node_classes) report << item.first << '=' << item.second << '\n';
    for (const auto& item : inv.sound_classes) report << "class " << item.first << '=' << item.second << '\n';
    int empty = 0;
    for (const auto& cue : inv.cues) {
        if (!cue.waves.empty()) continue;
        ++empty;
        report << "no wave connected: " << cue.package << '.' << cue.path << '\n';
    }
    report << "cues=" << inv.cue_objects << " with_waves=" << inv.cue_objects - empty
           << " empty=" << empty << " nodes=" << inv.graph_nodes << " empty_slots=" << inv.empty_slots
           << " unresolved=" << inv.graph_missing << '\n';
    const auto total = convert(dir, lk, inv, options, lang, maps, report);
    report << "SP00+TdGame cues=" << inv.cue_objects - inv.cues_per_package["A_M_Menu"]
           << " waves=" << inv.wave_objects - inv.waves_per_package["A_M_Menu"]
           << " seconds=" << total.sp00_seconds << '\n';
    for (const auto& [format, count] : total.formats)
        report << "rate=" << format.first << " channels=" << format.second << " waves=" << count << '\n';
    report << "waves=" << inv.wave_objects << " vorbis=" << inv.codec_counts["vorbis"]
           << " pcm16=" << inv.codec_counts["pcm16"] << " subtitles=" << total.subtitles
           << " spoken_text=" << total.spoken << " seconds=" << total.seconds << '\n'
           << "ima_files=" << total.files << " disk_bytes=" << total.bytes << " MB=" << total.bytes / 1e6
           << " MiB=" << total.bytes / 1048576.0 << " max_cached_ima_bytes=" << total.resident
           << " largest_ima_bytes=" << total.largest << '\n';
    return verify(dir, runtime, world, inv, report, options.sample);
}

}  // namespace

int main(int argc, char** argv) try {
    if (argc < 3) {
        std::fprintf(stderr, "usage: me_cook_audio <data root> <output root> [--loc <expanded LOC dir>] "
                             "[--sample] [--lang INT|FRA|DEU|ESN|ITA|POL|RUS] ... [--levels <SP01 zone.levels>] [--plain <dir>] "
                             "[--menus] [--chapters FILE] [--chapter ID --sets E0,E2|J0,J1|all] [--format vap|loose|vst] [--rate 24000|native]\n");
        return 2;
    }
    Options options;
    std::string chapter_id;
    options.root = argv[1];
    options.output = argv[2];
    options.plain = options.root / "plain";
    for (int i = 3; i < argc; ++i) {
        const std::string key = argv[i];
        if (key == "--sample") {
            options.sample = true;
            continue;
        }
        if (key == "--menus") {
            options.menus = true;
            continue;
        }
        require(i + 1 < argc, "missing value for " + key);
        const std::string value = argv[++i];
        if (key == "--levels") options.levels = value;
        else if (key == "--chapter") chapter_id = value;
        else if (key == "--chapters") {
            std::ifstream table(value);
            require(bool(table), "cannot open chapter table " + value);
            campaign::add_chapters(table);
        } else if (key == "--sets") options.sets = value;
        else if (key == "--plain") options.plain = value;
        else if (key == "--format" && (value == "loose" || value == "vap" || value == "vst")) {
            options.packed = value == "vap";
            options.captions_only = value == "vst";
        }
        else if (key == "--rate" && (value == "24000" || value == "native")) options.native_rate = value == "native";
        else if (key == "--loc") options.loc = value;
        else if (key == "--lang" && value.size() == 3 && value.find_first_not_of(
                     "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ") == value.npos) {
            auto language = value;
            for (char& ch : language) if (ch >= 'a' && ch <= 'z') ch -= 'a' - 'A';
            options.languages.push_back(language);
        }
        else throw std::runtime_error("invalid option: " + key + " " + value);
    }
    if (!chapter_id.empty()) {
        options.chapter = campaign::chapter_for_id(chapter_id);
        require(options.chapter, "unknown chapter " + chapter_id);
    }
    if (!options.captions_only && !options.chapter)
        for (const auto& lang : options.languages)
            require(std::string("INT FRA DEU ESN ITA POL RUS").find(lang) != std::string::npos,
                    lang + " has no voices we cook: me_cook_captions writes its lines for the English ones");
    require(!options.captions_only || !options.levels.empty(), "--format vst requires --levels");
    require(options.chapter ? options.levels.empty() && options.packed && !options.sets.empty() : options.sets.empty(),
            "use --chapter with --sets and packed output, without --levels");
    if (options.loc.empty()) options.loc = options.chapter ? options.plain : options.root / "plain";
    require(!options.menus || (options.packed && !options.chapter && options.levels.empty()), "--menus stands alone");
    if (options.menus) options.languages = {"INT"};
    if (options.languages.empty()) options.languages = {"FRA", "INT"};
    std::ostringstream report;
    report << std::fixed << std::setprecision(6)
           << (options.captions_only ? "Localized VST1\n" : options.chapter ? "Campaign VAP1\n" : options.menus ? "Menus VAP1\n" : options.levels.empty() ? "SP00 GOG 41238 / v536 lic43 / IMA ADPCM\n"
              "Includes TdGame shared exports and one separate menu music probe (A_M_Menu).\n" : "SP01 IMA ADPCM\n");
    std::map<std::string, uint64_t> voices;
    for (const auto& lang : options.languages) voices[lang] = cook(options, lang, report);
    if (!options.menus && !options.chapter && options.levels.empty() && voices.size() > 1) {
        std::set<uint64_t> spoken;
        for (const auto& [lang, voice] : voices) spoken.insert(voice);
        require(spoken.size() == voices.size(), "two languages produced identical Hint 5 PCM");
        report << "\nCeleste PCM differs in " << voices.size() << " languages: yes\n";
    }
    const auto text = report.str();
    write_bytes(options.output / "report.txt", text.data(), text.size());
    std::fputs(text.c_str(), stdout);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "me_cook_audio: %s\n", e.what());
    return 1;
}
