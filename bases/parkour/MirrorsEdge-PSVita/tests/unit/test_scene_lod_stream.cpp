#include "test.h"
#include "vita/frame_pipeline.h"
#include "vita/me_sp01_vita.h"
#include "vita/scene_lod_stream.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <stdexcept>
#include <thread>

using namespace amr::vita;
namespace {

struct Fixture {
    SceneLods lods;
    std::vector<SceneDraw> source;
    std::vector<float> centers;
    unsigned capacity = 0;
    Fixture() {
        for (unsigned g = 0; g < 9; ++g) {
            SceneDraw draw;
            draw.binding_index = g == 8 ? 0 : -1;
            draw.material_index = int(g); // use as the slice identifier
            draw.lightmap_index = int(g)+5;
            draw.vertex_count = 11;
            draw.flags = g%2;
            lods.groups.push_back(g);
            lods.exact_groups.push_back(g >= 7);
            source.push_back(draw);
            for (int k = 0; k < 3; ++k) centers.push_back(float(g)+k*.25f);
        }
        // Interleave groups in source order; greedy windows also need to
        // reunite non-consecutive triangles and handle overlapping intervals.
        const unsigned offsets[] = {0, 65000, 13, 70000, 140000};
        for (unsigned j = 0; j < 5; ++j) for (unsigned g = 0; g < 9; ++g) {
            SceneLodCluster c;
            c.draw = c.group = g;
            float x = 70.f+float(g)*55, y = float(int(j)-2)*50;
            c.bounds = {{x,y,-3},{x+10,y+10,3}};
            unsigned v = g*200000 + offsets[j];
            for (unsigned l = 0; l < 3; ++l) {
                c.first[l] = unsigned(lods.indices.size());
                c.count[l] = g >= 7 ? 9 : 9-l*3;
                c.error[l] = g >= 7 ? 0 : float(l)*.2f;
                const uint32_t t[] = {v,v+2,v+1,v+2,v+3,v+4,
                                      v+1,v+5,v+(j==1 ? 6000 : 6)};
                lods.indices.insert(lods.indices.end(), t, t+c.count[l]);
            }
            capacity += c.count[0];
            lods.clusters.push_back(c);
        }
    }
};

struct Image {
    std::vector<SceneDraw> draws;
    std::vector<uint32_t> indices;
    std::vector<float> centers;
};

bool same_draw(const SceneDraw& a, const SceneDraw& b) {
    return a.first_index == b.first_index && a.index_count == b.index_count &&
           a.first_vertex == b.first_vertex && a.vertex_count == b.vertex_count &&
           a.material_index == b.material_index && a.lightmap_index == b.lightmap_index &&
           a.binding_index == b.binding_index && a.flags == b.flags;
}

template<class T>
Image read_image(const SceneLodStream& stream, const std::vector<T>& gpu, const Fixture& f,
                 std::vector<std::vector<uint32_t>>* payloads) {
    Image image;
    image.centers = stream.centers();
    CHECK_EQ(image.centers.size(), 3*stream.draws().size());
    if (payloads) payloads->resize(f.lods.groups.size());
    size_t end = 0;
    for (auto draw : stream.draws()) {
        CHECK(draw.index_count > 0);
        CHECK_EQ(draw.index_count%3, 0u);
        CHECK(draw.first_index >= end);
        end = size_t(draw.first_index)+draw.index_count;
        CHECK(end <= f.capacity);
        if (end > f.capacity) break;
        // Every slice has exactly 45 entries in this fixture.
        CHECK(draw.first_index >= unsigned(draw.material_index)*45);
        CHECK(end <= unsigned(draw.material_index+1)*45);
        if (payloads) {
            auto& out = (*payloads)[size_t(draw.material_index)];
            out.push_back(draw.first_vertex);
            out.push_back(draw.index_count);
            out.insert(out.end(), gpu.begin()+draw.first_index+1, gpu.begin()+end+1);
        }
        const unsigned start = draw.first_index;
        draw.first_index = uint32_t(image.indices.size());
        for (unsigned j = 0; j < draw.index_count; ++j) {
            auto v = gpu[start+j+1];
            CHECK(uint64_t(v)+draw.first_vertex < 1800000u);
            image.indices.push_back(v);
        }
        image.draws.push_back(draw);
    }
    CHECK_EQ(gpu.front(), T(555));
    CHECK_EQ(gpu.back(), T(555));
    return image;
}

void equal_image(const Image& actual, const Image& expected) {
    CHECK(actual.indices == expected.indices);
    CHECK(actual.centers == expected.centers);
    CHECK_EQ(actual.draws.size(), expected.draws.size());
    for (size_t j = 0; j < std::min(actual.draws.size(), expected.draws.size()); ++j)
        CHECK(same_draw(actual.draws[j], expected.draws[j]));
}

template<class T>
void exercise(bool merge, float extent, bool supplied_centers) {
    Fixture f;
    SceneLodOptions opt;
    opt.index16 = sizeof(T)==2;
    opt.merge = merge;
    opt.merge_extent = extent;
    const auto* centers = supplied_centers ? &f.centers : nullptr;
    std::vector<T> gpu(f.capacity+2, T(555)), exact_gpu = gpu;
    SceneLodStream stream, exact;
    CHECK(!exact.reset(f.lods, f.source, centers, opt, exact_gpu.data()+1, f.capacity*sizeof(T)-1));
    CHECK(exact.reset(f.lods, f.source, centers, opt, exact_gpu.data()+1, f.capacity*sizeof(T)));
    // Give each slice a distinct base while retaining the original merge group.
    // The absolute oracle above still selects and packs the same triangles.
    auto slices = f.lods;
    for (auto& c : slices.clusters) {
        auto draw = f.source[c.draw];
        draw.first_vertex = f.lods.indices[c.first[0]];
        draw.vertex_count = 65536;
        c.draw = uint32_t(f.source.size());
        f.source.push_back(draw);
    }
    SceneLods compact;
    compact.groups = f.lods.groups;
    compact.exact_groups = f.lods.exact_groups;
    std::string why;
    std::vector<uint16_t> words;
    CHECK(compact_scene_lods(slices, f.source, compact.clusters, words, &why));
    CHECK(words.size() < f.lods.indices.size()/2);
    compact.relative.assign(words.begin(), words.end());
    CHECK(stream.reset(compact, f.source, centers, opt, gpu.data()+1, f.capacity*sizeof(T)));
    CHECK_EQ(stream.capacity_bytes(), f.capacity*sizeof(T));
    constexpr float aspect = 960.f/544.f;
    Camera cam;
    std::vector<int> oracle_selection;
    Image oracle;
    SceneLodStream::Writes writes;
    for (int step = 0; step < 32; ++step) {
        cam.yaw = step<4 ? float(step)*1.1f : float(step-8)*.21f;
        cam.x = step < 8 ? 0 : float(step-8)*11;
        cam.y = step < 8 ? 0 : float(step-8)*-6;
        float bias = step%8 < 4 ? 0.f : 2.f;
        const bool force = step%4 == 2;
        scene_lod_plan(f.lods, f.source, cam, 960, aspect, bias,
                       &oracle_selection, &oracle.draws, &oracle.indices, &oracle.centers,
                       centers, force, &opt);
        exact.select(cam, 960, aspect, bias, force);
        exact.upload(SIZE_MAX);
        equal_image(read_image(exact, exact_gpu, f, nullptr), oracle);

        stream.select(cam, 960, aspect, bias, force);
        CHECK(std::equal(oracle_selection.begin(), oracle_selection.end(), stream.selection().begin()));
        // Account for entry traffic independently of the optional budget.
        const size_t budget = size_t(step%2 ? 12 : 48)*sizeof(T);
        std::vector<std::vector<uint32_t>> previous, target;
        read_image(stream, gpu, f, &previous);
        read_image(exact, exact_gpu, f, &target);
        for (unsigned i = 0; stream.pending() && i < 10; ++i) {
            std::vector<bool> entering(f.lods.groups.size());
            for (size_t j = 0; j < f.lods.clusters.size(); ++j)
                if (stream.applied()[j] < 0 && stream.selection()[j] >= 0)
                    entering[f.lods.clusters[j].group] = true;
            size_t required = 0;
            for (auto& d : exact.draws())
                if (entering[d.material_index]) required += d.index_count * sizeof(T);
            const auto before = gpu;
            unsigned waits = 0;
            writes.begin([&] { CHECK(gpu == before); ++waits; });
            const auto update = stream.upload(budget, &writes);
            writes.finish();
            CHECK_EQ(waits, 1u);
            CHECK(update.groups > 0);
            CHECK(update.bytes >= required);
            CHECK(update.bytes <= required + std::max(budget, stream.max_group_bytes()));
            std::vector<std::vector<uint32_t>> active;
            read_image(stream, gpu, f, &active);
            for (size_t g = 0; g < active.size(); ++g)
                CHECK(active[g] == target[g] || (!entering[g] && active[g] == previous[g]));
            // Same camera skips selection but must not stop prior uploads.
            stream.select(cam, 960, aspect, bias);
        }
        CHECK_EQ(stream.pending(), 0u);
        equal_image(read_image(stream, gpu, f, nullptr), oracle);
        CHECK_EQ(stream.upload().bytes, 0u);
    }
}

} // namespace

