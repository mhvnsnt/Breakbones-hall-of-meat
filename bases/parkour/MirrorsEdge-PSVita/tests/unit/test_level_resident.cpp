#include "core/me_campaign.h"
#include "vita/level_resident.h"
#include "vita/pre_pool.h"
#include "vita/me_level_display.h"
#include "vita/me_scene_material.h"
#include "vita/scene_batch.h"
#include "../../tools/packed_image.h"
#include "../../tools/scene_weld.h"
#include "../../tools/level_budget.h"
#include "test.h"

#include <chrono>
#include <cstring>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <set>
#include <sstream>

namespace {
using namespace amr::vita;
using namespace amr::vita::levels;

TEST(level_resident_image_runs_limit_gaps_and_leave_large_images_direct) {
    std::vector<levels::Image> images(5);
    images[2].span = {0, 16384, 400};
    images[0].span = {0, 1024, 400 + 16384 + 4096};
    images[3].span = {0, 4096, 30000};
    images[1].span = {0, ImageRun::limit, 34096};
    images[4].span = {0, ImageRun::limit * 2, 34096 + ImageRun::limit};
    const std::vector<unsigned> order{2, 0, 3, 1, 4};
    const auto first = image_run(images, order, 0);
    CHECK_EQ(first.next, 2u);
    CHECK_EQ(first.span.file, 400u);
    CHECK_EQ(first.span.bytes, 16384u + 4096u + 1024u);
    CHECK_EQ(image_run(images, order, 2).next, 3u);
    CHECK_EQ(image_run(images, order, 3).next, 4u);
    CHECK_EQ(image_run(images, order, 4).next, 5u);
}

TEST(level_resident_reuses_only_unchanged_views_across_publications) {
    struct View { unsigned id; int* data; };
    ImageViews<View> cache;
    cache.reset(1001);
    std::vector<View> table;
    std::vector<unsigned> ids;
    int storage[1002];
    unsigned made = 0;
    bool move = false, fail = false;
    auto bind = [&] {
        made = 0;
        return cache.bind(ids, table, [&](unsigned id) { return storage + (move && !id ? 1001 : id); },
            [](const View& v) { return v.data; }, [&](unsigned id, int* ptr, View& v) {
                ++made;
                v = {id, ptr};
                return !fail;
            });
    };
    for (unsigned i = 0; i < 980; ++i) ids.push_back(i);
    CHECK(bind() && made == 980);
    table.push_back({1000, storage});  // private material view
    std::reverse(ids.begin(), ids.end());
    for (unsigned i = 980; i < 1000; ++i) ids.push_back(i);
    CHECK(bind() && made == 20 && table.size() == ids.size());
    for (size_t i = 0; i < ids.size(); ++i) CHECK(table[i].id == ids[i]);
    move = true;
    fail = true;
    CHECK(!bind() && table[979].data == storage);
    fail = false;
    CHECK(bind() && made == 1 && table[979].data == storage + 1001);
    ids = {999};
    CHECK(bind() && !made);
    ids = {0, 999};
    CHECK(bind() && made == 1);
    cache.reset(1001);
    CHECK(bind() && made == 2);
}

struct Host : Allocator {
    size_t count = 0, bytes[3]{}, physical_limit = 26*MiB;
    bool take(Block& b) override {
        if (b.memory == Memory::Contiguous && bytes[1]+b.reserved() > physical_limit) return false;
        b.base = new uint8_t[b.reserved()];
        ++count;
        bytes[unsigned(b.memory)] += b.reserved();
        return true;
    }
    void give(Block& b) override {
        delete[] b.base;
        bytes[unsigned(b.memory)] -= b.reserved();
        --count;
    }
};

TEST(level_pools_allow_whole_light_pages_in_either_overflow_bank) {
    for (bool phy : {true, false}) {
        Host host;
        {
            Pools pools(host);
            Header h;
            h.capacity[Index] = h.capacity[Texture] = 128;
            h.capacity[Lod] = lod_split+4;
            h.capacity[Light] = 4*page_size;
            CHECK(pools.init(h, MiB/2 + page_size, phy, nullptr));
            CHECK(pools.placement(Light, {0, page_size}) == Memory::Video);
            CHECK(pools.placement(Light, {page_size, page_size}) ==
                  (phy ? Memory::Contiguous : Memory::User));
            CHECK(pools.placement(Light, {3*page_size, page_size}) == Memory::User);
            CHECK(host.bytes[0] == MiB/2 + page_size);
            CHECK(host.bytes[1] == lod_split + (phy ? 4 : 0)*MiB);
            CHECK(host.bytes[2] == (phy ? 8 : 12)*MiB + 4096);
            CHECK(!pools.claim(Light, {page_size - 16, 32}));
        }
        CHECK(!host.count);
        Pools full(host);
        Header h;
        h.capacity[Index] = h.capacity[Texture] = 1;
        CHECK(!full.init(h, MiB/2 - 1, true, nullptr));
        CHECK(!host.count);
    }
}

TEST(me_stream_release_profiles_match_gxm_allocations) {
    CHECK(me_default_haze && me_default_bloom && me_default_cheap);
    CHECK(video_depth(true, false, true));
    CHECK(!video_depth(true, false, false));
    CHECK(!video_depth(false, false, true));
    const auto light = surface_bytes(LightStorage::plan(true, true, false, true, false).bytes, true);
    const auto depth = surface_bytes(depth_bytes(960, 544), true);
    const auto released = surface_bytes(depth_bytes(960, 544), false);
    CHECK_EQ(light, 1048576u);
    CHECK_EQ(depth, 2097152u);
    CHECK_EQ(released, 2088960u);
    const auto flight = flight_estimate();
    CHECK_EQ(flight.free[0].front() + light + depth, 82u * MiB);
    CHECK_EQ(flight.free[1].front(), 26u * MiB);
    CHECK_EQ(flight.free[2].front() - released, 50u * MiB);

    // Vita d595d4ae before_pools. Credit no video gain and charge the
    // remaining HUD block at its actual USER page alignment.
    constexpr unsigned video_mib[] = {78, 77, 78, 77, 78, 78, 79, 77, 78};
    constexpr unsigned user_mib[] = {55, 53, 54, 53, 54, 55, 53, 54, 52};
    for (unsigned chapter = 1; chapter <= 9; ++chapter) {
        const std::string suffix = chapter == 1 ? "" : "-sp0" + std::to_string(chapter);
        std::ifstream file(AMR_SOURCE_DIR "/games/mirrors-edge" + suffix + ".json");
        const std::string json((std::istreambuf_iterator<char>(file)), {});
        const auto key = json.find("\"free\"");
        const auto start = json.find('[', key);
        CHECK(start != std::string::npos);
        if (start == std::string::npos) continue;
        std::istringstream input(json.substr(start + 1));
        uint32_t video = 0, phy = 0, user = 0;
        char a = 0, b = 0, end = 0;
        CHECK((input >> video >> a >> phy >> b >> user >> end) && a == ',' && b == ',' && end == ']');
        CHECK_EQ(video, video_mib[chapter - 1] * MiB);
        CHECK_EQ(phy, 26u * MiB);
        CHECK_EQ(user + 1273856u, user_mib[chapter - 1] * MiB);
    }
}

TEST(me_stream_post_effects_charge_separate_video_blocks) {
    CHECK_EQ(release_video - haze_video, 512u * 1024);
    CHECK_EQ(diffuse_reserve, objectives_video + 2 * MiB);
    auto p = flight_estimate();
    const auto video = p.free[0].front();
    charge_video(p, fog_video);
    CHECK_EQ(p.free[0].front(), video - 256u * 1024);
    CHECK_EQ(p.free[1].front(), 26u * MiB);
    CHECK_EQ(p.free[2].front(), 50u * MiB + 2088960u);

    p.free[0] = {128 * 1024, 256 * 1024};
    charge_video(p, fog_video);
    CHECK_EQ(p.free[0][0], 128u * 1024);
    CHECK_EQ(p.free[0][1], 0u);
    bool refused = false;
    try { charge_video(p, fog_video); }
    catch (const std::runtime_error&) { refused = true; }
    CHECK(refused);
}

TEST(me_stream_mall_rejects_the_extra_user_light_page) {
    // The second g29 cook passed the video check alone. Its twentieth
    // full light page plus the worker stacks cannot fit the g28 sample.
    Header h;
    h.capacity[Vertex] = 44790096;
    h.capacity[Index] = 8824100;
    h.capacity[Texture] = 9480960;
    h.capacity[Light] = 85458944;
    h.capacity[Lod] = 11626265;
    LevelBudget p;
    p.free[0] = {81 * MiB - haze_video};
    p.free[1] = {26 * MiB};
    p.free[2] = {50 * MiB + release_user_released};
    BudgetAllocator tight(p);
    Pools rejected(tight);
    CHECK(!admit(h, p, tight, rejected));

    // Replay with room to measure the full request, including the stacks.
    p.free[2].front() += page_size;
    BudgetAllocator memory(p);
    Pools pools(memory);
    CHECK(admit(h, p, memory, pools));
    CHECK_EQ(p.free[2].front() - memory.available(Memory::User), 58032128u);
    CHECK_EQ(memory.available(Memory::Video) - objectives_video, 2359296u);
    CHECK(pools.placement(Light, {19 * page_size, page_size}) == Memory::User);
}

TEST(me_stream_mall_fog_keeps_a_contiguous_block_and_the_objectives_page) {
    Directory d;
    auto& h = d.header;
    h.capacity[Vertex] = 44776272;
    h.capacity[Index] = 8824100;
    h.capacity[Texture] = 9480960;
    h.capacity[Light] = 81920000;
    h.capacity[Lod] = 11622873;
    LevelBudget p;
    p.free[0] = {80740352};
    p.free[1] = {26 * MiB};
    const auto tail = 19 * page_size;
    // Even when a whole USER page fits, split first.
    d.images.resize(1);
    d.images[0].light = 1;
    d.images[0].span = {tail, MiB/2};
    for (auto extra : {0u, page_size}) {
        p.free[2] = {54525952 + extra};
        BudgetAllocator memory(p);
        Pools pools(memory);
        const bool fits = admit(h, p, memory, pools, nullptr, &d);
        CHECK(fits);
        if (!fits) continue;
        CHECK(pools.placement(Light, {tail, MiB}) == Memory::Contiguous);
        CHECK(pools.placement(Light, {tail + MiB, MiB}) == Memory::Video);
        CHECK(!pools.claim(Light, {tail + MiB - 16, 32}));
        CHECK_EQ(memory.available(Memory::Video), video_reserve);
        CHECK_EQ(memory.available(Memory::Contiguous), MiB);
        CHECK_EQ(memory.available(Memory::User), 704512u + extra);
    }

    // A genuine 2 MiB image rules out the smaller split.
    d.images[0].span.bytes = 2 * MiB;
    BudgetAllocator whole(p);
    Pools fallback(whole);
    CHECK(admit(h, p, whole, fallback, nullptr, &d));
    CHECK(fallback.placement(Light, {tail, 2 * MiB}) == Memory::User);
    CHECK_EQ(whole.available(Memory::Contiguous), 2u * MiB);
}

TEST(me_stream_srgb_flight_keeps_two_video_mib_after_bloom_and_objectives) {
    Directory d;
    auto& h = d.header;
    h.capacity[Vertex] = 37543008;
    h.capacity[Index] = 7135716;
    h.capacity[Texture] = 13998848;
    h.capacity[Light] = 62783488;
    h.capacity[Lod] = 11102213;
    d.images.emplace_back().desc.flags = 5;
    auto p = flight_estimate();
    p.free[0] = {82*MiB - haze_video - MiB/2};  // bloom, already paid at before_pools
    BudgetAllocator memory(p);
    Pools pools(memory);
    const bool fits = admit(h, p, memory, pools, nullptr, &d);
    CHECK(fits);
    if (!fits) return;
    CHECK(pools.claim(Index, {0, h.capacity[Index]}));
    CHECK(pools.placement(Light, {13*page_size, page_size}) == Memory::Contiguous);
    CHECK_EQ(memory.available(Memory::Video) - objectives_video, 5*MiB + MiB/2);
    CHECK_EQ(memory.available(Memory::Contiguous), 7u*MiB);
    CHECK_EQ(memory.available(Memory::User), 16318464u);
}

TEST(me_stream_partial_light_page_uses_both_remaining_banks) {
    // Measured SP05 sRGB pack, including the final LOD and light spans.
    Directory d;
    auto& h = d.header;
    h.capacity[Vertex] = 44806608;
    h.capacity[Index] = 8828708;
    h.capacity[Texture] = 10888192;
    h.capacity[Light] = 81920000;
    h.capacity[Lod] = 11590489;
    d.levels.resize(2);
    d.levels[0].lod = {11410304, 180185};
    d.levels[0].indices = {8597760, 217038};
    d.levels[1].indices = {8814848, 13860};
    const auto tail = 19 * page_size;
    d.images.resize(1);
    d.images[0].light = 1;
    d.images[0].span = {tail + 2 * MiB, MiB/8};
    d.images.emplace_back().desc.flags = 5;
    LevelBudget p;
    p.free[1] = {26 * MiB};
    constexpr uint32_t bloom = 81*MiB - haze_video - MiB/2;
    for (auto video : {82313216u, bloom, 80740352u}) {
        const bool spill = video < 82313216;
        p.free[0] = {video};
        p.free[2] = {video == 80740352 ? 54525952u : 54517760u};
        BudgetAllocator memory(p);
        Pools pools(memory);
        const bool fits = admit(h, p, memory, pools, nullptr, &d);
        CHECK(fits);
        if (!fits) continue;
        CHECK(pools.placement(Lod, d.levels[0].lod) == Memory::User);
        CHECK(pools.placement(Light, {tail, 2 * MiB}) == Memory::Contiguous);
        CHECK(pools.placement(Light, d.images[0].span) == (spill ? Memory::User : Memory::Video));
        CHECK(pools.claim(Index, {0, h.capacity[Index]}));
        CHECK(pools.placement(Index, {0, 1}) == Memory::Video);
        CHECK(!pools.claim(Light, {tail + 2 * MiB - 16, 32}));
        CHECK_EQ(memory.available(Memory::Video), spill ? video - 75 * MiB : 3407872u);
        CHECK_EQ(memory.available(Memory::Contiguous), MiB);
        CHECK_EQ(memory.available(Memory::User), spill ? p.free[2].front() - 54165504u : 483328u);
        if (video == bloom) CHECK_EQ(memory.available(Memory::Video) - objectives_video, 2u*MiB);
    }
    // Same spans with the measured marks-on budget, including the three
    // worker stacks. Also check the conservative whole-MiB projection.
    for (bool exact : {false, true}) {
        const auto sheets = MarkSheets::plan(349184, 10912);
        const uint32_t saved = surface_bytes(349184, true) + surface_bytes(10912, true) - surface_bytes(sheets.bytes, true);
        LevelBudget packed;
        packed.free[0] = {80740352u + uint32_t(HudPages::capacity) + (exact ? saved : 0)};
        packed.free[1] = {26 * MiB};
        packed.free[2] = {53477376u + (exact ? uint32_t(2 * depth_bytes(960, 544) - HudPages::capacity) : MiB)};
        BudgetAllocator memory(packed);
        Pools pools(memory);
        CHECK(admit(h, packed, memory, pools, nullptr, &d));
        CHECK_EQ(memory.available(Memory::Video) - objectives_video, 2 * MiB);
        CHECK_EQ(memory.available(Memory::Contiguous), MiB);
        CHECK_EQ(memory.available(Memory::User), exact ? 2572288u : 360448u);
    }
    // Mall before_pools on d595d4ae. Moving the rest of the HUD also
    // moves the light tail back to video, so account for both changes.
    for (bool moved : {false, true}) {
        LevelBudget mall;
        mall.free[0] = {81788928u + (moved ? uint32_t(surface_bytes(1272080, true)) : 0u)};
        mall.free[1] = {27262976u};
        mall.free[2] = {56623104u - uint32_t(HudPages::user_bytes(1272080, moved))};
        BudgetAllocator memory(mall);
        Pools pools(memory);
        CHECK(admit(h, mall, memory, pools, nullptr, &d));
        CHECK_EQ(memory.available(Memory::Video) - objectives_video, (moved ? 3u : 2u) * MiB);
        CHECK_EQ(memory.available(Memory::User), moved ? 1314816u : 2457600u);
        CHECK_EQ(memory.available(Memory::Contiguous), MiB);
    }
    LevelBudget conservative;
    conservative.free[0] = {81788928u};
    conservative.free[1] = {27262976u};
    conservative.free[2] = {55349248u};
    BudgetAllocator floor(conservative);
    Pools bounded(floor);
    CHECK(admit(h, conservative, floor, bounded, nullptr, &d));
    CHECK_EQ(floor.available(Memory::Video) - objectives_video, 2 * MiB);
    CHECK_EQ(floor.available(Memory::User), 1183744u);
    // A light image across the midpoint needs the original one-MiB cut.
    d.images[0].span = {tail + 2 * MiB - 16, 32};
    LevelBudget wide;
    wide.free[0] = {83099648u};
    wide.free[1] = {27262976u};
    wide.free[2] = {55349248u};
    BudgetAllocator intact(wide);
    Pools original(intact);
    CHECK(admit(h, wide, intact, original, nullptr, &d));
    CHECK(original.placement(Lod, d.levels[0].lod) == Memory::Contiguous);
    CHECK(original.placement(Light, d.images[0].span) == Memory::Video);
    d.images[0].span = {tail + 2 * MiB, MiB/8};
    // A LOD from another set crosses the proposed boundary. Neither
    // stream can be split, even though the sum of the free bytes fits.
    d.levels[1].lod = {11302592, 120000};
    BudgetAllocator crossed(p);
    Pools unsplit(crossed);
    CHECK(!admit(h, p, crossed, unsplit, nullptr, &d));
    d.levels[1].lod = {};
    p.free[1] = {25 * MiB};
    BudgetAllocator tight(p);
    Pools rejected(tight);
    CHECK(!admit(h, p, tight, rejected, nullptr, &d));
}

TEST(me_stream_split_rolls_back_when_the_video_hole_is_too_small) {
    Header h;
    h.capacity[Light] = 2 * MiB + MiB/8;
    LevelBudget p;
    p.free[0] = {MiB/8, MiB/8, MiB/8};
    p.free[1] = {3 * MiB};
    p.free[2] = {3 * MiB};
    BudgetAllocator memory(p);
    Pools pools(memory);
    CHECK(pools.init(h, MiB/4, true, nullptr));
    CHECK_EQ(pools.blocks().size(), 2u);
    CHECK_EQ(memory.available(Memory::Contiguous), MiB);
    CHECK_EQ(memory.peak[1], 2u * MiB);
    CHECK_EQ(memory.available(Memory::User), 3 * MiB - MiB/8);
}

TEST(me_stream_objectives_leave_a_mib_after_light_page_spill) {
    auto profile = flight_estimate();
    profile.video_limit = 80 * MiB;
    CHECK_EQ(level_video_limit(video_reserve - 1, profile.video_limit), 0u);
    CHECK_EQ(level_video_limit(82 * MiB, profile.video_limit), 80u * MiB);
    Header h;
    h.capacity[Texture] = 18 * MiB;
    h.capacity[Light] = 15 * page_size;
    BudgetAllocator memory(profile);
    Pools pools(memory);
    CHECK(admit(h, profile, memory, pools));
    CHECK_EQ(memory.peak[0], 18 * MiB + 14 * page_size);
    CHECK_EQ(memory.peak[1], page_size);
    CHECK(memory.available(Memory::Video) > objectives_video + MiB);

    // Enough bytes in total, but no single hole can hold the page.
    profile.free[0] = {MiB/2, MiB/2, MiB/2, MiB/2};
    BudgetAllocator split(profile);
    Pools empty(split);
    CHECK(!admit(Header{}, profile, split, empty));
}

TEST(level_pools_admission_counts_holes_stack_reserve_and_zone_owners) {
    Header h;
    h.capacity[Vertex] = 39644976;
    h.capacity[Index] = 7014272;
    h.capacity[Texture] = 9498976;
    h.capacity[Light] = 70385664;
    h.capacity[Lod] = 33984542;
    LevelBudget p;
    p.free[0] = {82*MiB};
    p.free[1] = {26*MiB};
    p.free[2] = {55*MiB};
    p.video_limit = 80*MiB;
    auto fits = [&] {
        BudgetAllocator memory(p);
        Pools pools(memory);
        if (!admit(h, p, memory, pools)) return false;
        CHECK_EQ(memory.peak[0], 80*MiB);
        if (p.phy_lights && p.free[1].front()) {
            CHECK_EQ(memory.peak[1], 25*MiB);
            CHECK_EQ(memory.largest(1), MiB);
            CHECK_EQ(memory.peak[2], 51613696u);
        } else if (p.free[1].front()) {
            CHECK_EQ(memory.peak[1], 21*MiB);
            CHECK_EQ(memory.peak[2], 54890496u);
        } else {
            CHECK_EQ(memory.peak[1], 0u);
            CHECK_EQ(memory.peak[2], 54890496u + 21*MiB);
        }
        return true;
    };
    CHECK(fits());
    p.phy_lights = false;
    CHECK(fits());
    p.phy_lights = true;
    p.zone_blocks = 1;
    CHECK(!fits());
    p.zone_blocks = 0;
    p.free[2] = {32*MiB, 23*MiB};
    CHECK(!fits());
    p.free[2] = {55*MiB};
    p.free[1] = {0};
    CHECK(!fits());
    p.free[2] = {80*MiB};
    CHECK(fits());
    p.free[0] = {16*MiB};
    CHECK(!fits());
}

TEST(level_pools_static_slots_recover_after_random_release) {
    Host host;
    host.physical_limit = 0;
    {
        Pools pools(host);
        Header h;
        for (auto& bytes : h.capacity) bytes = 65536;
        CHECK(pools.init(h, MiB/2, true, nullptr));
        CHECK(pools.placement(Light, {0, 256}) == Memory::User);
        CHECK(pools.placement(Index, {0, 256}) == Memory::Video);
        std::mt19937 rng(732);
        std::vector<Span> spans;
        for (unsigned p = 0; p < 65536; p += 4096) spans.push_back({p, 4096});
        for (unsigned turn = 0; turn < 300; ++turn) {
            for (unsigned i = 0; i < PoolCount; ++i) {
                std::shuffle(spans.begin(), spans.end(), rng);
                for (auto s : spans) CHECK(pools.claim(i, s));
                CHECK(!pools.claim(i, {1, 8192}));
                CHECK(pools.largest(i) == 0);
                std::shuffle(spans.begin(), spans.end(), rng);
                for (auto s : spans) pools.release(i, s);
                CHECK(pools.largest(i) == 65536);
                CHECK(!pools.used(i));
            }
        }
    }
    CHECK(host.count == 0);
}

SceneLodOptions options() {
    SceneLodOptions o;
    o.enabled = o.index16 = o.index_cdram = true;
    o.cull_pixels = 14;
    return o;
}

TEST(level_resident_weld_preserves_attribute_seams_and_window_endpoints) {
    SceneData scene;
    scene.vertices.resize(7);
    scene.vertices[2].x = -0.f;
    scene.vertices[3].u = 1;
    scene.vertices[4].reserved = 1;
    scene.vertices[5].v2 = 1;
    scene.draws.resize(2);
    scene.draws[0].vertex_count = 6;
    scene.draws[1].first_vertex = 6;
    scene.draws[1].vertex_count = 1;
    SceneLods lod;
    lod.groups = {0};
    lod.indices = {0, 1, 2, 3, 4, 5, 6, 6, 6};
    lod.clusters.resize(2);
    lod.clusters[0].count[0] = 6;
    lod.clusters[1].draw = 1;
    lod.clusters[1].first[0] = 6;
    lod.clusters[1].count[0] = 3;
    std::vector<SceneVertex> vertices;
    std::vector<SceneDraw> draws;
    packing::weld(scene, lod, draws, vertices);
    CHECK_EQ(vertices.size(), 6u);
    CHECK_EQ(draws[1].first_vertex, 5u);
    const uint32_t expected[] = {0,0,1,2,3,4,5,5,5};
    CHECK(std::equal(lod.indices.begin(), lod.indices.end(), expected));
    draws[1].first_vertex = 65535;
    CHECK(!packing::window_endpoints(draws, lod)[0]);
    draws[1].vertex_count = 2;
    const auto protected_pair = packing::window_endpoints(draws, lod);
    CHECK(protected_pair[0] && protected_pair[1]);
    draws[1].first_vertex = 65536 + draws[0].vertex_count;
    CHECK(!packing::window_endpoints(draws, lod)[0]);
}

TEST(level_resident_weld_keeps_separate_u16_windows) {
    // Removing duplicates from an intervening draw puts the two triangles
    // within physical U16 reach. The old window split must survive.
    std::vector<SceneDraw> draws(3);
    for (unsigned i = 0; i < draws.size(); ++i) {
        draws[i].first_vertex = i*3;
        draws[i].vertex_count = 3;
    }
    const uint32_t group = 0;
    SceneLodCluster clusters[2]{};
    clusters[0].count[0] = clusters[1].count[0] = 3;
    clusters[1].draw = 2;
    const uint16_t words[] = {2,0,1};
    const LodView view{{&group,1},{clusters,2},{},{},{words,3}};
    auto o = options();
    o.merge = true;
    for (float extent : {0.f, 1000.f}) {
        o.merge_extent = extent;
        SceneLodStream stream;
        uint16_t indices[6]{};
        CHECK(stream.reset_view(view, draws, nullptr, o, indices, sizeof indices));
        CHECK_EQ(stream.draws().size(), 1u);
        CHECK(stream.reset_view(view, draws, nullptr, o, indices, sizeof indices, {0,3,65539}));
        CHECK_EQ(stream.draws().size(), 2u);
        for (unsigned i = 0; i < 2; ++i) {
            CHECK_EQ(stream.draws().at(i).first_vertex, i*6);
            CHECK_EQ(stream.draws().at(i).index_count, 3u);
            CHECK(!std::memcmp(indices+i*3, words, sizeof words));
        }
        CHECK(!stream.reset_view(view, draws, nullptr, o, indices, sizeof indices, {0,2,65539}));
    }
}

TEST(level_resident_first_user_layout_and_coalesced_reads) {
    const char* path = std::getenv("ME_LEVEL_PACK_NEW");
    if (!path) { amrtest::skip("set ME_LEVEL_PACK_NEW to a newly cooked Flight pack"); return; }
    Host host;
    Resident display(host);
    std::string why;
    if (!display.open(path, 80*MiB, true, options(), nullptr, why)) throw std::runtime_error(why);
    const auto& d = display.directory();
    std::set<unsigned> seen;
    uint32_t end = 0;
    for (const auto& level : d.levels) {
        for (unsigned j = 0; j < level.count; ++j) {
            const auto id = d.refs[level.first + j];
            if (!seen.insert(id).second) continue;
            const auto& span = d.images[id].span;
            if (end) CHECK_EQ(span.file, end);
            end = span.file + span.bytes;
        }
    }
    CHECK_EQ(seen.size(), d.images.size());
    const auto& spec = *amr::campaign::chapter_for_id("SP01b");
    unsigned old_reads = 0;
    for (const auto& zone : spec.zones) {
        if (!display.update(zone, zone, [] {}, why)) throw std::runtime_error(why);
        seen.clear();
        for (const auto& level : d.levels) {
            if (std::find(zone.begin(), zone.end(), level.name) == zone.end()) continue;
            for (unsigned j = 0; j < level.count; ++j) {
                const auto id = d.refs[level.first + j];
                if (seen.insert(id).second) old_reads += 1 + (d.images[id].span.bytes - 1) / (128 * 1024);
            }
        }
        if (!display.update({}, {}, [] {}, why)) throw std::runtime_error(why);
    }
    CHECK(display.image_reads < display.images_loaded);
    CHECK(display.image_seeks < display.image_reads);
    std::printf("    images=%u old_reads=%u reads=%u seeks=%u\n",
                display.images_loaded, old_reads, display.image_reads, display.image_seeks);
}

TEST(level_resident_requires_matching_zone_digests) {
    const char* path = std::getenv("ME_LEVEL_PACK");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!path || !stage) {
        amrtest::skip("set ME_LEVEL_PACK and ME_FLIGHT_STAGE to check source identities");
        return;
    }
    const auto& spec = *amr::campaign::chapter_for_id("SP01b");
    Directory d;
    std::string why;
    if (!d.open(path, why) || !d.matches(stage, spec.persistent, spec.zones.size(), why, true))
        throw std::runtime_error(why);
    auto hash = d.checksum();
    d.sources.front()[0] ^= 1;
    CHECK(d.checksum() != hash);
    CHECK(!d.matches(stage, spec.persistent, spec.zones.size(), why));
    CHECK(why.find("cook mismatch") != std::string::npos && why.find("/E0/") != std::string::npos);
    d.sources.clear();
    CHECK(!d.matches(stage, spec.persistent, spec.zones.size(), why));
}

