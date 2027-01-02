// The way of her hands to an edge (TdMove_IntoGrab) must end: at the edge, on the ground or in a fall.
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "core/natives_engine.h"
#include "core/me_campaign.h"
#include "core/me_parkour.h"
#include "core/movement.h"
#include "test.h"
#include "vita/me_sp01_vita.h"

using namespace amr;
using namespace amr::vita;

namespace {

constexpr float kTick = 1.f / 30;

// Chapter 2 at the checkpoint before the inside corner of two roof pieces, where the console left her hanging in the air.
struct Corner {
    Sp01VitaSession session;
    World* w = nullptr;
    Object *pc = nullptr, *pawn = nullptr;

    bool start() {
        const char *data = std::getenv("ME_CAMPAIGN_DATA_ROOT"), *stage = std::getenv("ME_STORY_STAGE"), *table = std::getenv("ME_STORY_TABLE");
        if (!data || !stage || !table || !std::filesystem::exists(std::string(stage) + "/sp02")) {
            amrtest::skip("needs ME_CAMPAIGN_DATA_ROOT, ME_STORY_STAGE with SP02 and ME_STORY_TABLE");
            return false;
        }
        std::ifstream input(table);
        campaign::add_chapters(input);
        Sp01VitaOptions opt;
        opt.chapter = "SP02";
        opt.language = "FRA";
        opt.root = data;
        opt.stage = std::string(stage) + "/sp02";
        std::string why;
        const bool up = session.boot(opt, why) && session.start(why) && session.advance_to_playable_start(why) &&
                        session.resume_checkpoint("ChaseJK", why);
        if (!up) std::printf("    %s\n", why.c_str());
        CHECK(up);
        if (!up) return false;
        w = &session.story().scene.world;
        pc = w->local_player()->controller();
        for (int i = 0; i < 60; ++i) tick(0, 0);
        pawn = w->get_object(pc, "Pawn");
        return true;
    }
    void tick(float forward, float strafe) {
        PadSample pad{};
        pad.dt = kTick;
        pad.ly = int(128 - std::lround(forward * 127));
        pad.lx = int(128 + std::lround(strafe * 127));
        CHECK(session.tick_pad(pad));
    }
    int move() { return w->get_byte(pawn, "MovementState"); }
    void set_move(uint8_t move) {
        w->event_parms(pawn, "SetMove", [&](Function* fn, uint8_t* args) { args[fn->find_prop(names().make("NewMove"))->offset] = move; });
    }
    // In the air after the jump off a wall.
    void fly(Vec3 at, Vec3 speed, int yaw) {
        set_move(1);
        w->set_vec(pawn, "Velocity", {});
        for (auto* o : {pawn, pc}) w->set_rot(o, "Rotation", {0, yaw, 0});
        w->set_vec(pawn, "Location", at);
        actor_set_physics(*w, pawn, 2);
        set_move(2);
        set_move(12);
        w->set_vec(pawn, "Location", at);
        w->set_vec(pawn, "Velocity", speed);
    }
};

}  // namespace