TEST(lod_stream_retire_once_before_oversized_write) {
    SceneLodStream::Writes writes;
    std::vector<uint8_t> in(SceneLodStream::kFrameBytes + 1, 23), out(in.size(), 0);
    uint8_t first = 0, last = 0;
    unsigned waits = 0;
    writes.begin([&] {
        CHECK(!first && !last && out.front() == 0 && out.back() == 0);
        ++waits;
    });
    writes.copy(&first, in.data(), 1);
    CHECK_EQ(waits, 0u);
    writes.copy(out.data(), in.data(), in.size());
    CHECK_EQ(waits, 1u);
    writes.copy(&last, in.data(), 1);
    writes.finish();
    CHECK_EQ(waits, 1u);
    CHECK(first == 23 && last == 23 && out == in);
}

TEST(lod_stream_budget_and_fidelity_all_modes) {
    for (bool merge : {false,true}) for (bool centers : {false,true})
        for (float extent : {0.f,75.f}) {
            exercise<uint16_t>(merge,extent,centers);
            exercise<uint32_t>(merge,extent,centers);
        }
}

TEST(lod_stream_preserves_group_identity_across_empty_and_split_draws) {
    Fixture f;
    // Hide the even static groups, leave one cluster of group 1 and
    // several U16 windows of group 3. Group 8 moves and stays drawn.
    for (size_t i = 0; i < f.lods.clusters.size(); ++i) {
        auto& c = f.lods.clusters[i];
        const bool front = (c.group & 1) && (c.group != 1 || i == 1);
        const float x = (front ? 100.f : -100.f) + float(c.group);
        c.bounds = {{x,-1,-1},{x+1,1,1}};
    }
    SceneLodOptions opt;
    opt.index16 = true;
    std::vector<uint16_t> gpu(f.capacity);
    SceneLodStream stream;
    CHECK(stream.reset(f.lods, f.source, &f.centers, opt, gpu.data(), gpu.size()*2));
    Camera cam;
    for (int turn : {0, 32768, 0}) {
        cam.yaw = ue_rotator_to_radians(turn);
        stream.select(cam, 960, 960.f/544, 0);
        stream.upload(SIZE_MAX);
        const auto& draws = stream.draws();
        CHECK_EQ(stream.centers().size(), draws.size()*3);
        unsigned counts[9] = {};
        for (size_t i = 0; i < draws.size(); ++i) {
            const int g = draws[i].material_index;
            CHECK(g >= 0 && g < 9);
            if (g < 0 || g >= 9) continue;
            ++counts[g];
            if (i) CHECK(draws[i-1].material_index <= g);
            for (int k = 0; k < 3; ++k)
                CHECK_EQ(stream.centers().at(i*3+k), f.centers[g*3+k]);
            unsigned seen = 0;
            stream.shown_clusters(i, [&](const SceneBounds& box) {
                CHECK_EQ(box.lo[0], (box.lo[0] < 0 ? -100.f : 100.f) + float(g));
                ++seen;
            });
            CHECK_EQ(seen, g == 1 ? (turn ? 4u : 1u) : 5u);
        }
        CHECK(counts[8] > 0);
        CHECK_EQ(counts[0] == 0, turn == 0);
        CHECK_EQ(counts[3] > 1, turn == 0);
        if (!turn) CHECK_EQ(counts[1], 1u);
    }
}

TEST(lod_stream_snap_restores_partial_groups_before_refinement) {
    Fixture f;
    // Every static material keeps one member in both views. Looking away
    // removes the other four without ever emptying the group.
    for (size_t i = 0; i < f.lods.clusters.size(); ++i)
        f.lods.clusters[i].bounds = i < 9 ? SceneBounds{{-100,-1,-1},{100,1,1}}
                                          : SceneBounds{{100,-1,-1},{102,1,1}};
    SceneLodOptions opt;
    opt.index16 = true;
    std::vector<uint16_t> gpu(f.capacity+2, 555);
    SceneLodStream stream;
    CHECK(stream.reset(f.lods, f.source, &f.centers, opt, gpu.data()+1, f.capacity*2));
    Camera front, back;
    back.yaw = ue_rotator_to_radians(32768);
    constexpr float aspect = 960.f/544.f;
    constexpr size_t budget = 45 * sizeof(uint16_t);
    stream.select(back, 960, aspect, 0);
    stream.upload(SIZE_MAX);
    CHECK_EQ(stream.applied()[9], -1);
    CHECK(stream.applied()[0] >= 0);
    stream.select(front, 960, aspect, 8);
    stream.select(back, 960, aspect, 0);
    CHECK_EQ(stream.pending(), 0u);
    stream.select(front, 960, aspect, -8);
    stream.select(front, 960, aspect, 8); // change level while still missing
    CHECK(stream.upload(budget).bytes > budget);
    CHECK(stream.applied() == stream.selection());
    read_image(stream, gpu, f, nullptr);

    // Seven ordinary groups now need finer indices. One fits per frame.
    stream.select(front, 960, aspect, -8);
    CHECK_EQ(stream.pending(), 7u);
    for (int i = 0; i < 7; ++i) {
        const auto update = stream.upload(budget);
        CHECK_EQ(update.bytes, budget);
        CHECK_EQ(update.groups, 1u);
        read_image(stream, gpu, f, nullptr);
    }
    CHECK_EQ(stream.pending(), 0u);
}

