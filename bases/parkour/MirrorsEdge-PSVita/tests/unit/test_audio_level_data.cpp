// Real cooked cue/range regression. Separate process: native owners persist.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include "core/audio_runtime.h"
#include "core/package.h"
#include "core/linker.h"
#include "core/game.h"
#include "core/world.h"
#include "core/scenario.h"
#include "test.h"
using namespace amr;
namespace {
class Host : public ScenarioHost {
public:
    double now_ms() override { return 0; }
    bool file_exists(const std::string& path) override {
        FILE* f = std::fopen(path.c_str(),"rb"); if (!f) return false;
        std::fclose(f); return true;
    }
    std::unique_ptr<Package> load_package(const std::string& path, bool stream, std::string* why) override {
        return Package::load_file(path, stream ? Package::Mode::kStream : Package::default_mode(), why);
    }
    void log(const std::string& line) override { lines.push_back(line); }
    std::vector<std::string> lines;
    void error(const std::string& s) override { std::printf("%s\n",s.c_str()); }
};
double field(const std::string& line, const std::string& key) {
    const auto at = line.find(" " + key + "=");
    CHECK(at != std::string::npos);
    return at == std::string::npos ? 0 : std::stod(line.substr(at + key.size() + 2));
}
}
namespace {

constexpr UiMovie pause_hud = 9001;
constexpr int pause_start = 61, pause_end = 370;

void open_pause_prompt(World& world) {
    auto& ui = world.ui().runtime();
    CHECK(ui.open(pause_hud, UiAsset::Hud, false, false));
    CHECK(ui.invoke(pause_hud, "weaponUpgrade"));
}

void pause_input(const ScenarioFrame& frame, int enter = pause_start) {
    uint32_t buttons = 0;
    if (frame.frame == enter) buttons = ui_button(UiButton::Accept);
    if (frame.frame == pause_end - 9) buttons = ui_button(UiButton::Back);
    frame.world->ui().set_buttons(buttons);
}

ScenarioOptions pause_options() {
    ScenarioOptions opt;
    const char* dir = std::getenv("AMR_PACKAGE_DIR");
    opt.package_dir = dir ? dir : "../amr-data/packages";
    opt.start = "checkpoint";
    return opt;
}

void isolated(void (*test)()) {
    const pid_t child = fork();
    CHECK(child >= 0);
    if (child == 0) {
        const int before = amrtest::g_failures;
        test();
        _exit(amrtest::g_failures == before ? 0 : 1);
    }
    if (child > 0) {
        int result = 0;
        CHECK_EQ(waitpid(child, &result, 0), child);
        CHECK(WIFEXITED(result) && WEXITSTATUS(result) == 0);
    }
}

} // namespace

TEST(menu_pause_freezes_world_time_on_entry_and_until_resume) {
    isolated([] {
        Host host;
        auto opt = pause_options();
        opt.ticks = pause_end + 2;
        double before = 0;
        opt.frames.ui_input = [](const ScenarioFrame& frame) {
            pause_input(frame);
            return true;
        };
        opt.frames.end = [&](const ScenarioFrame& frame, double) {
            World& world = *frame.world;
            if (frame.frame == pause_start - 1) {
                before = world.time();
                open_pause_prompt(world);
            }
            if (frame.frame == pause_start || frame.frame == pause_end) {
                CHECK_NEAR(world.time(), before, 1e-7);
                CHECK_NEAR(world.get_float(world.world_info(), "TimeSeconds"), before, 1e-6);
            }
            if (frame.frame == pause_end + 1)
                CHECK_NEAR(world.time(), before + opt.dt, 1e-7);
            return true;
        };
        CHECK_EQ(run_scenario(host, opt, nullptr), 0);
    });
}

TEST(menu_pause_freezes_scripted_route_waypoint) {
    isolated([] {
        Host host;
        auto opt = pause_options();
        opt.ticks = pause_end + 2;
        opt.route = "chapter1_progress";
        const std::string arrival = "route chapter1_progress stop 1/";
        auto arrived = [&] {
            for (const auto& line : host.lines)
                if (line.rfind(arrival, 0) == 0) return true;
            return false;
        };
        opt.frames.ui_input = [](const ScenarioFrame& frame) {
            pause_input(frame, 1);
            return true;
        };
        opt.frames.end = [&](const ScenarioFrame& frame, double) {
            if (frame.frame == 0) {
                CHECK(!arrived());
                World& world = *frame.world;
                Vec3 pos = world.get_vec(frame.game->pawn, "Location");
                pos.x = 35800.f;
                pos.y = 1740.f;
                world.set_vec(frame.game->pawn, "Location", pos);
                open_pause_prompt(world);
            }
            if (frame.frame == pause_end) CHECK(!arrived());
            if (frame.frame == pause_end + 1) CHECK(arrived());
            return true;
        };
        CHECK_EQ(run_scenario(host, opt, nullptr), 0);
    });
}