TEST(level_resident_every_lod_range_matches_original_sidecars) {
    const char* path = std::getenv("ME_LEVEL_PACK");
    const char* root = std::getenv("ME_LEVEL_CHUNKS");
    if (!path || !root) {
        amrtest::skip("set ME_LEVEL_PACK and ME_LEVEL_CHUNKS for all LOD ranges");
        return;
    }
    Directory dir;
    std::string why;
    if (!dir.open(path, why)) throw std::runtime_error(why);
    std::ifstream pack(path, std::ios::binary);
    uint64_t ranges = 0, indices = 0, stored = 0;
    for (const auto& l : dir.levels) {
        if (!l.vertices.bytes) continue;
        const auto vsc = (std::filesystem::path(root) / (std::string(l.name)+".vsc")).string();
        SceneData scene;
        SceneLods ref;
        if (!load_scene_file(vsc, &scene, &why) ||
            !load_scene_lods(vsc+".vsl", vsc, scene, &ref, &why))
            throw std::runtime_error(why);
        SceneData mapped;
        std::vector<SceneDraw> draws;
        std::vector<SceneVertex> vertices;
        if (dir.header.version == '3') {
            if (!batch_irradiance_scene(std::move(scene), &mapped, &why, true)) throw std::runtime_error(why);
            draws.resize(mapped.draws.size());
            pack.seekg(l.metadata.file+16);
            for (size_t j = 0; j < draws.size(); ++j) {
                pack.read(reinterpret_cast<char*>(&draws[j]), sizeof(SceneDraw));
                pack.seekg(12, std::ios::cur);
                uint32_t logical;
                pack.read(reinterpret_cast<char*>(&logical), sizeof logical);
                CHECK_EQ(logical, mapped.draws[j].first_vertex);
            }
            vertices.resize(l.vertices.bytes/sizeof(SceneVertex));
            pack.seekg(l.vertices.file);
            if (!pack.read(reinterpret_cast<char*>(vertices.data()), l.vertices.bytes))
                throw std::runtime_error("missing welded vertices " + vsc);
        }
        std::vector<uint8_t> data(l.lod.bytes);
        pack.seekg(l.lod.file);
        if (!pack.read(reinterpret_cast<char*>(data.data()), data.size()) ||
            l.groups != ref.groups.size() || l.clusters != ref.clusters.size())
            throw std::runtime_error("LOD table mismatch " + vsc);
        CHECK(!std::memcmp(data.data(), ref.groups.data(), 4*l.groups));
        CHECK(!std::memcmp(data.data()+data.size()-l.groups, ref.exact_groups.data(), l.groups));
        auto* clusters = reinterpret_cast<const SceneLodCluster*>(data.data()+4*l.groups);
        auto* local = reinterpret_cast<const uint16_t*>(clusters+l.clusters);
        auto* absolute = reinterpret_cast<const uint32_t*>(clusters+l.clusters);
        stored += l.words * (dir.header.version == '1' ? 4 : 2);
        for (size_t i = 0; i < l.clusters; ++i) {
            const auto& original = ref.clusters[i];
            auto c = clusters[i];
            for (int k = 0; k < 3; ++k) {
                if (c.count[k] != original.count[k] || uint64_t(c.first[k])+c.count[k] > l.words)
                    throw std::runtime_error("LOD count mismatch " + vsc);
                for (unsigned j = 0; j < c.count[k]; ++j) {
                    const auto n = c.first[k]+j;
                    const auto v = ref.indices[original.first[k]+j];
                    if (dir.header.version == '3') {
                        const auto& d = draws.at(original.draw);
                        if (local[n] >= d.vertex_count ||
                            std::memcmp(&vertices.at(d.first_vertex+local[n]), &mapped.vertices[v], sizeof(SceneVertex)))
                            throw std::runtime_error("LOD corner mismatch " + vsc);
                    } else {
                        const auto base = scene.draws.at(original.draw).first_vertex;
                        if ((dir.header.version == '1' ? absolute[n] : base+local[n]) != v)
                            throw std::runtime_error("LOD triangle mismatch " + vsc);
                    }
                }
                c.first[k] = original.first[k];
                ++ranges;
                indices += c.count[k];
            }
            CHECK(!std::memcmp(&c, &original, sizeof c));
        }
    }
    CHECK(indices > 0);
    std::printf("    verified %llu ranges, %llu corners, %llu bytes encoded\n",
                (unsigned long long)ranges, (unsigned long long)indices, (unsigned long long)stored);
}

