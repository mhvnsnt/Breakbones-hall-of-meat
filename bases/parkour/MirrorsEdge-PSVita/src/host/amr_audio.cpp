// Host tool: inventory the first level's audio, decode its XMA2 or PS3 MP3 waves to PCM
// with FFmpeg, and write the Vita audio set (IMA ADPCM, Vorbis, or PCM) plus
// the manifest the runtime will read.
//
//   amr_audio [options]
//     --packages DIR  unpacked package folder      (../amr-data/packages)
//     --level-prefix P  prefix of streamed package names (Chapter1_L1_)
//     --locale CODE   voice sources, e.g. FRA, bound to verified INT keys (INT)
//     --shared-cues FILE  standalone AliceGame IMA supplement for missing cues
//                         in an amr_world --audio-trace log. Use a fresh --out.
//     --out DIR       Vita audio output            (../amr-data/vita-audio)
//     --list          inventory only, decode nothing
//     --decode        decode every wave, verify duration/RMS/peak, write nothing
//     --convert       decode and write the Vita files and manifest
//     --format F      auto | ima | vorbis | pcm    (auto)
//     --ffmpeg PATH   FFmpeg executable            (ffmpeg)
//     --trace FILE    amr_world --kismet-trace log to count activations
//     --limit N       stop after N waves (0: all)
//     --wave PATH     exact package.object filter; repeat to select several waves
//     --compare-ima-dir DIR  compare selected sources with staged files/wN.ima;
//                          export source/IMA WAVs under --out (read-only staging)
//     --quiet         one line per wave is the default; this hides them
//
// Source decoding is delegated to FFmpeg (LGPL, version printed at start). The
// tool never links FFmpeg and no decoder source is in the repository.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "core/audio_data.h"
#include "core/audio_runtime.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/package.h"

using namespace amr;