TEST(menu_pause_defers_cooked_gameplay_sound_finished) {
    isolated([] {
        Host host;
        auto opt = pause_options();
        opt.ticks = pause_end + 300;
        // Adopt the sound level at startup so the runtime owns this
        // SeqAct_PlaySound's Finished output rather than the latent shim.
        opt.levels = {"Chapter1_L1_P", "Chapter1_L1_Doctor_Ins", "Chapter1_L1_Sound_01"};
        AudioRuntimeOptions audio;
        audio.asset_dir = opt.package_dir + "/../vita-audio";
        audio.trace = true;
        audio_set_options(audio);
        std::string cue_name;
        auto finished_in = [&](const std::vector<std::string>& lines) {
            if (cue_name.empty()) return false;
            for (const auto& line : lines)
                if (line.find("callback cue=" + cue_name + " output=Finished") != line.npos)
                    return true;
            return false;
        };
        auto finished = [&] { return finished_in(audio_instance()->trace_lines()); };
        // The runtime goes with its World; keep the final trace.
        std::vector<std::string> final_trace;
        opt.audio_finished = [&](const AudioRuntime& audio) { final_trace = audio.trace_lines(); };
        opt.frames.ui_input = [](const ScenarioFrame& frame) {
            pause_input(frame);
            return true;
        };
        opt.frames.end = [&](const ScenarioFrame& frame, double) {
            if (frame.frame == pause_start - 1) {
                World& world = *frame.world;
                auto* sound = audio_instance();
                CHECK(sound && sound->ready());
                auto* op = frame.linker->find(
                    "Chapter1_L1_Sound_01.TheWorld.PersistentLevel.Main_Sequence.SeqAct_PlaySound_3");
                CHECK(op);
                if (sound && op) {
                    if (auto* cue = world.get_object(op, "PlaySound")) {
                        cue_name = cue->path();
                        if (cue->package && cue_name.rfind(cue->package->name() + ".", 0) != 0)
                            cue_name = cue->package->name() + "." + cue_name;
                    }
                    sound->kismet_play_sound(op);
                }
                CHECK(!cue_name.empty());
                open_pause_prompt(world);
            }
            if (frame.frame == pause_end) CHECK(!finished());
            return true;
        };
        CHECK_EQ(run_scenario(host, opt, nullptr), 0);
        CHECK(finished_in(final_trace));
    });
}

