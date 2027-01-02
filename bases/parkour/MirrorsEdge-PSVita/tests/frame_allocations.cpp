// Host-only. Count the calls made inside warmed, synchronous frame operations.
// Use a separate executable so the replacement allocator cannot affect other tests.
#include "core/object_path_match.h"
#include "core/audio_runtime.h"
#include "vita/me_sp01_vita.h"
#include "vita/skin_workers.h"
#include "../tools/me_host_audio.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <new>

namespace {
std::atomic<unsigned> calls{0};
}
void* operator new(size_t size) {
    ++calls;
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](size_t size) { return ::operator new(size); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }
void operator delete[](void* p, size_t) noexcept { std::free(p); }

int main() {
    using namespace amr;
    using namespace amr::vita;
    Object chain[65];
    for (size_t i = 0; i < std::size(chain); ++i) {
        chain[i].outer = i ? &chain[i - 1] : nullptr;
        chain[i].name = names().make("LongClassNameForPathComparison");
    }
    const auto path = chain[63].path();
    const auto paths = calls.load();
    if (!object_path_equals(&chain[63], path) || object_path_equals(&chain[63], "wrong") ||
        calls.load() != paths) return 4;
    chain[1].name = names().make("Part", 2);
    if (!object_path_equals(&chain[1], chain[1].path()) || !object_path_equals(&chain[64], chain[64].path()))
        return 5;
    // A back edge is skipped, a second visit from a sibling is required.
    AudioCueInfo cue;
    cue.first_node = 0;
    cue.nodes.resize(3);
    cue.nodes[0].cls = cue.nodes[1].cls = "SoundNodeMixer";
    cue.nodes[0].children = {1, 1};
    cue.nodes[1].children = {0, 2};
    cue.nodes[2].cls = "SoundNodeWave";
    cue.nodes[2].wave_package = "P";
    cue.nodes[2].wave_object = "a";
    unsigned visits = 0;
    const AudioAssetLookup lookup = [&](const std::string&, const std::string&) -> const AudioAsset* {
        ++visits;
        return nullptr;
    };
    AudioPlan plan;
    AudioRandom rng(1);
    const auto graphs = calls.load();
    for (int i = 0; i < 120; ++i)
        if (!audio_plan_build(cue, lookup, &rng, nullptr, &plan, nullptr)) return 6;
    const auto audio = calls.load() - graphs;
    std::printf("graph=%u visits=%u\n", audio, visits);
    if (visits != 240) return 7;
    cue.nodes.resize(65);
    cue.nodes[64] = cue.nodes[1];
    cue.nodes[64].children = {64, 2};
    cue.nodes[0].children = {64, 64};
    if (!audio_plan_build(cue, lookup, &rng, nullptr, &plan, nullptr) || visits != 242) return 8;
    AliceMesh mesh;
    mesh.bones.resize(64);
    std::vector<BoneXform> pose(64);
    std::vector<Mat4> palette;
    palette.reserve(65);
    for (size_t i = 0; i < pose.size(); ++i) {
        mesh.bones[i].parent = int16_t(int(i) - 1);
        pose[i].pos.x = 1;
    }
    const auto before = calls.load();
    for (int i = 0; i < 120; ++i) {
        alice_skin_palette(mesh, pose, Mat4{}, &palette);
        if (palette.size() != 64 || palette.back().m[12] != 64) return 2;
    }
    const auto palettes = calls.load() - before;
    // The fallback and a shortened pose must retain default transforms.
    mesh.bones.emplace_back();
    alice_skin_palette(mesh, pose, Mat4{}, &palette);
    if (palette.size() != 65 || palette[63].m[12] != 64 || palette.back().m[12] != 0) return 3;
    SkinWorkers workers(2);
    unsigned jobs = 0;
    const std::function<void()> beside = [&] { ++jobs; };
    Sp01SkinBatch{nullptr, 0}.run(workers, &beside);
    const auto start = calls.load();
    for (int i = 0; i < 120; ++i) Sp01SkinBatch{nullptr, 0}.run(workers, &beside);
    const auto batches = calls.load() - start;
    std::printf("palette=%u batch=%u jobs=%u\n", palettes, batches, jobs);
    return audio || palettes || batches || jobs != 121;
}
