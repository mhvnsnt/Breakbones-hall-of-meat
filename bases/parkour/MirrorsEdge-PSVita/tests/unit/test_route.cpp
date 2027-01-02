#include "automation/report.h"
#include "../../tools/route_stage.h"
#include "test.h"
#include <filesystem>
#include <fstream>

TEST(route_faces_interaction_without_leaving_the_use_radius) {
    std::istringstream file("check A 1\nface -100 -10 1\nuse 0.2\ncheck B 1\n");
    route::Player player(route::read(file),30,"A");
    route::View view{0,0,20,32000,1,false,"A"};
    auto pad = player.tick(view);
    CHECK(pad.rx > 128 && pad.lx == 128 && pad.ly == 128);
    CHECK(pad.key == route::Key::None);
    view.yaw = -31000;
    CHECK(player.tick(view).rx < 128);
    view.yaw = -31728;
    pad = player.tick(view);
    CHECK(pad.rx == 128 && pad.key == route::Key::Use);
}

TEST(route_names_its_chapter) {
    const std::string path = "check A 1\nwait 30\ncheck B 2\n";
    route::Window window;
    std::istringstream plain(path), named("chapter SP01a\nwindow B 60\n" + path);
    route::read(plain, &window);
    CHECK(window.chapter == "SP01b");
    route::read(named, &window);
    CHECK(window.chapter == "SP01a" && window.start == "B");
    for (const std::string wrong : {"chapter\n", "chapter SP01a extra\n", "chapter TOOLONGNAME\n", "check A 1\nchapter SP01a\n"}) {
        std::istringstream input(wrong + path);
        bool refused = false;
        try { route::read(input, &window); }
        catch (const std::runtime_error&) { refused = true; }
        CHECK(refused);
    }
}

TEST(route_ends_with_the_chapter) {
    std::istringstream file("check A 1\nevent complete 2\n");
    route::Player player(route::read(file),30,"A");
    route::View view{0,0,0,0,1,false,"A"};
    player.tick(view);
    CHECK(!player.done());
    view.complete = true;
    player.tick(view);
    CHECK(player.done() && player.failure.empty());
    std::istringstream open("check A 1\nevent ground 2\n");
    bool refused = false;
    try { route::read(open); } catch (const std::runtime_error&) { refused = true; }
    CHECK(refused);
}

// The stick to the left takes from a positive lean.
TEST(route_corrects_the_lean_on_a_beam) {
    std::istringstream file("check A 1\nrun 1000 0 0 50 10\ncheck B 1\n");
    route::Player player(route::read(file),30,"A");
    route::View view{0,0,0,0,29,false,"A"};
    CHECK_EQ(player.tick(view).lx, 128);
    view.lean = .5f;
    CHECK(player.tick(view).lx < 56);
    view.lean = -.5f;
    auto pad = player.tick(view);
    CHECK(pad.lx > 200 && pad.ly < 10);
    view.move = 1;
    CHECK_EQ(player.tick(view).lx, 128);
}

static route::Player route_of(const std::string& lines) {
    std::istringstream file("check A 1\n" + lines + "check B 1\n");
    return route::Player(route::read(file),30,"A");
}

TEST(route_presses_two_buttons_for_a_fixed_time) {
    auto player = route_of("press slide+attack 0.1\nahead jump 0.1\nhold - 0 100 0 0.1\n");
    route::View view{0,0,0,0,1,false,"A"};
    for (int i = 0; i < 3; ++i) {
        const auto pad = player.tick(view);
        CHECK(pad.key == route::Key::Slide && pad.also == route::Key::Attack && pad.lx == 128 && pad.ly == 128);
    }
    for (int i = 0; i < 3; ++i) {
        const auto pad = player.tick(view);
        CHECK(pad.key == route::Key::Jump && pad.ly == 0 && pad.lx == 128 && pad.rx == 128);
    }
    const auto pad = player.tick(view);
    CHECK(pad.key == route::Key::None && pad.lx > 200 && pad.rx > 200);
    for (const std::string wrong : {"press - 1\n", "press jump+slide+use 1\n", "press fly 1\n", "go jump 0 1 2 3 1\n",
                                    "foe 0 1\n", "hold jump 1 2 1\n", "check C 1 from\n"}) {
        bool refused = false;
        try { route_of(wrong); } catch (const std::runtime_error&) { refused = true; }
        CHECK(refused);
    }
}

// The PC takes the sideways part of the stick into a jump.
TEST(route_leaves_the_ground_straight_ahead) {
    for (const std::string line : {"jump 1000 200 0 50 2", "climb 1000 200 0 50 2", "hold jump 1000 200 0 2", "go jump 11 1000 200 0 2"}) {
        route::View view{0,0,0,0,1,false,"A"};
        auto as_before = route_of(line + "\n"), straight = route_of(line + " straight\n");
        CHECK(as_before.tick(view).lx > 160);
        auto pad = straight.tick(view);
        CHECK(pad.lx == 128 && pad.ly == 0 && pad.rx > 160 && pad.key == route::Key::Jump);
        view.move = 2;  // in the air the stick steers again
        CHECK(straight.tick(view).lx > 160);
        view.move = 1;
        view.yaw = 16384;  // she looks far to the side
        CHECK(straight.tick(view).ly > 40);
    }
    for (const std::string wrong : {"jump 1000 200 0 50 2 crooked\n", "jump 1000 200 0 50 straight\n", "jump 1000 200 0 50 2 straight 1\n",
                                    "run 1000 200 0 50 2 straight\n"}) {
        bool refused = false;
        try { route_of(wrong); } catch (const std::runtime_error&) { refused = true; }
        CHECK(refused);
    }
}

TEST(route_goes_until_the_move_and_not_until_the_place) {
    auto player = route_of("go jump 14 100 0 0 1\nwait 1\n");
    route::View view{100,0,0,0,11,false,"A"};
    for (int i = 0; i < 10; ++i) CHECK(player.tick(view).key == route::Key::Jump);
    view.move = 14;
    CHECK(player.tick(view).key == route::Key::None);
    CHECK_EQ(player.line(), 3);
    auto late = route_of("go jump 14 100 0 0 1\n");
    view.move = 11;
    for (int i = 0; i < 31; ++i) late.tick(view);
    CHECK(late.failure == "timeout line 2");
}

