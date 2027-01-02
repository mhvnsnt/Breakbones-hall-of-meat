// Run both builds with the same banks. Compare stdout as binary, or pass
// --time first for twelve iterations per workload (no I/O in timed loops).
#include "core/audio_data.h"
#include "vita/me_hud_gxm.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string_view>

using namespace amr;
using namespace amr::vita;

namespace {
void require(bool ok) {
    if (!ok) std::abort();
}
void emit(const void* p, size_t n) {
    if (n) require(std::fwrite(p, 1, n, stdout) == n);
}
template<class F> void measure(const char* name, F run) {
    run();
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 12; ++i) run();
    const auto elapsed = std::chrono::steady_clock::now() - start;
    std::printf("%s %.3f\n", name, std::chrono::duration<double, std::micro>(elapsed).count() / 12);
}
}  // namespace

int main(int argc, char** argv) {
    const bool time = argc > 1 && std::string_view(argv[1]) == "--time";
    std::mt19937 rng(801);
    std::vector<int16_t> pcm;
    std::vector<uint8_t> data;
    size_t samples = 0, waves = 0, vertices = 0;
    bool seen[3]{};
    for (int arg = time ? 2 : 1; arg < argc; ++arg) {
        std::string error;
        auto bank = AudioBank::open(argv[arg], error);
        require(bool(bank));
        for (size_t i = 0; i < bank->size(); ++i) {
            AudioAsset a;
            require(bank->find(bank->wave_key(i), &a));
            if (time && (seen[a.channels] || a.frames < 8192)) continue;
            require(bank->read(a, data));
            if (time) {
                seen[a.channels] = true;
                const size_t stride = data.size() / a.channels;
                std::vector<uint8_t> blocks(260 * 16 * a.channels);
                for (int c = 0; c < a.channels; ++c)
                    std::copy_n(data.data() + stride * c, 260 * 16, blocks.data() + 260 * 16 * c);
                measure(a.channels == 1 ? "mono" : "stereo", [&] {
                    for (int j = 0; j < 32; ++j)
                        require(ima_decode(blocks.data(), blocks.size(), a.channels, 8192, &pcm));
                });
            } else {
                const size_t frames = a.head ? AudioBank::kChunkBlocks * 512 : a.frames;
                require(ima_decode(data.data(), data.size(), a.channels, frames, &pcm));
                emit(pcm.data(), pcm.size() * 2);
                samples += pcm.size();
                ++waves;
            }
        }
    }
    if (!time) {
        for (int channels = 1; channels <= 8; ++channels) {
            for (size_t frames = 0; frames <= 1025; ++frames) {
                data.resize(ima_encoded_size(frames, channels));
                for (auto& v : data) v = uint8_t(rng());
                if (frames == 512) std::fill(data.begin(), data.end(), 0);
                for (size_t i = 0; i < data.size(); i += 260) {
                    data[i + 2] = uint8_t(frames % 89);
                    if (frames == 511 || frames == 513) {
                        data[i + 2] = 88;
                        std::fill_n(data.data() + i + 4, 256, frames == 511 ? 0xff : 0x77);
                    }
                }
                require(ima_decode(data.data(), data.size(), channels, frames, &pcm));
                emit(pcm.data(), pcm.size() * 2);
                samples += pcm.size();
                if (!frames) continue;
                require(!ima_decode(data.data(), data.size() - 1, channels, frames, &pcm));
                data[2] = 89;
                require(!ima_decode(data.data(), data.size(), channels, frames, &pcm));
            }
        }
    }
    MeHudGxm hud;
    require(hud.init());
    std::vector<MeHudSprite> sprites;
    for (int mode = 0; mode < (time ? 2 : 6); ++mode) {
        sprites.assign(mode == 5 ? 0 : MeHudGxm::max_quads, {});
        for (size_t i = 0; i < sprites.size(); ++i) {
            auto& s = sprites[i];
            s.x = float(rng() % 940);
            s.y = float(rng() % 520);
            s.w = 18;
            s.h = 22;
            s.u0 = float(rng() % 960) / 1024;
            s.v0 = float(rng() % 960) / 1024;
            s.u1 = s.u0 + .03125f;
            s.v1 = s.v0 + .046875f;
            s.texture_id = uint16_t(i / 128);
            if (mode == 1) s.rotation_deg = float(int(rng() % 360) - 180);
            if (mode == 2) {
                s.x -= 10;
                s.y -= 12;
                s.w = 70;
                s.h = 84;
                s.rotation_deg = 57;
            }
            if (mode == 3) {
                if (i % 3 == 0) s.u0 = NAN;
                if (i % 3 == 1) s.v1 = INFINITY;
                if (i % 3 == 2) s.rotation_deg = INFINITY;
            }
            if (mode == 4) s.rgba = 0;
        }
        auto draw = [&] { require(hud.update_textured(sprites.data(), sprites.size())); };
        if (time) {
            measure(mode ? "rotated" : "plain", draw);
            continue;
        }
        draw();
        size_t count = 0;
        for (size_t i = 0; i < hud.batch_count(); ++i) {
            const auto& b = hud.batch(i);
            emit(&b.first_quad, sizeof b.first_quad);
            emit(&b.quads, sizeof b.quads);
            emit(&b.rgba, sizeof b.rgba);
            emit(b.tint.data(), sizeof b.tint);
            emit(&b.texture_id, sizeof b.texture_id);
            count += 4 * b.quads;
        }
        emit(&count, sizeof count);
        emit(hud.vertices(), count * sizeof(SceneVertex));
        vertices += count;
    }
    if (!time) std::fprintf(stderr, "%zu bank waves, %zu PCM samples, %zu vertices\n", waves, samples, vertices);
}