namespace {

// Compare absolute, oriented triangles per original material. Buckets can
// leave gaps inside its slice and reorder opaque triangles, never lose them.
void check_packed(const SceneLods& lods, const SceneLodStream& stream,
                  const std::vector<uint16_t>& gpu, const std::vector<SceneDraw>* source = nullptr) {
    using Triangle = std::array<uint32_t, 3>;
    std::vector<std::vector<Triangle>> expected(lods.groups.size());
    std::vector<size_t> capacity(lods.groups.size());
    size_t missing = 0;
    for (size_t i = 0; i < lods.clusters.size(); ++i) {
        const auto& c = lods.clusters[i];
        capacity[c.group] += c.count[0];
        const int l = stream.applied()[i];
        if (l < 0) {
            if (stream.selection()[i] >= 0) ++missing;
            continue;
        }
        for (uint32_t j = 0; j < c.count[l]; j += 3) {
            const auto at = c.first[l] + j;
            if (lods.relative.empty()) {
                const auto* t = lods.indices.data() + at;
                expected[c.group].push_back({t[0], t[1], t[2]});
            } else {
                const auto* t = lods.relative.data() + at;
                const auto base = source->at(c.draw).first_vertex;
                expected[c.group].push_back({base+t[0], base+t[1], base+t[2]});
            }
        }
    }
    CHECK_EQ(missing, 0u);
    CHECK_EQ(stream.centers().size(), stream.draws().size() * 3);
    auto draw = stream.draws().begin();
    size_t end = 0;
    for (size_t g = 0; g < capacity.size(); ++g) {
        size_t next = end;
        end += capacity[g];
        std::vector<Triangle> actual;
        while (draw != stream.draws().end() && draw->first_index < end) {
            const auto& d = *draw++;
            const size_t first = d.first_index;
            if (first < next || !d.index_count || d.index_count % 3 ||
                first + d.index_count > end || first + d.index_count > gpu.size() - 2) {
                CHECK(false);
                return;
            }
            for (size_t j = 0; j < d.index_count; j += 3) {
                const auto* t = gpu.data() + 1 + first + j;
                actual.push_back({d.first_vertex + t[0], d.first_vertex + t[1], d.first_vertex + t[2]});
            }
            next = first + d.index_count;
        }
        if (g >= lods.exact_groups.size() || !lods.exact_groups[g]) {
            std::sort(expected[g].begin(), expected[g].end());
            std::sort(actual.begin(), actual.end());
        }
        CHECK(actual == expected[g]);
    }
    CHECK(draw == stream.draws().end());
    CHECK_EQ(end, gpu.size() - 2);
    CHECK_EQ(stream.capacity_bytes(), end * sizeof(uint16_t));
    CHECK_EQ(gpu.front(), 555);
    CHECK_EQ(gpu.back(), 555);
}

TEST(lod_stream_spatial_buckets_reuse_hidden_and_partial_windows) {
    SceneLods lods;
    lods.groups = {0, 1};
    std::vector<SceneDraw> source(2);
    std::vector<float> centers(6);
    // Alternate orthogonal streets in source order. Eight clusters fit in
    // each bucket. The second material spans both streets in a single draw.
    constexpr uint32_t count = 960;
    for (uint32_t i = 0; i < 66; ++i) {
        SceneLodCluster c;
        c.group = c.draw = i / 64;
        c.error[1] = c.error[2] = 100.f; // Stay at seeded LOD0 on both streets.
        const float x = i % 2 ? 0.f : 1000.f, y = 1000.f - x;
        c.bounds = {{x,y,-1},{x+1,y+1,1}};
        for (int l = 0; l < 3; ++l) {
            c.first[l] = uint32_t(lods.indices.size());
            c.count[l] = count;
        }
        const uint32_t base = 100000 + c.group * 100000;
        for (uint32_t j = 0; j < count; j += 3)
            lods.indices.insert(lods.indices.end(), {base, base + i + 1, base + 65535});
        lods.clusters.push_back(c);
    }
    SceneLodOptions opt;
    opt.index16 = true;
    SceneLodStream stream;
    std::vector<uint16_t> gpu(lods.indices.size() + 2, 555);
    const size_t bytes = lods.indices.size() * sizeof(uint16_t);
    CHECK(!stream.reset(lods, source, &centers, opt, gpu.data()+1, bytes-1));
    CHECK(stream.reset(lods, source, &centers, opt, gpu.data()+1, bytes));
    CHECK_EQ(stream.max_group_bytes(), 8u * count * sizeof(uint16_t));
    CHECK_EQ(stream.draws().size(), 9u);
    check_packed(lods, stream, gpu);
    Camera cam;
    cam.fov_y = 1.3f;
    auto turn = [&](int yaw, bool force = false) {
        cam.yaw = ue_rotator_to_radians(yaw);
        stream.select(cam, 960, 960.f/544.f, 0, force);
        const auto update = stream.upload(1);
        check_packed(lods, stream, gpu);
        return update.bytes;
    };
    turn(0);
    CHECK_EQ(stream.draws().size(), 5u);
    CHECK_EQ(turn(16384), count * sizeof(uint16_t)); // 90 degrees, frame zero
    CHECK_EQ(stream.draws().size(), 5u);
    const auto previous = gpu;
    CHECK_EQ(turn(8192), count * sizeof(uint16_t)); // append to the small material
    CHECK_EQ(stream.draws().size(), 9u);
    CHECK(std::equal(previous.begin(), previous.begin() + 1 + 65 * count, gpu.begin()));
    CHECK_EQ(turn(32768), 0u);
    CHECK(stream.draws().empty());
    CHECK_EQ(turn(8192), 0u); // same complete payload is still resident
    const auto forced = turn(8192, true);
    CHECK(forced > 0 && forced <= stream.max_group_bytes());
    CHECK_EQ(stream.pending(), 8u);
    CHECK_EQ(forced + stream.upload(SIZE_MAX).bytes, bytes);
    CHECK_EQ(stream.pending(), 0u);
    check_packed(lods, stream, gpu);
}

TEST(lod_stream_fixed_window_reuses_only_ordered_prefixes) {
    // One fixed U16 window. B lies to the left, C to the right, and A
    // stays visible on both turns. Bias 2 changes only C, bias 4 also B.
    SceneLods lods;
    lods.groups = {0};
    constexpr unsigned full = 96, coarse = 48;
    for (unsigned i = 0; i < 3; ++i) {
        auto& c = lods.clusters.emplace_back();
        const float y = i == 0 ? 0.f : i == 1 ? -600.f : 600.f;
        c.bounds = {{1000,y,-1}, {1001,y+1,1}};
        c.error[1] = i == 0 ? 1000.f : i == 1 ? 20.f : 5.f;
        c.error[2] = 1000.f;
        for (unsigned l = 0; l < 3; ++l) {
            c.first[l] = uint32_t(lods.indices.size());
            c.count[l] = full >> l;
            const uint32_t v = 100000 + 100*i + 10*l;
            for (unsigned j = 0; j < c.count[l]; j += 3)
                lods.indices.insert(lods.indices.end(), {v, v+1, v+2});
        }
    }
    SceneLodOptions opt;
    opt.index16 = true;
    std::vector<uint16_t> gpu(3*full + 2, 555);
    std::vector<float> centers(3);
    SceneLodStream stream;
    CHECK(stream.reset(lods, {SceneDraw{}}, &centers, opt, gpu.data()+1, 3*full*2));
    Camera cam;
    cam.fov_y = 1.3f;
    auto frame = [&](float yaw, float bias, size_t copied, size_t prefix, bool force = false) {
        const auto before = gpu;
        cam.yaw = yaw;
        stream.select(cam, 960, 960.f/544.f, bias, force);
        CHECK_EQ(stream.upload().bytes, copied * sizeof(uint16_t));
        CHECK(std::equal(before.begin()+1, before.begin()+1+prefix, gpu.begin()+1));
        CHECK(stream.applied() == stream.selection());
        check_packed(lods, stream, gpu);
    };
    frame(0, 0, 0, 3*full);
    frame(-.6f, 0, 0, 2*full); // dropping C only shortens the draw
    CHECK_EQ(stream.applied()[2], -1);
    frame(0, 0, 3*full, 0, true); // reseed a compact A B C window
    frame(0, 2, coarse, 2*full);
    frame(0, 4, 2*coarse, full);
    frame(0, 0, 2*full, full);
    frame(.6f, 0, full, full); // A C
    CHECK_EQ(stream.applied()[1], -1);
    frame(0, 0, full, 2*full); // append B after C
    CHECK_EQ(gpu[1+full], 200u);
    CHECK_EQ(gpu[1+2*full], 100u);
    frame(0, 2, 2*full+coarse, 0); // C changed, rebuild A B C in order
    frame(0, 0, full, 2*full);
    frame(3.14f, 0, 0, 3*full);
    CHECK(stream.draws().empty());
    frame(0, 0, 0, 3*full); // restore existing bytes without changing order
    frame(0, 2, coarse, 2*full);
}

void check_scene_turns(const std::string& path, Camera cam, bool prologue) {
    SceneData scene;
    SceneLods lods;
    std::string error;
    if (!load_scene_file(path, &scene, &error) ||
        !load_scene_lods(path + ".vsl", path, scene, &lods, &error, false)) {
        std::printf("%s: %s\n", path.c_str(), error.c_str());
        CHECK(false);
        return;
    }
    SceneLodOptions opt;
    opt.enabled = opt.index16 = opt.index_cdram = true;
    opt.bias = prologue ? 1.45f : 1.f;
    opt.cull_pixels = prologue ? 14.f : 0.f;
    opt.camera_pos_epsilon = 12.f;
    opt.camera_ang_epsilon = .01f;
    std::vector<uint16_t> gpu(scene.indices.size()+2, 555);
    std::vector<float> centers(scene.draws.size()*3);
    SceneLodStream stream;
    if (!stream.reset(lods, scene.draws, &centers, opt, gpu.data()+1, scene.indices.size()*2)) {
        CHECK(false);
        return;
    }
    check_packed(lods, stream, gpu, &scene.draws);

    constexpr float aspect = 960.f/544.f;
    const float yaw = cam.yaw;
    cam.yaw += ue_rotator_to_radians(32768);
    auto direct_gpu = gpu;
    SceneLodStream direct;
    CHECK(direct.reset(lods, scene.draws, &centers, opt, direct_gpu.data()+1, scene.indices.size()*2));
    direct.select(cam, 960, aspect, opt.bias);
    direct.upload(SIZE_MAX);
    SceneLodStream::Writes staged;
    stream.select(cam, 960, aspect, opt.bias);
    stream.upload(SIZE_MAX);
    bool exceeded_budget = false;
    // Snap into the dense view, turn back, then spin at 90 and 15 degrees/frame.
    for (int step = 0; step < 34; ++step) {
        const int angle = step < 2 ? step*180 : step < 10 ? (step-2)*90 : (step-10)*15;
        cam.yaw = yaw + angle * (3.14159265f/180.f);
        stream.select(cam, 960, aspect, opt.bias);
        direct.select(cam, 960, aspect, opt.bias);
        unsigned waits = 0;
        staged.begin([&] { CHECK(gpu == direct_gpu); ++waits; });
        const auto update = stream.upload(SceneLodStream::kFrameBytes, &staged);
        staged.finish();
        CHECK_EQ(waits, 1u);
        CHECK_EQ(update.bytes, direct.upload().bytes);
        CHECK(gpu == direct_gpu);
        CHECK(stream.applied() == direct.applied());
        CHECK(stream.centers() == direct.centers());
        exceeded_budget |= update.bytes > SceneLodStream::kFrameBytes;
        check_packed(lods, stream, gpu, &scene.draws);
    }
    CHECK(exceeded_budget);
    if (!prologue) {
        // Challenge 34 exit at 30 Hz. Start settled at F360, so this short
        // replay has no earlier visibility history to help the F361 upload.
        opt.camera_ang_epsilon = opt.camera_pos_epsilon = 0;
        opt.cull_pixels = 14.f;
        CHECK(stream.reset(lods, scene.draws, &centers, opt, gpu.data()+1, scene.indices.size()*2));
        camera_set_view(cam, {-8377.88379f,-3676.42627f,5950.13184f}, {57833,33,14}, 90, aspect);
        stream.select(cam, 960, aspect, 1.45f);
        stream.upload(SIZE_MAX);
        camera_set_view(cam, {-8376.89746f,-3678.71851f,5949.76758f}, {60085,-4193,6}, 90, aspect);
        stream.select(cam, 960, aspect, 1.45f);
        CHECK(stream.upload().bytes < 560u * 1024);
        check_packed(lods, stream, gpu, &scene.draws);
    }
}

} // namespace