TEST(route_walks_to_the_partner_and_turns_to_him) {
    auto player = route_of("foe 100 1\npress attack 0.1\n");
    route::View view{0,0,0,0,1,false,"A"};
    view.foe = true;
    view.foe_x = 500;
    CHECK(player.tick(view).ly < 10);
    view.x = 420;
    view.yaw = 4000;  // near, but she looks past him
    const auto pad = player.tick(view);
    CHECK(pad.ly == 128 && pad.lx == 128 && pad.rx < 128 && pad.key == route::Key::None);
    view.yaw = 200;
    CHECK(player.tick(view).key == route::Key::Attack);
    auto alone = route_of("foe 100 1\n");
    view.foe = false;
    for (int i = 0; i < 31; ++i) alone.tick(view);
    CHECK(alone.failure == "no partner line 2");
}

TEST(route_lets_the_bar_go_in_front_of_it_on_the_way_up) {
    auto player = route_of("swing 1000 0 0 50 3\n");
    route::View view{0,0,0,0,60,false,"A"};
    const auto at = [&](float angle) { view.swing = angle; return player.tick(view).key == route::Key::Jump; };
    CHECK(!at(-.8f) && !at(.2f) && at(.7f));
    CHECK(!at(.65f));  // the same angle on the way back
    CHECK_EQ(player.tick(view).ly, 0);
}

TEST(route_walks_a_ledge_sideways) {
    auto player = route_of("edge 0 300 0 50 3\n");
    route::View view{0,0,0,32768,3,false,"A"};  // she looks at the wall, to -x, and +y is on her left
    const auto pad = player.tick(view);
    CHECK(pad.lx == 1 && pad.ly == 128 && pad.rx == 128);
}

TEST(route_presses_once_just_before_the_ground) {
    auto player = route_of("roll 0 0 0 5 3\n");
    route::View view{0,0,1000,0,2,false,"A"};
    int presses = 0;
    float first = 0;
    bool down = false;
    for (; view.z > 10; view.z -= 40) {  // 1200 units a second
        const bool key = player.tick(view).key == route::Key::Slide;
        if (key && !down) { ++presses; first = view.z; }
        down = key;
    }
    CHECK_EQ(presses, 1);
    CHECK(first > 120 && first <= 180);
}

TEST(route_restarts_a_lesson_from_the_start_that_the_game_gives) {
    std::istringstream file("check A 1\nwait 0.1\ncheck B 1\nrun 10 0 0 5 1\ncheck C 1 from B\nrun 90 0 0 5 5\ncheck D 1\n");
    route::Player player(route::read(file),30,"B");
    route::View view{0,0,0,0,1,false,"B"};
    player.tick(view);
    view.x = 10;
    player.tick(view);
    view.checkpoint = "C";
    player.tick(view);
    CHECK_EQ(player.line(), 6);
    view.dead = true;
    player.tick(view);
    view.dead = false;
    view.x = 0;
    player.tick(view);
    CHECK_EQ(player.line(), 4);  // the way to C again, although C is reached
    view.x = 10;
    player.tick(view);
    CHECK_EQ(player.line(), 6);
}

TEST(route_stands_still_while_the_game_holds_the_controls) {
    auto player = route_of("run 100 0 0 5 1\n");
    route::View view{0,0,0,0,1,false,"A"};
    CHECK(player.tick(view).ly < 10);
    view.held = true;
    for (int i = 0; i < 300; ++i) CHECK_EQ(player.tick(view).ly, 128);
    view.held = false;
    CHECK(player.tick(view).ly < 10 && player.failure.empty());
    view.held = true;
    for (int i = 0; i < 90*30+2; ++i) player.tick(view);
    CHECK(player.failure == "the controls do not come back line 2");
}

// The game can place her in the next lesson while she still runs to the end of this one.
TEST(route_cross_ends_at_the_next_checkpoint_too) {
    auto player = route_of("cross 100 0 0 5 1\n");
    route::View view{0,0,0,0,1,false,"A"};
    CHECK(player.tick(view).ly < 10);
    view.checkpoint = "B";
    player.tick(view);
    CHECK(player.done() && player.failure.empty());
    auto run = route_of("run 100 0 0 5 1\n");
    view.checkpoint = "A";
    run.tick(view);
    view.checkpoint = "B";
    for (int i = 0; i < 31; ++i) run.tick(view);
    CHECK(run.failure == "timeout line 2");
    auto there = route_of("cross 100 0 0 5 1\nwait 1\n");
    view = {99,0,0,0,1,false,"A"};
    there.tick(view);
    CHECK_EQ(there.line(), 3);
}

TEST(route_timed_window_validates_checkpoint_and_duration) {
    const std::string path = "check A 1\nwait 30\ncheck B 2\ncheck C 2\n";
    for (const std::string prefix : {"window X 5", "window B -1", "window B 0", "window B 2.5",
                                     "window B 60 extra", "window B 9999999999"}) {
        std::istringstream input(prefix + "\n" + path);
        bool refused = false;
        try { route::Window window; route::read(input, &window); }
        catch (const std::runtime_error&) { refused = true; }
        CHECK(refused);
    }
    route::Window window;
    std::istringstream plain(path);
    CHECK_EQ(route::read(plain, &window).size(), 4u);
    CHECK(!window.frames && window.start.empty());
    std::istringstream named("window B 60\n" + path);
    auto steps = route::read(named, &window);
    CHECK(window.start == "B" && window.frames == 1800);
    route::Player player(steps, 30, window.start);
    CHECK(player.step()->name == "B");
    FILE* out = std::tmpfile();
    CHECK(out);
    route::Report report(out, 30, steps, window.start);
    report.actors = report.memory = 1;
    CHECK(report.failed(player, true));
    CHECK(report.checkpoint("B"));
    CHECK(report.failed(player));
    CHECK(!report.failed(player, true));
    player.failure = "timeout";
    CHECK(report.failed(player, true));
    std::fclose(out);
}

TEST(route_waits_for_observed_signal_and_accepts_it_on_the_deadline) {
    std::istringstream input("check A 1\nuntil open 60\nrun 100 0 0 10 2\ncheck B 2\n");
    const auto path = route::read(input);
    route::View v{0,0,0,0,1,false,"A"};
    route::Player ready(path,30,"A"), late(path,30,"A");
    for (int i = 0; i < 1800; ++i) {
        CHECK_EQ(ready.tick(v).ly,128);
        late.tick(v);
    }
    CHECK(!late.done() && !ready.done() && !ready.max_stale);
    CHECK(ready.tick(v,[](const std::string& name) { return name == "open"; }).ly < 5);
    late.tick(v);
    CHECK(late.failure == "timeout line 2");
}

