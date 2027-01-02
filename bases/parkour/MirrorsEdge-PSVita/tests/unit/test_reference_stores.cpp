// Every native store of an object reference reports its owner (core/departures.h).
#include <cstdio>
#include <cstdlib>
#include <string>

#include "test.h"

TEST(native_reference_stores_report_their_owner) {
    const std::string tool = std::string("python3 \"") + AMR_SOURCE_DIR + "/tools/reference_stores.py\" \"" +
                             AMR_BUILD_DIR + "\"";
    if (std::system("python3 --version > /dev/null 2>&1") || std::system("ninja --version > /dev/null 2>&1")) {
        std::printf("SKIP: needs python3 and ninja\n");
        return;
    }
    CHECK_EQ(std::system(tool.c_str()), 0);
}