TEST(lod_stream_real_scene_camera_turns) {
    if (const char* dir = std::getenv("ME_FLIGHT_STAGE")) {
        check_scene_turns(std::string(dir) + "/E0/scene/Escape_p.vsc",
                          {17594.5059f,-7849.59473f,12072,3.05301f,0,1.0311f,10,1e6f}, true);
        check_scene_turns(std::string(dir) + "/E2/scene/Escape_p.vsc",
                          {6042,5688,10704,-3.14159265f,0,1.0311f,10,1e6f}, true);
    }
    if (const char* dir = std::getenv("ME_SCENE_DIR"))
        check_scene_turns(std::string(dir) + "/SP00.vsc",
                          {-4805.43f,-7903.79f,5917.35f,0,.0016f,1.0311f,10,1e6f}, false);
    if (const char* dir = std::getenv("ME_SP01_SCENE_ROOT")) {
        check_scene_turns(std::string(dir) + "/sp01_z0/scene/Edge_p.vsc",
                          {32206.5332f,-4798.86572f,15277.209f,-3.14159265f,0,1.0311f,10,1e6f}, true);
        check_scene_turns(std::string(dir) + "/sp01_z2/scene/Edge_Pt2.vsc",
                          {-7086.57715f,-2204.82153f,5728,-2.79261f,0,1.0311f,10,1e6f}, true);
    }
}

// A late level is shown and hidden by its binding and never moves. Its draws are culled and get a level of detail as those
// without a binding. The bounds of a mover say nothing, so it stays whole.
TEST(lod_stream_culls_the_draws_of_a_level_that_stands_still) {
    SceneLods lods;
    std::vector<SceneDraw> source(3);
    source[1].binding_index = source[2].binding_index = 0;
    source[2].flags = kSceneStandsStill;
    for (uint32_t d = 0; d < 3; ++d) {
        source[d].material_index = int(d);
        lods.groups.push_back(d);
        lods.exact_groups.push_back(d == 1);
        auto& c = lods.clusters.emplace_back();
        c.draw = c.group = d;
        c.bounds = {{1000, -50, -50}, {1020, 50, 50}};
        for (int l = 0; l < 3; ++l) {
            c.first[l] = uint32_t(lods.indices.size());
            c.count[l] = 9 - 3 * l;
            c.error[l] = float(l);
            for (uint32_t i = 0; i < c.count[l]; ++i) lods.indices.push_back(i);
        }
    }
    SceneLodOptions opt;
    std::vector<uint32_t> gpu(27);
    SceneLodStream stream;
    CHECK(stream.reset(lods, source, nullptr, opt, gpu.data(), gpu.size() * 4));
    Camera cam;
    cam.zfar = 1e6f;
    const auto look = [&](float x, float yaw, int still, uint32_t shown) {
        cam.x = x;
        cam.yaw = yaw;
        std::vector<int> levels;
        std::vector<SceneDraw> draws;
        std::vector<uint32_t> indices;
        std::vector<float> centers;
        scene_lod_plan(lods, source, cam, 960, 960.f / 544.f, 0, &levels, &draws, &indices, &centers);
        stream.select(cam, 960, 960.f / 544.f, 0);
        stream.upload();
        for (const auto& got : {levels, std::vector<int>(stream.applied().begin(), stream.applied().end())}) {
            CHECK_EQ(got[0], still);
            CHECK_EQ(got[1], 0);
            CHECK_EQ(got[2], still);
        }
        for (const auto& list : {draws, stream.draws()}) {
            uint32_t count = 0, bound = 0;
            for (const auto& d : list) if (d.index_count) ++count, bound += d.binding_index == 0;
            CHECK_EQ(count, shown);
            CHECK_EQ(bound, still < 0 ? 1u : 2u);  // the still level keeps its binding, which hides it
        }
    };
    look(900, 0, 0, 3);
    look(-100000, 0, 2, 3);
    look(900, 3.14159265f, -1, 1);
    look(900, 0, 0, 3);
}

