#include "vita/skin_ring_layout.h"
#include "test.h"

using namespace amr::vita;

TEST(skin_ring_layout_rebuilds_for_a_different_body_and_outfit) {
    // Title and chapter share three NPC rows, including one unavailable row.
    // Changing the number of outfit parts moves the first NPC's stream index.
    const auto title = layout_skin_ring({0, 3, 1, 2, 5, 0, 2});
    CHECK((title.offsets == std::vector<size_t>{0, 0, 80, 112, 160, 288, 288}));
    CHECK_EQ(title.bytes, size_t(336));

    const auto chapter = layout_skin_ring({7, 1, 2, 3, 4, 5, 0, 2});
    CHECK((chapter.offsets == std::vector<size_t>{0, 176, 208, 256, 336, 432, 560, 560}));
    CHECK_EQ(chapter.bytes, size_t(608));

    const auto pawnless = layout_skin_ring({0, 5, 0, 2});
    CHECK((pawnless.offsets == std::vector<size_t>{0, 0, 128, 128}));
    CHECK_EQ(pawnless.bytes, size_t(176));
    CHECK_EQ(layout_skin_ring({0}).bytes, size_t(0));
}
