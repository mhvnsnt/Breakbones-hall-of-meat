#include "test.h"
#include "vita/heap_log.h"

#include <fstream>
#include <string>

using namespace amr::vita;

TEST(heap_log_asks_the_heap_only_when_the_lines_are_wanted) {
    struct Info { int uordblks, arena; };
    int asked = 0;
    const auto info = [&] { ++asked; return Info{12, 34}; };
    heap_log = false;
    CHECK_EQ(logged_heap(info).used, 0u);
    CHECK_EQ(asked, 0);
    heap_log = true;
    const auto use = logged_heap(info);
    heap_log = false;
    CHECK_EQ(use.used, 12u);
    CHECK_EQ(use.arena, 34u);
    CHECK_EQ(asked, 1);
}

// The console program alone calls it, so the host can only look at the text of the files that run during play.
TEST(heap_log_is_the_only_way_to_the_heap_during_play) {
    for (const char* name : {"src/vita/scene_app.cpp", "src/automation/me_route.h", "src/vita/me_level_display.h",
                             "src/vita/level_resident.cpp", "src/vita/render.cpp", "src/vita/me_sp01_vita.cpp"}) {
        std::ifstream file(std::string(AMR_SOURCE_DIR) + "/" + name);
        std::string line;
        int lines = 0, calls = 0;
        while (std::getline(file, line)) {
            ++lines;
            if (line.find("mallinfo(") != std::string::npos) ++calls;
        }
        if (calls) std::printf("    %s calls mallinfo %d times\n", name, calls);
        CHECK(lines > 0);
        CHECK_EQ(calls, 0);
    }
}
