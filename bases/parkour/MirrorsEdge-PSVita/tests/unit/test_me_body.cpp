#include <cstdlib>
#include <string>

#include "core/audio_runtime.h"
#include "core/me_body.h"
#include "core/me_campaign.h"
#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/me_world.h"
#include "test.h"

using namespace amr;

TEST(me_body_speed_child_blends_down_early) {
    const float limits[] = {0, 100, 200, 400};
    auto child = [&](float speed, int children = 4) { return body::speed_child(speed, limits, 4, children, .1f); };
    CHECK_EQ(child(0), 0);
    CHECK_EQ(child(10), 0);   // a tenth of the step from 0 to 100 still belongs to the child below
    CHECK_EQ(child(11), 1);
    CHECK_EQ(child(100), 1);
    CHECK_EQ(child(110), 1);
    CHECK_EQ(child(111), 2);
    CHECK_EQ(child(220), 2);
    CHECK_EQ(child(221), 3);
    CHECK_EQ(child(9000), 3);
    CHECK_EQ(child(9000, 3), 2);
    CHECK_EQ(child(50, 1), -1);
    CHECK_EQ(child(50, 5), -1);
}

// The breath of the player comes from the notifies of silent clips, one clip per range of speed.
TEST(me_body_sp01_breath_follows_speed) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) {
        amrtest::skip("SP01 packages and stage unset");
        return;
    }
    const std::string root(stage);
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime runtime;
    sp01::boot(runtime, data, root + "/plain", levels, "INT");
    sp01::Session story(runtime);
    const auto saved = audio_options();
    AudioRuntimeOptions options;
    options.asset_dir = root + "/audio/INT";
    options.trace = options.level_trace = true;
    audio_set_options(options);
    story.prepare(levels, root);
    audio_set_options(saved);
    auto* audio = audio_instance(*runtime.vm);
    CHECK(audio && audio->ready());
    if (!audio || !audio->ready()) return;
    const auto game = story.start();
    CHECK(game.error.empty() && game.pawn);
    if (!game.error.empty() || !game.pawn) return;
    std::string why;
    CHECK(story.advance_to_playable_start(why));
    auto breaths = [&](int ticks, uint8_t ly) {
        audio->clear_trace();
        for (int i = 0; i < ticks; ++i) {
            PadSample pad{};
            pad.dt = 1.f / 30;
            pad.ly = ly;
            CHECK(story.tick(pad));
        }
        int soft = 0, hard = 0;
        for (const auto& line : audio->trace_lines()) {
            if (line.find("level cue name=") != 0) continue;
            if (std::getenv("ME_BREATH_TRACE") && line.find("Breath") != line.npos) std::puts(line.c_str());
            soft += line.find(".Breath_Soft") != line.npos;
            hard += line.find(".Breath_Medium") != line.npos;
        }
        std::printf("breath: ly=%d soft=%d medium=%d\n", ly, soft, hard);
        return std::make_pair(soft, hard);
    };
    const auto rest = breaths(150, 128);
    CHECK(rest.first > 0);
    CHECK_EQ(rest.second, 0);
    const auto run = breaths(120, 0);  // the first roof is long enough, no jump
    CHECK(run.second > 0);
}
