#include "test.h"
#include "vita/gpu_pipeline.h"
#include "vita/post_slots.h"
#include "vita/scene_lod_stream.h"
using namespace amr::vita;

TEST(gpu_pipeline_retire_before_reuse) {
    PipelineSerial f;
    CHECK_EQ(f.acquire(1), 0u);
    f.submit(1);
    CHECK_EQ(f.acquire(2), 0u);
    f.submit(2);
    CHECK_EQ(f.acquire(3), 1u);
    CHECK(!f.writable(1));
    f.complete(1);
    CHECK_EQ(f.acquire(3), 0u);
    CHECK(f.writable(1));
    CHECK(!f.writable(2));
    f.submit(3);
    CHECK_EQ(f.acquire(4), 2u);
    f.complete(3); // destructive drain
    CHECK(f.writable(3));
    CHECK_EQ(f.acquire(4), 0u);
}

TEST(gpu_pipeline_exposure_and_repeated_bindings) {
    PipelineSerial f;
    PostSlots lut;
    unsigned current = lut.bind(0, true), previous = current;
    for (unsigned i = 1; i < 128; ++i) {
        const auto due = f.acquire(i);
        if (due) f.complete(due);
        CHECK_EQ(f.sample(i), i > 2 ? i - 2 : 0u);
        CHECK(f.writable(f.sample(i)));
        const bool update = i % 5 == 0;
        const auto next = lut.bind(i, update);
        if (update) CHECK(next != current && next != previous);
        else CHECK_EQ(next, current);
        previous = current;
        current = next;
        f.submit(i);
    }
}

TEST(gpu_pipeline_lod_and_texture_hazards) {
    PipelinePages p;
    CHECK_EQ(p.bytes(), size_t(0));
    p.reset(4096);
    p.read(252, 6);
    CHECK(p.collision(255, 2));
    CHECK(p.collision(257, 1));
    CHECK(!p.collision(512, 10));
    CHECK(p.collision(4095, 2));
    p.reset(4096);
    CHECK(!p.collision(252, 6));
    CHECK(!PipelineSerial::evictable(5, 6, 4, true));
    CHECK(PipelineSerial::evictable(5, 6, 5, true));
    CHECK(!PipelineSerial::evictable(6, 6, 5, true));
    CHECK(PipelineSerial::evictable(5, 6, 4, false));
    CHECK_EQ(PipelineSerial::banks(false), 1u);
    CHECK_EQ(PipelineSerial::banks(true), 2u);
}

TEST(gpu_pipeline_lod_collision_before_copy_and_overflow) {
    PipelinePages pages;
    SceneLodStream::Writes writes;
    std::vector<uint8_t> to(SceneLodStream::kFrameBytes + 1), from(to.size(), 7);
    pages.reset(to.size());
    pages.read(0, 100);
    int fences = 0;
    const auto retire = [&] {
        CHECK_EQ(to[0], 0);
        if (writes.overlaps([&](void* ptr, size_t count) {
            return pages.collision(static_cast<uint8_t*>(ptr) - to.data(), count);
        })) ++fences;
    };
    writes.begin(retire);
    writes.copy(to.data() + 512, from.data(), 16);
    writes.finish();
    CHECK_EQ(fences, 0);
    CHECK_EQ(to[512], 7);
    writes.begin(retire);
    writes.copy(to.data(), from.data(), 16);
    writes.finish();
    CHECK_EQ(fences, 1);
    CHECK_EQ(to[0], 7);
    to[0] = 0;
    writes.begin(retire);
    writes.copy(to.data(), from.data(), to.size());
    writes.finish();
    CHECK_EQ(fences, 2);
    CHECK(to == from);
}

TEST(gpu_pipeline_retired_sample_owns_tint_and_gain) {
    uint32_t pixels[2][32*18]{};
    PipelineSample samples[2];
    PipelineSerial f;
    float tint[3] = {1, 1, 1};
    for (unsigned next = 1; next <= 60; ++next) {
        const auto bank = (next - 1) & 1;
        if (auto old = f.acquire(next)) {
            CHECK_EQ(f.sample(next), 0u);
            f.complete(old);
        }
        if (next > 2) {
            CHECK_EQ(f.sample(next), next - 2);
            CHECK_EQ(samples[bank].exposure, float(next - 2));
            CHECK_EQ(samples[bank].view.tint[0], float(next - 2) / 64);
            CHECK_EQ(*static_cast<const uint32_t*>(samples[bank].view.pixels), next - 2);
        }
        tint[0] = float(next) / 64;
        pixels[bank][0] = next;
        PostLut::SceneSample view{pixels[bank], 32, 18};
        view.tint = tint;
        samples[bank].save(view, float(next));
        f.submit(next);
    }
}

TEST(gpu_pipeline_off_exposure_bit_identical) {
    amr::MePost post;
    for (auto& row : post.slope) std::fill_n(row, 3, 1.f);
    post.low = .5f;
    post.high = 1.5f;
    post.speed_up = 8;
    post.speed_down = 6;
    PostLut original, off;
    float a, b, u, v;
    original.build_me(post, 2.2f, a, u);
    off.build_me(post, 2.2f, b, v);
    uint32_t pixels[32*18];
    for (unsigned i = 1; i < 80; ++i) {
        std::fill_n(pixels, 32*18, 0xff000000u | ((i*17u % 255) * 0x10101u));
        PostLut::SceneSample sample{pixels, 32, 18};
        const uint64_t now = i * 33333;
        // g25 stepped the camera with the gain of the immediately previous frame.
        original.camera.adapt(i == 1 ? 0.f : 33333 * 1.e-6f, i == 1 ? .25f : sample.luminance(a));
        original.rebuild_me(original.camera.settings(), 2.2f);
        a = original.camera.exposure() / original.peak;
        u = std::pow(a, 1.f / 2.2f);
        off.adapt_me(now, 2.2f, b, v, sample, nullptr, b);
        CHECK(!std::memcmp(&a, &b, sizeof a));
        CHECK(!std::memcmp(&u, &v, sizeof u));
        CHECK(original.data == off.data);
    }
}
