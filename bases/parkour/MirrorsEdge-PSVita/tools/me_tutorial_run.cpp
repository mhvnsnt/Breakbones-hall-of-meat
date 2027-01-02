#include "me_tutorial_run.h"
#include "host/world_state_hash.h"
#include <fstream>

#include <cstring>
#include <filesystem>

#include "automation/me_tutorial_route.h"
#include "core/audio_runtime.h"
#include "core/me_runtime.h"
#include "core/movement.h"
#include "core/natives_engine.h"
#include "me_route_jitter.h"
#include "me_route_menus.h"
#include "me_route_texts.h"
#include "vita/me_characters.h"

using namespace amr;
using namespace amr::vita;

namespace {
void start_lesson(MeWorld& game, int32_t number) {
    auto& w = game.world;
    auto* rules = w.get_object(w.world_info(),"Game");
    if (!w.event_parms(rules,"StartMovementChallenge",[&](Function* fn, uint8_t* args) {
            auto* p = fn->find_prop(names().make("Index"));
            if (!p || p->pk != PropKind::Int) throw std::runtime_error("StartMovementChallenge has other arguments");
            std::memcpy(args+p->offset,&number,sizeof number);
        }) || !w.event(rules,"ReStartCurrentMovementChallenge"))
        throw std::runtime_error("the game does not start the lesson");
}
}  // namespace