namespace {

struct Options {
    std::string level_prefix = "Chapter1_L1_";
    std::string locale = "INT";
    std::string packages = "../amr-data/packages";
    std::string out = "../amr-data/vita-audio";
    std::string ffmpeg = "ffmpeg";
    std::string trace;
    std::string shared_cues;
    std::string format = "auto";
    std::vector<std::string> waves;
    std::string compare_ima_dir;
    int limit = 0;
    bool list_only = false;
    bool decode = false;
    bool convert = false;
    bool quiet = false;
};

struct Decoded {
    std::vector<int16_t> pcm;
    uint32_t frames = 0;
    uint32_t bytes = 0;
    double rms = 0;
    int32_t peak = 0;
    uint32_t clipped = 0;
    bool ok = false;
};

std::string shell_quote(const std::string& s) {
    std::string q = "'";
    for (char c : s) {
        if (c == '\'') q += "'\\''";
        else q.push_back(c);
    }
    q += "'";
    return q;
}

void put_le32(std::vector<uint8_t>* v, uint32_t x) {
    v->push_back(uint8_t(x));
    v->push_back(uint8_t(x >> 8));
    v->push_back(uint8_t(x >> 16));
    v->push_back(uint8_t(x >> 24));
}
void put_le16(std::vector<uint8_t>* v, uint16_t x) {
    v->push_back(uint8_t(x));
    v->push_back(uint8_t(x >> 8));
}
uint16_t be16_at(const std::vector<uint8_t>& b, size_t at) {
    return uint16_t(uint16_t(b[at]) << 8 | b[at + 1]);
}
uint32_t be32_at(const std::vector<uint8_t>& b, size_t at) {
    return uint32_t(b[at]) << 24 | uint32_t(b[at + 1]) << 16 | uint32_t(b[at + 2]) << 8 |
           b[at + 3];
}

std::vector<uint8_t> make_wav(const AudioWaveInfo& w, const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> out;
    const uint32_t channels = uint32_t(std::max(1, w.channels));
    const uint32_t rate = uint32_t(std::max(1, w.sample_rate));
    out.insert(out.end(), {'R', 'I', 'F', 'F'});
    put_le32(&out, 0);  // patched below
    out.insert(out.end(), {'W', 'A', 'V', 'E'});
    out.insert(out.end(), {'f', 'm', 't', ' '});
    put_le32(&out, 52);
    // The cooked 52-byte XMA2WAVEFORMATEX is big-endian. Write it field by
    // field in little-endian order, as UE Viewer's XMA export does.
    const std::vector<uint8_t>& f = w.format;
    if (f.size() < 52) return {};
    put_le16(&out, be16_at(f, 0));    // wFormatTag
    put_le16(&out, uint16_t(channels));  // nChannels (tagged value wins)
    put_le32(&out, rate);              // nSamplesPerSec (tagged value wins)
    put_le32(&out, be32_at(f, 8));     // nAvgBytesPerSec
    put_le16(&out, be16_at(f, 12));    // nBlockAlign
    put_le16(&out, be16_at(f, 14));    // wBitsPerSample
    put_le16(&out, be16_at(f, 16));    // cbSize
    put_le16(&out, be16_at(f, 18));    // NumStreams
    for (int i = 20; i < 52; i += 4) put_le32(&out, be32_at(f, size_t(i)));
    out.insert(out.end(), {'d', 'a', 't', 'a'});
    put_le32(&out, uint32_t(payload.size()));
    out.insert(out.end(), payload.begin(), payload.end());
    if (payload.size() & 1) out.push_back(0);
    const uint32_t riff = uint32_t(out.size() - 8);
    out[4] = uint8_t(riff);
    out[5] = uint8_t(riff >> 8);
    out[6] = uint8_t(riff >> 16);
    out[7] = uint8_t(riff >> 24);
    return out;
}

bool read_file(const std::string& path, std::vector<uint8_t>* out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    in.seekg(0, std::ios::end);
    const std::streamoff n = in.tellg();
    in.seekg(0, std::ios::beg);
    out->resize(size_t(std::max<std::streamoff>(0, n)));
    if (!out->empty()) in.read(reinterpret_cast<char*>(out->data()), std::streamsize(out->size()));
    return bool(in) || out->empty();
}

bool write_file(const std::string& path, const void* data, size_t n) {
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    if (n) out.write(static_cast<const char*>(data), std::streamsize(n));
    return bool(out);
}

bool run_ffmpeg(const std::string& ffmpeg, const std::string& args) {
    const std::string cmd = shell_quote(ffmpeg) + " " + args;
    const int rc = std::system(cmd.c_str());
    return rc == 0;
}

Decoded measure(const std::vector<int16_t>& pcm, int channels, uint32_t sample_rate) {
    Decoded d;
    d.pcm = pcm;
    d.bytes = uint32_t(pcm.size() * 2);
    d.frames = channels > 0 ? uint32_t(pcm.size() / size_t(channels)) : 0;
    double sum = 0;
    for (int16_t s : pcm) {
        sum += double(s) * double(s);
        const int a = s < 0 ? -int(s) : int(s);
        if (a > d.peak) d.peak = a;
        if (a >= 32767) ++d.clipped;
    }
    d.rms = pcm.empty() ? 0 : std::sqrt(sum / double(pcm.size()));
    d.ok = d.frames > 0;
    (void)sample_rate;
    return d;
}

bool decode_stream(const Options& o, Package& pkg, const AudioWaveInfo& w, const std::string& stem,
                   size_t offset, uint32_t length, std::vector<int16_t>* pcm, std::string* error) {
    std::vector<uint8_t> input(length);
    if (!length || !pkg.read_range(offset, input.data(), input.size())) {
        if (error) *error = "short payload read";
        return false;
    }
    const bool mp3 = w.codec == AudioCodec::Mp3;
    if (!mp3) input = make_wav(w, input);
    if (input.empty()) {
        if (error) *error = "no XMA2 format block stored";
        return false;
    }
    const std::string in = stem + (mp3 ? ".mp3" : ".wav");
    const std::string pcm_path = stem + ".pcm";
    if (!write_file(in, input.data(), input.size())) {
        if (error) *error = "cannot write " + in;
        return false;
    }
    std::ostringstream args;
    args << "-hide_banner -loglevel error -y ";
    if (mp3) args << "-xerror -f mp3 ";  // even the shortest UI sounds are only two packets
    args << "-i " << shell_quote(in)
         << " -f s16le -acodec pcm_s16le " << shell_quote(pcm_path);
    const bool decoded = run_ffmpeg(o.ffmpeg, args.str());
    std::remove(in.c_str());
    std::vector<uint8_t> bytes;
    const bool have_pcm = decoded && read_file(pcm_path, &bytes);
    std::remove(pcm_path.c_str());
    if (!decoded) {
        if (error) *error = "ffmpeg failed to decode " + w.package + "." + w.path;
        return false;
    }
    if (!have_pcm || bytes.empty() || (bytes.size() & 1)) {
        if (error) *error = "missing or incomplete decoded PCM";
        return false;
    }
    pcm->resize(bytes.size() / 2);
    std::memcpy(pcm->data(), bytes.data(), bytes.size());
    return true;
}

bool decode_wave(const Options& o, Package& pkg, const AudioWaveInfo& w,
                 const std::string& tmpdir, int seq, Decoded* out, std::string* error) {
    const std::string stem = tmpdir + "/w" + std::to_string(seq);
    std::vector<int16_t> pcm;
    if (w.codec == AudioCodec::Xma2) {
        if (!decode_stream(o, pkg, w, stem, w.payload_offset, w.payload_bytes, &pcm, error)) return false;
    } else if (w.codec == AudioCodec::Mp3) {
        // Each nonempty MSF slot is one independently encoded mono or stereo
        // track. Keep the cooked channel order and the full decoded packets.
        const int group = std::min(w.channels, 2);
        if (group <= 0 || w.mp3_streams.size() * group != size_t(w.channels)) {
            if (error) *error = "invalid CookedPS3 MP3 channel groups";
            return false;
        }
        for (size_t i = 0; i < w.mp3_streams.size(); ++i) {
            const auto& stream = w.mp3_streams[i];
            std::vector<int16_t> track;
            if (!decode_stream(o, pkg, w, stem, stream.offset, stream.bytes, &track, error)) return false;
            if (track.size() != size_t(w.mp3_frames) * group) {
                if (error) *error = "decoded PCM length differs from CookedPS3 MP3 frame count";
                return false;
            }
            if (w.mp3_streams.size() == 1) {
                pcm = std::move(track);
                break;
            }
            if (i == 0) pcm.resize(size_t(w.mp3_frames) * w.channels);
            for (size_t f = 0; f < w.mp3_frames; ++f)
                std::copy_n(track.data() + f * group, group, pcm.data() + f * w.channels + i * group);
        }
    } else {
        if (error) *error = "codec is " + std::string(audio_codec_name(w.codec)) + ": " +
                            (w.problem.empty() ? "unsupported source codec" : w.problem);
        return false;
    }
    *out = measure(pcm, w.channels, uint32_t(w.sample_rate));
    return out->ok;
}

bool ends_with(const std::string& name, const std::string& suffix) {
    return name.size() >= suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// Keep the runtime's exact INT package|object keys, cue graph and wave order.
// Match both the package and the localized namespace, never the leaf alone.
using VoiceSources = std::map<size_t, std::pair<std::string, std::string>>;
bool bind_voices(const Options& o, const AudioInventory& voices, AudioInventory& inventory,
                 VoiceSources& sources) {
    const std::string suffix = "_LOC_" + o.locale;
    std::map<std::string, const AudioWaveInfo*> by_key;
    for (const auto& voice : voices.waves) {
        if (!ends_with(voice.package, suffix)) continue;  // shared assets
        const auto pos = voice.path.find("_" + o.locale + ".");
        if (pos == std::string::npos) {
            std::fprintf(stderr, "missing locale namespace in %s.%s\n", voice.package.c_str(), voice.path.c_str());
            return false;
        }
        std::string path = voice.path;
        path.erase(pos, o.locale.size() + 1);
        const std::string key = voice.package.substr(0, voice.package.size() - suffix.size()) + "_LOC_INT|" + path;
        if (!by_key.emplace(key, &voice).second) {
            std::fprintf(stderr, "ambiguous voice for %s\n", key.c_str());
            return false;
        }
    }
    for (size_t i = 0; i < inventory.waves.size(); ++i) {
        auto& dst = inventory.waves[i];
        if (!ends_with(dst.package, "_LOC_INT")) continue;
        const std::string key = dst.package + "|" + dst.path;
        auto it = by_key.find(key);
        if (it == by_key.end() || it->second->codec != dst.codec || dst.codec == AudioCodec::Unknown) {
            std::fprintf(stderr, "missing or incompatible %s voice for %s\n", o.locale.c_str(), key.c_str());
            return false;
        }
        auto src = *it->second;
        sources.emplace(i, std::make_pair(src.package, src.path));
        if (!o.quiet) std::printf("voice %s.%s -> %s\n", src.package.c_str(), src.path.c_str(), key.c_str());
        src.package = dst.package;
        src.path = dst.path;
        src.volume = dst.volume;
        src.pitch = dst.pitch;
        src.category = dst.category;
        dst = std::move(src);
        by_key.erase(it);
    }
    if (sources.empty() || !by_key.empty()) {
        std::fprintf(stderr, "incomplete %s to INT voice mapping (%zu matched, %zu unbound)\n",
                     o.locale.c_str(), sources.size(), by_key.size());
        return false;
    }
    std::printf("voice locale %s: %zu INT keys matched\n", o.locale.c_str(), sources.size());
    return true;
}

// A trace records only the leaf chosen by this replay. Include every leaf of
// the same cooked cue so a later random choice has the same source coverage.
// The trace never supplies an output filename or a package to open.
bool select_shared_cues(const std::string& path, const AudioInventory& inv,
                        std::set<size_t>& selected) {
    std::ifstream input(path);
    const std::string prefix = " empty cue=AliceGame.";
    const std::string missing = " (no converted asset for ";
    std::set<std::string> cues;
    std::string line;
    while (std::getline(input, line)) {
        if (line.compare(0, 7, "audio f")) continue;
        if (line.back() == '\r') line.pop_back();
        const auto frame_end = line.find_first_not_of("0123456789", 7);
        if (frame_end == 7 || frame_end == std::string::npos ||
            line.compare(frame_end, prefix.size(), prefix)) continue;
        const size_t start = frame_end + prefix.size();
        const auto split = line.find(missing, start);
        if (split == std::string::npos) continue;  // Empty for another reason.
        const auto name = line.substr(start, split - start);
        const auto* cue = inv.cue_by_path("AliceGame", name);
        bool matched = false;
        if (cue && cue->has_graph() && line.back() == ')') {
            const auto leaf = line.substr(split + missing.size(), line.size() - split - missing.size() - 1);
            for (int i : cue->waves) {
                if (i < 0 || size_t(i) >= inv.waves.size()) return false;
                const auto& w = inv.waves[size_t(i)];
                if (w.package != "AliceGame" || w.codec == AudioCodec::Unknown) {
                    std::fprintf(stderr, "cannot export shared wave %s.%s\n", w.package.c_str(), w.path.c_str());
                    return false;
                }
                if (w.package + "." + w.path == leaf) matched = true;
                selected.insert(size_t(i));
            }
        }
        if (!matched) {
            std::fprintf(stderr, "shared cue or leaf does not match AliceGame: %s\n", line.c_str());
            return false;
        }
        cues.insert(name);
    }
    if (!input.eof() || selected.empty()) {
        std::fprintf(stderr, "cannot read missing AliceGame cues from %s\n", path.c_str());
        return false;
    }
    std::printf("shared audio: %zu AliceGame cues, %zu unique waves\n", cues.size(), selected.size());
    return true;
}

void print_inventory(const AudioInventory& inv, const Options& o) {
    std::printf("audio inventory: %zu waves, %zu cues, %zu ambient actors, %zu Kismet actions\n",
                inv.waves.size(), inv.cues.size(), inv.ambients.size(), inv.seq_ops.size());
    std::printf("packages: %d level, linked %d; graph nodes %d, missing edges %d, shared waves %d\n",
                inv.level_packages, inv.linked_packages, inv.graph_nodes, inv.graph_missing,
                inv.shared_waves);
    std::printf("codecs:");
    for (const auto& [k, v] : inv.codec_counts) std::printf(" %s=%d", k.c_str(), v);
    std::printf("; problems %d\n", inv.wave_problems);
    uint64_t encoded = 0, rawpcm = 0;
    double seconds = 0;
    std::map<std::string, int> layout;
    for (const AudioWaveInfo& w : inv.waves) {
        encoded += w.payload_bytes;
        rawpcm += uint64_t(std::max(0, w.raw_pcm_bytes));
        seconds += w.duration;
        layout[std::to_string(w.sample_rate) + " Hz " + std::to_string(w.channels) + " ch"]++;
    }
    std::printf("payload %llu B on disk, tagged RawPCMDataSize %llu B, duration %.2f s\n",
                (unsigned long long)encoded, (unsigned long long)rawpcm, seconds);
    std::printf("layouts:");
    for (const auto& [k, v] : layout) std::printf(" %s=%d", k.c_str(), v);
    std::printf("\n");
    int spoken = 0, subtitled = 0;
    for (const AudioWaveInfo& w : inv.waves) {
        if (!w.spoken_text.empty()) ++spoken;
        if (w.subtitle_count > 0) ++subtitled;
    }
    std::printf("dialogue fields: %d waves with SpokenText, %d with subtitle records\n",
                spoken, subtitled);
    std::printf("waves per package:\n");
    for (const auto& [k, v] : inv.waves_per_package) std::printf("  %-30s %4d\n", k.c_str(), v);
    std::printf("cues per package:\n");
    for (const auto& [k, v] : inv.cues_per_package) std::printf("  %-30s %4d\n", k.c_str(), v);
    std::printf("SoundClass use:");
    for (const auto& [k, v] : inv.sound_classes) std::printf(" %s=%d", k.c_str(), v);
    std::printf("\n");
    std::printf("cue node classes:\n");
    std::vector<std::pair<std::string, int>> nodes(inv.cue_node_classes.begin(),
                                                   inv.cue_node_classes.end());
    std::sort(nodes.begin(), nodes.end(),
              [](const auto& a, const auto& b) { return a.second > b.second; });
    for (const auto& [k, v] : nodes) std::printf("  %-34s %4d\n", k.c_str(), v);
    std::printf("categories (waves/cues):");
    for (const auto& [k, v] : inv.category_waves)
        std::printf(" %s=%d/%d", k.c_str(), v, inv.category_cues.count(k) ? inv.category_cues.at(k) : 0);
    std::printf("\n");
    int auto_amb = 0, cued_amb = 0;
    for (const AudioAmbientInfo& a : inv.ambients) {
        if (a.auto_play) ++auto_amb;
        if (!a.cue_path.empty()) ++cued_amb;
    }
    std::printf("ambient: %d auto-play, %d with a cue\n", auto_amb, cued_amb);
    for (const AudioAmbientInfo& a : inv.ambients) {
        if (a.cue_path.empty()) continue;
        std::printf("  %-42s %s  auto=%d playing=%d\n", a.path.c_str(), a.cue_path.c_str(),
                    a.auto_play ? 1 : 0, a.is_playing ? 1 : 0);
    }
    int plays = 0, music = 0, modes = 0;
    for (const AudioSeqOpInfo& s : inv.seq_ops) {
        if (s.cls == "SeqAct_PlaySound") ++plays;
        else if (s.cls == "SeqAct_PlayMusicTrack") ++music;
        else if (s.cls == "SeqAct_SetSoundMode") ++modes;
    }
    std::printf("Kismet: %d PlaySound, %d PlayMusicTrack, %d SetSoundMode\n", plays, music, modes);
    for (const AudioSeqOpInfo& s : inv.seq_ops) {
        if (s.cls == "SeqAct_SetSoundMode") {
            std::printf("  %-40s mode=%s\n", s.path.c_str(), s.sound_mode.c_str());
            continue;
        }
        std::printf("  %-40s %-34s -> %s\n", s.cls.c_str(), s.path.c_str(), s.cue_path.c_str());
    }
    if (!o.trace.empty()) {
        std::ifstream in(o.trace);
        int ps = 0, pm = 0, sm = 0, native = 0, comp = 0;
        std::string line;
        while (std::getline(in, line)) {
            if (line.find("activate Engine.SeqAct_PlaySound") != std::string::npos) ++ps;
            if (line.find("activate Engine.SeqAct_PlayMusicTrack") != std::string::npos) ++pm;
            if (line.find("activate Engine.SeqAct_SetSoundMode") != std::string::npos) ++sm;
            if (line.find("Engine.Actor.PlaySound") != std::string::npos) ++native;
            if (line.find("Engine.AudioComponent.Play") != std::string::npos) ++comp;
        }
        std::printf("trace %s: PlaySound activations %d, PlayMusicTrack activations %d, "
                    "SetSoundMode activations %d, PlaySound native lines %d, "
                    "AudioComponent.Play lines %d\n",
                    o.trace.c_str(), ps, pm, sm, native, comp);
    }
}

std::string choose_format(const Options& o, const AudioWaveInfo& w, std::string* note) {
    if (o.format == "ima" || o.format == "vorbis" || o.format == "pcm") return o.format;
    if (w.category == "music") {
        *note = "music uses Vorbis: minutes-long beds, CPU decode is cheaper than the bytes";
        return "vorbis";
    }
    if (w.category == "dialogue") {
        *note = "dialogue uses IMA ADPCM: low latency, 4:1, voice quality is enough";
        return "ima";
    }
    if (w.category == "ambience") {
        *note = "ambience uses IMA ADPCM: seamless loops, no codec frame latency";
        return "ima";
    }
    *note = "short SFX use IMA ADPCM: 4:1, cheap decode, no encoder delay";
    return "ima";
}

bool encode_vorbis(const Options& o, const Decoded& d, int rate, int channels,
                   const std::string& tmpdir, int seq, const std::string& path,
                   uint32_t* bytes_out, uint32_t* frames_out, std::string* error) {
    const std::string pcm = tmpdir + "/e" + std::to_string(seq) + ".pcm";
    const std::vector<uint8_t> le = audio_pcm16le(d.pcm.data(), d.pcm.size());
    if (!write_file(pcm, le.data(), le.size())) {
        *error = "cannot write PCM for Vorbis";
        return false;
    }
    std::ostringstream args;
    // FFmpeg's built-in Vorbis encoder accepts stereo only; mono waves are
    // encoded as dual mono so the size comparison stays honest.
    args << "-hide_banner -loglevel error -y -f s16le -ar " << rate << " -ac " << channels
         << " -i " << shell_quote(pcm)
         << " -ac 2 -c:a vorbis -strict -2 -qscale:a 4 -f ogg " << shell_quote(path);
    const bool ok = run_ffmpeg(o.ffmpeg, args.str());
    std::remove(pcm.c_str());
    if (!ok) {
        *error = "ffmpeg failed to encode Vorbis";
        return false;
    }
    std::vector<uint8_t> bytes;
    if (!read_file(path, &bytes) || bytes.empty()) {
        *error = "Vorbis output missing";
        return false;
    }
    *bytes_out = uint32_t(bytes.size());
    // Verify by decoding what was just written.
    const std::string back = tmpdir + "/v" + std::to_string(seq) + ".pcm";
    std::ostringstream dec;
    dec << "-hide_banner -loglevel error -y -i " << shell_quote(path)
        << " -f s16le -acodec pcm_s16le " << shell_quote(back);
    if (!run_ffmpeg(o.ffmpeg, dec.str())) {
        *error = "cannot decode the Vorbis output";
        return false;
    }
    std::vector<uint8_t> pcm2;
    read_file(back, &pcm2);
    std::remove(back.c_str());
    *frames_out = uint32_t(pcm2.size() / 4);  // the encoder wrote stereo
    if (*frames_out == 0) {
        *error = "Vorbis output decodes to zero frames";
        return false;
    }
    return true;
}

bool convert_wave(const Options& o, Package& pkg, const AudioWaveInfo& w, int index,
                  const Decoded& d, const std::string& tmpdir,
                  std::ofstream& manifest, std::map<std::string, uint64_t>* cat_bytes,
                  std::map<std::string, uint64_t>* cat_pcm, std::string* error) {
    std::string note;
    const std::string fmt = choose_format(o, w, &note);
    const std::string category = w.category.empty() ? "sfx" : w.category;
    const std::string rel = (o.shared_cues.empty() ? "files/w" : "files/shared_") +
                            std::to_string(index) + (fmt == "ima" ? ".ima" :
                                fmt == "pcm" ? ".pcm" : ".ogg");
    const std::string path = o.out + "/" + rel;
    uint32_t bytes = 0, frames = d.frames;
    if (fmt == "ima") {
        std::vector<uint8_t> enc;
        if (!ima_encode(d.pcm.data(), d.frames, w.channels, &enc)) {
            *error = "IMA encoder rejected the wave";
            return false;
        }
        if (!write_file(path, enc.data(), enc.size())) {
            *error = "cannot write " + path;
            return false;
        }
        bytes = uint32_t(enc.size());
        std::vector<int16_t> back;
        if (!ima_decode(enc.data(), enc.size(), w.channels, d.frames, &back) ||
            back.size() != d.pcm.size()) {
            *error = "IMA round trip failed";
            return false;
        }
        double sum = 0;
        for (int16_t s : back) sum += double(s) * double(s);
        const double rms = back.empty() ? 0 : std::sqrt(sum / double(back.size()));
        if (d.rms > 1 && rms < d.rms * 0.5) {
            *error = "IMA round trip lost more than half the RMS";
            return false;
        }
    } else if (fmt == "pcm") {
        const std::vector<uint8_t> enc = audio_pcm16le(d.pcm.data(), d.pcm.size());
        if (!write_file(path, enc.data(), enc.size())) {
            *error = "cannot write " + path;
            return false;
        }
        bytes = uint32_t(enc.size());
    } else {
        if (!encode_vorbis(o, d, w.sample_rate, w.channels, tmpdir, index, path, &bytes,
                           &frames, error))
            return false;
        if (frames + 2048 < d.frames || frames > d.frames + 4096) {
            *error = "Vorbis round trip frame count differs (" + std::to_string(frames) +
                     " vs " + std::to_string(d.frames) + ")";
            return false;
        }
    }
    (*cat_bytes)[category] += bytes;
    (*cat_pcm)[category] += d.bytes;
    AudioWaveInfo copy = w;
    copy.pcm_frames = d.frames;
    copy.pcm_bytes = d.bytes;
    const std::string line =
        audio_manifest_line(copy, fmt, category, rel, bytes);
    manifest << line;
    if (!o.quiet)
        std::printf("  %-34s %-6s %6u frames %8u B  rms %7.1f peak %5d clip %u  %s\n",
                    (w.package + "." + w.path).c_str(), fmt.c_str(), d.frames, bytes, d.rms,
                    int(d.peak), d.clipped, w.category.c_str());
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    // Standalone checks that do not need the packages:
    //   --wav-stats FILE   duration, RMS per second and peak of a mixed WAV
    //   --vorbis-check FILE decode one Vorbis file through the runtime mixer
    for (int i = 1; i + 1 < argc; ++i) {
        if (!std::strcmp(argv[i], "--wav-stats")) {
            AudioWavStats s;
            std::string why;
            if (!audio_wav_stats(argv[i + 1], &s, &why)) {
                std::fprintf(stderr, "%s\n", why.c_str());
                return 1;
            }
            std::printf("wav %s: %u frames, %d Hz, %d channels, %.3f s, rms %.4f, peak %.3f%s\n",
                        argv[i + 1], s.frames, s.rate, s.channels, s.seconds, s.rms, s.peak,
                        s.silent ? ", silent" : "");
            for (size_t k = 0; k < s.rms_per_second.size(); ++k)
                std::printf("  second %zu rms %.4f\n", k, s.rms_per_second[k]);
            return 0;
        }
        if (!std::strcmp(argv[i], "--vorbis-check")) {
            AudioMixer mixer;
            AudioAsset a;
            a.package = "check";
            a.object = "vorbis";
            a.codec = "vorbis";
            a.file = argv[i + 1];
            a.sample_rate = 44100;
            a.channels = 2;
            a.frames = 44100 * 5;
            a.loop_length = a.frames;
            mixer.add_asset(a);
            AudioPlan plan;
            AudioLeaf leaf;
            leaf.asset_key = a.key();
            plan.leaves.push_back(leaf);
            const uint32_t id = mixer.play(plan, "vorbis-check", "GameMusic", nullptr, 1.0f, 1.0f);
            if (!id) {
                std::fprintf(stderr, "vorbis: play failed\n");
                return 1;
            }
            double energy = 0;
            uint64_t frames = 0;
            for (int k = 0; k < 10; ++k) {
                mixer.tick(0.1f);
                for (int16_t v : mixer.block()) energy += double(v) * double(v);
                frames += mixer.block_frames();
            }
            const double rms = frames ? std::sqrt(energy / double(frames * 2)) / 32768.0 : 0.0;
            std::printf("vorbis %s: %llu frames mixed, rms %.4f\n", argv[i + 1],
                        static_cast<unsigned long long>(frames), rms);
            return rms > 0.0001 ? 0 : 1;
        }
    }
    Options o;
    bool explicit_out = false;
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        auto next = [&](const char* what) -> std::string {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "%s needs a value\n", what);
                std::exit(2);
            }
            return argv[++i];
        };
        if (!std::strcmp(a, "--packages")) o.packages = next(a);
        else if (!std::strcmp(a, "--level-prefix")) o.level_prefix = next(a);
        else if (!std::strcmp(a, "--locale")) o.locale = next(a);
        else if (!std::strcmp(a, "--out")) { o.out = next(a); explicit_out = true; }
        else if (!std::strcmp(a, "--shared-cues")) {
            o.shared_cues = next(a);
            if (o.shared_cues.empty()) {
                std::fprintf(stderr, "--shared-cues requires an audio trace\n");
                return 2;
            }
        }
        else if (!std::strcmp(a, "--ffmpeg")) o.ffmpeg = next(a);
        else if (!std::strcmp(a, "--trace")) o.trace = next(a);
        else if (!std::strcmp(a, "--format")) o.format = next(a);
        else if (!std::strcmp(a, "--wave")) o.waves.push_back(next(a));
        else if (!std::strcmp(a, "--compare-ima-dir")) o.compare_ima_dir = next(a);
        else if (!std::strcmp(a, "--limit")) o.limit = std::stoi(next(a));
        else if (!std::strcmp(a, "--list")) o.list_only = true;
        else if (!std::strcmp(a, "--decode")) o.decode = true;
        else if (!std::strcmp(a, "--convert")) o.convert = true;
        else if (!std::strcmp(a, "--quiet")) o.quiet = true;
        else {
            std::fprintf(stderr, "unknown option %s\n", a);
            return 2;
        }
    }
    if (!o.list_only && !o.decode && !o.convert) o.list_only = true;
    if (o.format != "auto" && o.format != "ima" && o.format != "pcm" && o.format != "vorbis") {
        std::fprintf(stderr, "--format must be auto, ima, pcm or vorbis\n");
        return 2;
    }

    if (o.locale.size() != 3 || o.locale.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ") != std::string::npos) {
        std::fprintf(stderr, "--locale requires a three-letter uppercase code such as FRA\n");
        return 2;
    }
    const bool shared = !o.shared_cues.empty();
    std::vector<std::string> level_packages, voice_packages;
    std::error_code ec;
    std::vector<std::string> all = {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI",
                                    "Kynapse", "AliceGame"};
    if (shared) {
        // AliceGame is already linked. Its effects are independent of the
        // level's localized voices and use a separate manifest and file prefix.
        if (!o.waves.empty() || o.limit || !o.compare_ima_dir.empty() ||
            (o.format != "auto" && o.format != "ima")) {
            std::fprintf(stderr, "--shared-cues requires complete cues and IMA output\n");
            return 2;
        }
        if (!o.list_only) {
            const bool exists = std::filesystem::exists(o.out, ec);
            if (!explicit_out || o.out.empty() || ec || (exists &&
                (!std::filesystem::is_directory(o.out, ec) || !std::filesystem::is_empty(o.out, ec)))) {
                std::fprintf(stderr, "--shared-cues requires a fresh --out directory\n");
                return 2;
            }
        }
        o.format = "ima";
        level_packages.push_back("AliceGame");
    } else {
        // Include the persistent level and its streamed packages in the inventory.
        for (const auto& e : std::filesystem::directory_iterator(o.packages, ec)) {
            if (!e.is_regular_file()) continue;
            const std::string name = e.path().filename().string();
            if (name.rfind(o.level_prefix, 0) != 0) continue;
            if (name.size() < 4 || name.substr(name.size() - 4) != ".upk") continue;
            const auto stem = name.substr(0, name.size() - 4);
            if (stem.find("_LOC_") == std::string::npos || ends_with(stem, "_LOC_INT"))
                level_packages.push_back(stem);
            else if (ends_with(stem, "_LOC_" + o.locale))
                voice_packages.push_back(stem);
        }
        if (o.locale != "INT" && voice_packages.empty()) {
            std::fprintf(stderr, "no %s packages for %s\n", o.locale.c_str(), o.level_prefix.c_str());
            return 2;
        }
        std::sort(level_packages.begin(), level_packages.end());
        std::sort(voice_packages.begin(), voice_packages.end());
        all.insert(all.end(), level_packages.begin(), level_packages.end());
        all.insert(all.end(), voice_packages.begin(), voice_packages.end());
    }

    Linker lk;
    for (const std::string& name : all) {
        std::string err;
        auto p = Package::load_file(o.packages + "/" + name + ".upk", &err);
        if (!p) {
            if (shared || o.locale != "INT") {
                std::fprintf(stderr, "%s: %s\n", name.c_str(), err.c_str());
                return 1;
            }
            // A set unpacked by an older run may lack a never-loaded sublevel;
            // report it and continue with the packages that exist.
            std::fprintf(stderr, "%s: %s (skipped)\n", name.c_str(), err.c_str());
            continue;
        }
        lk.add_package(std::move(p));
    }
    lk.link();
    InstanceStats st;
    instantiate_all(lk, &st);

    AudioInventory inv;
    std::string err;
    if (!audio_build_inventory(lk, level_packages, &inv, &err)) {
        std::fprintf(stderr, "audio inventory: %s\n", err.c_str());
        return 1;
    }
    inv.linked_packages = int(lk.packages().size());
    VoiceSources sources;
    if (!voice_packages.empty()) {
        AudioInventory voices;
        if (!audio_build_inventory(lk, voice_packages, &voices, &err)) {
            std::fprintf(stderr, "voice inventory: %s\n", err.c_str());
            return 1;
        }
        if (!bind_voices(o, voices, inv, sources)) return 1;
    }
    print_inventory(inv, o);
    std::set<size_t> selected;
    if (shared && !select_shared_cues(o.shared_cues, inv, selected)) return 1;
    const size_t wave_count = shared ? selected.size() : inv.waves.size();

    if (o.list_only) return 0;

    std::filesystem::create_directories(o.out + "/files");
    const std::string tmpdir = o.out + "/.tmp";
    std::filesystem::create_directories(tmpdir);
    std::ofstream manifest;
    if (o.convert) {
        manifest.open(o.out + "/audio-manifest.txt", std::ios::binary);
        if (!manifest) {
            std::fprintf(stderr, "cannot write %s/audio-manifest.txt\n", o.out.c_str());
            return 1;
        }
        manifest << audio_manifest_header();
    }
    if (!shared) {
        std::ofstream cues(o.out + "/audio-cues.txt", std::ios::binary);
        for (const AudioCueInfo& c : inv.cues) cues << audio_cue_tree(c, inv) << "\n";
    }
    if (!shared) {
        std::ofstream req(o.out + "/audio-requests.txt", std::ios::binary);
        req << "ambient actors with cues:\n";
        for (const AudioAmbientInfo& a : inv.ambients)
            if (!a.cue_path.empty())
                req << a.package << "." << a.path << "\t" << a.cue_path << "\tauto="
                    << (a.auto_play ? 1 : 0) << "\n";
        req << "kismet audio actions:\n";
        for (const AudioSeqOpInfo& s : inv.seq_ops)
            req << s.cls << "\t" << s.package << "." << s.path << "\t" << s.cue_path << "\n";
    }

    // Package lookup for payload reads.
    std::map<std::string, Package*> by_name;
    for (const auto& p : lk.packages()) by_name[p->name()] = p.get();

    std::map<std::string, uint64_t> cat_bytes, cat_pcm;
    std::vector<int> failed;
    uint32_t total_frames = 0;
    double total_rms = 0;
    double min_rms = 1e30, max_rms = 0;
    int peak_max = 0;
    uint64_t clipped_total = 0;
    int duration_mismatches = 0;
    int zero_rms = 0;
    int decoded = 0;
    std::printf("decoding %zu waves with %s\n", wave_count, o.ffmpeg.c_str());
    {
        const std::string version = shell_quote(o.ffmpeg) + " -version 2>/dev/null | head -1";
        std::fflush(stdout);
        std::system(version.c_str());
    }
    for (size_t i = 0; i < inv.waves.size(); ++i) {
        if (shared && !selected.count(i)) continue;
        if (o.limit > 0 && int(i) >= o.limit) break;
        AudioWaveInfo& w = inv.waves[i];
        auto source = sources.find(i);
        if (!o.waves.empty() && std::none_of(o.waves.begin(), o.waves.end(), [&](const std::string& name) {
            return w.package + "." + w.path == name || (source != sources.end() &&
                source->second.first + "." + source->second.second == name);
        })) continue;
        auto it = by_name.find(source == sources.end() ? w.package : source->second.first);
        if (it == by_name.end()) {
            w.problem = "package not linked";
            failed.push_back(int(i));
            continue;
        }
        Decoded d;
        std::string why;
        if (!decode_wave(o, *it->second, w, tmpdir, int(i), &d, &why)) {
            w.problem = why;
            failed.push_back(int(i));
            if (!o.quiet) std::printf("  FAIL %s.%s: %s\n", w.package.c_str(), w.path.c_str(),
                                      why.c_str());
            continue;
        }
        if (!o.compare_ima_dir.empty()) {
            const std::string stem = "/files/w" + std::to_string(i);
            std::vector<uint8_t> existing, regenerated;
            std::vector<int16_t> back;
            if (!read_file(o.compare_ima_dir + stem + ".ima", &existing) ||
                !ima_decode(existing.data(), existing.size(), w.channels, d.frames, &back) ||
                !ima_encode(d.pcm.data(), d.frames, w.channels, &regenerated)) {
                std::fprintf(stderr, "source comparison failed for %s.%s\n", w.package.c_str(), w.path.c_str());
                failed.push_back(int(i)); continue;
            }
            const auto measured = measure(back, w.channels, w.sample_rate);
            std::printf("source_compare name=%s.%s index=%zu source_rms=%.9g source_peak=%d ima_rms=%.9g ima_peak=%d encoded_identical=%d\n",
                w.package.c_str(), w.path.c_str(), i, d.rms, d.peak, measured.rms, measured.peak, int(existing == regenerated));
            if (!audio_write_wav_samples(o.out + stem + "-source.wav", d.pcm.data(), d.frames, w.sample_rate, w.channels) ||
                !audio_write_wav_samples(o.out + stem + "-ima.wav", back.data(), d.frames, w.sample_rate, w.channels)) {
                std::fprintf(stderr, "cannot write comparison WAVs for %s.%s\n", w.package.c_str(), w.path.c_str());
                failed.push_back(int(i));
            }
        }
        w.decoded = true;
        w.pcm_frames = d.frames;
        w.pcm_bytes = d.bytes;
        w.rms = d.rms;
        w.peak = d.peak;
        w.clipped = d.clipped;
        ++decoded;
        total_frames += d.frames;
        total_rms += d.rms;
        min_rms = std::min(min_rms, d.rms);
        max_rms = std::max(max_rms, d.rms);
        peak_max = std::max(peak_max, int(d.peak));
        clipped_total += d.clipped;
        if (d.rms <= 0.5) ++zero_rms;
        // Both decoders emit complete codec frames, including padding.
        if (w.sample_rate > 0 && w.duration > 0) {
            const double expect = double(w.duration) * double(w.sample_rate);
            if (std::fabs(double(d.frames) - expect) > 2048) {
                ++duration_mismatches;
                std::printf("  duration mismatch %s.%s: %u frames, tagged %.1f s = %.0f\n",
                            w.package.c_str(), w.path.c_str(), d.frames, double(w.duration),
                            expect);
            }
        }
        if (!o.quiet && !o.convert)
            std::printf("  %-34s %6u frames %7.3f s  rms %7.1f peak %5d clip %u\n",
                        (w.package + "." + w.path).c_str(), d.frames,
                        w.sample_rate > 0 ? double(d.frames) / double(w.sample_rate) : 0.0,
                        d.rms, int(d.peak), d.clipped);
        if (o.convert) {
            std::string err2;
            if (!convert_wave(o, *it->second, w, int(i), d, tmpdir, manifest, &cat_bytes,
                              &cat_pcm, &err2)) {
                w.problem = err2;
                failed.push_back(int(i));
                if (!o.quiet) std::printf("  CONVERT FAIL %s.%s: %s\n", w.package.c_str(),
                                          w.path.c_str(), err2.c_str());
            }
        }
    }
    if (manifest.is_open()) manifest.close();

    std::printf("decoded %d / %zu waves, %u PCM frames, mean RMS %.1f (min %.1f max %.1f), "
                "peak %d, clipped samples %llu, silent waves %d, duration mismatches %d, "
                "failures %zu\n",
                decoded, wave_count, total_frames, decoded ? total_rms / decoded : 0.0,
                decoded ? min_rms : 0.0, max_rms, peak_max,
                (unsigned long long)clipped_total, zero_rms, duration_mismatches, failed.size());
    if (!failed.empty()) {
        std::printf("failed waves:\n");
        size_t shown = 0;
        for (int i : failed) {
            if (shown++ >= 40) break;
            std::printf("  %s.%s: %s\n", inv.waves[size_t(i)].package.c_str(),
                        inv.waves[size_t(i)].path.c_str(), inv.waves[size_t(i)].problem.c_str());
        }
        if (failed.size() > 40) std::printf("  ... %zu more\n", failed.size() - 40);
    }
    if (o.convert) {
        std::printf("category totals (chosen format):\n");
        for (const auto& [cat, bytes] : cat_bytes) {
            const auto pcm = cat_pcm.find(cat);
            std::printf("  %-9s %10llu B encoded, %10llu B PCM (%5.1f%%)\n", cat.c_str(),
                        (unsigned long long)bytes,
                        (unsigned long long)(pcm == cat_pcm.end() ? 0 : pcm->second),
                        pcm != cat_pcm.end() && pcm->second
                            ? 100.0 * double(bytes) / double(pcm->second)
                            : 0.0);
        }
    }
    // Remove only the tool's own temporary files, never a directory tree.
    for (const auto& e : std::filesystem::directory_iterator(tmpdir, ec))
        if (e.is_regular_file()) std::filesystem::remove(e.path(), ec);
    std::filesystem::remove(tmpdir, ec);
    if (shared && (size_t(decoded) != wave_count || (o.convert && !manifest))) return 3;
    return failed.empty() && (o.waves.empty() || decoded > 0) ? 0 : 3;
}