TEST(lod_stream_keeps_tower_shaft_but_culls_isolated_prop) {
    // All share a material. A whole BVH subtree of tiny panels can fit
    // below the micro threshold even though the tower fills the view.
    SceneLods lods;
    lods.groups = {0};
    lods.indices = {0, 1, 2};
    for (int j = 0; j < 66; ++j) {
        auto& c = lods.clusters.emplace_back();
        c.draw = j == 65 ? 1 : 0;
        const float z = j == 65 ? 0.f : (j - 32) * 200.f;
        const float width = j == 64 ? 800.f : 20.f;
        c.bounds = {{20000, -width, z}, {20020, width, z+200}};
        c.count[0] = c.count[1] = c.count[2] = 3;
        c.error[1] = c.error[2] = 1000.f;
    }
    lods.clusters[32].count[2] = 0; // coarsest nonempty level is LOD1
    SceneLodOptions opt;
    opt.cull_pixels = 14.f;
    std::vector<uint32_t> gpu(66*3);
    SceneLodStream stream;
    CHECK(stream.reset(lods, {SceneDraw{}, SceneDraw{}}, nullptr, opt, gpu.data(), gpu.size()*4));
    Camera cam;
    cam.zfar = 1e6f;
    for (float yaw : {0.f, 3.14f, 0.f}) {
        cam.yaw = yaw;
        stream.select(cam, 960, 960.f/544.f, 0);
        stream.upload();
        for (size_t j = 0; j < 64; ++j)
            CHECK_EQ(stream.applied()[j], yaw ? -1 : j == 32 ? 1 : 2);
        CHECK_EQ(stream.applied()[64], yaw ? -1 : 0);
        CHECK_EQ(stream.applied()[65], -1);
    }
    cam.x = -200000;
    stream.select(cam, 960, 960.f/544.f, 0);
    CHECK_EQ(stream.selection()[0], -1);

    // Exactly 4:1 with a cubic crown. At both distances the crown alone
    // clears the leaf threshold but each narrow shaft panel falls below it.
    constexpr float height = 12800, side = height / 4;
    for (int j = 0; j < 64; ++j) {
        const float z = -height/2 + j*150.f;
        lods.clusters[j].bounds = {{20000,-20,z}, {20020,20,z+150}};
    }
    lods.clusters[64].bounds = {{20000,-side/2,height/2-side}, {20000+side,side/2,height/2}};
    CHECK(stream.reset(lods, {SceneDraw{}, SceneDraw{}}, nullptr, opt, gpu.data(), gpu.size()*4));
    auto project = [&](float pixels, bool visible) {
        const float focal = 544.f / (2.f * std::tan(cam.fov_y*.5f));
        cam.x = 20000.f - focal * height / pixels;
        stream.select(cam, 960, 960.f/544.f, 0);
        stream.upload();
        for (unsigned i = 0; i <= 64; ++i) CHECK_EQ(stream.applied()[i] >= 0, visible);
        CHECK_EQ(stream.applied()[65], -1);
    };
    project(100, true);
    project(55, true); // receding with 14 px history
    project(29, true);
    project(27, false);
    project(32, false); // below the 33.6 px re-entry floor
    project(42, true); // approaching with 16.8 px re-entry
    project(27, false);
    project(34, true);
}

TEST(lod_stream_flight_tower_scanlines) {
    const char* dir = std::getenv("ME_FLIGHT_STAGE");
    if (!dir) return;
    const auto path = std::string(dir) + "/E0/scene/Escape_p.vsc";
    SceneData scene;
    SceneLods lods;
    std::string error;
    if (!load_scene_file(path, &scene, &error) ||
        !load_scene_lods(path + ".vsl", path, scene, &lods, &error)) {
        CHECK(false);
        return;
    }
    Camera cam{18328,-8336,12906,2.337f,.440f,1.0311f,10,1e6f};
    constexpr float aspect = 960.f/544.f;
    float m[16];
    camera_view_projection(cam, aspect, m);
    SceneLodOptions opt;
    opt.index16 = true;
    opt.cull_pixels = 14.f;
    std::vector<uint16_t> gpu(scene.indices.size());
    std::vector<float> centers(scene.draws.size()*3);
    for (bool reenter : {false, true}) {
        SceneLodStream stream;
        CHECK(stream.reset(lods, scene.draws, &centers, opt, gpu.data(), gpu.size()*2));
        // Seed visible history at high resolution for the 14 px path.
        // Cold leaves use the 16.8 px re-entry threshold.
        if (!reenter) stream.select(cam, 96000, aspect, 1.45f);
        stream.select(cam, 960, aspect, 1.45f);
        stream.upload(SIZE_MAX);
        CHECK(stream.selection() == stream.applied());
        std::array<bool, 18> covered{};
        unsigned clusters = 0;
        for (size_t i = 0; i < lods.clusters.size(); ++i) {
            const auto& c = lods.clusters[i];
            if (c.draw < 57 || c.draw > 61) continue;
            ++clusters;
            const int l = stream.applied()[i];
            if (l < 0) continue;
            for (unsigned j = 0; j < c.count[l]; j += 3) {
                float x[3], y[3];
                bool in_front = true;
                for (int k = 0; k < 3; ++k) {
                    const auto& v = scene.vertices[lods.indices[c.first[l] + j + k]];
                    auto clip = [&](int a) { return v.x*m[a]+v.y*m[a+4]+v.z*m[a+8]+m[a+12]; };
                    const float w = clip(3);
                    if (!(w > 0.f)) { in_front = false; break; }
                    x[k] = 480.f * (1.f + clip(0)/w);
                    y[k] = 272.f * (1.f - clip(1)/w);
                }
                if (!in_front) continue;
                for (size_t row = 0; row < covered.size(); ++row) {
                    const float scan = 259.f + row;
                    float left = 960, right = 0;
                    for (int a = 0, b = 2; a < 3; b = a++) {
                        if ((y[a] > scan) == (y[b] > scan)) continue;
                        const float hit = x[a] + (x[b]-x[a])*(scan-y[a])/(y[b]-y[a]);
                        left = std::min(left, hit);
                        right = std::max(right, hit);
                    }
                    if (std::min(right, 960.f) > std::max(left, 0.f)) covered[row] = true;
                }
            }
        }
        CHECK_EQ(clusters, 347u);
        CHECK_EQ(std::count(covered.begin(), covered.end(), false), 0);
    }
}

TEST(lod_stream_moving_frustum_matches_flat_plan) {
    // The flat planner tests every cluster against all six planes. Exercise
    // deep, partially visible branches and revisit them after camera cuts.
    Fixture f;
    std::mt19937 rng(0x71ac013u);
    auto jitter = [&](float radius) { return (float(rng() >> 8) / 8388608.f - 1.f) * radius; };
    const auto original = f.lods.clusters;
    for (int i = 1; i < 16; ++i)
        f.lods.clusters.insert(f.lods.clusters.end(), original.begin(), original.end());
    f.capacity *= 16;
    const float center[] = {31000.f, -4900.f, 15300.f};
    for (auto& c : f.lods.clusters) {
        for (int k = 0; k < 3; ++k) {
            const float p = center[k] + jitter(4800.f);
            const float half = 125.f + jitter(125.f);
            c.bounds.lo[k] = p - half;
            c.bounds.hi[k] = p + half;
        }
        for (float& e : c.error) e *= 20.f;
    }

    SceneLodOptions options;
    std::vector<uint32_t> gpu(f.capacity);
    SceneLodStream stream;
    CHECK(stream.reset(f.lods, f.source, nullptr, options, gpu.data(), gpu.size() * sizeof(gpu[0])));
    Camera cam;
    std::vector<int> expected;
    Image image;
    constexpr float aspect = 960.f / 544.f;
    for (int i = 0; i < 256; ++i) {
        if (i % 32 == 0) {
            cam.x = center[0] + jitter(2400.f);
            cam.y = center[1] + jitter(2400.f);
            cam.z = center[2] + jitter(2400.f);
            cam.yaw = jitter(3.14f);
            cam.pitch = jitter(1.3f);
            cam.roll = jitter(3.14f);
            cam.fov_y = 1.1f + jitter(.5f);
        } else {
            camera_move(&cam, 1.f, jitter(.8f), jitter(.5f), 1.f / 30.f, 650.f);
            camera_look(&cam, jitter(.09f), jitter(.06f));
            cam.roll += jitter(.13f);
        }
        Camera view = cam;
        if (i % 32 == 12) view.z += 50000.f;
        const float bias = i % 64 < 32 ? 0.f : 1.45f;
        scene_lod_plan(f.lods, f.source, view, 960, aspect, bias,
                       &expected, &image.draws, &image.indices, &image.centers);
        stream.select(view, 960, aspect, bias);
        CHECK(std::equal(expected.begin(), expected.end(), stream.selection().begin(), stream.selection().end()));
    }
}