// The console stopped in this corner in the first play of chapter 2. Her hands go to a place inside the roof piece beside
// her: each tick is 13 units into that piece and 1 down, and the slide is refused because its 1% push off the wall counts
// more than the fall. So her speed is zero again on every tick. The rule of the PC holds her for ever.
TEST(me_grab_in_a_corner_ends) {
    Corner game;
    if (!game.start()) return;
    auto& w = *game.w;
    struct Start { Vec3 at, speed; float forward; };
    const Start starts[] = {{{1882.2310f, 8854.2070f, 3107.3457f}, {495, -6, 45}, 1}, {{1895.4734f, 8854.1826f, 3107.9568f}, {397.2729f, -.7324f, -8.3350f}, 0}};
    for (const bool pc_rule : {true, false})
        for (const auto& start : starts) {
            fall_holds = pc_rule;
            game.fly(start.at, start.speed, -5000);
            Vec3 last = w.get_vec(game.pawn, "Location");
            int still = 0, longest = 0, grab = 0, lands = -1;
            for (int i = 0; i < 90 && lands < 0; ++i) {
                game.tick(start.forward, 0);
                const auto at = w.get_vec(game.pawn, "Location");
                const bool same = at.x == last.x && at.y == last.y && at.z == last.z;
                still = same ? still + 1 : 0;
                longest = std::max(longest, still);
                grab += game.move() == 14;
                last = at;
                if (w.get_byte(game.pawn, "Physics") == 1) lands = i;
            }
            std::printf("    %s: still for %d ticks, %d in IntoGrab, on the ground at tick %d, z %.1f\n", pc_rule ? "rule of the PC" : "ours", longest, grab, lands, double(last.z));
            CHECK(!w.get_bool(game.pawn, "bDeleteMe"));
            if (pc_rule) {
                // The place she wants lies inside the roof piece beside her: its face is at y 8824 and she is 30 wide.
                const auto goal = w.get_vec(me_current_move(w, game.pawn), "PreciseLocation");
                std::printf("    wanted place %.3f %.3f %.3f, speed %.1f\n", double(goal.x), double(goal.y), double(goal.z), double(w.get_float(me_current_move(w, game.pawn), "PreciseLocationSpeed")));
                CHECK(goal.y < 8854 && std::fabs(goal.x - last.x) < 2 && goal.z < last.z);
                CHECK(longest > 80);
                CHECK_EQ(lands, -1);
                continue;
            }
            CHECK(longest >= 15 && longest <= 17);  // half a second at 30 Hz
            CHECK(lands > 0);
            CHECK(std::fabs(last.x - start.at.x) < 40 && std::fabs(last.y - start.at.y) < 40);
        }
    fall_holds = true;
}

