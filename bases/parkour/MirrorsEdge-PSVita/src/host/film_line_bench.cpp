// amr_me_ui <dir> films <seed> <count>: the lines of a film read from random texts, for tools/ui_tree_bench/films.py.
#include "host/film_line_bench.h"

#include <cstdio>
#include <string>

#include "core/me_films.h"

namespace amr {

int film_line_bench(uint32_t seed, int count) {
    const auto dice = [&](uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    };
    static const char* const kOdd[] = {"", "\n", "abc", "12", "12,", "12,13", "12,13,", "12,13, ", "x,3,Key", ",,", "4;5;Key", "7,8 ,Key", " 9,10,Key", "3,4,Two words"};
    static const char* const kEnds[] = {"\r\n", "\n", "\r", "\r\n\r\n"};
    static const char* const kUnits[] = {"1000", "1000", "30", "25", " 24", "60 fps", "", "units", "title\r\n500"};
    for (int n = 0; n < count; ++n) {
        const char* end = kEnds[dice(4)];
        std::string text = kUnits[dice(9)] + std::string(end);
        uint32_t at = 1 + dice(50);
        const uint32_t lines = dice(9);
        for (uint32_t i = 0; i < lines; ++i) {
            if (!dice(5)) text += kOdd[dice(14)];
            else {
                const uint32_t from = dice(12) ? at : dice(300), to = dice(12) ? from + dice(60) : dice(300);
                text += std::to_string(from) + "," + std::to_string(to) + (dice(2) ? ", " : ",") + "Scene" + std::to_string(i) + "[0]";
                at = to + dice(40);
            }
            if (i + 1 < lines || dice(2)) text += end;
        }
        if (!dice(8)) text += "0,0,Always";
        std::printf("text\t");
        for (const unsigned char c : text) std::printf("%02x", c);
        auto held = me_film_lines(text);
        std::printf("\nlines\t%d\t%d\n", int(held.all.size()), int(held.one_for_all));
        for (const auto& line : held.all) std::printf("line\t%u\t%u\t%s\n", line.from, line.to, line.key.c_str());
        if (!held.all.empty()) held.taken = int32_t(dice(uint32_t(held.all.size())));
        std::printf("taken\t%d\n", held.taken);
        for (int i = 0; i < 24; ++i) {
            uint32_t now = dice(12000);
            if (!held.all.empty() && dice(3)) {  // on an edge
                const auto& line = held.all[dice(uint32_t(held.all.size()))];
                now = (dice(2) ? line.from : line.to) + dice(3) - 1;
            }
            const auto* line = held.at(now);
            std::printf("at\t%u\t%s\n", now, line ? line->key.c_str() : "");
        }
    }
    return 0;
}

}  // namespace amr
