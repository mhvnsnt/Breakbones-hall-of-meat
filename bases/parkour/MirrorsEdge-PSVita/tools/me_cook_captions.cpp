// me_cook_captions <voices> <game root> <language> <output>
// me_cook_captions --compare <left audio.vst> <right audio.vst>
//
// The captions of a language, from its texts, for the bank of voices <voices> (audio.vap and audio.vst). Two uses:
// Czech, Hungarian and Portuguese have no voices, the PC writes their lines under the English ones; and a string
// of a package keeps only Latin letters in our reader, so the lines of Polish and Russian come from here too.
// The PC does the same: a SoundNodeWave takes Subtitles from <package>.<language>, section "<wave> SoundNodeWave".
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <stdexcept>

#include "core/audio_data.h"
#include "core/config.h"

using namespace amr;
namespace fs = std::filesystem;

namespace {
// Text="..." and Time=... of one entry. False: no caption.
bool read_line(const ConfigKey& key, AudioSubtitle& out) {
    out = {};
    if (key.key.compare(0, 10, "Subtitles[") != 0 || !key.read_float(&out.time, "Time")) return false;
    auto at = key.value.find("Text=\"");
    if (at == std::string::npos) return false;
    for (at += 6; at < key.value.size() && key.value[at] != '"'; ++at) {
        const bool escape = key.value[at] == '\\' && at + 1 < key.value.size();
        const char c = key.value[at += escape];
        out.text += escape && c == 'n' ? '\n' : c;
    }
    return at < key.value.size() && std::isfinite(out.time) && out.time >= 0.f;
}

// audio_write_captions takes the letters of a package, one byte each. Ours are UTF-8 already.
using Lines = std::vector<AudioSubtitle>;

int compare(const std::string& left, const std::string& right) {
    AudioCaptions a, b;
    if (!a.load(left) || !b.load(right)) throw std::runtime_error("cannot read the captions");
    int same = 0, differ = 0, only_left = 0, only_right = 0;
    for (uint32_t i = 0; i < a.size(); ++i) {
        const auto x = a.at(i), y = b.find(x.key());
        if (!y) {
            ++only_left;
            if (x.count()) std::printf("only left: %.*s\n", int(x.key().size()), x.key().data());
            continue;
        }
        bool good = x.count() == y.count() && x.flags() == y.flags();
        for (uint32_t n = 0; good && n < x.count(); ++n) good = x.time(n) == y.time(n) && x.text(n) == y.text(n);
        ++(good ? same : differ);
        if (!good) std::printf("differ: %.*s counts %u %u flags %u %u\n", int(x.key().size()), x.key().data(), x.count(),
                               y.count(), x.flags(), y.flags());
        for (uint32_t n = 0; !good && n < std::max(x.count(), y.count()); ++n) {
            const auto l = n < x.count() ? x.text(n) : std::string_view(), r = n < y.count() ? y.text(n) : std::string_view();
            std::printf("  left:  %.*s\n  right: %.*s\n", int(l.size()), l.data(), int(r.size()), r.data());
        }
    }
    for (uint32_t i = 0; i < b.size(); ++i)
        if (!a.find(b.at(i).key())) {
            ++only_right;
            if (b.at(i).count()) std::printf("only right: %.*s\n", int(b.at(i).key().size()), b.at(i).key().data());
        }
    std::printf("same=%d differ=%d only_left=%d only_right=%d\n", same, differ, only_left, only_right);
    return differ || only_left || only_right;
}
}  // namespace

int main(int argc, char** argv) try {
    if (argc == 4 && std::string(argv[1]) == "--compare") return compare(argv[2], argv[3]);
    if (argc != 5) return std::fprintf(stderr, "usage: me_cook_captions <voices> <game root> <language> <output>\n"), 2;
    const fs::path voices = argv[1], output = argv[4];
    const std::string language = argv[3];
    ConfigDb texts;
    std::string error;
    if (!load_pc_config(argv[2], language, &texts, &error)) throw std::runtime_error(error);
    AudioCaptions from;
    if (!from.load((voices / "audio.vst").string())) throw std::runtime_error("no captions in " + voices.string());
    const auto bank = AudioBank::open((voices / "audio.vap").string(), error);
    if (!bank) throw std::runtime_error(error);

    std::map<std::string, AudioWaveInfo> waves;
    const auto wave = [&](std::string_view key) -> AudioWaveInfo& {
        auto& w = waves[std::string(key)];
        const auto bar = key.find('|');
        w.package = key.substr(0, bar);
        w.path = key.substr(bar + 1);
        return w;
    };
    for (size_t i = 0; i < bank->size(); ++i) wave(bank->wave_key(i));
    for (uint32_t i = 0; i < from.size(); ++i) {
        const auto track = from.at(i);
        auto& w = wave(track.key());
        w.suppress_subtitles = track.flags() & AudioCaptions::Suppress;
        w.manual_wrap = track.flags() & AudioCaptions::ManualWrap;
        w.single_line = track.flags() & AudioCaptions::SingleLine;
        w.mature = track.flags() & AudioCaptions::Mature;
        for (uint32_t n = 0; n < track.count(); ++n)
            w.subtitles.push_back({std::string(track.text(n)), track.time(n)});
    }
    int taken = 0, kept = 0;
    std::vector<AudioWaveInfo> all;
    for (auto& [key, w] : waves) {
        // The file has the name of the package that the wave was made in: the first name of its path.
        const auto dot = w.path.find('.');
        const auto* section = dot == std::string::npos
            ? nullptr : texts.section(w.path.substr(0, dot), w.path.substr(w.path.find_last_of('.') + 1) + " SoundNodeWave");
        Lines lines;
        AudioSubtitle line;
        if (section)
            for (const auto& entry : section->keys)
                if (read_line(entry, line)) lines.push_back(line);
        if (!lines.empty()) w.subtitles = std::move(lines), ++taken;
        else kept += !w.subtitles.empty();
        all.push_back(std::move(w));
    }
    fs::create_directories(output);
    const auto path = (output / "audio.vst").string();
    AudioCaptions check;
    if (!audio_write_captions(path, language, all, true) || !check.load(path) || check.language() != language)
        throw std::runtime_error("cannot write " + path);
    std::printf("%s waves=%zu from_texts=%d kept=%d bytes=%zu\n", language.c_str(), all.size(), taken, kept, check.bytes());
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "me_cook_captions: %s\n", e.what());
    return 1;
}