TEST(level_resident_shard_emission_ramp) {
    const char* stage = std::getenv("ME_SHARD_STAGE");
    if (!stage) { amrtest::skip("set ME_SHARD_STAGE to the packed Shard chapter"); return; }
    const auto path = (std::filesystem::path(stage)/"levels.vlp").string();
    Host host;
    Resident display(host);
    std::string why;
    if (!display.open(path, 80*MiB, true, options(), nullptr, why) ||
        !display.update({"Scraper_Ext_Lgts","Scraper_Heli_Bac"}, {}, [] {}, why))
        throw std::runtime_error(why);
    SceneData scene;
    std::vector<unsigned> textures;
    display.assemble(scene,textures);
    unsigned seen = 0;
    for (const auto* chunk : display.visible()) for (auto draw : chunk->scene.draws) {
        chunk->move(draw);
        if (draw.material_index < 0) continue;
        const auto& m = scene.materials.at(draw.material_index);
        if (m.name != "L_Skydome.Skydomes.M_Skydome_SP09" && m.name != "L_Skydome.Skydomes.M_Skydome_Night") continue;
        ++seen;
        const auto id = textures.at(scene.lightmaps.at(draw.lightmap_index).texture_index);
        const auto& image = display.directory().images.at(id);
        CHECK(!image.light && !image.desc.swizzled);
        CHECK(image.desc.format == uint8_t(amr::TextureFormat::RGB9E5));
        CHECK(display.image_data(id) != nullptr);
    }
    CHECK_EQ(seen,2u);
}

