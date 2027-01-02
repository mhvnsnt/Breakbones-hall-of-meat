// c++ -std=c++17 -Isrc tests/render/surfaces.cpp -o /tmp/surfaces && /tmp/surfaces
#include "vita/render_surfaces.h"
#include "vita/scene_draw_order.h"
#include <cassert>
#include <cstdlib>
#include <new>

using namespace amr::vita;

// Count temporary sort buffers independently of draw-list growth.
static size_t heap_calls;
void* operator new(size_t bytes) {
    ++heap_calls;
    if (void* p = std::malloc(bytes ? bytes : 1)) return p;
    throw std::bad_alloc();
}
// libstdc++ stable_sort uses the nothrow overload and ordinary sized delete.
// Both allocation paths must use the same allocator under ASan.
void* operator new(size_t bytes, const std::nothrow_t&) noexcept {
    ++heap_calls;
    return std::malloc(bytes ? bytes : 1);
}
void operator delete(void* p, const std::nothrow_t&) noexcept { std::free(p); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }

int main() {
    QualificationOrder qualification;
    qualification.prepare(5);
    const auto before_rank = heap_calls;
    qualification.select(100, [](size_t, float&) { return false; });
    for (auto keep : qualification.keep) assert(!keep);
    qualification.select(50, [](size_t i, float& distance) {
        distance = i == 4 ? 1.f : 2.f;
        return i != 0;
    });
    assert(heap_calls == before_rank);
    assert((qualification.keep == std::vector<unsigned char>{0,1,0,0,1}));
    qualification.select(100, [](size_t, float&) { return true; });
    for (auto keep : qualification.keep) assert(keep);

    // The world emits draws in file order, then wearers in increasing order.
    // Depth ties must still pick the last submitted surface.
    std::vector<SceneDrawOrder> world;
    for (uint32_t i = 0; i < 4096; ++i) {
        const uint64_t key = (i * 193u % 37u) << 4;
        if (i % 5) world.push_back({key, i, -1});
        else for (int wearer = 7; wearer <= 10; ++wearer) world.push_back({key, i, wearer});
    }
    std::vector<SceneBlendOrder> glass;
    for (const auto& d : world) glass.push_back({d.key ? float(d.key) : INFINITY, d.index, d.mover});
    auto expected_glass = glass;
    std::stable_sort(expected_glass.begin(), expected_glass.end(), [](auto a, auto b) { return a.distance > b.distance; });
    auto expected = world;
    std::stable_sort(expected.begin(), expected.end(), [](auto a, auto b) { return a.key < b.key; });
    const auto before_sort = heap_calls;
    sort_world_draws(glass);
    sort_world_draws(world);
    assert(heap_calls == before_sort);
    for (size_t i = 0; i < world.size(); ++i) {
        assert(world[i].key == expected[i].key);
        assert(world[i].index == expected[i].index);
        assert(world[i].mover == expected[i].mover);
        assert(glass[i].distance == expected_glass[i].distance);
        assert(glass[i].index == expected_glass[i].index);
        assert(glass[i].mover == expected_glass[i].mover);
    }

    // A skipped frame, a delayed fence and failure to acquire a spare must all be safe.
    DistortionBanks banks;
    unsigned completed = 0, waits = 0;
    const auto before_banks = heap_calls;
    banks.spare = true;
    const auto acquire = [&](unsigned serial) {
        return banks.acquire(serial, completed, [&](unsigned reader) { ++waits; completed = reader; });
    };
    assert(acquire(1) == 0);
    assert(acquire(2) == 1 && !waits);
    assert(acquire(3) == 0 && waits == 1 && completed == 1);
    completed = 3;
    assert(acquire(6) == 0 && waits == 1);
    banks = {};
    banks.spare = false;
    assert(acquire(7) == 0);
    assert(acquire(8) == 0 && completed == 7);
    assert(acquire(9) == 0 && completed == 8);

    // At most two frames in flight. A frame without refraction must not
    // create a dependency on a bank that it never sampled.
    for (bool spare : {false, true}) {
        waits = completed = 0;
        banks = {};
        banks.spare = spare;
        unsigned last_read[2]{};
        for (unsigned frame = 1; frame <= 1000; ++frame) {
            if (frame > 2) completed = std::max(completed, frame - 2);
            if (frame % 7 == 0) continue;
            const auto bank = acquire(frame);
            assert(bank <= unsigned(spare));
            assert(last_read[bank] <= completed);
            last_read[bank] = frame;
        }
        assert(heap_calls == before_banks);
        assert(spare ? waits == 0 : waits == 715);
    }

    assert(!SurfaceEffect::pass(false, true, true, 0));
    assert(!SurfaceEffect::pass(true, false, true, 0));
    assert(!SurfaceEffect::pass(true, true, false, 0));
    assert(!SurfaceEffect::pass(true, true, true, 15));
    assert(SurfaceEffect::pass(true, true, true, 14));

    auto divider = std::make_shared<SurfaceEffect>();
    divider->field.assign(SurfaceEffect::bytes, 128);
    divider->scale = .5f;
    auto darker = std::make_shared<SurfaceEffect>(*divider);
    darker->motion.u = 1.f;
    assert(!same_field(nullptr, *divider, 4));
    assert(same_field(divider.get(), *darker, 4));
    assert(!same_field(divider.get(), *darker, 65));
    darker->pan_v = -.1f;
    assert(!same_field(divider.get(), *darker, 4));
    darker->pan_v = 0;
    darker->field.back() = 129;
    assert(!same_field(divider.get(), *darker, 4));
    FieldUploads left, right;
    assert(left.upload(0, divider));
    assert(!left.upload(0, divider));
    assert(right.upload(0, divider));
    assert(left.upload(1, divider));
    assert(left.upload(0, darker));
    divider.reset();
    assert(left.source[1].expired() && right.source[0].expired());

    const float wvp[] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    const SceneBounds boxes[] = {{{-2,-1,-1},{-1,1,1}}, {{2,0,0},{3,1,1}}, {{0,0,0},{1,1,1}}};
    const auto visible = [&](int i) { return scene_bounds_visible(boxes[i], wvp); };
    std::vector<int> draws{2,1,0,1};
    trim_distortion(draws, visible);
    assert((draws == std::vector<int>{2,0}));
    draws.assign(64, 1);
    trim_distortion(draws, visible);
    assert(draws.empty());
    draws.assign(65, 1);
    trim_distortion(draws, visible);
    assert(draws.size() == 65);

    SceneDraw a, b;
    a.material_index = 2;
    a.lightmap_index = 5;
    b = a;
    assert(repeat_reflection(a, b, -1, 0));
    assert(!repeat_reflection(a, b, 0, 0));
    assert(!repeat_reflection(a, b, -1, 1ull << 57));
    b.flags |= kSceneDecal;
    assert(!repeat_reflection(a, b, -1, 0));
    b = a;
    ++b.material_index;
    assert(!repeat_reflection(a, b, -1, 0));
    b = a;
    ++b.lightmap_index;
    assert(!repeat_reflection(a, b, -1, 0));

    SurfaceMotion u, v;
    MotionUniforms last;
    assert(!last.matches(u, -1, 0));
    last = {&u, -1, 0};
    assert(last.matches(u, -1, 0));
    assert(!last.matches(v, -1, 0));
    assert(!last.matches(u, 1, 0));
    assert(!last.matches(u, -1, 1));
    last = {};
    assert(!last.matches(u, -1, 0));

    SecondPrograms state;
    int x, y, z;
    assert(state.vertex(&x) && state.fragment(&y));
    assert(!state.vertex(&x) && !state.fragment(&y));
    assert(!state.vertex(&x) && state.fragment(&z));
    state = {};
    assert(state.vertex(&x) && state.fragment(&z));
}
