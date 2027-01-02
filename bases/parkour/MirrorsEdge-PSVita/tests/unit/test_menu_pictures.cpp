#include "test.h"
#include "vita/menu_pictures.h"

using namespace amr::vita;

TEST(menu_pictures_one_for_each_page_after_a_second) {
    MenuPictures p;
    p.hear("scenes given back: 3 objects us=12", 0);
    CHECK(p.take(9000000).empty());
    p.hear("real menu page open: TdMainMenu", 1000000);
    CHECK(p.take(1999999).empty());
    CHECK(p.take(2000000) == "menu-01-TdMainMenu.ppm");
    CHECK(p.take(9000000).empty());
    // Another page closes: this one stays. It closes itself: no picture of what is behind it.
    p.hear("real menu page open: TdSPPause", 3000000);
    p.hear("real menu page closed: TdMainMenu", 3100000);
    CHECK(p.take(4000000) == "menu-02-TdSPPause.ppm");
    p.hear("real menu page open: TdMessageBox", 5000000);
    p.hear("real menu page closed: TdMessageBox", 5500000);
    CHECK(p.take(9000000).empty());
    for (int i = 0; i < 100; ++i) p.hear("real menu page open: A", 0), p.take(1000000);
    p.hear("real menu page open: A", 0);
    CHECK(p.take(1000000).empty());
}