int run_tutorial(const char* pack, const char* stage, const std::vector<route::Step>& steps,
                 const std::string& table_path, const std::string& from) {
    std::unique_ptr<FILE,decltype(&std::fclose)> table(std::fopen(table_path.c_str(),"w"),std::fclose);
    if (!table) throw std::runtime_error("cannot open table");
    me_fall_step = 1.f/60;  // as on the console
    me_edge_push_stops_grab = false;
    fall_holds = false;
    if (const char* seed = std::getenv("ME_ROUTE_BOOT_SEED")) core_natives_seed(uint32_t(std::strtoul(seed,nullptr,0)));
    RouteMenus menus;  // before the packages: with ME_ROUTE_MENUS those of the interface come too
    MeRuntime runtime;
    if (!runtime.boot(pack,"FRA",[](const auto&) {},MeRuntime::Use::PrepareWorld)) throw std::runtime_error("SP00 boot");
    if (const char* banks = std::getenv("ME_AUDIO_BANKS")) {
        AudioRuntimeOptions options;
        options.asset_dir = std::string(banks) + "/FRA";
        audio_set_options(options);
    }
    const bool every_tick = std::getenv("ME_ROUTE_TICKS") != nullptr;
    runtime.vm->set_strict(false);
    MeProfile profile = default_me_profile();
    MeWorld game(runtime);
    std::string why;
    const std::string cook = std::filesystem::exists(std::string(stage)+"/collision") ? std::string(stage)+"/collision" : stage;
    if (!game.prepare(cook,why)) throw std::runtime_error(why);
    auto& w = game.world;
    auto& hud = game.enable_hud(MeHudLanguage::FRA);
    hud.bind_profile(&profile);
    hud.set_chapter_id("SP00");
    hud.set_resume_only(false);
    menus.enable(game);
    const auto begun = game.start();
    if (!begun.error.empty() || !begun.pawn) throw std::runtime_error("SP00 start: " + begun.error);
    const char* bodies = std::getenv("ME_CHARACTER_DIR");
    if (!bodies) throw std::runtime_error("the training needs ME_CHARACTER_DIR, the characters of the cook");
    MeCharacters cast;
    if (!cast.load(w,bodies,why)) throw std::runtime_error(why);
    if (const char* seed = std::getenv("ME_ROUTE_SEED")) core_natives_seed(uint32_t(std::strtoul(seed,nullptr,0)));
    RouteJitter jitter;
    RouteTexts texts;

    const std::string first = steps.front().name;
    std::unique_ptr<route::Player> player;
    std::unique_ptr<MeReport> report;
    TutorialEyes eyes;
    SkipButton menu;
    PlayerCameraPOV view;
    int frame = 0, line = -1, move = -1, lesson = 0;
    const Object* reached = nullptr;
    const auto play = [&](const std::vector<route::Step>& path, const std::string& start) {
        player = std::make_unique<route::Player>(path,30,start);
        report = std::make_unique<MeReport>(table.get(),30,path,start);
        TutorialEyes::credit(*report);
        const int began = frame;
        std::string shown;
        for (;; ++frame) {
            RouteMenus::close_windows(game.menus(),frame);
            const auto v = eyes.observe(game);
            texts.look(game,frame,v.checkpoint);
            const auto input = player->tick(v,[&](const std::string& name) { return TutorialEyes::ready(game,name); });
            if (menu.released(input.key)) TutorialEyes::press_select(game);
            auto pad = controls(input);
            pad.buttons = jitter.keys(pad.buttons);
            record(*report,game,v,*player);
            if (v.checkpoint != shown) {
                std::fprintf(stderr,"lesson %s after %.1f s\n",v.checkpoint.c_str(),double(frame-began)/30);
                shown = v.checkpoint;
            }
            if (const auto* at = w.get_object(w.get_object(w.world_info(),"Game"),"LastCheckPoint"); at != reached)
                if ((reached = at)) std::fprintf(stderr,"%d reached %s order %d\n",frame,names().str(at->name).c_str(),int(v.move));
            if (every_tick || frame%15 == 0 || player->line() != line || move != v.move || player->done()) {
                line = player->line();
                move = v.move;
                const auto speed = w.get_vec(w.get_object(w.local_player()->controller(),"Pawn"),"Velocity");
                std::fprintf(stderr,"%d %s L%d %.1f %.1f %.1f yaw=%d m=%d dead=%d pad=%d,%d,%d,%u v=%.0f,%.0f,%.0f free=%d",
                    frame,v.checkpoint.c_str(),line,double(v.x),double(v.y),double(v.z),int(int16_t(v.yaw)),move,int(v.dead),
                    pad.lx,pad.ly,pad.rx,unsigned(pad.buttons),double(speed.x),double(speed.y),double(speed.z),
                    int(TutorialEyes::ready(game,"free")));
                if (v.foe) std::fprintf(stderr," foe=%.0f,%.0f d=%.0f",double(v.foe_x),double(v.foe_y),
                                        double(std::hypot(v.foe_x-v.x,v.foe_y-v.y)));
                if (v.move == 60) std::fprintf(stderr," swing=%.2f",double(v.swing));
                std::fputc('\n',stderr);
            }
            if (player->done()) break;
            hud.tick(uint32_t((frame+1)*1000/30-frame*1000/30));
            if (hud.state().menu == MeHudMenu::None && !(game.menus() && game.menus()->paused())) game.tick_pad(pad);
            // The frame of the console takes the view and the poses after every tick. A body that is not drawn has no
            // hand that hits.
            if (!game.player_view(view,why)) throw std::runtime_error(why);
            if (!cast.capture(w)) throw std::runtime_error("no pose of the bodies");
            const int now = w.get_byte(w.get_object(w.world_info(),"Game"),"ActiveMovementChallenge");
            if (now != lesson) hud.tutorial_challenge_started(uint8_t(lesson = now));
            hud.set_enemy_targeted(game.hud_telemetry().enemy_targeted);
        }
        if (!player->failure.empty()) std::fprintf(stderr,"%s\n",player->failure.c_str());
        return player->failure.empty();
    };
    if (from != first) {
        // The opening of the route, to the first lesson. Its buttons unlock the controls.
        const auto end = std::find_if(steps.begin(),steps.end(),[](const auto& s) { return s.op == "check" && s.name == "C1"; });
        if (end == steps.end()) throw std::runtime_error("the route has no first lesson");
        if (!play({steps.begin(),end+1},first)) return 2;
        start_lesson(game,std::atoi(from.c_str()+1));
        eyes = {};
        std::rewind(table.get());
    }
    if (const auto* one = w.local_player()) jitter.start(w,w.get_object(one->controller(),"Pawn"));
    const bool finished = play(steps,from);
    if (std::getenv("ME_ROUTE_STATE_HASH")) {
        std::ofstream state(table_path + ".state.tsv");
        state << frame << '\t' << std::hex << WorldStateHash{}.world(w) << '\n';
        state.close();
        if (!state) throw std::runtime_error("cannot write training state");
    }
    std::fprintf(stderr,"training frames=%d deaths=%d put_back=%d still_ms=%d scripts=%d natives=%d actions=%d order=%d\n",
                 frame,player->deaths,eyes.thrown,player->max_stale*1000/30,report->scripts,report->natives,report->actions,report->order);
    for (const auto& error : w.script_errors()) std::fprintf(stderr,"script error: %s\n",error.c_str());
    if (w.kismet()) for (const auto& cls : w.kismet()->stops())
        for (const auto& reason : cls.second) std::fprintf(stderr,"stop %d %s %s\n",reason.second,cls.first.c_str(),reason.first.c_str());
    if (const auto line = report->left_out_line(); !line.empty()) std::fprintf(stderr,"%s\n",line.c_str());
    if (std::ferror(table.get())) throw std::runtime_error("cannot write table");
    return !finished ? 2 : report->failed(*player) ? 1 : 0;
}
