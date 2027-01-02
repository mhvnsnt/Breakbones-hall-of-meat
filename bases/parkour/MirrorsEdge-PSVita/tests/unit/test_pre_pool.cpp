#include "test.h"
#include "vita/pre_pool.h"
#include "vita/light_storage.h"

using namespace amr::vita;

TEST(pre_pool_vertex_banks_and_both_sheets_fit) {
    CHECK_EQ(MarkSpace::bank, 98304u);
    CHECK_EQ(MarkSpace::indices, 196608u);
    CHECK_EQ(MarkSpace::bytes, 204800u);
    // Five levels each. The 112-byte file headers never reach the GPU.
    const auto mall = MarkSheets::plan(349184, 10912);
    CHECK_EQ(mall.shine, 349184u);
    CHECK_EQ(mall.bytes, 360096u);
    CHECK_EQ(surface_bytes(mall.bytes, true), 524288u);
    const auto plan = MarkSheets::plan(524288, 11024);
    CHECK_EQ(plan.shine, 524288u);
    CHECK_EQ(plan.bytes, 535312u);
    CHECK_EQ(surface_bytes(plan.bytes, true), 786432u);
    CHECK_EQ(MarkSheets::plan(524288, 0).bytes, 524288u);
    for (size_t i = 1; i < 513; ++i) {
        const auto p = MarkSheets::plan(i, 17);
        CHECK(p.shine >= i && p.shine % 256 == 0);
        CHECK(p.bytes >= p.shine + 17 && p.bytes % 16 == 0);
    }
    CHECK(!MarkSheets::plan(0, 1).bytes);
    CHECK(!MarkSheets::plan(SIZE_MAX, 16).bytes);
    CHECK(!MarkSheets::plan(128, UINT32_MAX).bytes);
}

TEST(pre_pool_hud_streamed_textures_release_video) {
    HudPages pages;
    size_t video = 16;
    for (size_t n : {65536,65536,32768,65536,131072,8192,65536,65536,65536,32768,128,128,1024,
                     262144,65536,65536,65536,4096,512,131072,262144,131072,262144,4096,1024,1024,
                     1024,1024,65536,65536,65536,256,256,4096,262144}) {
        if (!pages.take(n)) video += n;
    }
    CHECK_EQ(pages.used, 1048576u);
    CHECK(!pages.take(262144));
    CHECK_EQ(video, 1272080u);
    CHECK_EQ(surface_bytes(video, true), 1310720u);
    CHECK_EQ(HudPages::user_bytes(video, true), 1273856u);
    CHECK_EQ(HudPages::user_bytes(video, false), 0u);
    CHECK_EQ(HudPages::user_bytes(5 * HudPages::page + 1, true), 0u);
    CHECK_EQ(81788928u + surface_bytes(video, true), 83099648u);
    CHECK_EQ(56623104u - HudPages::user_bytes(video, true), 55349248u);
    CHECK_EQ(surface_bytes(video + pages.used, true) - surface_bytes(video, true), 1048576u);
    CHECK_EQ(2 * depth_bytes(960, 544) - pages.used, 3129344u);
}

TEST(pre_pool_shines_fit_a_full_vertex_bank_and_reset) {
    MeMarkDraw::Shines shines;
    CHECK(!shines.append({}));
    shines.prepare();
    for (size_t i = 0; i < MeMarkDraw::kCorners / 3; ++i)
        CHECK(shines.append({uint16_t(i * 3), 3}));
    CHECK(!shines.append({}));
    CHECK_EQ(shines.size(), 1365u);
    size_t corner = 0;
    for (const auto& one : shines) {
        CHECK_EQ(one.first, corner);
        corner += one.count;
    }
    CHECK_EQ(corner, 4095u);
    shines.clear();
    CHECK(shines.empty());
    CHECK(shines.append({42, 3}));
    CHECK_EQ(shines.begin()->first, 42u);
    CHECK_EQ(shines.end() - shines.begin(), 1);
}

TEST(pre_pool_mark_owner_rollback_reload_and_shutdown) {
    struct Block { int uid = -1; uint8_t* base = nullptr; size_t size = 0; } block;
    int live = 0;
    size_t charged = 0;
    auto drop = [&](Block& b) {
        CHECK_EQ(live, 1);
        delete[] b.base;
        --live;
        b = {};
    };
    for (int attempt = 0; attempt < 4; ++attempt) {
        auto take = [&](Block& b, size_t n) {
            CHECK_EQ(live, 0);
            if (attempt == 0) return false;
            b = {0, new uint8_t[n], n};
            ++live;
            return true;
        };
        auto copy = [&](uint8_t* at, size_t room) {
            CHECK_EQ(room, 524288u);
            at[room-1] = 37;
            return attempt != 1;
        };
        const auto p = MarkSheets::plan(524288, 11024);
        CHECK_EQ(p.open(block, charged, take, drop, copy), attempt >= 2);
        CHECK_EQ(charged, attempt < 2 ? 0u : p.bytes);
        CHECK_EQ(live, int(attempt >= 2));
        if (block.base) {
            block.base[p.shine] = 11;
            block.base[p.bytes-1] = 22;
            CHECK_EQ(block.base[524287], 37);
        }
    }
    MarkSheets::close(block, charged, drop);
    MarkSheets::close(block, charged, drop);
    CHECK_EQ(charged, 0u);
    CHECK_EQ(live, 0);
}