TEST(lod_stream_keeps_plane_contacts_and_rejects_points_one_ulp_outside) {
    Camera cam;
    cam.znear = 16.f;
    cam.zfar = 48.f; // Exact depth coefficients of -2 and -48.
    cam.fov_y = ue_rotator_to_radians(16384);
    float m[16];
    camera_view_projection(cam, 1.f, m);
    // At zero rotation X is depth. Use the actual projection scale so
    // the side-plane terms cancel exactly even across math libraries.
    const float edges[][3] = {
        {cam.znear, 0, 0}, {cam.zfar, 0, 0},
        {32 * m[4], -32, 0}, {32 * m[4], 32, 0},
        {32 * m[9], 0, -32}, {32 * m[9], 0, 32},
    };
    SceneLods lods;
    lods.groups = {0};
    lods.indices = {0, 1, 2};
    for (const auto& edge : edges) {
        const float out = edge[0] == cam.zfar ? 1.f : -1.f;
        for (float dx : {0.f, -out, out}) {
            const float x = std::nextafter(edge[0], edge[0] + dx);
            SceneLodCluster c;
            c.bounds = {{x, edge[1], edge[2]}, {x, edge[1], edge[2]}};
            for (auto& n : c.count) n = 3;
            lods.clusters.push_back(c);
        }
    }
    SceneLodStream stream;
    std::vector<uint32_t> gpu(3 * lods.clusters.size());
    CHECK(stream.reset(lods, {SceneDraw{}}, nullptr, {}, gpu.data(), gpu.size() * sizeof(gpu[0])));
    stream.select(cam, 960, 1.f, 0.f);
    for (size_t i = 0; i < lods.clusters.size(); ++i)
        CHECK_EQ(stream.selection()[i] >= 0, i % 3 != 2);
}

TEST(lod_stream_failed_reset_discards_state) {
    Fixture f;
    SceneLodOptions opt;
    opt.index16 = true;
    std::vector<uint16_t> gpu(f.capacity);
    SceneLodStream stream;
    const size_t bytes = gpu.size() * sizeof(gpu[0]);
    const auto empty = [&] {
        CHECK(stream.draws().empty());
        CHECK(stream.centers().empty());
        CHECK(stream.selection().empty());
        CHECK_EQ(stream.capacity_bytes(), 0u);
        CHECK_EQ(stream.max_group_bytes(), 0u);
        CHECK_EQ(stream.pending(), 0u);
        CHECK_EQ(stream.upload().groups, 0u);
    };
    CHECK(stream.reset(f.lods, f.source, &f.centers, opt, gpu.data(), bytes));
    CHECK(!stream.draws().empty());
    const auto seed = gpu;
    CHECK(!stream.reset(f.lods, f.source, &f.centers, opt, gpu.data(), bytes - 1));
    empty();
    CHECK(!stream.reset(f.lods, f.source, &f.centers, opt, nullptr, bytes));
    empty();
    auto invalid = f.lods;
    invalid.indices[invalid.clusters.back().first[0]] = UINT32_MAX;
    CHECK(!stream.reset(invalid, f.source, &f.centers, opt, gpu.data(), bytes));
    empty();
    CHECK(gpu == seed);
    CHECK(stream.reset(f.lods, f.source, &f.centers, opt, gpu.data(), bytes));
    CHECK(!stream.draws().empty());
}

TEST(lod_stream_dirty_single_group_and_reverted_requests) {
    Fixture f;
    SceneLodOptions opt;
    opt.index16 = true;
    std::vector<uint16_t> gpu(f.capacity);
    SceneLodStream stream;
    CHECK(stream.reset(f.lods, f.source, &f.centers, opt, gpu.data(), gpu.size()*2));
    Camera cam;
    constexpr float aspect = 960.f/544.f;
    stream.select(cam, 960, aspect, 0);
    stream.upload(SIZE_MAX);
    // Find a small camera step changing exactly one slice. Another camera
    // change before upload must compare against the resident generation.
    std::vector<int8_t> before = stream.selection();
    Camera last = cam;
    bool found = false;
    for (int step = 1; step <= 100; ++step) {
        cam.yaw = step*.002f;
        stream.select(cam, 960, aspect, 0);
        if (stream.pending() == 1) {
            const auto untouched = gpu;
            const auto final_selection = stream.selection();
            unsigned g = 0;
            uint32_t n = 0;
            for (size_t i = 0; i < before.size(); ++i)
                if (before[i] != final_selection[i]) g = f.lods.clusters[i].group;
            for (size_t i = 0; i < before.size(); ++i)
                if (f.lods.clusters[i].group == g && final_selection[i] >= 0)
                    n += f.lods.clusters[i].count[final_selection[i]];
            stream.select(last, 960, aspect, 0);
            CHECK_EQ(stream.pending(), 0u);
            CHECK(gpu == untouched);
            stream.select(cam, 960, aspect, 0);
            const auto update = stream.upload();
            CHECK_EQ(update.groups, 1u);
            CHECK_EQ(update.bytes, n*2u);
            for (size_t j = 0; j < gpu.size(); ++j)
                if (j/45 != g) CHECK_EQ(gpu[j], untouched[j]);
            found = true;
            break;
        }
        stream.upload(SIZE_MAX);
        before = stream.selection();
        last = cam;
    }
    CHECK(found);
}

TEST(lod_stream_sparse_node_keeps_the_largest_leaf_through_hysteresis) {
    // At x=0 the largest leaf spans 11 pixels, between the ordinary
    // cutoff (10) and the re-entry cutoff (12). Put it at either end
    // of the hierarchy to exercise both children of the root.
    for (int end : {0, 31}) {
        SceneLods lods;
        lods.groups = {0};
        lods.indices = {0, 1, 2};
        for (int i = 0; i < 32; ++i) {
            SceneLodCluster c;
            const float y = float(i - end) * 8.f;
            const float half = i == end ? 11.f : 1.f;
            c.bounds = {{1024.f, y, -half}, {1024.f, y, half}};
            for (auto& n : c.count) n = 3;
            lods.clusters.push_back(c);
        }
        SceneLodOptions options;
        options.cull_pixels = 10.f;
        options.cull_min_distance = 0.f;
        SceneLodStream stream;
        std::vector<uint32_t> gpu(3 * lods.clusters.size());
        CHECK(stream.reset(lods, {SceneDraw{}}, nullptr, options, gpu.data(), gpu.size() * sizeof(gpu[0])));
        Camera cam;
        cam.fov_y = ue_rotator_to_radians(16384);
        const auto check = [&](float x, bool visible) {
            cam.x = x;
            stream.select(cam, 1024, 1.f, 0.f);
            for (int i = 0; i < 32; ++i)
                CHECK_EQ(stream.selection()[i] >= 0, visible && i == end);
        };
        check(256.f, true);
        check(0.f, true);
        check(-256.f, false);
        check(0.f, false);
        check(256.f, true);
    }
}