TEST(audio_route_refreshes_listener_and_respects_cooked_ranges_required_data) {
    Host host;
    ScenarioOptions opt;
    const char* dir = std::getenv("AMR_PACKAGE_DIR");
    opt.package_dir = dir ? dir : "../amr-data/packages";
    CHECK(host.file_exists(opt.package_dir + "/AliceGame.upk"));
    opt.ticks = 900; opt.start = "checkpoint"; opt.route = "chapter1_progress";
    AudioRuntimeOptions audio;
    audio.asset_dir = opt.package_dir + "/../vita-audio";
    audio.trace = audio.level_trace = audio.capture = true;
    audio_set_options(audio);
    // A separate diagnostic activation of the actual cooked no-target action
    // must remain audible even though its AmbientSound owner is far away.
    // Fork before the scenario: subsystem owners outlive a scenario.
    const pid_t diagnostic = fork();
    CHECK(diagnostic >= 0);
    if (diagnostic == 0) {
        bool requested = false;
        opt.frames.end = [&](const ScenarioFrame& frame, double) {
            if (frame.frame != 60) return true;
            for (Object* object : frame.linker->objects()) {
                if (!object || object->path() !=
                    "Chapter1_L1_Sound_01.TheWorld.PersistentLevel.Main_Sequence.SeqAct_PlaySound_65") continue;
                audio_instance()->kismet_play_sound(object);
                requested = true;
                break;
            }
            return true;
        };
        std::vector<std::string> trace;
        opt.audio_finished = [&](const AudioRuntime& audio) { trace = audio.trace_lines(); };
        ScenarioStats child_stats;
        CHECK_EQ(run_scenario(host,opt,&child_stats),0);
        CHECK(requested);
        bool audible = false;
        for (const auto& line : trace) {
            if (line.rfind("level voice ",0) != 0 || line.find(" id=8 ") == std::string::npos) continue;
            CHECK_EQ(field(line,"attenuate"),0.0);
            CHECK_EQ(field(line,"spatial"),0.0);
            CHECK_EQ(field(line,"attenuation"),1.0);
            CHECK_NEAR(field(line,"base"),1.05,1e-6);
            audible = audible || field(line,"rms_l") > 100;
        }
        CHECK(audible);
        _exit(amrtest::g_failures ? 1 : 0);
    }
    if (diagnostic > 0) {
        int result = 0;
        CHECK_EQ(waitpid(diagnostic,&result,0),diagnostic);
        CHECK(WIFEXITED(result) && WEXITSTATUS(result) == 0);
    }
    std::vector<std::string> trace, summary;
    opt.audio_finished = [&](const AudioRuntime& audio) {
        trace = audio.trace_lines();
        audio.log_summary([&](const char* line) { summary.emplace_back(line); });
    };
    ScenarioStats stats;
    CHECK_EQ(run_scenario(host,opt,&stats),0);
    CHECK_EQ(stats.ticks_done,900);
    CHECK_EQ(stats.script_error_groups,size_t(0));
    CHECK(audio_instance() == nullptr);
    CHECK(!trace.empty());
    CHECK_EQ(summary.size(), trace.size() + 4);
    if (summary.size() == trace.size() + 4) {
        CHECK(std::equal(trace.begin(), trace.end(), summary.begin()));
        CHECK(summary[trace.size()].rfind("audio cues ", 0) == 0);
        CHECK(summary[trace.size() + 1].rfind("audio mix: ", 0) == 0);
        CHECK(summary[trace.size() + 2].rfind("audio vorbis: ", 0) == 0);
        CHECK(summary[trace.size() + 3].rfind("audio mix voices: ", 0) == 0);
    }
    // The London FIFO charges by expanded package size. The PS3 Market
    // becomes visible six ticks earlier. Require the exact stream event
    // and every subsequent mixer tick, even though the violin is out of range.
    const char* cook = std::getenv("AMR_AUDIO_COOK");
    const bool ps3 = cook && std::string(cook) == "ps3";
    CHECK(!cook || ps3 || std::string(cook) == "xenon");
    const int market_frame = ps3 ? 38 : 44;
    const auto market = "stream f" + std::to_string(market_frame) +
                        " Chapter1_L1_LSP_Market loaded 1 visible 1 ";
    CHECK_EQ(std::count_if(host.lines.begin(), host.lines.end(), [&](const std::string& line) {
        return line.rfind(market, 0) == 0;
    }), 1);
    int violin_ticks = 0, voices = 0, music_ticks = 0;
    // Two visits to Touch_4 and one to Touch_6. The voice duration varies
    // with the locale and codec. The six starts and the gains do not.
    const std::string kids = "VO_HoundsditchKids.1_1_A_";
    const std::string alice = "VO_Alice.1_1_B_";
    const std::string key = " asset=Chapter1_L1_LSP_DocUp_LOC_INT|";
    std::map<int, std::string> starts{
        {122, kids + "1_HoundsditchKids"}, {140, alice + "1_Alice"},
        {370, kids + "1_HoundsditchKids"}, {388, alice + "1_Alice"},
        {465, kids + "2_HoundsditchKids"}, {483, alice + "2_Alice"}};
    std::map<int, double> dialogue_peak;
    double music_energy = 0;
    double minimum = 1e9, maximum = 0;
    for (const auto& line : trace) {
        if (line.rfind("level voice ",0) != 0) continue;
        ++voices;
        const auto at = line.find(key);
        if (at != line.npos) {
            const int id = int(field(line, "id"));
            const auto first = at + key.size();
            const auto wave = line.substr(first, line.find(' ', first) - first);
            if (!dialogue_peak.count(id)) {
                auto it = starts.find(int(field(line, "tick")));
                CHECK(it != starts.end());
                if (it != starts.end()) {
                    CHECK(wave == it->second);
                    starts.erase(it);
                }
            }
            const bool spatial = wave.rfind(kids, 0) == 0;
            CHECK_EQ(field(line, "spatial"), spatial ? 1.0 : 0.0);
            CHECK_NEAR(field(line, "graph"), (spatial ? 0.65 : 0.75) * 0.75, 1e-6);
            dialogue_peak[id] = std::max(dialogue_peak[id], field(line, "peak_r"));
            continue;
        }
        if (line.find("Mystery_AMB_1_LOOP_PnoCello") != std::string::npos) {
            if (!music_ticks) {
                CHECK_EQ(field(line,"tick"),284.0);
                CHECK(field(line,"fade_max") < .01);
            }
            ++music_ticks;
            CHECK_EQ(field(line,"attenuation"),1.0);
            CHECK_EQ(field(line,"spatial"),0.0);
            music_energy += std::pow(field(line,"rms_l"),2);
            continue;
        }
        CHECK_EQ(field(line,"attenuation"),0.0);
        if (line.find("A2_ViolinSolo_Loop_Mono") == std::string::npos) continue;
        ++violin_ticks;
        CHECK_EQ(field(line, "tick"), double(market_frame + violin_ticks));
        minimum = std::min(minimum,field(line,"distance"));
        maximum = std::max(maximum,field(line,"distance"));
        CHECK_NEAR(field(line,"graph"),0.45*0.75,1e-6);
        CHECK_EQ(field(line,"radius_max"),1500.0);
    }
    CHECK(starts.empty());
    CHECK_EQ(dialogue_peak.size(), size_t(6));
    for (const auto& voice : dialogue_peak) CHECK(voice.second > 100.0);
    CHECK(voices > 5000); CHECK_EQ(violin_ticks, ps3 ? 861 : 855);
    CHECK(minimum > 3000 && minimum < 3300);
    CHECK(maximum > 4000 && maximum < 4100);
    // The saved delayed activation survives streaming; 44.1kHz Vorbis must
    // survive every lookahead refill through the end of this 30s capture.
    CHECK_EQ(music_ticks,616);
    CHECK(std::sqrt(music_energy / 900) > 100);
}