TEST(route_enter_times_out_without_traversal_and_tracks_running_separately) {
    std::istringstream input("check A 1\nenter 100 0 0 10 60\nrun 200 0 0 10 10\ncheck B 2\n");
    route::Player p(route::read(input),30,"A");
    route::View v{0,0,0,0,1,false,"A"};
    for (int i=0; i<1800; ++i) CHECK(p.tick(v).ly < 5);
    CHECK(!p.done() && !p.max_stale);
    p.tick(v);
    CHECK(p.failure == "timeout line 2");
}

TEST(route_steers_from_observation_and_requires_checkpoint) {
    std::istringstream file("check A 1\njump 100 0 0 10 1\ncheck B 1\n");
    route::Player p(route::read(file),30,"A");
    route::View v{0,0,0,0,1,false,"A"};
    auto pad = p.tick(v);
    CHECK(pad.ly < 5 && pad.key == route::Key::Jump);
    v.yaw = 16384;
    CHECK(p.tick(v).lx < 5);
    v.x = 100;
    p.tick(v);
    CHECK(!p.done());
    for (int i=0; i<30; ++i) p.tick(v);
    CHECK(!p.failure.empty());
}

TEST(route_planned_hazard_requires_death_before_deadline) {
    for (float x : {0.f, 100.f}) {
        std::istringstream file("check A 1\ndie 100 0 0 5 7\ncheck B 1\n");
        route::Player p(route::read(file),30,"A");
        route::View v{x,0,0,0,1,false,"A"};
        for (int i=0; i<211; ++i) p.tick(v);
        CHECK(!p.failure.empty() && p.planned == 0);
        CHECK((p.max_stale >= 150) == (x == 0));
    }
}

TEST(route_retries_only_after_observed_death) {
    std::istringstream file("check A 1\ndie 100 0 0 5 1\nuse 0.1\ncheck B 1\n");
    route::Player p(route::read(file),60,"A");
    route::View v{100,0,0,0,1,false,"A"};
    p.tick(v);
    CHECK(!p.deaths);
    v.dead = true;
    for (int i=0; i<100; ++i) p.tick(v);
    v.dead = false;
    for (int i=0; i<6; ++i) CHECK(p.tick(v).key == route::Key::Use);
    v.checkpoint = "B";
    p.tick(v);
    CHECK(p.done() && p.failure.empty() && p.deaths == 1 && p.planned == 1);
}

TEST(route_events_need_the_observed_move_and_bad_lines_are_refused) {
    std::istringstream file("check A 1\nevent interact 1\ncheck B 1\n");
    route::Player p(route::read(file),30,"A");
    route::View v{0,0,0,0,1,false,"A"};
    p.tick(v);
    CHECK(p.line() == 2);
    v.move = 39;
    p.tick(v);
    CHECK(p.line() == 3);
    for (auto op : {"run 1 2 3 0 5","use -1","jump 1 2","event invalid 2","wait 3 junk","put 0 0 0"}) {
        std::istringstream bad(std::string("check A 1\n")+op+"\ncheck B 1\n");
        bool rejected = false;
        try { route::read(bad); } catch (const std::runtime_error&) { rejected = true; }
        CHECK(rejected);
    }
}

TEST(route_fallbacks_need_a_dispatch_for_each_handled_call) {
    std::istringstream file("check A 1\ncheck B 2\n");
    FILE* out = std::tmpfile();
    CHECK(out);
    if (!out) return;
    route::Report report(out,30,route::read(file),"A");
    std::map<std::string,std::map<std::string,int>> stops{
        {"X",{{"action X is not simulated",5},{"output with no linked op",13}}},
        {"Y",{{"action Y is not simulated",2}}},
        {"Z",{{"latent action needs a system this runtime does not have",1}}}};
    report.dispatched["X"] = 4;
    report.dispatched["Other"] = 7;
    report.action_counts(stops);
    CHECK(report.actions == 4 && report.handled_actions == 4);
    report.dispatched["X"] = 5;
    report.dispatched["Y"] = 2;
    report.action_counts(stops);
    CHECK(report.actions == 1 && report.handled_actions == 7);
    report.left_out = {"Z"};
    report.action_counts(stops);
    CHECK(report.actions == 0 && report.handled_actions == 7);
    std::fclose(out);
}

// A whole Edge on the console, without a death, once ended with "fail" for its Kismet alone: 15 crowd spawners counted while the
// crowd was off. The input locks, the checkpoints and the animations of the guards run a handler and never counted. The split
// of the 16 handled ones is made up. An action where nothing runs still fails the route.
TEST(route_passes_an_edge_with_its_input_locks_checkpoints_and_guard_animations) {
    std::istringstream file("check A 1\ncheck B 2\n");
    FILE* out = std::tmpfile();
    CHECK(out);
    if (!out) return;
    const auto steps = route::read(file);
    route::Player player(steps,30,"A");
    for (auto name : {"A","B"}) player.tick({0,0,0,0,1,false,name});
    const std::map<std::string,int> handled{{"TdGame.SeqAct_TdDisablePlayerInput",3},{"TdGame.SeqAct_TdEnablePlayerInput",2},
                                            {"TdGame.SeqAct_TdCheckpoint",4},{"TdGame.SeqAct_TdAIPlayAnimation",7}};
    const auto actions = [&](const std::string& idle, bool fails) {
        route::Report report(out,30,steps,"A");
        report.memory = report.actors = 1;
        for (auto name : {"A","B"}) report.checkpoint(name);
        std::map<std::string,std::map<std::string,int>> stops;
        for (const auto& [cls, times] : handled) {
            stops[cls]["action " + cls + " is not simulated"] = times + (cls == idle);
            report.dispatched[cls] = times;
        }
        const std::string crowd = "TdGame.SeqAct_TdCrowdSpawner";
        stops[crowd] = {{"action " + crowd + " is not simulated",15},{"latent action needs a system this runtime does not have",15}};
        report.crowd(false);
        report.action_counts(stops);
        CHECK_EQ(report.handled_actions,16);
        CHECK_EQ(report.actions,int(fails));
        CHECK_EQ(report.failed(player),fails);
    };
    actions("",false);
    for (const auto& entry : handled) actions(entry.first,true);  // once more, and this time nothing ran
    std::fclose(out);
}