TEST(lod_stream_second_view_keeps_the_larger_child) {
    // Two subtrees. At a focal length of 512 only the last cluster
    // spans more than 10 pixels. A minimum at the root loses it.
    SceneLods lods;
    lods.groups = {0};
    lods.indices = {0, 1, 2};
    for (int i = 0; i < 16; ++i) {
        SceneLodCluster c;
        const float y = float(i - 15) * 8.f;
        const float half = i == 15 ? 16.f : 1.f;
        c.bounds = {{1024.f, y, -half}, {1024.f, y, half}};
        for (auto& n : c.count) n = 3;
        lods.clusters.push_back(c);
    }
    SceneLodOptions options;
    options.index16 = true;
    options.cull_pixels = 10.f;
    options.cull_min_distance = 0.f;
    SceneLodStream stream;
    uint16_t gpu[16 * 3], indices[3];
    CHECK(stream.reset(lods, {SceneDraw{}}, nullptr, options, gpu, sizeof(gpu)));
    Camera cam;
    cam.fov_y = ue_rotator_to_radians(16384);
    SecondList list;
    list.begin(indices, 3);
    stream.look(second_view(cam, 1024, 1024), 0.f, list);
    CHECK_EQ(list.used, 3u);
    CHECK(list.seen.size() == 1 && list.seen.front().cluster == 15);
}

TEST(lod_stream_cull_pixels_protects_near_and_culls_micro_clusters) {
    Fixture f;
    SceneLodOptions opt;
    opt.index16 = true;
    opt.cull_pixels = 80.f;
    opt.cull_min_distance = 50.f;
    std::vector<uint16_t> gpu(f.capacity);
    SceneLodStream stream;
    CHECK(stream.reset(f.lods, f.source, &f.centers, opt, gpu.data(), gpu.size() * 2));

    Camera near_cam;
    near_cam.x = 0; near_cam.y = 0; near_cam.z = 0;
    stream.select(near_cam, 960, 960.f / 544.f, 0);
    stream.upload(SIZE_MAX);
    const size_t near_draws = stream.draws().size();
    CHECK(near_draws > 0u);

    Camera far_cam;
    far_cam.x = -50000.f; far_cam.y = 0; far_cam.z = 0;
    stream.select(far_cam, 960, 960.f / 544.f, 0);
    stream.upload(SIZE_MAX);
    CHECK(stream.draws().size() < near_draws);
}

TEST(lod_stream_leaves_out_what_is_beyond_its_draw_distance) {
    Fixture f;
    constexpr float aspect = 960.f/544.f;
    SceneLodOptions opt;
    opt.index16 = true;
    std::vector<uint16_t> gpu(f.capacity+2, 555), plain_gpu = gpu;
    SceneLodStream stream, plain;
    CHECK(stream.reset(f.lods, f.source, &f.centers, opt, gpu.data()+1, f.capacity*2));
    CHECK(plain.reset(f.lods, f.source, &f.centers, opt, plain_gpu.data()+1, f.capacity*2));
    DrawReaches::Level level;
    level.draws = uint32_t(f.source.size());
    // Draw 1: one object. Draw 3: two objects, which go one after the other.
    level.rows = {{1, {100, 0, 0}, 200.f}, {3, {100, 0, 0}, 200.f}, {3, {100, 0, 0}, 400.f}};
    CHECK(stream.set_reaches(level));
    auto shows = [&](float x, float zoom, bool one, bool three) {
        Camera cam;
        cam.x = x;
        cam.zoom = zoom;
        stream.select(cam, 960, aspect, 0);
        stream.upload(SIZE_MAX);
        plain.select(cam, 960, aspect, 0);
        plain.upload(SIZE_MAX);
        bool drawn[9]{};
        for (const auto& d : stream.draws()) drawn[d.material_index] = true;
        CHECK_EQ(drawn[1], one);
        CHECK_EQ(drawn[3], three);
        // Nothing else changes.
        for (size_t i = 0; i < f.lods.clusters.size(); ++i) {
            const auto draw = f.lods.clusters[i].draw;
            const bool gone = (draw == 1 && !one) || (draw == 3 && !three);
            const int mine = stream.selection()[i], usual = plain.selection()[i];
            // A draw that was away has no level to stay at, as one that was outside the view.
            if (gone || usual < 0) CHECK_EQ(mine, -1);
            else if (draw == 1 || draw == 3) CHECK(mine >= 0);
            else CHECK_EQ(mine, usual);
        }
    };
    shows(0, 1, true, true);
    shows(-100, 1, true, true);     // at the distance: still drawn
    shows(-101, 1, false, true);
    shows(-301, 1, false, false);
    shows(-301, .5f, false, true);  // the player looks closer: 401 units count as 200.5
    shows(-299, .5f, true, true);   // 399 as 199.5
    shows(-299, 1, false, true);    // the zoom alone makes a new choice
    shows(0, 1, true, true);

    CHECK(stream.set_reaches({level.draws, {}}));
    shows(-301, 1, true, true);
    CHECK(!stream.set_reaches({3, {}}));                                 // fewer draws than the clusters
    CHECK(!stream.set_reaches({level.draws, {{9, {0, 0, 0}, 1.f}}}));     // no such draw
    CHECK(!stream.set_reaches({level.draws, {{1, {0, 0, 0}, 0.f}}}));     // no distance
    CHECK(!stream.set_reaches({level.draws, {{3, {0, 0, 0}, 1.f}, {1, {0, 0, 0}, 1.f}}}));

    // A new scene starts without distances.
    CHECK(stream.set_reaches(level));
    CHECK(stream.reset(f.lods, f.source, &f.centers, opt, gpu.data()+1, f.capacity*2));
    shows(-301, 1, true, true);
}

TEST(draw_reaches_file_round_trip) {
    const std::string path = "draw-reach-test.reach";
    DrawReaches a, b;
    a.sources.resize(2);
    a.sources[1][0] = 7;
    a.levels["One"] = {4, {{0, {1, 2, 3}, 5000.f}, {3, {-1, 0, .5f}, 20000.f}}};
    a.levels["Two"] = {1, {}};
    CHECK(a.write(path));
    CHECK(b.read(path));
    CHECK(b.sources == a.sources);
    CHECK_EQ(b.levels.size(), 2u);
    CHECK_EQ(b.levels["One"].draws, 4u);
    CHECK_EQ(b.levels["One"].rows.size(), 2u);
    CHECK_EQ(b.levels["One"].rows[1].draw, 3u);
    CHECK_EQ(b.levels["One"].rows[1].centre[2], .5f);
    CHECK_EQ(b.levels["One"].rows[1].distance, 20000.f);
    std::FILE* file = std::fopen(path.c_str(), "ab");
    std::fputc(0, file);
    std::fclose(file);
    CHECK(!b.read(path));  // a byte too many
    std::remove(path.c_str());
    CHECK(!b.read(path));
}

TEST(lod_stream_roll_alone_invalidates_visibility) {
    Fixture f;
    f.lods.clusters.front().bounds = {{100, 79, -1}, {102, 81, 1}};
    for (float epsilon : {0.f, .01f}) {
        SceneLodOptions opt;
        opt.index16 = true;
        opt.camera_ang_epsilon = epsilon;
        std::vector<uint16_t> gpu(f.capacity);
        SceneLodStream stream;
        CHECK(stream.reset(f.lods, f.source, &f.centers, opt, gpu.data(), gpu.size() * 2));
        Camera cam;
        stream.select(cam, 960, 960.f / 544.f, 0);
        CHECK(stream.selection().front() >= 0);
        cam.roll = ue_rotator_to_radians(16384);
        stream.select(cam, 960, 960.f / 544.f, 0);
        CHECK_EQ(stream.selection().front(), -1);
        cam.roll = 0.f;
        stream.select(cam, 960, 960.f / 544.f, 0);
        CHECK(stream.selection().front() >= 0);
    }
}

