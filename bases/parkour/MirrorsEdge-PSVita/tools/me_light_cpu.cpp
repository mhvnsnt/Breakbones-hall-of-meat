// Build with -O3 -ffp-contract=off -std=c++17 -Isrc. Define ME_LIGHT_BASE
// when compiling this file against d963ad136 without the input cache.
// Link with the host libamr_core and its compression libraries.
// CPU work only. The arrays live in host RAM, with no GPU calls or waits.
#include "vita/added_light.h"
#include <chrono>
#include <cstdio>
#include <vector>

using namespace amr::vita;
namespace {
volatile float sink;
template<class F>
void measure(const char* label, int n, F work) {
    double times[9];
    for (double& elapsed : times) {
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < n; ++i) sink = work(i);
        elapsed = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / n;
    }
    std::sort(times, times + 9);
    std::printf("%s %.1f ns\n", label, times[4]);
}
#if defined(__GNUC__)
__attribute__((noinline))
#endif
float sample(const PostLut::SceneSample& frame) { return frame.luminance(.875f); }
}

int main() {
    std::vector<uint32_t> scene(960 * 544 + 16), light(kLightWidth * kLightHeight);
    uint32_t seed = 23;
    for (auto* image : {&scene, &light})
        for (auto& pixel : *image) pixel = seed = seed * 1664525u + 1013904223u;
    PostLut::SceneSample frame{scene.data(), 960, 544};
    auto meter = [&](int i) {
        frame.pixels = scene.data() + (i & 15);
        return sample(frame);
    };
    measure("plain", 10000, meter);
    frame.light = light.data();
    frame.light_width = kLightWidth;
    frame.light_height = kLightHeight;
    frame.light_moved = true;
    measure("haze + bloom", 10000, meter);
    frame.light_width = GlowTerms::width;
    frame.light_height = GlowTerms::height;
    measure("bloom", 10000, meter);
    PostLut lut;
    for (unsigned i = 0; i < lut.size; ++i) lut.data[i].fill(PostLut::half(float(i) / lut.size));
    std::array<PostLut::Row, PostLut::direct_size> rows;
    measure("post direct update", 1000, [&](int i) {
        lut.direct(rows.data());
        return float(rows[i % rows.size()][0]);
    });
    LightTable table;
    std::vector<uint32_t> direct(LightTable::direct_bytes / 4);
    measure("light direct update", 200, [&](int i) {
        table.build_direct(lut, direct.data());
        return float(direct[i]);
    });
    amr::MePost post;
    for (auto& row : post.slope) std::fill_n(row, 3, 1.f);
    post.low = .95f;
    post.high = 1.f;
    lut.room = kGlareRoom;
    lut.build_me(post, 2.f);
#ifndef ME_LIGHT_BASE
    PostLut::Levels levels;
#endif
    measure("transition including both tables", 100, [&](int i) {
        post.slope[0][0] = .75f + .003f * (i % 31);
#ifdef ME_LIGHT_BASE
        lut.rebuild_me(post, 2.f);
#else
        lut.rebuild_me(post, 2.f, &levels);
#endif
        lut.direct(rows.data());
        table.build_direct(lut, direct.data());
        return float(direct[i] ^ rows[i][0]);
    });
}