// The pedestrians are off by default: their spawners do not fail a route then, the report names them, and nothing else goes through.
TEST(route_leaves_out_the_crowd_only_while_it_is_off) {
    std::istringstream file("check A 1\ncheck B 2\n");
    FILE* out = std::tmpfile();
    CHECK(out);
    if (!out) return;
    const auto steps = route::read(file);
    route::Player player(steps,30,"A");
    for (auto name : {"A","B"}) player.tick({0,0,0,0,1,false,name});
    const std::string other = "TdGame.SeqAct_TdOther";
    const auto stop = [](const std::string& cls, int times) {
        return std::map<std::string,int>{{"action " + cls + " is not simulated",times}};
    };
    const auto judge = [&](const std::string& crowd, bool on, bool beside, std::string& line) {
        route::Report report(out,30,steps,"A");
        report.memory = report.actors = 1;
        for (auto name : {"A","B"}) report.checkpoint(name);
        std::map<std::string,std::map<std::string,int>> stops{{crowd,stop(crowd,2)}};
        if (beside) stops[other] = stop(other,1);
        report.crowd(on);
        report.action_counts(stops);
        report.action_counts(stops);  // each row counts again from the start
        line = report.left_out_line();
        CHECK_EQ(report.actions,(on ? 2 : 0) + (beside ? 1 : 0));
        return report.failed(player);
    };
    // The rats of chapter 9 come from the class of the engine itself.
    for (const std::string crowd : {"TdGame.SeqAct_TdCrowdSpawner","Engine.SeqAct_CrowdSpawner"}) {
        std::string line;
        CHECK(!judge(crowd,false,false,line));
        CHECK(line == "left out: crowd off, " + crowd + " 2");
        CHECK(judge(crowd,true,false,line));  // the crowd is on and its spawner has no code
        CHECK(line.empty());
        CHECK(judge(crowd,false,true,line));  // another action without code beside it
        CHECK(line == "left out: crowd off, " + crowd + " 2");
    }
    std::fclose(out);
}

TEST(route_visible_pawn_missing_from_display_fails_run) {
    std::istringstream file("check A 1\ncheck B 2\n");
    FILE* out = std::tmpfile();
    CHECK(out);
    if (!out) return;
    auto steps = route::read(file);
    route::Report report(out,30,steps,"A");
    route::Player player(steps,30,"A");
    report.memory = report.actors = 1;
    for (auto name : {"A","B"}) {
        report.checkpoint(name);
        player.tick({0,0,0,0,1,false,name});
    }
    CHECK(!report.failed(player));
    route::DrawAudit audit;
    CHECK(std::string(audit.observe(false,true)) == "drawn");
    CHECK(std::string(audit.observe(true,false)) == "hidden");
    report.missing_draws = audit.missing;
    CHECK(!report.failed(player));
    CHECK(std::string(audit.observe(false,false)) == "missing");
    report.missing_draws = audit.missing;
    CHECK(report.failed(player));
    CHECK_EQ(audit.checked, 3);
    CHECK_EQ(audit.hidden, 1);
    CHECK_EQ(audit.missing, 1);
    report.missing_draws = 0;
    CHECK(!report.failed(player));
    for (int* count : {&report.hull_sinks, &report.hull_held}) {
        *count = 0;
        CHECK(!report.failed(player));
        *count = 1;
        CHECK(report.failed(player));
        *count = -1;  // nobody watched
        CHECK(!report.failed(player));
    }
    std::fclose(out);
}

TEST(route_census_only_on_report_rows) {
    std::istringstream file("check A 1\ncheck B 2\n");
    FILE* out = std::tmpfile();
    CHECK(out);
    if (!out) return;
    route::Report report(out,30,route::read(file),"A");
    route::View view{0,0,0,0,1,false,"A"};
    std::vector<int> samples;
    for (int frame=0; frame<=1822; ++frame) {
        report.frame = frame;
        if (frame == 43) view.checkpoint = "B";
        view.dead = frame >= 61 && frame < 99;
        if (report.begin_frame(view,frame < 48 ? 0 : 2,frame == 1822))
            samples.push_back(frame);
    }
    const std::vector<int> expected{0,43,48,61,99,1800,1822};
    CHECK(samples == expected);
    CHECK(report.reached == 2 && !report.order);
    std::fclose(out);
}

