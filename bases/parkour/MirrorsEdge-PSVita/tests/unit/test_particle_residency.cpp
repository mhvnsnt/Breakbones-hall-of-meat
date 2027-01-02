#include "vita/particle_residency.h"
#include "test.h"

#include <vector>

using namespace amr::vita;

namespace {
constexpr size_t mib = levels::MiB, page = particle_page_bytes;
constexpr size_t reserve = 2 * mib;

struct Load {
    size_t video, phy;
    size_t scans = 0, reads = 0, allocations = 0;
    ParticleArena arena{};
    std::array<size_t, ParticleArena::capacity> end{};

    ParticleResidency run(const std::vector<size_t>& sizes, size_t bad = 0) {
        return arena.preload(sizes, video,
            [&](size_t bytes) { ++scans; return bytes; },
            [&](size_t block, size_t bytes, bool contiguous) {
                ++allocations;
                CHECK_EQ(block, arena.count);
                const size_t alignment = contiguous ? mib : page;
                CHECK_EQ(bytes % alignment, size_t(0));
                CHECK(bytes >= alignment && bytes <= particle_arena_limit - arena.reserved);
                auto& bank = contiguous ? phy : video;
                if (bytes % alignment || bytes > bank) return false;
                bank -= bytes;
                if (!contiguous) CHECK(video >= reserve);
                return true;
            },
            [&](size_t bytes, size_t block, size_t offset) {
                CHECK_EQ(offset, end.at(block));
                CHECK(bytes && bytes <= arena.blocks.at(block).size - offset);
                ++reads;
                if (bytes == bad) return false;
                end.at(block) += bytes;
                return true;
            });
    }
};
}

TEST(particle_residency_exact_budget_and_preload) {
    // Measured totals, synthetic splits. Include the objectives reserve.
    for (const auto& sample : std::vector<std::vector<size_t>>{
            {13, 852224, 4}, {32, 2108176, 9}, {22, 1414352, 6}}) {
        std::vector<size_t> files(sample[0], 65536);
        files.back() = sample[1] - (files.size()-1)*65536;
        const size_t arena = sample[2]*page;
        Load load{reserve + arena, 0};
        const auto result = load.run(files);
        CHECK_EQ(result.reserved, arena);
        CHECK_EQ(result.requested, sample[1]);
        CHECK_EQ(result.used, sample[1]);
        CHECK_EQ(result.loaded, files.size());
        CHECK_EQ(load.scans, files.size());
        CHECK_EQ(load.reads, files.size());
        CHECK_EQ(load.allocations, size_t(1));
        CHECK_EQ(load.video, reserve);
        CHECK(!result.contiguous);
    }
}

TEST(particle_residency_objectives_survive_mall_and_smoke) {
    CHECK_EQ(levels::video_reserve, reserve);
    for (size_t free : {size_t(0), reserve-1, reserve, reserve+mib-1, reserve+mib, reserve+2*mib}) {
        Load load{free, mib};
        const auto result = load.run({852224});
        CHECK_EQ(result.loaded, size_t(1));
        CHECK_EQ(result.contiguous, free < reserve+mib);
        const bool smoke = particle_video_room(load.video) >= mib;
        CHECK_EQ(smoke, free >= reserve+2*mib);
        if (smoke) load.video -= mib;
        CHECK(free < reserve ? load.video == free : load.video >= reserve);
    }
}

TEST(particle_residency_phycont_whole_mebibytes) {
    for (size_t bytes : {size_t(2108176), size_t(371344), mib-1, mib, mib+1}) {
        Load load{reserve, 3*mib};
        const auto result = load.run({bytes});
        CHECK(result.contiguous);
        CHECK_EQ(result.reserved, ((bytes-1)/mib+1)*mib);
        CHECK_EQ(result.used, bytes);
        CHECK_EQ(load.allocations, size_t(1));
        CHECK_EQ(load.video, reserve);
    }
    Load limited{reserve, 2*mib};
    const auto result = limited.run({mib, mib, 16});
    CHECK_EQ(result.reserved, 2*mib);
    CHECK_EQ(result.loaded, size_t(2));
    CHECK_EQ(limited.allocations, size_t(2));
}

TEST(particle_residency_fallback_and_exhaustion) {
    Load phy{reserve+page, mib};
    auto result = phy.run({page, 16});
    CHECK(result.contiguous);
    CHECK_EQ(result.reserved, mib);
    CHECK_EQ(result.loaded, size_t(2));
    CHECK_EQ(phy.allocations, size_t(1));
    Load small{reserve+page, 0};
    result = small.run({0, page+16, 1232, page-16, 16}, 1232);
    CHECK_EQ(result.reserved, page);
    CHECK_EQ(result.used, page);
    CHECK_EQ(result.loaded, size_t(2));
    CHECK_EQ(small.reads, size_t(3));
    Load refused{0, 0};
    result = refused.run({page, page});
    CHECK_EQ(result.reserved, size_t(0));
    CHECK_EQ(refused.allocations, size_t(1));
    CHECK_EQ(refused.reads, size_t(0));
    Load empty{page, page};
    CHECK_EQ(empty.run({}).loaded, size_t(0));
    CHECK_EQ(empty.run({0, 0}).loaded, size_t(0));
    CHECK_EQ(empty.allocations, size_t(0));
}

TEST(particle_residency_publication_reuses_tails_and_caps_growth) {
    Load tail{reserve+page, mib};
    CHECK_EQ(tail.run({page-16}).used, page-16);
    CHECK_EQ(tail.run({16}).reserved, size_t(0));
    CHECK_EQ(tail.allocations, size_t(1));
    CHECK_EQ(tail.end[0], page);
    Load load{reserve+page, 4*mib};
    CHECK_EQ(load.run({page-16}).used, page-16);
    const auto added = load.run({0, 16, mib+16});
    CHECK_EQ(added.loaded, size_t(2));
    CHECK_EQ(added.reserved, 2*mib);
    CHECK_EQ(load.end[0], page);
    CHECK_EQ(load.end[1], mib+16);
    CHECK_EQ(load.run({0, 0}).loaded, size_t(0));
    CHECK_EQ(load.reads, size_t(3));
    CHECK_EQ(load.run({mib-16, mib, mib}).reserved, mib);
    CHECK_EQ(load.arena.reserved, 3*mib+page);
    CHECK_EQ(load.run({mib}).loaded, size_t(0));
    CHECK_EQ(load.allocations, size_t(3));
    CHECK_EQ(load.video, reserve);
}

TEST(particle_residency_large_chains_do_not_wrap_or_starve_small_ones) {
    Load load{reserve+particle_arena_limit, 0};
    const auto result = load.run({0xfffffff0u, 32, particle_arena_limit-32, 16});
    CHECK_EQ(result.requested, 0x100000000ull+particle_arena_limit);
    CHECK_EQ(result.used, particle_arena_limit);
    CHECK_EQ(result.loaded, size_t(2));
}