TEST(lod_stream_guard_band_cannot_narrow_a_wide_projection) {
    Fixture f;
    f.lods.clusters.front().bounds = {{100,-1,420},{101,1,421}};
    f.lods.clusters[1].bounds = {{100,590,-1},{101,591,1}};
    SceneLodOptions opt;
    opt.camera_ang_epsilon = .01f;
    std::vector<uint32_t> gpu(f.capacity);
    SceneLodStream stream;
    CHECK(stream.reset(f.lods, f.source, nullptr, opt, gpu.data(), gpu.size()*4));
    Camera cam;
    cam.fov_y = 2.8f;
    float m[16];
    camera_view_projection(cam, 1.f, m);
    CHECK(scene_bounds_visible(f.lods.clusters.front().bounds, m));
    stream.select(cam, 960, 1.f, 0);
    CHECK(stream.selection().front() >= 0);
    CHECK_EQ(stream.selection()[1], -1);
    cam.yaw += .009f;
    camera_view_projection(cam, 1.f, m);
    CHECK(scene_bounds_visible(f.lods.clusters[1].bounds, m));
    stream.select(cam, 960, 1.f, 0);
    CHECK(stream.selection()[1] >= 0);
}

TEST(lod_stream_camera_epsilon_skips_micro_jitter_and_triggers_on_motion) {
    Fixture f;
    SceneLodOptions opt;
    opt.index16 = true;
    opt.camera_pos_epsilon = 12.f;
    opt.camera_ang_epsilon = 0.01f;
    std::vector<uint16_t> gpu(f.capacity);
    SceneLodStream stream;
    CHECK(stream.reset(f.lods, f.source, &f.centers, opt, gpu.data(), gpu.size() * 2));

    Camera cam;
    stream.select(cam, 960, 960.f / 544.f, 0);
    stream.upload(SIZE_MAX);
    const auto base_sel = stream.selection();

    // Micro jitter inside epsilon must not trigger a re-select or dirty any group.
    Camera jitter = cam;
    jitter.x += 2.f;
    jitter.z -= 1.f;
    jitter.yaw += 0.004f;
    jitter.pitch -= 0.003f;
    stream.select(jitter, 960, 960.f / 544.f, 0);
    CHECK_EQ(stream.pending(), 0u);
    CHECK(stream.selection() == base_sel);

    // Turning away past epsilon triggers a full re-select.
    Camera turned = cam;
    turned.yaw += 3.14159f;
    stream.select(turned, 960, 960.f / 544.f, 0);
    CHECK(stream.pending() > 0u);
    CHECK(stream.selection() != base_sel);
}

namespace {
// One drawn character, in the console's 32-byte lines.
struct SkinJob {
    AliceMesh mesh;
    SkinPalette bones;
    std::vector<AliceDrawVertex> out;
    explicit SkinJob(size_t count) : out(count) {
        mesh.bones.resize(2);
        mesh.vertices.resize(count);
        mesh.bind_normals.assign(4 * count, 128);
        for (size_t i = 0; i < count; ++i) {
            auto& v = mesh.vertices[i];
            v.pos = {float(i % 97), float(i % 31), float(i % 13)};
            v.bone[0] = 0;
            v.bone[1] = 1;
            v.weight[0] = i % 3 ? 155 : 255;
            v.weight[1] = i % 3 ? 100 : 0;
            mesh.bind_normals[4 * i] = 255;
        }
        CHECK(alice_prepare_skin_lines(&mesh));
    }
    void run(SkinWorkers& workers, int frame, const std::function<void()>* beside) {
        const std::vector<amr::Mat4> palette{
            alice_actor_matrix_scaled({float(frame), 5.f, 2.f}, frame * 311, 1.f),
            alice_actor_matrix_scaled({3.f, float(frame), 1.f}, frame * -97, 1.f)};
        bones.build(palette);
        const Sp01SkinSegment segment{&mesh, nullptr, nullptr, out.data(), nullptr, &bones};
        Sp01SkinBatch batch{&segment, 1};
        batch.run(workers, beside);
    }
};

struct Scenery {
    Fixture scene;
    std::vector<uint32_t> gpu;
    SceneLodStream stream;
    Scenery() : gpu(scene.capacity) {
        CHECK(stream.reset(scene.lods, scene.source, nullptr, SceneLodOptions{}, gpu.data(),
                           gpu.size() * sizeof gpu[0]));
    }
    void select(int frame) {
        Camera cam;
        cam.x = float(frame % 17) * 30.f;
        cam.y = float(frame % 5) * 40.f - 80.f;
        cam.yaw = float(frame % 63) * .1f;
        stream.select(cam, 960, 960.f / 544.f, 0);
    }
};
}  // namespace

TEST(lod_stream_on_a_skin_lane_matches_the_serial_order) {
    for (unsigned lanes : {1u, 2u}) for (size_t vertices : {0u, 64u, 20000u}) {
        SkinWorkers workers(lanes);
        SkinJob serial_skin(vertices), skin(vertices);
        Scenery serial, beside;
        const auto caller = std::this_thread::get_id();
        for (int frame = 0; frame < 128; ++frame) {
            serial_skin.run(workers, frame, nullptr);
            serial.select(frame);
            int calls = 0;
            const std::function<void()> list = [&] {
                ++calls;
                if (lanes == 1) {
                    CHECK(std::this_thread::get_id() == caller);
                    CHECK(!vertices || skin.out.back().x == serial_skin.out.back().x);
                }
                beside.select(frame);
            };
            skin.run(workers, frame, &list);
            CHECK_EQ(calls, 1);
            CHECK(!vertices || !std::memcmp(skin.out.data(), serial_skin.out.data(), vertices * sizeof skin.out[0]));
            CHECK(beside.stream.selection() == serial.stream.selection());
            serial.stream.upload();
            beside.stream.upload();
            CHECK(beside.gpu == serial.gpu);
            const auto& a = serial.stream.draws();
            const auto& b = beside.stream.draws();
            CHECK(a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), same_draw));
        }
    }
}

TEST(lod_stream_failure_on_a_skin_lane_reaches_the_caller) {
    for (unsigned lanes : {1u, 2u}) {
        SkinWorkers workers(lanes);
        SkinJob whole(5000), skin(5000);
        whole.run(workers, 7, nullptr);
        const std::function<void()> fail = [] { throw std::runtime_error("list"); };
        bool caught = false;
        try { skin.run(workers, 7, &fail); } catch (const std::runtime_error&) { caught = true; }
        CHECK(caught);
        // The other lane still finished the row, and the pool still works.
        CHECK(!std::memcmp(skin.out.data(), whole.out.data(), 5000 * sizeof skin.out[0]));
        int calls = 0;
        const std::function<void()> list = [&] { ++calls; };
        skin.run(workers, 8, &list);
        CHECK_EQ(calls, 1);
    }
}

// scene_app frees a zone's meshes and scenery after render_owner.wait(). By
// then neither lane may hold them. Meant for ThreadSanitizer and
// AddressSanitizer as much as for its own checks.
TEST(lod_stream_on_a_skin_lane_is_joined_before_a_zone_change) {
    struct Zone { SkinJob skin{3000}; Scenery scenery; int drawn = 0; };
    SkinWorkers workers(2);
    auto zone = std::make_unique<Zone>();
    FramePipeline render(true);
    for (int frame = 0; frame < 400; ++frame) {
        render.wait();
        if (frame % 5 == 4) {
            CHECK_EQ(zone->drawn, frame < 5 ? 4 : 5);
            zone = std::make_unique<Zone>();
        }
        render.submit([&workers, z = zone.get(), frame] {
            const std::function<void()> list = [z, frame] { z->scenery.select(frame); };
            z->skin.run(workers, frame, &list);
            z->scenery.stream.upload();
            ++z->drawn;
        });
    }
    render.wait();
}
