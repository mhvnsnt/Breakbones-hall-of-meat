// The record of what a run showed around its events (automation/device_record.h).
#include <cstdio>
#include <cstdlib>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "automation/device_record.h"
#include "core/kismet.h"
#include "core/me_sp01.h"
#include "core/me_world.h"
#include "test.h"
#include "vita/me_sp01_vita.h"

using namespace amr;
using namespace amr::vita;

namespace {

using Fields = std::map<std::string, std::string>;

std::vector<Fields> rows(DeviceRecord& record) {
    std::vector<Fields> out;
    record.write([&](const std::string& line) {
        std::istringstream words(line);
        Fields row;
        words >> row["kind"];
        for (std::string word; words >> word;) {
            const auto at = word.find('=');
            if (at == std::string::npos) throw std::runtime_error("not a field: " + word);
            row[word.substr(0, at)] = word.substr(at + 1);
        }
        out.push_back(std::move(row));
    });
    return out;
}

struct Screen {
    static constexpr int kPitch = 1024, kWidth = 960, kHeight = 544;
    std::vector<uint32_t> pixels = std::vector<uint32_t>(size_t(kPitch) * kHeight, 0xff00ff00u);
    void fill(uint32_t color) {
        for (int y = 0; y < kHeight; ++y)
            for (int x = 0; x < kWidth; ++x) pixels[size_t(y) * kPitch + size_t(x)] = color;
    }
};

// One frame of the program: the game ticks, the picture is drawn and shown.
void frame(DeviceRecord& record, Screen& screen, uint32_t n, const std::string& checkpoint = "Start",
           const ScreenQuad& quad = {}) {
    record.tick(nullptr, nullptr, checkpoint, n, n * 33, quad);
    if (const auto shown = record.shown(quad, n == 5 ? 3 : 0); shown.record)
        shown.record->present(shown, n * 33 + 40, screen.pixels.data(), Screen::kPitch, Screen::kWidth, Screen::kHeight);
}

}  // namespace

TEST(device_record_reads_the_middle_of_each_cell) {
    Screen screen;
    screen.fill(0);
    for (int y = 0; y < 9; ++y)
        for (int x = 0; x < 16; ++x)  // cells of 60 x 60.4 pixels
            screen.pixels[size_t((2 * y + 1) * 544 / 18) * Screen::kPitch + size_t(x * 60 + 30)] =
                0xff000000u | uint32_t(200) << 16 | uint32_t(y * 16) << 8 | uint32_t(x);
    ScreenGrid grid;
    grid.sample(screen.pixels.data(), Screen::kPitch, Screen::kWidth, Screen::kHeight);
    for (int i = 0; i < ScreenGrid::kPoints; ++i) {
        CHECK_EQ(int(grid.rgb[3 * i]), i % 16);
        CHECK_EQ(int(grid.rgb[3 * i + 1]), i / 16 * 16);
        CHECK_EQ(int(grid.rgb[3 * i + 2]), 200);
    }
}

TEST(device_record_keeps_each_frame_after_an_event) {
    DeviceRecord record;
    Screen screen;
    record.reserve(true);
    record.open_scene("C1", "Start");
    screen.fill(0xff505050u);
    for (uint32_t n = 1; n < 100; ++n) frame(record, screen, n);
    engine_event("restart");  // in the tick of frame 100
    for (uint32_t n = 100; n < 200; ++n) {
        screen.fill(n == 107 ? 0xffffffffu : 0xff505050u);
        frame(record, screen, n);
    }
    const auto text = rows(record);
    CHECK(text.front().at("part") == "1");
    CHECK(text.front().at("chapter") == "C1");
    CHECK(text.front().at("from") == "Start");
    CHECK(text.back().at("lost") == "0");
    std::vector<int> frames, expected;
    int events = 0, white = 0;
    for (const auto& row : text) {
        if (!row.count("f")) continue;
        const int n = std::atoi(row.at("f").c_str());
        if (row.at("ev") != "-") {
            ++events;
            CHECK(row.at("ev") == "restart");
            CHECK(row.at("ms") == "3300");
            CHECK_EQ(n, 100);
            CHECK(frames.back() < 100);  // before its own frame
            continue;
        }
        frames.push_back(n);
        CHECK(row.at("nomat") == (n == 5 ? "3" : "0"));
        CHECK(row.at("ms") == std::to_string(n * 33 + 40));
        CHECK_EQ(row.at("grid").size(), size_t(864));
        if (row.at("grid") == std::string(864, 'f')) white = n;
        else CHECK(row.at("grid").substr(0, 6) == "505050");
    }
    for (int n = 1; n < 200; ++n)
        if (n <= 45 || (n >= 100 && n <= 145) || n % 30 == 0) expected.push_back(n);
    CHECK(frames == expected);
    CHECK_EQ(events, 1);
    CHECK_EQ(white, 107);
    CHECK_EQ(rows(record).size(), size_t(1));  // written once
}