TEST(level_resident_flight_three_runs_and_continue) {
    const char* path = std::getenv("ME_LEVEL_PACK");
    if (!path) { amrtest::skip("set ME_LEVEL_PACK to the Flight display pack"); return; }
    const auto& spec = *amr::campaign::chapter_for_id("SP01b");
    std::string why;
    Host host;
    Resident display(host);
    if (!display.open(path, 80*MiB, true, options(), nullptr, why)) throw std::runtime_error(why);
    auto& pools = display.pools();
    const auto count = host.count;
    size_t largest[PoolCount];
    for (unsigned p = 0; p < PoolCount; ++p) largest[p] = pools.largest(p);
    size_t retirements = 0;
    auto fence = [&] { ++retirements; };
    auto restore = [&] {
        display.clear(fence);
        CHECK(display.gate().entries().empty());
        CHECK(display.visible().empty());
        for (unsigned p = 0; p < PoolCount; ++p) {
            CHECK(pools.largest(p) == largest[p]);
            CHECK(pools.used(p) == 0);
        }
    };
    size_t all_looks = 0;
    auto visit = [&](unsigned current, unsigned next, bool warm = true) {
        const auto& visible = spec.zones[current];
        if (!display.update(visible, spec.zones[next], fence, why)) throw std::runtime_error(why);
        // Let every prediction finish to reach the simultaneous pool peak.
        while (warm && display.pending()) {
            while (!display.completed()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            if (!display.update(visible, spec.zones[next], fence, why)) throw std::runtime_error(why);
        }
        if (warm)
            for (const auto& key : spec.zones[next])
                CHECK(display.gate().entries().at(display.gate().request(key)).display_ready);
        const auto& d = display.directory();
        size_t expected = 0;
        for (const auto& l : d.levels)
            if (l.vertices.bytes && std::find(visible.begin(), visible.end(), l.name) != visible.end())
                ++expected;
        CHECK(display.visible().size() == expected);
        for (auto* chunk : display.visible()) {
            CHECK(chunk->published && chunk->complete);
            CHECK(std::find(visible.begin(), visible.end(), d.levels[chunk->level].name) != visible.end());
        }
        SceneData scene;
        std::vector<unsigned> textures;
        display.assemble(scene, textures);
        size_t looks = 0;
        for (size_t i = 0; i < scene.materials.size(); ++i) {
            const auto& m = scene.materials[i];
            CHECK(m.texture_index < int(textures.size()));
            MeMaterialLook look;
            std::string path;
            size_t slot = 0;
            if (!look.parse(m.name, &path, &slot)) continue;
            ++looks;
            CHECK(slot < i && scene.materials[slot].name == path);
        }
        all_looks += looks;
        std::vector<SceneDraw> draws;
        std::vector<float> centers;
        Camera camera{10732,27865,3115,0,0,1.03f,10,1e6f};
        display.select(camera, 960, 960.f/544, 1.45f);
        display.upload(draws, centers);
        CHECK(centers.size() == draws.size()*3);
        for (const auto& draw : draws) {
            CHECK(draw.first_vertex < d.header.capacity[Vertex]/24);
            CHECK(draw.first_index+draw.index_count <= d.header.capacity[Index]/2);
            CHECK(draw.material_index >= 0 && draw.material_index < int(scene.materials.size()));
            CHECK(draw.lightmap_index < int(scene.lightmaps.size()));
            CHECK(draw.binding_index < int(scene.bindings.size()));
        }
        CHECK(host.count == count);
    };
    for (int run = 0; run < 3; ++run) {
        const unsigned route[] = {0,2,3,4,5,6,7,8,8};
        for (size_t i = 0; i < 8; ++i) visit(route[i], route[i+1]);
        restore();
    }
    CHECK(all_looks > 0);  // the buttons of the lifts
    visit(4,6);
    visit(6,7);
    auto impossible = spec.zones[6];
    for (int zone : {7, 8})
        impossible.insert(impossible.end(), spec.zones[zone].begin(), spec.zones[zone].end());
    // Three zones do not fit. The game goes on with the levels that do, and the first that does not is named.
    CHECK(display.update(impossible, {}, fence, why));
    CHECK(!display.no_room().empty() && display.shortages().too_big > 0);
    CHECK(!display.visible().empty() && display.visible().size() < impossible.size()-1);
    for (const auto* chunk : display.visible()) CHECK(chunk->complete && display.directory().levels[chunk->level].name != display.no_room());
    CHECK(host.count == count);
    restore();
    visit(6,7,false);
    CHECK(display.pending());
    restore();
    visit(4,4);
    restore();
    visit(1,6);
    restore();
    CHECK(retirements >= 27);
    std::printf("    display reads=%zu fixed blocks=%zu video=%zu contiguous=%zu user=%zu\n",
                display.reads(), count, host.bytes[0], host.bytes[1], host.bytes[2]);
}

TEST(level_resident_flight_keeps_connector_after_missing_trigger_2284) {
    const char* path = std::getenv("ME_LEVEL_PACK");
    if (!path) { amrtest::skip("set ME_LEVEL_PACK to the Flight display pack"); return; }
    const auto& spec = *amr::campaign::chapter_for_id("SP01b");
    std::string why;
    Host host;
    Resident display(host);
    if (!display.open(path, 80*MiB, true, options(), nullptr, why)) throw std::runtime_error(why);
    for (unsigned zone : {4,6,7,8}) {
        auto required = spec.zones[zone];
        if (zone != 4) required.push_back("Escape_Off-R1_Spt");
        auto ahead = spec.zones[zone == 4 ? 6 : std::min(zone+1, 8u)];
        if (!display.update(required, ahead, [] {}, why)) throw std::runtime_error(why);
        const auto& visible = display.visible();
        for (const auto& level : display.directory().levels) {
            if (!level.vertices.bytes || std::find(required.begin(), required.end(), level.name) == required.end())
                continue;
            CHECK(std::any_of(visible.begin(), visible.end(), [&](const Chunk* c) {
                return &display.directory().levels[c->level] == &level;
            }));
        }
    }
}

// Without 2210 the office stays through the street. Without 2214 the old
// corridor remains and the next roof connection never arrives.
TEST(level_resident_flight_keeps_neighbours_after_missing_2210_or_2214) {
    const char* path = std::getenv("ME_LEVEL_PACK");
    if (!path) { amrtest::skip("set ME_LEVEL_PACK to the Flight display pack"); return; }
    const auto& zones = amr::campaign::chapter_for_id("SP01b")->zones;
    Host host;
    Resident display(host);
    std::string why;
    if (!display.open(path, 80*MiB, true, options(), nullptr, why)) throw std::runtime_error(why);
    const size_t blocks = host.count;
    std::ifstream file(path, std::ios::binary);
    std::vector<char> bytes;
    auto compare = [&](Span source, const void* data) {
        bytes.resize(source.bytes);
        file.seekg(source.file);
        file.read(bytes.data(), bytes.size());
        CHECK(file && data && !std::memcmp(data, bytes.data(), bytes.size()));
    };
    for (unsigned misses : {1u, 2u, 3u}) {
        for (unsigned zone : {7, 8}) {
            auto visible = zones[zone];
            if (misses & 1)
                visible.insert(visible.end(), {"Escape_Intro-Off_Aud", "Escape_Intro-Off_Spt", "Escape_Off",
                    "Escape_Off_Art", "Escape_Off_Aud", "Escape_Off_LW", "Escape_Off_Lgts", "Escape_Off_Spt"});
            if (misses & 2) {
                visible.erase(std::remove(visible.begin(), visible.end(), "Escape_R1-St1_Spt"), visible.end());
                visible.erase(std::remove(visible.begin(), visible.end(), "Edge_SL01_Mus"), visible.end());
                visible.insert(visible.end(), {"Escape_Off-R1_Aud", "Escape_Off-R1_Slc", "Escape_Off-R1_Slc_Lgts"});
            } else if (zone == 8) visible.push_back("Edge_SL01_Mus");
            const bool ok = display.update(visible, zone == 7 ? zones[8] : Resident::Names{}, [] {}, why);
            if (!ok) std::printf("    missed=%u E%u: %s\n", misses, zone, why.c_str());
            CHECK(ok);
            if (!ok) break;
            CHECK_EQ(host.count, blocks);
            const auto& dir = display.directory();
            const auto& pools = display.pools();
            for (auto* c : display.visible()) {
                const auto& l = dir.levels[c->level];
                compare(l.vertices, pools.address(Vertex, c->vertices));
                compare(l.lod, pools.address(Lod, c->lod));
                for (unsigned i = 0; i < l.count; ++i) {
                    const auto id = dir.refs[l.first + i];
                    compare(dir.images[id].span, display.image_data(id));
                }
            }
            for (const auto& level : display.directory().levels) {
                if (!level.vertices.bytes) continue;
                const bool expected = std::find(visible.begin(), visible.end(), level.name) != visible.end();
                const bool drawn = std::any_of(display.visible().begin(), display.visible().end(), [&](auto* c) {
                    return &display.directory().levels[c->level] == &level;
                });
                CHECK(drawn == expected);
            }
        }
        display.clear([] {});
        for (unsigned pool = 0; pool < PoolCount; ++pool) CHECK_EQ(display.pools().used(pool), 0u);
    }
}

TEST(flight_display_predicts_without_showing_hidden_levels) {
    const auto& spec = *amr::campaign::chapter_for_id("SP01b");
    amr::StreamingState state;
    auto roof = state.add_level("Escape_R1", "Escape_R1", true);
    auto street = state.add_level("Escape_ST1", "Escape_St1");
    LevelDisplay display;
    CHECK(display.sample(spec, state, 6));
    CHECK(display.visible == (Resident::Names{"Escape_p", "Escape_R1"}));
    CHECK(display.ahead == spec.zones[7]);
    CHECK(!display.sample(spec, state, 6));
    state.loaded(street, false);
    CHECK(display.sample(spec, state, 6));
    CHECK(display.visible.size() == 2);
    state.loaded(street, true);
    CHECK(display.sample(spec, state, 6));
    CHECK(display.visible.size() == 3);
    state.unloaded(roof);
    CHECK(display.sample(spec, state, 7));
    CHECK(display.visible == (Resident::Names{"Escape_p", "Escape_St1"}));
    CHECK(display.ahead == spec.zones[8]);
    CHECK(display.sample(spec, state, 8));
    CHECK(display.ahead.empty());
}

// The zones of a table have no order of their own: the story says which one comes next.
TEST(level_display_reads_ahead_in_the_order_of_the_story) {
    std::istringstream table("chapter\tT9\tStory\tOrder_p\t4\n"
                             "level\tOrder_A\t0\nlevel\tOrder_B\t1\nlevel\tOrder_C\t2\nlevel\tOrder_D\t0\t3\n"
                             "checkpoint\ta\t0\t0\ncheckpoint\ta2\t0\t5\ncheckpoint\tb\t1\t10\ncheckpoint\td\t3\t15\n"
                             "default\ta\n");
    CHECK(amr::campaign::add_chapters(table).empty());
    const auto& spec = *amr::campaign::chapter_for_id("T9");
    amr::StreamingState state;
    state.add_level("Order_A", "Order_A", true);
    LevelDisplay display;
    CHECK(display.sample(spec, state, 0));
    CHECK(display.ahead == spec.zones[1]);
    CHECK(display.sample(spec, state, 1));
    CHECK(display.ahead == spec.zones[3]);
    CHECK(display.sample(spec, state, 3));
    CHECK(display.ahead.empty());
    CHECK(display.sample(spec, state, 2));  // no checkpoint of the story is there
    CHECK(display.ahead.empty());
}

// Flight says it in its own description: E1 is a flight past the chase, and E5 is a part of E4.
TEST(level_display_keeps_the_order_of_flight) {
    const auto& spec = *amr::campaign::chapter_for_id("SP01b");
    const int next[] = {2, 6, 3, 4, 6, 6, 7, 8, -1};
    LevelDisplay display;
    for (int zone = 0; zone < 9; ++zone) {
        CHECK(display.sample(spec, amr::StreamingState(), zone));
        CHECK(display.ahead == (next[zone] < 0 ? Resident::Names{} : spec.zones[size_t(next[zone])]));
    }
}

// test_scene_chunks.py compares these source chunks against every zone.
// Continue that comparison through packing, reading, and descriptor remaps.
TEST(level_resident_draws_and_textures_at_every_checkpoint) {
    const char* path = std::getenv("ME_LEVEL_PACK");
    const char* root = std::getenv("ME_LEVEL_CHUNKS");
    if (!path || !root) {
        amrtest::skip("set ME_LEVEL_PACK and ME_LEVEL_CHUNKS to compare resident draws");
        return;
    }
    const auto& spec = *amr::campaign::chapter_for_id("SP01b");
    Host host;
    Resident display(host);
    std::string why;
    if (!display.open(path, 80*MiB, false, options(), nullptr, why)) throw std::runtime_error(why);
    const auto& dir = display.directory();
    const auto& pools = display.pools();
    std::mt19937 rng(5731);
    auto checkpoints = spec.checkpoints;
    std::shuffle(checkpoints.begin(), checkpoints.end(), rng);
    size_t looks = 0, worn = 0;
    for (const auto& cp : checkpoints) {
        auto zone = spec.zones[cp.zone];
        std::shuffle(zone.begin(), zone.end(), rng);
        Resident::Names active;
        for (auto& level : zone) {
            active.push_back(level);
            if (!display.update(active, {}, [] {}, why)) throw std::runtime_error(why);
        }
        SceneData scene;
        std::vector<unsigned> textures;
        display.assemble(scene, textures);
        size_t draws = 0;
        for (const auto& key : zone) {
            const auto vsc = std::filesystem::path(root) / (key+".vsc");
            const auto& visible = display.visible();
            auto it = std::find_if(visible.begin(), visible.end(), [&](const Chunk* c) {
                return key == dir.levels[c->level].name;
            });
            if (!std::filesystem::exists(vsc)) {
                CHECK(it == visible.end());
                continue;
            }
            if (it == visible.end()) throw std::runtime_error("missing level " + key);
            const auto& c = **it;
            const auto& l = dir.levels[c.level];
            SceneData raw, ref;
            if (!load_scene_file(vsc.string(), &raw, &why) ||
                !batch_irradiance_scene(std::move(raw), &ref, &why, true)) throw std::runtime_error(why);
            CHECK(ref.draws.size() == c.scene.draws.size());
            const auto* vertex = pools.address(Vertex, c.vertices);
            uint32_t next = 0;
            for (size_t i = 0; i < ref.draws.size(); ++i) {
                auto src = ref.draws[i];
                const auto& dst = c.scene.draws.at(i);
                CHECK_EQ(next, dst.first_vertex);
                CHECK(dst.vertex_count <= src.vertex_count);
                std::set<std::array<uint8_t, sizeof(SceneVertex)>> unique;
                for (unsigned j = 0; j < src.vertex_count; ++j) {
                    const auto& v = ref.vertices[src.first_vertex+j];
                    if (src.vertex_count != dst.vertex_count) {
                        CHECK(dir.header.version == '3');
                        std::array<uint8_t, sizeof(SceneVertex)> key;
                        std::memcpy(key.data(), &v, key.size());
                        if (!unique.insert(key).second) continue;
                    }
                    if (next >= l.vertices.bytes/sizeof v || std::memcmp(vertex+next*sizeof v, &v, sizeof v))
                        throw std::runtime_error("resident vertex mismatch " + key);
                    ++next;
                }
                CHECK_EQ(next, dst.first_vertex + dst.vertex_count);
                src.first_vertex = dst.first_vertex;
                src.vertex_count = dst.vertex_count;
                CHECK(!(src.flags & kSceneDarkBehind));  // found when the level is read (test_me_beam.cpp)
                src.flags |= dst.flags & kSceneDarkBehind;
                CHECK(!std::memcmp(&src, &dst, sizeof src));
            }
            CHECK_EQ(next*sizeof(SceneVertex), l.vertices.bytes);
            draws += ref.draws.size();
            std::set<unsigned> checked;
            auto image = [&](int local, int remapped) {
                if (local < 0) { CHECK(remapped == -1); return; }
                unsigned id = textures.at(remapped);
                CHECK(dir.refs.at(l.first+local) == id);
                if (!checked.insert(id).second) return;
                const auto& img = dir.images.at(id);
                const auto source = packing::prepare(std::filesystem::path(root) / "textures" / ref.textures.at(local), packing::Layout::Vtp);
                const auto& t = source.texture;
                CHECK(img.desc.format == t.format && img.desc.flags == t.flags && img.desc.levels == t.levels);
                CHECK(img.desc.width == t.width && img.desc.height == t.height && img.desc.swizzled == t.swizzled);
                CHECK(source.bytes.size() == img.span.bytes);
                CHECK(!std::memcmp(source.bytes.data(), display.image_data(id),
                                   source.bytes.size()));
            };
            for (size_t i = 0; i < ref.materials.size(); ++i) {
                const auto& a = ref.materials[i];
                const auto& b = scene.materials.at(c.material+i);
                std::string name = a.name;
                // A look ends with "@<slot>:<values>", and its slot moves with the level. The other names keep every letter: a
                // material that Kismet puts on ends with "@<level>|<component>|<section>|<asked>".
                if (const auto at = name.rfind('@'); at != std::string::npos) {
                    const auto end = name.find_first_not_of("0123456789", at + 1);
                    if (end != std::string::npos && end > at + 1 && name[end] == ':') {
                        const int slot = std::stoi(name.substr(at + 1, end - at - 1)) + c.material;
                        name.replace(at + 1, end - at - 1, std::to_string(slot));
                        ++looks;
                    } else {
                        CHECK_EQ(std::count(name.begin() + at, name.end(), '|'), 3);
                        ++worn;
                    }
                }
                CHECK(a.flags == b.flags && name == b.name && a.runner_actor == b.runner_actor);
                CHECK(!std::memcmp(a.loi_color, b.loi_color, sizeof a.loi_color));
                image(a.texture_index, b.texture_index);
            }
            for (size_t i = 0; i < ref.lightmaps.size(); ++i)
                image(ref.lightmaps[i].texture_index, scene.lightmaps.at(c.light+i).texture_index);
            for (size_t i = 0; i < ref.bindings.size(); ++i) {
                const auto& a = ref.bindings[i];
                const auto& b = scene.bindings.at(c.binding+i);
                CHECK(a.actor == b.actor && a.component == b.component && a.level == b.level);
                CHECK(!std::memcmp(a.baked_actor, b.baked_actor, sizeof a.baked_actor));
            }
        }
        std::printf("    %s E%u draws=%zu textures=%zu\n", cp.name.c_str(), unsigned(cp.zone), draws, textures.size());
        std::shuffle(active.begin(), active.end(), rng);
        while (!active.empty()) {
            active.pop_back();
            if (!display.update(active, {}, [] {}, why)) throw std::runtime_error(why);
        }
        for (unsigned i = 0; i < PoolCount; ++i) CHECK(!pools.used(i));
    }
    std::printf("    %zu names of looks moved, %zu names of worn materials kept\n", looks, worn);
}

TEST(level_resident_short_read_never_publishes) {
    const char* path = std::getenv("ME_LEVEL_PACK");
    if (!path) { amrtest::skip("set ME_LEVEL_PACK to the Flight display pack"); return; }
    namespace fs = std::filesystem;
    const auto file = fs::temp_directory_path() /
        ("level-io-failure-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".vlp");
    Directory d;
    std::string why;
    if (!d.open(path, why)) throw std::runtime_error(why);
    {
        std::ifstream in(path, std::ios::binary);
        std::ofstream out(file, std::ios::binary);
        std::vector<char> table(sizeof(Header) + d.levels.size()*sizeof(Level) +
                                d.images.size()*sizeof(levels::Image) + d.refs.size()*4 + d.source_bytes());
        in.read(table.data(), table.size());
        out.write(table.data(), table.size());
    }
    fs::resize_file(file, d.header.bytes);
    Host host;
    Resident display(host);
    if (!display.open(file.string(), 80*MiB, true, options(), nullptr, why)) throw std::runtime_error(why);
    fs::resize_file(file, sizeof(Header));
    CHECK(!display.update({d.levels.front().name}, {}, [] {}, why));
    CHECK(!why.empty());
    CHECK(display.visible().empty());
    CHECK(display.gate().entries().empty());
    for (unsigned i = 0; i < PoolCount; ++i) CHECK(display.pools().used(i) == 0);
    fs::remove(file);
}

// The same zones read twice: every light map holds the same texels, in the order that its descriptor names.
TEST(level_resident_light_maps_in_the_order_of_the_gpu) {
    const char* path = std::getenv("ME_LEVEL_PACK");
    if (!path) { amrtest::skip("set ME_LEVEL_PACK to the Flight display pack"); return; }
    const auto& spec = *amr::campaign::chapter_for_id("SP01b");
    std::string why;
    Host hosts[2];
    Resident plain(hosts[0]), tiled(hosts[1]);
    light_tiled = false;
    if (!plain.open(path, 80*MiB, true, options(), nullptr, why)) throw std::runtime_error(why);
    light_tiled = true;
    // Also cross the light page boundary imposed by the default haze and objectives.
    const auto limit = level_video_limit(flight_estimate().free[0].front(), 80*MiB);
    const bool opened = tiled.open(path, limit, true, options(), nullptr, why);
    light_tiled = false;
    if (!opened) throw std::runtime_error(why);
    size_t lights = 0;
    for (const auto& zone : spec.zones) {
        if (!plain.update(zone, zone, [] {}, why) || !tiled.update(zone, zone, [] {}, why)) throw std::runtime_error(why);
        SceneData scene, other;
        std::vector<unsigned> ids, others;
        plain.assemble(scene, ids);
        tiled.assemble(other, others);
        CHECK(ids == others);
        for (const auto id : ids) {
            const auto& a = plain.directory().images[id];
            const auto& b = tiled.directory().images[id];
            CHECK(b.desc.swizzled == (a.light ? 1 : a.desc.swizzled));
            std::vector<uint8_t> want(plain.image_data(id), plain.image_data(id) + a.span.bytes);
            if (a.light) {
                ++lights;
                CHECK(!a.desc.swizzled);
                CHECK(amr::gxm_swizzle_mip(plain.image_data(id), a.span.bytes, a.desc.width, a.desc.height, 4, &want, &why));
            }
            CHECK(std::memcmp(want.data(), tiled.image_data(id), want.size()) == 0);
        }
    }
    CHECK(lights > 0);
}

// A compressed picture that a light map names is in the order of the GPU in the pack already. It is read as it is.
TEST(level_resident_compressed_light_map_is_read_as_it_is) {
    const char* path = std::getenv("ME_LEVEL_PACK");
    if (!path) { amrtest::skip("set ME_LEVEL_PACK to the Flight display pack"); return; }
    namespace fs = std::filesystem;
    Directory d;
    std::string why;
    if (!d.open(path, why)) throw std::runtime_error(why);
    // A level with a light map and a compressed picture, which becomes a light map in a page that the level leaves free.
    const Level* level = nullptr;
    unsigned changed = 0;
    for (const auto& l : d.levels) {
        std::set<uint32_t> pages;
        int found = -1;
        for (unsigned j = 0; j < l.count; ++j) {
            const auto id = d.refs[l.first+j];
            const auto& i = d.images[id];
            if (i.light) pages.insert(i.span.start / page_size);
            else if (i.desc.swizzled && i.desc.levels == 1 && i.desc.format <= 3 && i.span.bytes <= page_size) found = int(id);
        }
        uint32_t page = 0;
        while (pages.count(page)) ++page;
        if (pages.empty() || found < 0 || (page + 1) * page_size > d.header.capacity[Light]) continue;
        level = &l;
        changed = unsigned(found);
        d.images[changed].light = 1;
        d.images[changed].span.start = page * page_size;
        break;
    }
    CHECK(level != nullptr);
    if (!level) return;
    d.header.checksum = d.checksum();
    const auto file = fs::temp_directory_path() /
        ("level-bc-light-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".vlp");
    std::vector<uint8_t> stored;
    {
        std::ifstream in(path, std::ios::binary);
        std::ofstream out(file, std::ios::binary);
        const auto table = [&](const auto& a) { out.write(reinterpret_cast<const char*>(a.data()), a.size()*sizeof(a[0])); };
        out.write(reinterpret_cast<const char*>(&d.header), sizeof d.header);
        table(d.levels);
        table(d.images);
        table(d.refs);
        const auto zones = uint32_t(d.sources.size());
        if (zones) { out.write(reinterpret_cast<const char*>(&zones), 4); table(d.sources); }
        const auto copy = [&](Span s) {
            std::vector<uint8_t> data(s.bytes);
            in.seekg(s.file);
            in.read(reinterpret_cast<char*>(data.data()), s.bytes);
            out.seekp(s.file);
            out.write(reinterpret_cast<const char*>(data.data()), s.bytes);
            return data;
        };
        copy(level->metadata); copy(level->vertices); copy(level->lod);
        for (unsigned j = 0; j < level->count; ++j) {
            const auto id = d.refs[level->first+j];
            auto data = copy(d.images[id].span);
            if (id == changed) stored = std::move(data);
        }
    }
    fs::resize_file(file, d.header.bytes);
    for (const bool on : {false, true}) {
        Host host;
        Resident display(host);
        light_tiled = on;
        const bool opened = display.open(file.string(), 80*MiB, true, options(), nullptr, why);
        light_tiled = false;
        if (!opened) throw std::runtime_error(why);
        // The switch counts when the pack is opened, not when a level is read.
        light_tiled = !on;
        const bool shown = display.update({level->name}, {}, [] {}, why);
        light_tiled = false;
        if (!shown) throw std::runtime_error(why);
        const auto& image = display.directory().images[changed];
        CHECK(image.desc.swizzled == 1 && image.desc.format == d.images[changed].desc.format);
        CHECK(std::memcmp(stored.data(), display.image_data(changed), stored.size()) == 0);
    }
    fs::remove(file);
}
} // namespace