// The film and view steps, without a game: one view in, one pad out.
namespace {
constexpr int kHz = 30;

route::Player player(const std::string& steps) {
    std::istringstream file("check A 5\n" + steps + "\ncheck B 5\n");
    return {route::read(file), kHz, "A"};
}

bool accepts(const std::string& steps) {
    try {
        player(steps);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

// Turns with the stick as the game does: up looks up, down looks down.
struct Body {
    route::View view{0, 0, 0, 0, 1, false, "A"};
    route::Pad pad;
    int ticks = 0;
    void play(route::Player& p) {
        pad = p.tick(view);
        view.pitch -= (pad.ry - 128) * 6;
        view.yaw += (pad.rx - 128) * 6;
        ++ticks;
    }
};
}  // namespace

// A resume at A does not bring B. Any other run needs it.
TEST(route_checkpoint_absent_after_a_resume) {
    const std::string text = "check Z 1\ncheck A 1\ncheck B 1 resumed  # not after a resume\nwait 1\ncheck C 1\n";
    for (const std::string start : {"Z", "A"}) {
        std::istringstream file(text);
        const auto steps = route::read(file);
        FILE* out = std::tmpfile();
        CHECK(out);
        if (!out) return;
        route::Report report(out,30,steps,start);
        route::Player player(steps,30,start);
        report.memory = report.actors = 1;
        route::View view{0,0,0,0,1,false,start};
        for (int i=0; i<200 && !player.done(); ++i) {
            if (i == 2) view.checkpoint = "A";
            if (i == 80) view.checkpoint = "C";
            report.checkpoint(view.checkpoint);
            player.tick(view);
        }
        CHECK(report.failed(player) == (start == "Z"));
        CHECK(player.failure == (start == "Z" ? "timeout line 3" : ""));
        std::fclose(out);
    }
    for (const char* bad : {"check A 1 later","check A","check A x","check A 1 resumed 2"}) CHECK(!accepts(bad));
}

TEST(route_skip_and_look_are_read) {
    for (const char* good : {"skip", "skip  # the first film", "look -80 90", "look 45 1  # up",
                             "look -80 60 100 200 -50 40", "event film 30"})
        CHECK(accepts(good));
    for (const char* bad : {"skip 3", "skip now", "look", "look -80", "look 0 30", "look 90 30", "look -90 30",
                            "look -80 0", "look -80 -3", "look -80 30 1", "look -80 30 1 2 3", "look -80 30 1 2 3 0",
                            "look -80 30 1 2 3 4 5", "event movie 30"})
        CHECK(!accepts(bad));
}

TEST(route_skip_presses_once_and_waits_for_the_end_of_the_film) {
    auto p = player("wait 0.1\nskip\nrun 1000 0 0 10 5");
    Body b;
    // The route asks for the film only where a step needs it, one step ahead.
    CHECK(!p.needs_film());
    b.play(p);
    CHECK(p.needs_film());
    b.view.film = true;
    int pressed = 0, presses = 0;
    bool down = false;
    for (int i = 0; i < 20; ++i) {
        b.play(p);
        const bool now = b.pad.key == route::Key::Skip;
        pressed += now;
        presses += now && !down;
        down = now;
        CHECK(b.pad.lx == 128 && b.pad.ly == 128);
    }
    CHECK_EQ(presses, 1);
    CHECK_EQ(pressed, 2);
    CHECK_EQ(p.line(), 3);
    b.view.film = false;
    b.play(p);
    CHECK_EQ(p.line(), 4);
    CHECK(b.pad.ly < 128);
    CHECK(!p.needs_film());
    CHECK(p.failure.empty());
}

TEST(route_skip_fails_without_a_film_and_when_the_film_goes_on) {
    auto none = player("skip");
    Body b;
    b.play(none);
    CHECK(none.failure == "no film to skip line 2");
    CHECK(b.pad.key == route::Key::None);
    CHECK(none.done());

    auto deaf = player("skip");
    Body c;
    c.view.film = true;
    while (!deaf.done() && c.ticks < 10 * kHz) c.play(deaf);
    CHECK(deaf.failure == "the film goes on line 2");
    CHECK_NEAR(c.ticks, 2 * kHz, 2);
}

TEST(route_disarm_takes_the_weapon_in_the_window_and_drops_it) {
    std::istringstream file("check A 1\ndisarm 5\ncheck A 1\n");
    route::Player p(route::read(file), 30, "A");
    route::View view{0,0,0,0,1,false,"A"};
    p.tick(view);
    CHECK(p.needs_foe());
    CHECK_EQ(p.tick(view).ly, 128);  // nobody in sight: she waits

    view.foe = true;
    view.foe_x = 500;
    auto pad = p.tick(view);
    CHECK(pad.ly < 128 && pad.key == route::Key::None);

    view.x = 420;  // within 110 units she stands and waits for the blow
    pad = p.tick(view);
    CHECK(pad.lx == 128 && pad.ly == 128 && pad.key == route::Key::None);
    view.disarm = true;
    CHECK(p.tick(view).key == route::Key::Weapon);

    view.disarm = view.foe = false;
    view.armed = true;
    view.move = 18;
    for (int i = 0; i < 20; ++i) CHECK(p.tick(view).key == route::Key::None);
    view.move = 1;
    CHECK(p.tick(view).key == route::Key::Weapon);
    view.armed = false;
    p.tick(view);
    CHECK(!p.needs_foe());
    CHECK(p.failure.empty());
}

TEST(route_disarm_fails_when_nobody_can_be_disarmed) {
    std::istringstream file("check A 1\ndisarm 1\ncheck A 1\n");
    route::Player p(route::read(file), 30, "A");
    route::View view{0,0,0,0,1,false,"A"};
    for (int i = 0; i < 60 && p.failure.empty(); ++i) p.tick(view);
    CHECK(p.failure == "timeout line 2");
}

TEST(route_disarm_walks_around_an_obstacle) {
    // A post stands at x 100 between her and the enemy at x 500. It is 60 units wide.
    std::istringstream file("check A 1\ndisarm 15\ncheck A 1\n");
    route::Player p(route::read(file), 30, "A");
    route::View view{0,0,0,0,1,false,"A"};
    p.tick(view);
    view.foe = true;
    view.foe_x = 500;
    for (int i = 0; i < 300 && view.x < 380 && p.failure.empty(); ++i) {
        const auto pad = p.tick(view);
        // She looks along x: the stick moves her forwards and to the right, behind a dead zone, and she slides.
        const auto stick = [](int value) {
            const int push = std::max(0, std::abs(value-128) - 39);
            return value < 128 ? -push/88.f*13 : push/88.f*13;
        };
        const auto post = [](float x, float y) { return x > 100 && x < 130 && std::abs(y) < 30; };
        if (const float x = view.x - stick(pad.ly); !post(x,view.y)) view.x = x;
        if (const float y = view.y + stick(pad.lx); !post(view.x,y)) view.y = y;
    }
    CHECK(view.x >= 380);
    CHECK(p.failure.empty());
}

TEST(route_disarm_with_a_radius_leaves_a_distant_enemy_alone) {
    for (const float height : {0.f, 900.f}) for (const float far : {500.f, 1500.f}) {
        std::istringstream file("check A 1\ndisarm 5 900\ncheck B 1\n");
        route::Player p(route::read(file), 30, "A");
        route::View view{0,0,0,0,1,false,"A"};
        p.tick(view);
        view.foe = true;
        view.foe_x = far;
        view.foe_z = height;
        for (int i = 0; i < 3; ++i) p.tick(view);
        CHECK_EQ(p.line(), far > 900 || height > 800 ? 3 : 2);
    }
    std::istringstream file("check A 1\ndisarm 5 900\ncheck B 1\n");
    route::Player p(route::read(file), 30, "A");
    route::View view{0,0,0,0,1,false,"A"};
    for (int i = 0; i < 3; ++i) p.tick(view);
    CHECK_EQ(p.line(), 3);  // nobody armed is there
}

TEST(route_event_film_waits_for_a_film) {
    auto p = player("event film 1\nskip");
    Body b;
    for (int i = 0; i < 10; ++i) b.play(p);
    CHECK_EQ(p.line(), 2);
    b.view.film = true;
    b.play(p);
    CHECK_EQ(p.line(), 3);
    CHECK(b.pad.key == route::Key::Skip);

    auto late = player("event film 1");
    Body c;
    while (!late.done() && c.ticks < 10 * kHz) c.play(late);
    CHECK(late.failure == "timeout line 2");
}

TEST(route_look_holds_the_pitch_and_comes_back_to_level) {
    constexpr float kDegree = 65536.f / 360;
    for (const float pitch : {-80.f, 45.f}) {
        auto p = player("look " + std::to_string(int(pitch)) + " 60\nwait 1");
        Body b;
        int held = 0;
        float furthest = 0;
        while (p.line() < 3 && b.ticks < 10 * kHz) {
            b.play(p);
            // Down is a stick below the middle.
            if (b.ticks == 2) CHECK((b.pad.ry > 128) == (pitch < 0));
            CHECK(b.pad.lx == 128 && b.pad.ly == 128 && b.pad.rx == 128);
            const float now = b.view.pitch / kDegree;
            held += std::fabs(now - pitch) < 3;
            if (std::fabs(now) > std::fabs(furthest)) furthest = now;
        }
        CHECK(p.failure.empty());
        CHECK_EQ(p.line(), 3);
        CHECK_NEAR(furthest, pitch, 3);
        CHECK_NEAR(b.view.pitch / kDegree, 0, 3);
        CHECK(held >= 60 && held < 75);
    }
}

TEST(route_look_walks_to_a_place) {
    auto p = player("look -60 30 1000 0 0 50\nwait 1");
    Body b;
    b.play(p);
    CHECK(b.pad.ly < 60);   // forward
    CHECK(b.pad.ry > 128);  // and down
    b.view.x = 980;
    b.play(p);
    CHECK_EQ(b.pad.ly, 128);
    CHECK(b.pad.ry > 128);
}

TEST(route_look_fails_when_the_view_does_not_turn) {
    auto p = player("look -80 30");
    route::View still{0, 0, 0, 0, 1, false, "A"};
    int ticks = 0;
    while (!p.done() && ticks < 10 * kHz) p.tick(still), ++ticks;
    CHECK(p.failure == "the view does not reach the pitch line 2");
}

// The other steps do not touch the new controls.
TEST(route_steps_before_skip_and_look_give_the_same_pad) {
    auto p = player("wait 0.2\nrun 500 300 0 40 5\njump 900 0 0 40 5\nuse 0.2");
    Body b;
    while (p.line() < 6 && b.ticks < 20 * kHz) {
        b.play(p);
        CHECK_EQ(b.pad.ry, 128);
        CHECK(b.pad.key != route::Key::Skip);
        CHECK(!p.needs_film());
        b.view.x += (128 - b.pad.ly) * .1f * std::cos(b.view.yaw * 6.2831853f / 65536);
        b.view.y += (128 - b.pad.ly) * .1f * std::sin(b.view.yaw * 6.2831853f / 65536);
    }
    CHECK_EQ(p.line(), 6);
}

// A restart at frame 8469 changes the approach to the Avenue rail. A fast
// vault puts the player back on the ground before the next jump pulse.
TEST(route_flight_releases_jump_after_the_avenue_rail) {
    std::ifstream file(AMR_SOURCE_DIR "/tools/routes/flight.route");
    const auto path = route::read(file);
    const auto approach = std::find_if(path.begin(), path.end(), [](const route::Step& s) {
        return s.op == "jump" && s.x == 10960 && s.y == 47460;
    });
    CHECK(approach != path.end());
    if (approach == path.end()) return;
    std::vector<route::Step> steps{{"check", "Avenue"}};
    steps.insert(steps.end(), approach, path.end());
    route::Player player(std::move(steps), 30, "Avenue");
    auto sample = [&](float x, float y, float z, int move) {
        return player.tick({x, y, z, -13031, move, false, "Avenue"});
    };
    CHECK(sample(11038, 47647, 3667, 5).key == route::Key::Jump);
    CHECK(sample(11042, 47607, 3604, 3).key == route::Key::Jump);
    CHECK(sample(11085, 47529, 3787, 1).key == route::Key::None);
    CHECK(sample(11128, 47439, 3677, 1).key == route::Key::None);
    CHECK(sample(11143, 47384, 3677, 1).key == route::Key::None);
    CHECK(!player.done());
}

// A lane compared its programs for days on a Flight without the collision of one zone. Another had no folder for it.
TEST(route_refuses_a_stage_that_lacks_the_collision_of_a_zone) {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / "amr-route-stage";
    fs::remove_all(root);
    amr::campaign::ChapterSpec chapter;
    chapter.id = "SP01b";
    chapter.zones = {{"A_p"}, {"A_p", "A_Art"}};
    const auto source = (root / "source").string();
    fs::create_directories(root);
    std::ofstream(source) << "levels";
    amr::Sha256Digest full{};
    for (size_t i = 0; i < 2; ++i) {
        const auto zone = root / ("E" + std::to_string(i));
        fs::create_directories(zone / "collision");
        for (const auto& level : chapter.zones[i]) std::ofstream(zone / "collision" / (level + ".alc")) << "x";
        CHECK(amr::LevelCollisionSourceHashes::append_sample((zone / "alc3.sources").string(), source, full));
    }
    const auto gap = [&] { return amr::stage_gap(chapter, root.string()); };
    CHECK(gap().empty());
    fs::rename(root / "E1/alc3.sources", root / "kept");
    CHECK(gap().find("alc3.sources") != std::string::npos);
    std::ofstream(root / "E1/alc3.sources") << '@' << std::string(64, '0') << '\n';  // of another core
    CHECK(gap().find("stale") != std::string::npos);
    fs::rename(root / "kept", root / "E1/alc3.sources");
    CHECK(gap().empty());
    fs::remove(root / "E1/collision/A_Art.alc");
    CHECK(gap().find("A_Art") != std::string::npos);
    fs::remove_all(root / "E1/collision");
    CHECK(gap().find("A_p in ") != std::string::npos);
    fs::remove_all(root / "E1");
    CHECK(gap().find("E1") != std::string::npos);
    fs::remove_all(root);
}

TEST(route_compares_the_zones_entered_with_those_of_its_checkpoints) {
    amr::campaign::ChapterSpec chapter;
    chapter.id = "SP01b";
    chapter.checkpoints = {{"A", 0, 0}, {"Flyby", 1, 1}, {"B", 2, 2}, {"C", 2, 3}, {"D", 3, 4}};
    std::istringstream file("check A 1\ncheck B 1\ncheck C 1\ncheck D 1\n");
    const auto steps = route::read(file);
    const auto gap = [&](const char* start, const std::vector<int>& entered) {
        return amr::zone_gap(chapter, steps, start, entered);
    };
    CHECK(gap("A", {0, 2, 3}).empty());
    CHECK(gap("B", {2, 3}).empty());
    CHECK(gap("A", {0, 2, 0, 2, 3}).empty());  // a death takes her back
    CHECK(!gap("A", {0, 3}).empty());
    CHECK(!gap("A", {0, 2}).empty());
    CHECK(!gap("A", {0, 3, 2}).empty());
    std::istringstream part("check A 1\ncheck B 1\n");  // ends at a checkpoint before its levels have come
    const auto inside = route::read(part);
    CHECK(amr::zone_gap(chapter, inside, "A", {0}).empty());
    CHECK(!amr::zone_gap(chapter, inside, "A", {0, 1}).empty());
    CHECK(gap("A", {0, 2, 1, 3}) == "entered the zones 0 2 1 3, the checkpoints lie in 0 2 3");
    chapter.zones = {{"p"}, {"p", "x"}, {"p", "room"}, {"p", "room", "hall"}};
    CHECK(gap("A", {0, 3}).empty());  // the room is part of the hall, which stays drawn
    CHECK(!gap("A", {0, 2}).empty());
    chapter.zones[2].push_back("lights");
    CHECK(!gap("A", {0, 3}).empty());
}

TEST(route_train_crossing_checks_the_whole_approach) {
    const route::Crossing crossing("clear:1000,0,50,100,2");
    CHECK(crossing.blocked(0,0,50,1000,0,0));  // past the crossing by the last tick
    CHECK(crossing.blocked(995,0,50,500,0,0));  // leaving, but still too close
    CHECK(!crossing.blocked(0,0,50,-1000,0,0));
    CHECK(!crossing.blocked(0,0,50,400,0,0));
    CHECK(!crossing.blocked(0,0,250,1000,0,0));  // another track overhead
    CHECK(!crossing.blocked(1000,0,50,0,0,0));
    for (auto bad : {"clear:0,1,2,3", "clear:0,0,0,1,-1", "clear:0,0,0,0,1", "clear:0,0,0,1,1x"}) {
        bool rejected = false;
        try { route::Crossing point(bad); } catch (const std::runtime_error&) { rejected = true; }
        CHECK(rejected);
    }
}

TEST(route_ambush_waits_in_cover_and_disarms_during_a_strike) {
    auto player = route_of("ambush 300 5\ndisarm 5 early\n");
    route::View view{0,0,0,0,1,false,"A"};
    view.foe = true;
    view.foe_y = 500;
    const auto waiting = player.tick(view);
    CHECK(waiting.lx == 128 && waiting.ly == 128 && waiting.rx > 128);
    view.foe_y = 0;
    view.foe_x = 100;
    view.foe_move = 17;
    for (int i=0; i<9; ++i) CHECK(player.tick(view).key == route::Key::None);
    CHECK(player.tick(view).key == route::Key::Weapon);
}

TEST(route_disarm_anticipates_a_strike_only_when_requested) {
    for (bool early : {false,true}) {
        auto p = route_of(early ? "disarm 5 900 keep early\n" : "disarm 5 900 keep\n");
        route::View view{0,0,0,0,1,false,"A"};
        view.foe = true;
        view.foe_x = 100;
        view.foe_move = 17;
        for (int i=1; i<=11; ++i)
            CHECK(p.tick(view).key == (early && i == 10 ? route::Key::Weapon : route::Key::None));
        view.disarm = true;
        CHECK(p.tick(view).key == route::Key::Weapon);
    }
    for (const char* bad : {"disarm 5 early early", "disarm 5 900 early keep", "disarm 5 900 keep earlier"})
        CHECK(!accepts(bad));
}

TEST(route_fight_counts_distinct_stumbles_before_the_grab) {
    auto player = route_of("fight 2 30 1000\n");
    route::View view{0,0,0,0,1,false,"A"};
    view.foe = true;
    view.foe_x = 100;
    view.foe_move = 17;
    CHECK(player.tick(view).key == route::Key::Attack);
    view.foe_move = 35;
    for (int i=0; i<20; ++i) CHECK(player.tick(view).key != route::Key::Weapon);
    view.foe_move = 17;
    view.left = false;
    const auto dodge = player.tick(view);
    CHECK(dodge.key == route::Key::Jump && dodge.lx == 255);
    view.foe_move = 35;
    for (int i=0; i<12; ++i) CHECK(player.tick(view).key != route::Key::Weapon);
    CHECK(player.tick(view).key == route::Key::Weapon);
    view.move = 18;
    view.checkpoint = "B";
    player.tick(view);
    CHECK(player.done() && player.failure.empty());
}

TEST(route_shoot_is_read) {
    for (const char* good : {"shoot Convoy_Chase_Spt.DynamicBlockingVolume_3 40 10", "shoot at 1 2 -3 40 10 zoom", "shoot A.B 40 10 zoom  # the van", "press zoom 0.1"})
        CHECK(accepts(good));
    for (const char* bad : {"shoot", "shoot A.B 40", "shoot A 40 10", "shoot A.B 0 10", "shoot at 1 2 40 10", "shoot A.B 40 10 scope", "shoot A.B 40 10 zoom zoom", "shoot A.B 40 0"})
        CHECK(!accepts(bad));
}

TEST(route_shoot_follows_a_target_and_fires_once) {
    // A van crosses her view 3,000 units away and 500 below her eye, at 1,200 units a second.
    for (const bool zoom : {false, true}) {
        auto p = player(std::string("shoot Map.Van 40 8") + (zoom ? " zoom" : "") + "\nwait 1");
        Body b;
        b.view.eye_z = 60;
        b.play(p);
        CHECK(p.target() && p.target()->name == "Map.Van");
        int presses = 0, zooms = 0, pressed = 0;
        bool down = false, looked = false;
        float off = 0;
        for (int i = 0; i < 8 * kHz && p.line() < 3; ++i) {
            b.view.aims = i > 10;  // it comes round a corner
            b.view.aim_x = 3000;
            b.view.aim_y = -1500 + 40 * float(i);
            b.view.aim_z = -440;
            b.pad = p.tick(b.view);
            // Behind the dead zone of the stick the view turns up to 170 degrees a second.
            const auto turn = [](int stick) { return int(std::copysign(std::max(0,std::abs(stick-128)-39) * 11.6f,float(stick-128))); };
            b.view.yaw += turn(b.pad.rx);
            b.view.pitch -= turn(b.pad.ry);
            zooms += b.pad.key == route::Key::Zoom;
            if (i > 20 && b.pad.key == route::Key::Zoom) b.view.zoomed = true;  // the first press is lost
            const bool now = b.pad.key == route::Key::Attack;
            if (now && !down) {
                ++presses;
                looked = b.view.zoomed;
                const float yaw = float(b.view.yaw) * .00009587379924f, pitch = float(b.view.pitch) * .00009587379924f;
                const float far = std::hypot(b.view.aim_x,b.view.aim_y);
                off = std::hypot(far * std::remainder(std::atan2(b.view.aim_y,b.view.aim_x)-yaw,6.283185307f), far * (std::atan2(-500.f,far)-pitch));
            }
            pressed += now;
            down = now;
            CHECK(b.pad.lx == 128 && b.pad.ly == 128);
        }
        CHECK_EQ(presses, 1);
        CHECK_EQ(pressed, kHz / 15);
        CHECK(off < 60);
        CHECK(p.failure.empty());
        CHECK_EQ(p.line(), 3);
        CHECK(zoom ? looked && zooms == 2 : !zooms);  // the end of the first press, and the second one a second later
        CHECK(!p.target());
    }
}

TEST(route_shoot_says_what_was_missing) {
    const auto why = [](const char* step, bool aims, float turns) {
        auto p = player(step);
        Body b;
        b.view.aims = aims;
        b.view.aim_x = 1000;
        while (!p.done() && b.ticks < 10 * kHz) {
            b.play(p);
            b.view.yaw += int(turns);
            CHECK(b.pad.key != route::Key::Attack);
        }
        CHECK_NEAR(b.ticks, 2 * kHz, 2);
        return p.failure;
    };
    CHECK(why("shoot Map.Van 40 2", false, 0) == "no target line 2");
    CHECK(why("shoot Map.Van 40 2 zoom", true, 0) == "no scope line 2");
    CHECK(why("shoot at 1000 0 0 1 2", false, 3000) == "the view does not stay on the target line 2");
}

TEST(route_disarm_keep_ends_with_the_weapon_in_her_hands) {
    for (const bool keep : {false, true}) {
        auto p = player(std::string("disarm 5 900") + (keep ? " keep" : "") + "\nwait 1");
        route::View view{0,0,0,0,1,false,"A"};
        view.foe = true;
        view.foe_x = 75;
        while (p.line() < 2) p.tick(view);
        view.disarm = true;
        CHECK(p.tick(view).key == route::Key::Weapon);
        view.disarm = view.foe = false;
        view.armed = true;
        view.move = 18;
        for (int i = 0; i < 20; ++i) CHECK(p.tick(view).key == route::Key::None);
        view.move = 1;
        CHECK((p.tick(view).key == route::Key::Weapon) == !keep);
        CHECK_EQ(p.line(), keep ? 3 : 2);
        CHECK(p.failure.empty());
    }
    for (const char* bad : {"disarm 5 keep", "disarm 5 900 drop", "disarm 5 900 keep keep", "gun 900", "gun 0 5", "gun 5000 5", "gun 900 5 0", "gun 900 5 1 1"})
        CHECK(!accepts(bad));
}

TEST(route_gun_fires_at_the_enemy_in_view_and_ends_without_one) {
    struct Case { const char* step; float far; bool taps; int rest; };
    for (const auto& c : {Case{"gun 4000 20",1000,false,kHz}, Case{"gun 4000 20 0.1",2500,true,kHz/10}}) {
        auto p = player(std::string(c.step) + "\nwait 1");
        Body b;
        b.view.eye_z = 60;
        b.view.armed = b.view.foe = true;
        b.view.foe_x = c.far;
        b.view.foe_y = c.far;
        b.view.foe_z = 60;
        int first = -1, held = 0, ticks = 0;
        for (int i = 0; i < 4 * kHz; ++i) {
            b.pad = p.tick(b.view);
            CHECK(p.line() < 3);
            if (p.line() < 2) continue;
            CHECK(p.needs_foe() && p.target());
            const auto turn = [](int stick) { return int(std::copysign(std::max(0,std::abs(stick-128)-39) * 11.6f,float(stick-128))); };
            const float off = std::remainder(.7853981634f - float(b.view.yaw) * .00009587379924f,6.283185307f);
            const bool fires = b.pad.key == route::Key::Attack;
            if (fires) CHECK(std::abs(off) * c.far * 1.4142f < 60);  // never before the view is on him
            if (fires && first < 0) first = i;
            if (first >= 0) ++ticks, held += fires;
            b.view.yaw += turn(b.pad.rx);
            b.view.pitch -= turn(b.pad.ry);
            CHECK(b.pad.lx == 128 && b.pad.ly == 128);
        }
        CHECK(first > 0 && first < 2 * kHz);
        CHECK(c.taps ? held * 2 < ticks && held * 6 > ticks : held == ticks);
        // Behind a wall he is waited for, one second if the line says nothing, then the step is over.
        b.view.foe = false;
        for (int i = 0; i < c.rest; ++i) {
            CHECK(p.tick(b.view).key == route::Key::None);
            CHECK_EQ(p.line(), 2);
        }
        p.tick(b.view);
        CHECK_EQ(p.line(), 3);
        CHECK(p.failure.empty());
    }
    // Without a weapon there is nothing to do, and the limit is no failure.
    for (const bool armed : {false, true}) {
        auto p = player("gun 3000 1\nwait 1");
        route::View view{0,0,0,0,1,false,"A"};
        view.armed = armed;
        view.foe = true;
        view.foe_x = 500;
        while (p.line() < 2) p.tick(view);
        int n = 0;
        while (p.line() == 2 && n < 10 * kHz) p.tick(view), ++n;
        CHECK(armed ? n >= kHz-2 && n <= kHz+2 : n <= 3);
        CHECK(p.failure.empty());
    }
}

TEST(route_chapter_transition_observes_the_last_tick_once) {
    for (const std::string event : {"completed", "complete"}) {
        std::istringstream file("check A 1\nevent " + event + " 2\n");
        route::Player player(route::read(file),30,"A");
        route::View view{0,0,0,0,1,false,"A"};
        player.tick(view);
        CHECK(!player.chapter_transition(view));
        CHECK(!player.done());
        view.completed = true;
        CHECK_EQ(player.chapter_transition(view), event == "completed");
        CHECK_EQ(player.done(), event == "completed");
        CHECK(!player.chapter_transition(view));
        CHECK(player.failure.empty());
    }
}