TEST(device_record_follows_a_fade_to_its_end) {
    DeviceRecord record;
    Screen screen;
    record.reserve(true);
    record.open_scene("C1", "Start");
    for (uint32_t n = 1; n < 400; ++n) {
        ScreenQuad quad;
        if (n >= 100 && n < 220) quad = {{1, 1, 1, float(220 - n) / 120}};
        frame(record, screen, n, n < 300 ? "Start" : "Next Point", quad);
    }
    int covered = 0;
    std::string events;
    for (const auto& row : rows(record)) {
        if (!row.count("f")) continue;
        if (row.at("ev") != "-") events += row.at("f") + ":" + row.at("ev") + ":" + row.at("id") + " ";
        else covered += row.at("quad") != "-";
        if (row.at("f") == "100" && row.at("ev") == "-") CHECK(row.at("quad") == "1.000,1.000,1.000,1.0000");
    }
    CHECK_EQ(covered, 120);
    CHECK(events == "100:fade_started:- 300:checkpoint:Next_Point ");
}

TEST(device_record_starts_again_with_each_scene_and_tells_what_it_lost) {
    DeviceRecord record;
    Screen screen;
    engine_event("restart");  // nobody listens
    frame(record, screen, 1);
    CHECK(rows(record).empty());
    record.reserve(true);
    record.open_scene("C1", "-");
    for (uint32_t n = 1; n < 10; ++n) frame(record, screen, n, "-");
    record.open_scene("C2", "");
    for (uint32_t n = 1; n < 10; ++n) frame(record, screen, n, "");
    auto text = rows(record);
    std::vector<std::string> parts;
    for (size_t i = 0; i < text.size(); ++i)
        if (text[i].count("part")) parts.push_back(text[i].at("part") + text[i].at("chapter") + "@" + std::to_string(i));
    CHECK(parts == (std::vector<std::string>{"1C1@0", "2C2@10"}));
    // A fade that never ends fills the memory. The first rows stay, and the loss is told.
    const ScreenQuad white{{1, 1, 1, 1}};
    for (uint32_t n = 10; n < 10 + DeviceRecord::kGrids + 25; ++n) frame(record, screen, n, "", white);
    text = rows(record);
    CHECK(text.back().at("lost") == "25");
    CHECK_EQ(text.size(), DeviceRecord::kGrids + 2);  // the event, the frames, the loss
    // Quiet frames stop at half of the memory, so the next event has room.
    const uint32_t first = 30 * 1000;
    for (uint32_t n = first; n < first + 30 * DeviceRecord::kGrids; ++n) frame(record, screen, n, "");
    text = rows(record);
    CHECK(text.back().at("lost") == "0");
    CHECK(text.size() <= DeviceRecord::kGrids / 2 + 50);
}

// The game itself: a death and its restart are events, and the frames after them are there.
TEST(device_record_of_a_death_in_flight) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Sp01VitaSession session;
    Sp01VitaOptions opt;
    opt.chapter = "SP01b";
    opt.root = data;
    opt.stage = stage;
    std::string why;
    if (!session.boot(opt, why) || !session.start(why) || !session.advance_to_playable_start(why) ||
        !session.resume_checkpoint("After_Office", why)) throw std::runtime_error(why);
    auto& w = session.story().scene.world;
    DeviceRecord record;
    record.reserve(false);
    record.open_scene("SP01b", session.story().active_checkpoint());
    const auto pawn = [&] { return w.get_object(w.local_player()->controller(), "Pawn"); };
    auto* victim = pawn();
    uint32_t n = 0;
    const auto run = [&](uint32_t frames) {
        for (const uint32_t end = n + frames; n < end;) {
            PadSample pad{};
            pad.dt = 1.f / 30;
            if (!session.tick_pad(pad)) throw std::runtime_error("the game stopped");
            ++n;
            record.tick(&w, &session.story().streaming->state(), session.story().active_checkpoint(), n, n * 33, {});
            if (const auto shown = record.shown({}); shown.record) record.present(shown, n * 33, nullptr, 0, 0, 0);
        }
    };
    run(100);
    CHECK(w.event(victim, "Suicide"));
    run(400);
    CHECK(pawn() && pawn() != victim);
    int died = 0, restart = 0, after = 0;
    for (const auto& row : rows(record)) {
        if (!row.count("f")) continue;
        const int f = std::atoi(row.at("f").c_str());
        if (row.at("ev") == "pawn_died") died = f;
        if (row.at("ev") == "restart") {
            CHECK_EQ(restart, 0);
            restart = f;
        }
        CHECK(row.at("grid") == "-");
        after += restart && row.at("ev") == "-" && f >= restart && f <= restart + 45;
    }
    std::printf("    died at frame %d, restart at frame %d\n", died, restart);
    CHECK_EQ(died, 101);
    CHECK(restart > died);
    CHECK_EQ(after, 46);
}