// The same corner from starts that were played on the PC (62 of them, 33.3 ms, a wall run jump, the stick released or forward).
// With the view near the wall she grabs, a little off she falls, far off she can stop in the air on the PC too.
TEST(me_grab_in_a_corner_goes_as_on_the_pc) {
    Corner game;
    if (!game.start()) return;
    auto& w = *game.w;
    struct Start { Vec3 at, speed; int yaw; float forward; const char* pc; };
    const Vec3 far{1768.607f, 8854.838f, 3044.861f}, back{1765.607f, 8854.838f, 3044.861f}, fast{550, -5, 480}, near{1890.2f, 8854.2f, 3107.9f}, slow{495, -6, 80};
    const Start starts[] = {{far, fast, 0, 0, "grab"}, {far, fast, 3000, 0, "grab"}, {far, fast, 8000, 0, "grab"}, {far, fast, -3000, 0, "fall"},
                            {far, fast, -1000, 0, "fall"},
                            {far, fast, -5000, 0, "fall"}, {far, fast, -8000, 0, "fall"},
                            {back, fast, 0, 0, "grab"}, {back, fast, 3000, 0, "grab"}, {back, fast, 8000, 0, "grab"}, {back, fast, -1000, 0, "fall"},
                            {back, fast, -4000, 0, "fall"}, {back, fast, -16384, 0, "grab"},
                            {back, fast, -5000, 0, "freeze"}, {back, fast, -8000, 0, "freeze"}, {back, fast, -10000, 0, "freeze"}, {near, slow, 0, 0, "grab"}, {near, slow, 3000, 0, "grab"},
                            {near, slow, -3000, 0, "fall"}, {far, fast, 0, 1, "vault"}};
    // Tick by tick against the PC, yaw -5000: with the stick at rest she slides down and falls, with it forward she hangs for good.
    struct Tick { int tick; Vec3 at; float down; int move; };
    const auto compare = [&](const char* name, float forward, Vec3 from, Vec3 speed, const std::vector<Tick>& pc) {
        fall_holds = true;
        game.fly(from, speed, -5000);
        for (int i = 0; i <= pc.back().tick; ++i) {
            game.tick(forward, 0);
            const auto at = w.get_vec(game.pawn, "Location"), v = w.get_vec(game.pawn, "Velocity");
            for (const auto& row : pc) {
                if (row.tick != i) continue;
                std::printf("    %s tick %d: %.4f %.4f %.4f, down %.3f, move %d; the PC %.4f %.4f %.4f, %.3f, %d\n", name, i, double(at.x), double(at.y),
                            double(at.z), double(v.z), game.move(), double(row.at.x), double(row.at.y), double(row.at.z), double(row.down), row.move);
                CHECK(std::fabs(at.x - row.at.x) < .02f && std::fabs(at.y - row.at.y) < .02f && std::fabs(at.z - row.at.z) < .02f);
                CHECK_NEAR(v.z, row.down, .5f);
                CHECK_EQ(game.move(), row.move);
            }
        }
    };
    compare("slides", 0, {1882.2310f, 8854.2070f, 3107.3457f}, {495, -6, 45},
            {{0, {1895.00073f, 8854.05176f, 3107.8186f}, -16.626f, 12}, {1, {1895.09265f, 8854.18066f, 3106.37549f}, -69.9609f, 14},
             {2, {1895.1095f, 8854.3125f, 3103.15454f}, -123.296f, 14}});
    compare("the same, forward", 1, {1882.2310f, 8854.2070f, 3107.3457f}, {495, -6, 45},
            {{0, {1895.47339f, 8854.18262f, 3107.95679f}, -8.335f, 12}, {1, {1895.47339f, 8854.18262f, 3107.95679f}, 0, 14},
             {59, {1895.47339f, 8854.18262f, 3107.95679f}, 0, 14}});
    compare("hangs", 0, {1895.4734f, 8854.1826f, 3107.9568f}, {397.2729f, -.7324f, -8.3350f},
            {{0, {1895.47339f, 8854.18262f, 3107.95679f}, 0, 14}, {59, {1895.47339f, 8854.18262f, 3107.95679f}, 0, 14}});
    for (const bool pc_rule : {true, false})
        for (const auto& start : starts) {
            fall_holds = pc_rule;
            game.fly(start.at, start.speed, start.yaw);
            int into = 0, still = 0, longest = 0;
            std::string how;
            Vec3 last = start.at;
            for (int i = 0; i < 61 && how.empty(); ++i) {
                game.tick(start.forward, 0);
                const auto at = w.get_vec(game.pawn, "Location");
                still = at.x == last.x && at.y == last.y && at.z == last.z ? still + 1 : 0;
                longest = std::max(longest, still);
                last = at;
                into += game.move() == 14;
                if (game.move() == 3) how = "grab";
                else if (game.move() == 9) how = "vault";
                else if (w.get_byte(game.pawn, "Physics") == 1) how = "fall";
            }
            if (how.empty()) how = longest > 30 ? "freeze" : "open";
            std::printf("    %s x %.0f yaw %6d stick %.0f: %s, %d in IntoGrab, still %d, at %.2f %.2f %.2f; the PC: %s\n", pc_rule ? "PC rule" : "help   ",
                        double(start.at.x), start.yaw, double(start.forward), how.c_str(), into, longest, double(last.x), double(last.y), double(last.z), start.pc);
            if (pc_rule) CHECK(std::string(start.pc).find(how) != std::string::npos);
            else CHECK(how != "freeze");
        }
    fall_holds = true;
}

// A fall that moves is the same with and without the rule, to the last bit.
TEST(me_grab_a_fall_that_moves_is_the_one_of_the_pc) {
    Corner game;
    if (!game.start()) return;
    auto& w = *game.w;
    int compared = 0, held = 0;
    for (int yaw : {0, -2500, -5000})
        for (float dx : {-16.5f, -8.f, 3.f})
            for (float up = 5; up < 130; up += 15) {
                std::vector<Vec3> path[2];
                for (const bool pc_rule : {true, false}) {
                    fall_holds = pc_rule;
                    game.fly({1890.231f + dx, 8854.207f, 3107.864f}, {495, -6, up}, yaw);
                    for (int i = 0; i < 14; ++i) {
                        game.tick(0, 0);
                        path[pc_rule].push_back(w.get_vec(game.pawn, "Location"));
                    }
                }
                ++compared;
                const auto &a = path[0], &b = path[1];
                for (size_t i = 0; i < a.size(); ++i) CHECK(a[i].x == b[i].x && a[i].y == b[i].y && a[i].z == b[i].z);
                held += a[12].z == a[13].z && w.get_byte(game.pawn, "Physics") == 2;
            }
    fall_holds = true;
    std::printf("    %d falls, %d of them held at the end\n", compared, held);
    CHECK_EQ(compared, 81);
}
